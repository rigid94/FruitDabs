/*
 * The simulated Peak Pro. Shares nothing with the code it is there to test:
 * its Lorax server, its CBOR and its SHA-256 are its own.
 */
#include <stdio.h>
#include <stdlib.h>

#include "sim_internal.h"
#include "sim_peak.h"

#define VALUES 80
#define VALUE_MAX 400
#define PATH_MAX_LEN 40

#define ST_OPCODE 0x01
#define ST_PATH 0x02
#define ST_VALUE 0x03
#define ST_LONG 0x04
#define ST_UNLOCK 0x05
#define ST_BUSY 0x06
#define ST_LOCKED 0x0A

#define CAN_READ 1
#define CAN_WRITE 2

struct value {
    bool used;
    char path[PATH_MAX_LEN];
    uint8_t can;
    uint8_t fail;
    uint16_t len;
    uint8_t data[VALUE_MAX];
    uint32_t reads, writes;
};

struct sim_peak {
    sim *s;
    bool stuck;
    sim_periph *p;
    sim_peak_config c;
    struct value v[VALUES];
    uint16_t h_reply;

    bool unlocked, have_seed;
    uint8_t seed[16];
    struct value *open;
    uint16_t open_handle;
    uint8_t open_flags;
    uint16_t open_end; /* where the data written so far ends */

    bool heating, counted;
    uint64_t started, active_until;
    uint32_t preheat;
    float hotter; /* what was added to the cycle that runs */
    uint64_t lantern_until;
    uint8_t rest;

    bool refuse_unlock, no_limits, silent;
    unsigned lose_cmd_skip, lose_cmd, lose_reply_skip, lose_reply;
    uint32_t delay;
    unsigned delayed;
    sim_peak_hook hook;
    void *hook_ctx;
    bool fresh; /* no command yet on this connection */
    sim_peak_stats st;
};

#define LOCK(d) pthread_mutex_lock(&(d)->s->mutex)
#define UNLOCK(d) pthread_mutex_unlock(&(d)->s->mutex)

/* ---- SHA-256, written apart from the app's ------------------------------------- */

static uint32_t ror(uint32_t x, int n) { return x >> n | x << (32 - n); }

/* Of exactly 32 bytes: one block. */
static void digest32(const uint8_t in[32], uint8_t out[32])
{
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
    };
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint32_t w[64] = {0}, x[8];

    for (int i = 0; i < 32; i++)
        w[i / 4] |= (uint32_t)in[i] << (24 - 8 * (i % 4));
    w[8] = 0x80000000u;
    w[15] = 256;
    for (int i = 16; i < 64; i++)
        w[i] = w[i - 16] + w[i - 7] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3) +
               (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10);
    memcpy(x, h, sizeof x);
    for (int i = 0; i < 64; i++) {
        uint32_t a = x[7] + (ror(x[4], 6) ^ ror(x[4], 11) ^ ror(x[4], 25)) +
                     ((x[4] & x[5]) ^ (~x[4] & x[6])) + k[i] + w[i];
        uint32_t b = (ror(x[0], 2) ^ ror(x[0], 13) ^ ror(x[0], 22)) +
                     ((x[0] & x[1]) ^ (x[0] & x[2]) ^ (x[1] & x[2]));

        memmove(x + 1, x, 7 * sizeof x[0]);
        x[4] += a;
        x[0] = a + b;
    }
    for (int i = 0; i < 32; i++)
        out[i] = (uint8_t)((h[i / 4] + x[i / 4]) >> (24 - 8 * (i % 4)));
}

/* ---- the store of values ----------------------------------------------------------- */

static struct value *find(sim_peak *d, const char *path)
{
    for (int i = 0; i < VALUES; i++)
        if (d->v[i].used && strcmp(d->v[i].path, path) == 0)
            return &d->v[i];
    return NULL;
}

static struct value *put(sim_peak *d, const char *path, const void *data, size_t len)
{
    struct value *v = find(d, path);

    for (int i = 0; !v && i < VALUES; i++)
        if (!d->v[i].used) {
            v = &d->v[i];
            memset(v, 0, sizeof *v);
            v->used = true;
            v->can = CAN_READ | CAN_WRITE;
            snprintf(v->path, sizeof v->path, "%s", path);
        }
    if (!v || len > VALUE_MAX) {
        fprintf(stderr, "sim_peak: no room for %s\n", path);
        abort();
    }
    memcpy(v->data, data, len);
    v->len = (uint16_t)len;
    return v;
}

static void float_bytes(uint8_t out[4], float f)
{
    uint32_t u;

    memcpy(&u, &f, 4);
    for (int i = 0; i < 4; i++)
        out[i] = (uint8_t)(u >> (8 * i));
}

static float bytes_float(const uint8_t *p)
{
    uint32_t u = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
    float f;

    memcpy(&f, &u, 4);
    return f;
}

static struct value *put_float(sim_peak *d, const char *path, float f)
{
    uint8_t b[4];

    float_bytes(b, f);
    return put(d, path, b, 4);
}

static struct value *put_byte(sim_peak *d, const char *path, uint8_t b) { return put(d, path, &b, 1); }

static float value_float(sim_peak *d, const char *path)
{
    struct value *v = find(d, path);

    return v && v->len >= 4 ? bytes_float(v->data) : 0.0f;
}

/* ---- the heat cycle ------------------------------------------------------------------- */

#define FADE_MS 3000
#define BOOST_MS 15000
#define ROOM_TEMP 24.0f

/* Bring the values that follow the clock up to the present. */
static void refresh(sim_peak *d)
{
    uint64_t now = d->s->now;
    float target = value_float(d, "/p/app/thc/temp");
    float heater = ROOM_TEMP, elapsed = 0, total = 0;
    uint8_t state = d->rest;

    if (d->heating)
        target += d->hotter;

    if (d->heating && now >= d->active_until + FADE_MS)
        d->heating = false;
    if (d->heating) {
        uint64_t ready = d->started + d->preheat;

        if (now < ready) {
            state = 7;
            heater = ROOM_TEMP + (target - ROOM_TEMP) * (float)(now - d->started) / (float)d->preheat;
        } else {
            state = now < d->active_until ? 8 : 9;
            elapsed = (float)(now - ready) / 1000.0f;
            total = (float)(d->active_until - ready) / 1000.0f;
            heater = target;
            if (!d->counted) {
                d->counted = true;
                put_float(d, "/p/app/odom/0/nc", value_float(d, "/p/app/odom/0/nc") + 1.0f);
            }
        }
    }
    if (find(d, "/p/app/stat/elap"))
        put_float(d, "/p/app/stat/elap", elapsed);
    if (find(d, "/p/app/stat/tott"))
        put_float(d, "/p/app/stat/tott", total);
    if (find(d, "/p/app/ltrn/remt"))
        put_float(d, "/p/app/ltrn/remt", d->lantern_until > now ? (float)(d->lantern_until - now) / 1000.0f : 0.0f);
    if (d->lantern_until && now >= d->lantern_until) {
        d->lantern_until = 0;
        put_byte(d, "/p/app/ltrn/cmd", 0);
    }
    if (find(d, "/p/app/stat/id"))
        put_byte(d, "/p/app/stat/id", state);
    if (find(d, "/p/app/htr/temp"))
        put_float(d, "/p/app/htr/temp", heater);
    if (find(d, "/p/app/htr/tcmd"))
        put_float(d, "/p/app/htr/tcmd", d->heating ? target : 0.0f);
    if (find(d, "/p/app/htr/ttag"))
        put_float(d, "/p/app/htr/ttag", target);
}

static void begin_cycle(sim_peak *d)
{
    d->heating = true;
    d->counted = false;
    d->hotter = 0;
    d->started = d->s->now;
    d->active_until = d->started + d->preheat +
                      (uint64_t)(1000.0f * value_float(d, "/p/app/thc/time"));
}

static void select_profile(sim_peak *d, int n)
{
    static const char *const part[] = {"name", "temp", "time", "colr", "btmp", "btim"};

    for (int i = 0; i < 6; i++) {
        char from[PATH_MAX_LEN], to[PATH_MAX_LEN];
        struct value *v;

        snprintf(from, sizeof from, "/u/app/hc/%d/%s", n, part[i]);
        snprintf(to, sizeof to, "/p/app/thc/%s", part[i]);
        v = find(d, from);
        if (v)
            put(d, to, v->data, v->len);
    }
}

static void hang_up(void *arg)
{
    sim_peak *d = arg;

    sim_periph_disconnect(d->p, 0x13);
    sim_periph_set_powered(d->p, false);
}

static uint8_t mode_command(sim_peak *d, uint8_t mode)
{
    d->st.mode_commands++;
    switch (mode) {
    case 0:
        d->st.offs++;
        d->heating = false;
        d->rest = 3;
        sim_after(d->s, 60, hang_up, d); /* it answers first */
        return 0;
    case 1:
        d->rest = 4;
        return 0;
    case 2:
        if (!d->stuck)
            d->rest = 5;
        return 0;
    case 7:
        d->st.starts++;
        if (!d->heating && d->rest != 13 && d->rest != 3) /* it says yes and does nothing */
            begin_cycle(d);
        return 0;
    case 8:
        d->st.stops++;
        d->heating = false;
        return 0;
    case 9:
        d->st.boosts++;
        if (!d->heating)
            return ST_VALUE;
        d->active_until += BOOST_MS;
        return 0;
    default:
        return ST_VALUE;
    }
}

/* ---- writing a value -------------------------------------------------------------------- */

static bool ends_with(const char *s, const char *end)
{
    size_t a = strlen(s), b = strlen(end);

    return a >= b && strcmp(s + a - b, end) == 0;
}

static bool is_light(const char *path)
{
    return ends_with(path, "/colr") || strncmp(path, "/u/app/led/ca/", 14) == 0;
}

/* Something has been written: what the device does about it. */
static uint8_t written(sim_peak *d, struct value *v)
{
    v->writes++;
    d->st.writes++;
    if (is_light(v->path))
        d->st.light_writes++;
    else if (strncmp(v->path, "/u/app/hc/", 10) == 0)
        d->st.profile_writes++;
    if (strcmp(v->path, "/p/app/mc") == 0)
        return mode_command(d, v->data[0]);
    if (strcmp(v->path, "/p/app/hcs") == 0)
        select_profile(d, v->data[0]);
    if (strcmp(v->path, "/p/app/tmpo") == 0 || strcmp(v->path, "/p/app/timo") == 0) {
        float more = bytes_float(v->data);

        refresh(d);
        if (!d->heating)
            return ST_VALUE;
        if (v->path[8] == 'm')
            d->hotter += more;
        else
            d->active_until += (uint64_t)(1000.0f * more);
    }
    if (strcmp(v->path, "/p/app/ltrn/cmd") == 0)
        d->lantern_until = v->data[0] ? d->s->now + 1800000 : 0;
    if (strcmp(v->path, "/p/app/ltrn/time") == 0 && d->lantern_until)
        d->lantern_until = d->s->now + (uint64_t)(1000.0f * bytes_float(v->data));
    return 0;
}

static uint8_t store(struct value *v, size_t offset, const uint8_t *data, size_t n, uint8_t flags)
{
    if (offset + n > VALUE_MAX)
        return ST_LONG;
    if (offset > v->len)
        return ST_VALUE;
    memcpy(v->data + offset, data, n);
    if (offset + n > v->len || (flags & 4))
        v->len = (uint16_t)(offset + n);
    return 0;
}

/* Is this value one the path can hold? */
static bool acceptable(const char *path, const uint8_t *data, size_t n)
{
    if (strcmp(path, "/p/app/hcs") == 0)
        return n == 1 && data[0] <= 3;
    if (strcmp(path, "/u/app/ui/stlm") == 0 || strcmp(path, "/p/app/ltrn/cmd") == 0)
        return n == 1 && data[0] <= 1;
    if (strcmp(path, "/u/app/ui/lbrt") == 0 || ends_with(path, "/temp") || ends_with(path, "/time") ||
        ends_with(path, "/btmp") || ends_with(path, "/btim") || ends_with(path, "/tmpo") || ends_with(path, "/timo") ||
        strcmp(path, "/u/bat/msoc") == 0 || strcmp(path, "/u/app/rdym/hc") == 0)
        return n == 4;
    if (ends_with(path, "/name"))
        return n >= 1 && n <= 31;
    return n >= 1;
}

/* ---- the Lorax server --------------------------------------------------------------------- */

struct late {
    sim_peak *d;
    uint16_t len;
    uint8_t bytes[200];
};

static void send_late(void *arg)
{
    struct late *l = arg;

    sim_gatt_notify(l->d->p, l->d->h_reply, l->bytes, l->len);
    free(l);
}

static void answer(sim_peak *d, uint16_t seq, uint8_t status, const uint8_t *data, size_t n)
{
    uint8_t out[200];

    if (d->lose_reply_skip) {
        d->lose_reply_skip--;
    } else if (d->lose_reply) {
        d->lose_reply--;
        return;
    }
    sim_wr16(out, seq);
    out[2] = status;
    if (n > sizeof out - 3)
        n = sizeof out - 3;
    if (n)
        memcpy(out + 3, data, n);
    if (d->delayed) {
        struct late *l = malloc(sizeof *l);

        d->delayed--;
        l->d = d;
        l->len = (uint16_t)(3 + n);
        memcpy(l->bytes, out, 3 + n);
        sim_after(d->s, d->delay, send_late, l);
        return;
    }
    sim_gatt_notify(d->p, d->h_reply, out, 3 + n);
}

static bool take_path(const uint8_t *p, size_t n, char out[PATH_MAX_LEN])
{
    if (n == 0 || n >= PATH_MAX_LEN || memchr(p, 0, n))
        return false;
    memcpy(out, p, n);
    out[n] = 0;
    return true;
}

static uint8_t unlock(sim_peak *d, const uint8_t *body, size_t n)
{
    static const uint8_t key[16] = {0x64, 0xC6, 0x45, 0x62, 0x56, 0xF2, 0x6F, 0x5B,
                                    0x1C, 0xA1, 0x27, 0x37, 0xA5, 0xDD, 0x71, 0xFB};
    uint8_t both[32], want[32];

    if (n != 16 || !d->have_seed)
        return ST_VALUE;
    memcpy(both, key, 16);
    memcpy(both + 16, d->seed, 16);
    digest32(both, want);
    if (d->refuse_unlock || memcmp(body, want, 16) != 0) {
        d->st.bad_unlocks++;
        return ST_UNLOCK;
    }
    d->st.unlocks++;
    d->unlocked = true;
    return 0;
}

/* Carry out one command. Fills out and returns the status. */
static uint8_t carry_out(sim_peak *d, uint8_t op, const uint8_t *b, size_t n, const char *path,
                         uint8_t *out, size_t *out_len)
{
    struct value *v = path[0] ? find(d, path) : NULL;
    size_t offset, ask;
    uint8_t st;

    switch (op) {
    case 0x00:
        for (int i = 0; i < 16; i++)
            d->seed[i] = (uint8_t)(sim_device_random(d->s) >> 8);
        d->have_seed = true;
        memcpy(out, d->seed, 16);
        *out_len = 16;
        return 0;
    case 0x01:
        return unlock(d, b, n);
    case 0x02:
        if (d->no_limits)
            return ST_OPCODE;
        sim_wr16(out, d->c.max_payload);
        memcpy(out + 2, "\x05\x00\x01\x00", 4);
        *out_len = 6;
        return 0;
    default:
        break;
    }
    if (!d->unlocked) {
        d->st.locked++;
        return ST_LOCKED;
    }
    if (path[0] && !v)
        return ST_PATH;
    if (v && v->fail)
        return v->fail;

    switch (op) {
    case 0x10: /* ReadShort */
        if (n < 5)
            return ST_VALUE;
        if (!(v->can & CAN_READ))
            return ST_PATH;
        offset = sim_rd16(b);
        ask = sim_rd16(b + 2);
        if (ask > d->c.max_payload) {
            d->st.oversize++;
            return ST_LONG;
        }
        if (offset == 0)
            v->reads++;
        refresh(d);
        if (offset < v->len) {
            size_t left = v->len - offset;

            *out_len = left < ask ? left : ask;
            memcpy(out, v->data + offset, *out_len);
        }
        return 0;
    case 0x11: { /* WriteShort */
        size_t head = 3 + strlen(path) + 1;

        if (!(v->can & CAN_WRITE))
            return ST_PATH;
        offset = sim_rd16(b);
        if (offset == 0 && !acceptable(path, b + head, n - head))
            return ST_VALUE;
        st = store(v, offset, b + head, n - head, b[2]);
        return st ? st : written(d, v);
    }
    case 0x20: /* Open */
        if (!(v->can & CAN_WRITE))
            return ST_PATH;
        if (d->open && d->open != v)
            return ST_BUSY;
        d->open = v;
        d->open_handle++;
        d->open_flags = b[0];
        d->open_end = 0;
        d->st.opens++;
        sim_wr16(out, d->open_handle);
        *out_len = 2;
        return 0;
    case 0x22: /* Write */
        if (n < 5 || !d->open || sim_rd16(b) != d->open_handle)
            return ST_VALUE;
        offset = sim_rd16(b + 2);
        st = store(d->open, offset, b + 4, n - 4, 0);
        if (st == 0 && offset + n - 4 > d->open_end)
            d->open_end = (uint16_t)(offset + n - 4);
        return st;
    case 0x26: /* Close */
        if (n != 2 || !d->open || sim_rd16(b) != d->open_handle)
            return ST_VALUE;
        v = d->open;
        d->open = NULL;
        d->st.closes++;
        if (d->open_flags & 4)
            v->len = d->open_end;
        return written(d, v);
    default:
        return ST_OPCODE;
    }
}

static int on_command(void *ctx, sim_periph *p, uint16_t handle, const uint8_t *data, size_t len,
                      bool with_response)
{
    sim_peak *d = ctx;
    char path[PATH_MAX_LEN] = "";
    uint8_t out[200], status;
    size_t out_len = 0, n;
    const uint8_t *b;
    uint16_t seq;
    uint8_t op;
    bool whole = true;

    (void)handle;
    (void)with_response;
    if (len < 3) {
        d->st.oversize++;
        return 0;
    }
    if (d->lose_cmd_skip) {
        d->lose_cmd_skip--;
    } else if (d->lose_cmd) {
        d->lose_cmd--;
        return 0;
    }
    seq = sim_rd16(data);
    op = data[2];
    b = data + 3;
    n = len - 3;
    if (d->fresh)
        d->st.first_seq = seq;
    else if (seq != (uint16_t)(d->st.last_seq + 1))
        d->st.seq_jumps++;
    d->fresh = false;
    d->st.last_seq = seq;
    d->st.commands++;
    d->st.by_opcode[op]++;
    if (d->silent)
        return 0;

    if (op == 0x10)
        whole = n > 4 && take_path(b + 4, n - 4, path);
    else if (op == 0x20)
        whole = n > 1 && take_path(b + 1, n - 1, path);
    else if (op == 0x11) {
        const uint8_t *end = n > 3 ? memchr(b + 3, 0, n - 3) : NULL;

        whole = end && take_path(b + 3, (size_t)(end - b) - 3, path);
    }
    if (d->hook)
        d->hook(d->hook_ctx, d, op, path);
    if (!sim_periph_connected(p)) /* the hook's doing */
        return 0;
    if (!whole || 1 + n > d->c.max_payload) {
        d->st.oversize++;
        status = whole ? ST_LONG : ST_VALUE;
    } else {
        status = carry_out(d, op, b, n, path, out, &out_len);
    }
    answer(d, seq, status, out, status ? 0 : out_len);
    return 0;
}

static void on_link(void *ctx, sim_periph *p, sim_link_event ev)
{
    sim_peak *d = ctx;

    (void)p;
    if (ev == SIM_LINK_ENCRYPTED)
        return;
    d->unlocked = false;
    d->have_seed = false;
    d->open = NULL;
    if (ev == SIM_LINK_UP)
        d->fresh = true;
}

/* ---- lights ----------------------------------------------------------------------------------- */

static void wheel(uint8_t out[3], unsigned i, unsigned n)
{
    unsigned x = 6 * 255 * i / n, up = x % 255, down = 255 - up;
    static const uint8_t order[6][3] = {{2, 1, 0}, {3, 2, 0}, {0, 2, 1}, {0, 3, 2}, {1, 0, 2}, {2, 0, 3}};

    for (int k = 0; k < 3; k++) {
        uint8_t o = order[x / 255 % 6][k];

        out[k] = (uint8_t)(o == 2 ? 255 : o == 1 ? up : o == 3 ? down : 0);
    }
}

/* What each of the five lights shows: steady in a colour, or a run. */
struct show {
    uint8_t r, g, b;
    bool run;
    uint8_t plays; /* table form's byte 7 */
    uint8_t tempo;
};

static const struct show shows[5] = {
    {255, 80, 0, false, 32, 40},  /* profile 1: steady orange           */
    {0, 0, 0, true, 0, 26},       /* profile 2: a run; 0 stands for 32  */
    {0, 0, 0, true, 15, 65},      /* profile 3: a run of 15             */
    {0, 0, 255, false, 32, 50},   /* profile 4: steady blue             */
    {0, 0, 0, true, 0, 33},       /* the lantern: a run                 */
};

static void light_path(char *out, size_t cap, int slot)
{
    if (slot == 4)
        snprintf(out, cap, "/p/app/ltrn/colr");
    else
        snprintf(out, cap, "/u/app/hc/%d/colr", slot);
}

static void make_table_lights(sim_peak *d)
{
    for (int slot = 0; slot < 5; slot++) {
        const struct show *w = &shows[slot];
        uint8_t mark = (uint8_t)(8 | (slot + 1));
        uint8_t light[8] = {0xFF, w->tempo, 0x01, 0x01, 0, 0, (uint8_t)(mark << 4 | mark), w->plays};
        uint8_t array[128] = {0};
        unsigned n = w->plays ? w->plays : 32;
        char path[PATH_MAX_LEN];

        for (unsigned i = 0; i < n; i++) {
            if (w->run)
                wheel(array + 4 * i, i, n);
            else
                memcpy(array + 4 * i, &w->r, 3);
        }
        array[4 * 5 + 3] = 0x5A; /* a fourth byte that must survive */
        light_path(path, sizeof path, slot);
        put(d, path, light, 8);
        snprintf(path, sizeof path, "/u/app/led/ca/%d", slot + 1);
        put(d, path, array, sizeof array);
    }
}

struct cbor_out {
    uint8_t *p;
    size_t n;
};

static void cb_head(struct cbor_out *c, int major, unsigned v)
{
    if (v < 24) {
        c->p[c->n++] = (uint8_t)(major << 5 | v);
    } else if (v < 256) {
        c->p[c->n++] = (uint8_t)(major << 5 | 24);
        c->p[c->n++] = (uint8_t)v;
    } else {
        c->p[c->n++] = (uint8_t)(major << 5 | 25);
        c->p[c->n++] = (uint8_t)(v >> 8);
        c->p[c->n++] = (uint8_t)v;
    }
}

static void cb_text(struct cbor_out *c, const char *s)
{
    cb_head(c, 3, (unsigned)strlen(s));
    memcpy(c->p + c->n, s, strlen(s));
    c->n += strlen(s);
}

static void cb_pair(struct cbor_out *c, const char *key, unsigned v)
{
    cb_text(c, key);
    cb_head(c, 0, v);
}

static void make_program_lights(sim_peak *d)
{
    for (int slot = 0; slot < 5; slot++) {
        static const bool mood[5] = {false, true, false, false, true};
        const struct show *w = &shows[slot];
        size_t total = slot == 4 ? 349 : 379, fill;
        uint8_t buf[VALUE_MAX], colour[96] = {0};
        struct cbor_out c = {buf, 0};
        char path[PATH_MAX_LEN];

        for (unsigned i = 0; i < 32; i++)
            if (mood[slot])
                wheel(colour + 3 * i, i, 32);
        if (slot == 2)
            memcpy(colour, "\x00\xC8\xFF", 3);
        else if (!mood[slot])
            memcpy(colour, &w->r, 3);

        cb_head(&c, 5, 3);
        cb_pair(&c, "ver", 1);
        cb_text(&c, "lamp");
        cb_head(&c, 5, 2);
        cb_text(&c, "name");
        cb_text(&c, "pikaled2");
        cb_text(&c, "param");
        cb_head(&c, 5, 9);
        cb_pair(&c, "bright", 255);
        cb_pair(&c, "speed", w->tempo);
        cb_text(&c, "gamma");
        memcpy(c.p + c.n, "\xFA\x40\x0C\xCC\xCD", 5); /* a float: 2.2 */
        c.n += 5;
        cb_pair(&c, "anim", mood[slot] ? 1 : 0);
        cb_pair(&c, "plNum", 1);
        cb_pair(&c, "plDenom", mood[slot] ? 32 : 1);
        cb_text(&c, "offset");
        cb_head(&c, 4, 4);
        for (unsigned i = 0; i < 4; i++)
            cb_head(&c, 0, 8 * i);
        cb_text(&c, "color");
        cb_head(&c, 2, 96);
        memcpy(c.p + c.n, colour, 96);
        c.n += 96;
        cb_pair(&c, "colorLen", mood[slot] ? 32 : 1);
        cb_text(&c, "meta");
        cb_head(&c, 5, 1);
        cb_text(&c, "note");
        fill = total - c.n - 2; /* a head of two bytes */
        cb_head(&c, 3, (unsigned)fill);
        memset(c.p + c.n, 'x', fill);
        c.n += fill;
        if (c.n != total)
            abort();
        light_path(path, sizeof path, slot);
        put(d, path, buf, c.n);
    }
}

/* ---- making one --------------------------------------------------------------------------------- */

static void reversed(uint8_t out[16], const uint8_t printed[16])
{
    for (int i = 0; i < 16; i++)
        out[i] = printed[15 - i];
}

static void advertise(sim_peak *d, const uint8_t service[16])
{
    static const uint8_t more[4] = {0x01, 0x10, 0x20, 0x30};
    uint8_t adv[31], rsp[31];
    size_t a = sim_ad_flags(adv, 0, 0x06), r;

    if (d->c.by_uuid)
        a = sim_ad_uuid128(adv, a, service);
    else
        a = sim_ad_company(adv, a, 0x0C03, more, sizeof more);
    r = sim_ad_name(rsp, 0, d->c.name, true);
    sim_periph_set_adv(d->p, adv, a, rsp, r);
    sim_periph_set_rssi(d->p, d->c.rssi);
}

static void make_gatt(sim_peak *d, const uint8_t service[16])
{
    static const uint8_t printed[4][16] = {
        {0x05, 0x43, 0x4b, 0xca, 0xcc, 0x7f, 0x4e, 0xf6, 0xbb, 0xb3, 0xb1, 0xc5, 0x20, 0xb9, 0x80, 0x0c},
        {0x60, 0x13, 0x3d, 0x5c, 0x57, 0x27, 0x4f, 0x2c, 0x96, 0x97, 0xd8, 0x42, 0xc5, 0x29, 0x2a, 0x3c},
        {0x8d, 0xc5, 0xec, 0x05, 0x8f, 0x7d, 0x45, 0xad, 0x99, 0xdb, 0x3f, 0xbd, 0xe6, 0x5d, 0xbd, 0x9c},
        {0x43, 0x31, 0x2c, 0xd1, 0x7d, 0x34, 0x46, 0xce, 0xa7, 0xd3, 0x0a, 0x98, 0xfd, 0x9b, 0x4c, 0xb8},
    };
    static const uint8_t gap[2] = {0x00, 0x18}, info[2] = {0x0A, 0x18};
    static const uint8_t name[2] = {0x00, 0x2A}, maker[2] = {0x29, 0x2A};
    uint8_t u[16];
    uint16_t h;

    sim_gatt_service(d->p, gap, 2);
    h = sim_gatt_char(d->p, name, 2, 0x02, 0, NULL, NULL, NULL);
    sim_gatt_set_value(d->p, h, (const uint8_t *)"Peak", 4);
    sim_gatt_skip_handles(d->p, 4 + d->c.handle_gap);

    sim_gatt_service(d->p, service, 16);
    reversed(u, printed[0]);
    h = sim_gatt_char(d->p, u, 16, 0x02, SIM_SEC_READ, NULL, NULL, NULL);
    sim_gatt_set_value(d->p, h, (const uint8_t *)"\x02", 1);
    reversed(u, printed[1]);
    sim_gatt_char(d->p, u, 16, 0x04, SIM_SEC_WRITE, NULL, on_command, d);
    reversed(u, printed[2]);
    d->h_reply = sim_gatt_char(d->p, u, 16, 0x10, 0, NULL, NULL, NULL);
    sim_gatt_cccd(d->p, SIM_SEC_WRITE);
    reversed(u, printed[3]);
    sim_gatt_char(d->p, u, 16, 0x10, 0, NULL, NULL, NULL);
    sim_gatt_cccd(d->p, SIM_SEC_WRITE);

    sim_gatt_service(d->p, info, 2);
    h = sim_gatt_char(d->p, maker, 2, 0x02, 0, NULL, NULL, NULL);
    sim_gatt_set_value(d->p, h, (const uint8_t *)"Puffco", 6);
    sim_periph_set_entries_per_response(d->p, 2);
}

static void make_values(sim_peak *d)
{
    static const struct {
        const char *name;
        float temp, time;
    } profile[4] = {{"Low", 254.44f, 60}, {"Medium", 265.56f, 50}, {"High", 276.67f, 45}, {"Peak", 287.78f, 40}};
    char path[PATH_MAX_LEN];

    put(d, "/u/sys/name", d->c.name, strlen(d->c.name));
    put(d, "/p/sys/fw/ver", "\x27\0\0\0", 4); /* 39: "AR" */
    put_float(d, "/p/bat/soc", 73.0f);
    put_float(d, "/p/bat/cap", 3000.0f);
    put_byte(d, "/p/bat/chg/stat", 3);
    put_byte(d, "/p/app/stat/id", 5);
    put_byte(d, "/p/app/mc", 0)->can = CAN_WRITE;
    put_byte(d, "/p/app/hcs", 1);
    put_float(d, "/p/app/htr/temp", ROOM_TEMP);
    put_float(d, "/p/app/htr/tcmd", 0);
    put_float(d, "/p/app/htr/ttag", 0);
    put_byte(d, "/p/htr/chmt", 3);
    put_float(d, "/p/app/odom/0/nc", 1234.0f);
    put(d, "/p/app/info/dtot", "\xD2\x04\0\0", 4);
    put_byte(d, "/p/app/ltrn/cmd", 0);
    put(d, "/u/app/ui/lbrt", "\x99\x99\x99\x99", 4);
    put_byte(d, "/u/app/ui/stlm", 0);
    put_float(d, "/p/app/stat/elap", 0);
    put_float(d, "/p/app/stat/tott", 0);
    put_float(d, "/p/app/tmpo", 0)->can = CAN_WRITE;
    put_float(d, "/p/app/timo", 0)->can = CAN_WRITE;
    put_float(d, "/p/app/info/drem", 17.4f);
    put_float(d, "/p/bat/chg/etf", 2700.0f);
    put_float(d, "/u/bat/msoc", 100.0f);
    put_float(d, "/u/app/rdym/hc", -1.0f);
    put_float(d, "/p/app/ltrn/time", 7200.0f);
    put_float(d, "/p/app/ltrn/remt", 0);
    for (int i = 0; i < 4; i++) {
        snprintf(path, sizeof path, "/u/app/hc/%d/name", i);
        put(d, path, profile[i].name, strlen(profile[i].name));
        snprintf(path, sizeof path, "/u/app/hc/%d/temp", i);
        put_float(d, path, profile[i].temp);
        snprintf(path, sizeof path, "/u/app/hc/%d/time", i);
        put_float(d, path, profile[i].time);
        snprintf(path, sizeof path, "/u/app/hc/%d/btmp", i);
        put_float(d, path, 50.0f / 9.0f); /* 10 F */
        snprintf(path, sizeof path, "/u/app/hc/%d/btim", i);
        put_float(d, path, 15.0f);
    }
    if (d->c.form == SIM_PEAK_TABLE)
        make_table_lights(d);
    else
        make_program_lights(d);
    select_profile(d, 1);
}

sim_peak *sim_peak_new(sim *s, const sim_peak_config *c)
{
    static const uint8_t printed[16] = {0xe2, 0x76, 0x96, 0x7f, 0xea, 0x8a, 0x47, 0x8a,
                                        0xa9, 0x2e, 0xd7, 0x8f, 0x5d, 0xd1, 0x5d, 0xd5};
    sim_peak *d = calloc(1, sizeof *d);
    uint8_t service[16];

    if (!d)
        abort();
    d->s = s;
    d->c = *c;
    if (!d->c.mtu)
        d->c.mtu = 185;
    if (!d->c.max_payload)
        d->c.max_payload = 125;
    if (!d->c.rssi)
        d->c.rssi = -50;
    d->preheat = 6000;
    d->rest = 5;
    d->p = sim_periph_new(s, c->addr, c->addr_type);
    LOCK(d);
    reversed(service, printed);
    sim_periph_set_user(d->p, d);
    sim_periph_set_server_mtu(d->p, d->c.mtu);
    sim_periph_set_mtu_request(d->p, true, d->c.mtu);
    sim_periph_set_pairable(d->p, true);
    sim_periph_set_link_hook(d->p, on_link, d);
    make_gatt(d, service);
    make_values(d);
    advertise(d, service);
    UNLOCK(d);
    return d;
}

void sim_peak_free(sim_peak *d) { free(d); }
sim_periph *sim_peak_periph(sim_peak *d) { return d->p; }

/* ---- what tests look at and change ------------------------------------------------------------------ */

int sim_peak_get(sim_peak *d, const char *path, uint8_t *out, size_t cap)
{
    struct value *v;
    int n = -1;

    LOCK(d);
    refresh(d);
    v = find(d, path);
    if (v) {
        n = v->len;
        memcpy(out, v->data, v->len < cap ? v->len : cap);
    }
    UNLOCK(d);
    return n;
}

float sim_peak_get_float(sim_peak *d, const char *path)
{
    uint8_t b[4] = {0};

    return sim_peak_get(d, path, b, 4) == 4 ? bytes_float(b) : -1.0f;
}

int sim_peak_get_byte(sim_peak *d, const char *path)
{
    uint8_t b = 0;

    return sim_peak_get(d, path, &b, 1) > 0 ? b : -1;
}

void sim_peak_set(sim_peak *d, const char *path, const void *data, size_t len)
{
    LOCK(d);
    put(d, path, data, len);
    UNLOCK(d);
}

void sim_peak_set_float(sim_peak *d, const char *path, float v)
{
    LOCK(d);
    put_float(d, path, v);
    UNLOCK(d);
}

void sim_peak_set_byte(sim_peak *d, const char *path, uint8_t v) { sim_peak_set(d, path, &v, 1); }

void sim_peak_remove(sim_peak *d, const char *path)
{
    struct value *v;

    LOCK(d);
    v = find(d, path);
    if (v)
        v->used = false;
    UNLOCK(d);
}

void sim_peak_fail(sim_peak *d, const char *path, uint8_t status)
{
    struct value *v;

    LOCK(d);
    v = find(d, path);
    if (v)
        v->fail = status;
    UNLOCK(d);
}

uint32_t sim_peak_reads(sim_peak *d, const char *path)
{
    struct value *v;
    uint32_t n;

    LOCK(d);
    v = find(d, path);
    n = v ? v->reads : 0;
    UNLOCK(d);
    return n;
}

uint32_t sim_peak_writes(sim_peak *d, const char *path)
{
    struct value *v;
    uint32_t n;

    LOCK(d);
    v = find(d, path);
    n = v ? v->writes : 0;
    UNLOCK(d);
    return n;
}

void sim_peak_ignore_idle(sim_peak *d, bool on) { LOCK(d); d->stuck = on; UNLOCK(d); }
void sim_peak_rest_state(sim_peak *d, uint8_t state) { LOCK(d); d->rest = state; UNLOCK(d); }
void sim_peak_start_cycle(sim_peak *d) { LOCK(d); begin_cycle(d); UNLOCK(d); }
void sim_peak_set_preheat(sim_peak *d, uint32_t ms) { LOCK(d); d->preheat = ms; UNLOCK(d); }
int sim_peak_state(sim_peak *d) { return sim_peak_get_byte(d, "/p/app/stat/id"); }

void sim_peak_refuse_unlock(sim_peak *d, bool on) { LOCK(d); d->refuse_unlock = on; UNLOCK(d); }
void sim_peak_set_limits_reply(sim_peak *d, bool on) { LOCK(d); d->no_limits = !on; UNLOCK(d); }
void sim_peak_set_silent(sim_peak *d, bool on) { LOCK(d); d->silent = on; UNLOCK(d); }

void sim_peak_lose_commands(sim_peak *d, unsigned skip, unsigned count)
{
    LOCK(d);
    d->lose_cmd_skip = skip;
    d->lose_cmd = count;
    UNLOCK(d);
}

void sim_peak_lose_replies(sim_peak *d, unsigned skip, unsigned count)
{
    LOCK(d);
    d->lose_reply_skip = skip;
    d->lose_reply = count;
    UNLOCK(d);
}

void sim_peak_delay_replies(sim_peak *d, uint32_t ms, unsigned count)
{
    LOCK(d);
    d->delay = ms;
    d->delayed = count;
    UNLOCK(d);
}

void sim_peak_set_hook(sim_peak *d, sim_peak_hook fn, void *ctx)
{
    LOCK(d);
    d->hook = fn;
    d->hook_ctx = ctx;
    UNLOCK(d);
}

const sim_peak_stats *sim_peak_get_stats(sim_peak *d) { return &d->st; }
