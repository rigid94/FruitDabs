/*
 * The device's values by name: every path except the lights' (peak_light.c).
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "peak_internal.h"

static const char P_NAME[] = "/u/sys/name";
static const char P_FIRMWARE[] = "/p/sys/fw/ver";
static const char P_BATTERY[] = "/p/bat/soc";
static const char P_CAPACITY[] = "/p/bat/cap";
static const char P_CHARGE[] = "/p/bat/chg/stat";
static const char P_STATE[] = "/p/app/stat/id";
static const char P_MODE[] = "/p/app/mc";
static const char P_PROFILE[] = "/p/app/hcs";
static const char P_USED_NAME[] = "/p/app/thc/name";
static const char P_USED_TEMP[] = "/p/app/thc/temp";
static const char P_USED_TIME[] = "/p/app/thc/time";
static const char P_HEATER[] = "/p/app/htr/temp";
static const char P_TARGET[] = "/p/app/htr/tcmd";
static const char P_TARGET_OTHER[] = "/p/app/htr/ttag";
static const char P_CHAMBER[] = "/p/htr/chmt";
static const char P_DABS[] = "/p/app/odom/0/nc";
static const char P_DABS_OTHER[] = "/p/app/info/dtot";
static const char P_LANTERN[] = "/p/app/ltrn/cmd";
static const char P_BRIGHTNESS[] = "/u/app/ui/lbrt";
static const char P_STEALTH[] = "/u/app/ui/stlm";
static const char P_ELAPSED[] = "/p/app/stat/elap";
static const char P_TOTAL[] = "/p/app/stat/tott";
static const char P_ADD_HEAT[] = "/p/app/tmpo";
static const char P_ADD_TIME[] = "/p/app/timo";
static const char P_DABS_LEFT[] = "/p/app/info/drem";
static const char P_TO_FULL[] = "/p/bat/chg/etf";
static const char P_LIMIT[] = "/u/bat/msoc";
static const char P_READY_MODE[] = "/u/app/rdym/hc";
static const char P_LANTERN_TIME[] = "/p/app/ltrn/time";
static const char P_LANTERN_LEFT[] = "/p/app/ltrn/remt";

/* ---- what is polled ---------------------------------------------------------- */

static int poll_byte(peak_lorax *lx, peak_snapshot *s, const char *path, uint32_t bit, uint8_t *v)
{
    int rc = peak_lorax_read_byte(lx, path, v);

    if (rc == 0)
        s->have |= bit;
    return rc;
}

static int poll_float(peak_lorax *lx, peak_snapshot *s, const char *path, uint32_t bit, float *v)
{
    float f = 0;
    int rc = peak_lorax_read_float(lx, path, &f);

    if (rc == 0 && !peak_finite((double)f))
        rc = PEAK_ERR_VALUE;
    if (rc == 0) {
        *v = f;
        s->have |= bit;
    }
    return rc;
}

int peak_read_state(peak_lorax *lx, peak_snapshot *s)
{
    return poll_byte(lx, s, P_STATE, PEAK_HAVE_STATE, &s->state);
}

static int read_heater(peak_lorax *lx, peak_snapshot *s)
{
    return poll_float(lx, s, P_HEATER, PEAK_HAVE_HEATER, &s->heater);
}

static int read_target(peak_lorax *lx, peak_snapshot *s)
{
    int rc = poll_float(lx, s, P_TARGET, PEAK_HAVE_TARGET, &s->target);

    if (rc != 0 && !peak_link_lost(rc))
        rc = poll_float(lx, s, P_TARGET_OTHER, PEAK_HAVE_TARGET, &s->target);
    return rc;
}

int peak_read_stealth(peak_lorax *lx, peak_snapshot *s)
{
    uint8_t v = 0;
    int rc = peak_lorax_read_byte(lx, P_STEALTH, &v);

    if (rc == 0) {
        s->stealth = v != 0;
        s->have |= PEAK_HAVE_STEALTH;
    }
    return rc;
}

int peak_read_brightness(peak_lorax *lx, peak_snapshot *s)
{
    uint8_t v[4];
    size_t n;
    int rc = peak_lorax_read_short(lx, P_BRIGHTNESS, v, 4, &n);

    if (rc == 0 && n < 4)
        rc = PEAK_ERR_VALUE;
    if (rc == 0) {
        memcpy(s->brightness, v, 4);
        s->have |= PEAK_HAVE_BRIGHTNESS;
    }
    return rc;
}

int peak_read_lantern(peak_lorax *lx, uint8_t *on)
{
    return peak_lorax_read_byte(lx, P_LANTERN, on);
}

/* For a number the device may keep in one of several fashions: log the raw
 * bytes when it is first read, and whenever it cannot be made sense of. */
static void note_raw(peak_lorax *lx, bool known, bool decoded, const char *path, const uint8_t *v,
                     size_t n)
{
    if (!known || !decoded)
        peak_note_bytes(lx->log, path, v, n);
}

static int read_battery(peak_lorax *lx, peak_snapshot *s)
{
    static const char *const paths[2] = {P_BATTERY, P_CAPACITY};
    int rc = 0;

    for (int i = 0; i < 2; i++) {
        uint8_t v[4];
        size_t n;

        rc = peak_lorax_read_short(lx, paths[i], v, sizeof v, &n);
        if (peak_link_lost(rc))
            return rc;
        if (rc == 0) {
            bool ok = peak_decode_battery(v, n, i == 1, &s->battery);

            note_raw(lx, peak_has(s, PEAK_HAVE_BATTERY), ok, paths[i], v, n);
            if (ok) {
                s->have |= PEAK_HAVE_BATTERY;
                return 0;
            }
            rc = PEAK_ERR_VALUE;
        }
    }
    return rc;
}

static int read_dabs(peak_lorax *lx, peak_snapshot *s)
{
    static const char *const paths[2] = {P_DABS, P_DABS_OTHER};
    int rc = 0;

    for (int i = 0; i < 2; i++) {
        uint8_t v[12];
        size_t n;

        rc = peak_lorax_read_short(lx, paths[i], v, sizeof v, &n);
        if (peak_link_lost(rc))
            return rc;
        if (rc == 0) {
            bool ok = peak_decode_dabs(v, n, &s->dabs);

            note_raw(lx, peak_has(s, PEAK_HAVE_DABS), ok, paths[i], v, n);
            if (ok) {
                s->have |= PEAK_HAVE_DABS;
                return 0;
            }
            rc = PEAK_ERR_VALUE;
        }
    }
    return rc;
}

static int read_used_name(peak_lorax *lx, peak_snapshot *s)
{
    uint8_t v[64];
    size_t n;
    int rc = peak_lorax_read_short(lx, P_USED_NAME, v, sizeof v, &n);

    if (rc == 0) {
        /* the whole field: snapshots are compared byte by byte */
        memset(s->profile_name, 0, sizeof s->profile_name);
        peak_text_clean(s->profile_name, sizeof s->profile_name, v, n);
        s->have |= PEAK_HAVE_PROFILE_NAME;
    }
    return rc;
}

static int read_charge(peak_lorax *lx, peak_snapshot *s)
{
    return poll_byte(lx, s, P_CHARGE, PEAK_HAVE_CHARGE, &s->charge);
}

int peak_read_selected(peak_lorax *lx, peak_snapshot *s)
{
    return poll_byte(lx, s, P_PROFILE, PEAK_HAVE_PROFILE, &s->profile);
}

static int read_used_temp(peak_lorax *lx, peak_snapshot *s)
{
    return poll_float(lx, s, P_USED_TEMP, PEAK_HAVE_PROFILE_TEMP, &s->profile_temp);
}

static int read_used_time(peak_lorax *lx, peak_snapshot *s)
{
    return poll_float(lx, s, P_USED_TIME, PEAK_HAVE_PROFILE_TIME, &s->profile_time);
}

static int read_chamber(peak_lorax *lx, peak_snapshot *s)
{
    return poll_byte(lx, s, P_CHAMBER, PEAK_HAVE_CHAMBER, &s->chamber);
}

static int read_dabs_left(peak_lorax *lx, peak_snapshot *s)
{
    float v = 0;
    int rc = peak_lorax_read_float(lx, P_DABS_LEFT, &v);

    if (rc == 0 && v >= 0.0f && v < 1000.0f) { /* (false for a NaN) */
        s->dabs_left = v;
        s->have |= PEAK_HAVE_DABS_LEFT;
    }
    return rc;
}

static int read_to_full(peak_lorax *lx, peak_snapshot *s)
{
    float v = 0;
    int rc;

    if (!peak_has(s, PEAK_HAVE_CHARGE) || s->charge > PEAK_CHARGE_TOPPING_UP) {
        s->to_full = 0.0f;
        return 0;
    }
    rc = peak_lorax_read_float(lx, P_TO_FULL, &v);
    if (rc == 0) {
        s->to_full = v > 0.0f && v < 86400.0f ? v : 0.0f;
        s->have |= PEAK_HAVE_TO_FULL;
    }
    return rc;
}

int peak_read_charge_limit(peak_lorax *lx, peak_snapshot *s)
{
    float v = 0;
    int rc = peak_lorax_read_float(lx, P_LIMIT, &v);

    if (rc != 0)
        return rc;
    if (!peak_has(s, PEAK_HAVE_CHARGE_LIMIT) || v != s->charge_limit)
        peak_note(lx->log, "%s: %.3f", P_LIMIT, (double)v);
    if (!(v >= 10.0f && v <= 100.5f)) /* not percent: hands off */
        return PEAK_ERR_VALUE;
    s->charge_limit = v;
    s->have |= PEAK_HAVE_CHARGE_LIMIT;
    return 0;
}

int peak_read_ready_mode(peak_lorax *lx, peak_snapshot *s)
{
    float v = 0;
    int rc = peak_lorax_read_float(lx, P_READY_MODE, &v);

    if (rc != 0)
        return rc;
    if (!(v > -100.0f && v < 100.0f))
        return PEAK_ERR_VALUE;
    s->ready_mode = v > -0.5f && v < PEAK_PROFILES - 0.5f ? (int8_t)(v + 0.5f) : -1;
    s->have |= PEAK_HAVE_READY_MODE;
    return 0;
}

int peak_read_cycle(peak_lorax *lx, float *elapsed, float *total)
{
    int rc = peak_lorax_read_float(lx, P_TOTAL, total);

    if (rc == 0) /* second: it is the one that moves */
        rc = peak_lorax_read_float(lx, P_ELAPSED, elapsed);
    return rc;
}

int peak_read_lantern_left(peak_lorax *lx, float *seconds)
{
    return peak_lorax_read_float(lx, P_LANTERN_LEFT, seconds);
}

typedef int (*read_fn)(peak_lorax *lx, peak_snapshot *s);

static int read_list(peak_lorax *lx, peak_snapshot *s, const read_fn *list, size_t n)
{
    int silent = 0;

    for (size_t i = 0; i < n; i++) {
        int rc = list[i](lx, s);

        if (peak_link_lost(rc))
            return rc;
        /* Each field is on its own, but a device that has stopped answering
         * altogether is not asked for the other dozen, six seconds each:
         * commands are waiting behind this poll. The next one tries again. */
        silent = rc == BT_ERR_TIMEOUT ? silent + 1 : 0;
        if (silent == 2) {
            peak_note(lx->log, "poll: the device answers nothing; leaving it for now");
            return BT_ERR_TIMEOUT;
        }
    }
    return 0;
}

int peak_poll_fast_rest(peak_lorax *lx, peak_snapshot *s)
{
    static const read_fn list[] = {read_heater, read_target};
    bool target = peak_has(s, PEAK_HAVE_STATE) &&
                  (s->state == PEAK_STATE_PREHEAT || s->state == PEAK_STATE_ACTIVE);

    return read_list(lx, s, list, target ? 2 : 1);
}

int peak_poll_full_rest(peak_lorax *lx, peak_snapshot *s)
{
    static const read_fn list[] = {
        read_heater,    read_target,    read_battery,      read_charge,
        peak_read_selected, read_used_temp, read_used_time, read_used_name,
        peak_read_stealth,  read_chamber,   read_dabs,      peak_read_brightness,
        read_dabs_left,     read_to_full,   peak_read_charge_limit, peak_read_ready_mode,
    };

    return read_list(lx, s, list, sizeof list / sizeof list[0]);
}

/* ---- read once per connection --------------------------------------------------- */

int peak_read_name(peak_lorax *lx, char *out, size_t cap)
{
    uint8_t v[127];
    size_t n;
    int rc = peak_lorax_read_short(lx, P_NAME, v, sizeof v, &n);

    if (rc == 0)
        peak_text_clean(out, cap, v, n);
    return rc;
}

int peak_write_name(peak_lorax *lx, const char *name)
{
    size_t len = peak_text_fit((const uint8_t *)name, strlen(name), PEAK_RENAME_MAX);

    if (len == 0)
        return BT_ERR_PARAM;
    return peak_lorax_write(lx, P_NAME, PEAK_LORAX_TRUNCATE, (const uint8_t *)name, len);
}

int peak_read_firmware(peak_lorax *lx, char *out, size_t cap)
{
    uint8_t v[32];
    size_t n;
    int rc = peak_lorax_read_short(lx, P_FIRMWARE, v, sizeof v, &n);

    if (rc == 0) {
        peak_decode_firmware(v, n, out, cap);
        peak_note_bytes(lx->log, P_FIRMWARE, v, n);
        peak_note(lx->log, "firmware reads as \"%s\"", out);
    }
    return rc;
}

/* ---- commands ---------------------------------------------------------------------- */

int peak_mode_command(peak_lorax *lx, uint8_t mode)
{
    /* Stopping twice is stopping, and so is going idle. A second start, boost or power-off would
     * be one the user did not ask for. */
    if (mode == PEAK_MODE_ABORT || mode == PEAK_MODE_IDLE)
        return peak_lorax_write_byte(lx, P_MODE, mode);
    return peak_lorax_write_once(lx, P_MODE, &mode, 1);
}

int peak_select_profile(peak_lorax *lx, int n)
{
    if (n < 0 || n >= PEAK_PROFILES)
        return BT_ERR_PARAM;
    return peak_lorax_write_byte(lx, P_PROFILE, (uint8_t)n);
}

int peak_write_stealth(peak_lorax *lx, bool on)
{
    return peak_lorax_write_byte(lx, P_STEALTH, on);
}

int peak_write_lantern(peak_lorax *lx, bool on)
{
    return peak_lorax_write_byte(lx, P_LANTERN, on);
}

int peak_write_brightness(peak_lorax *lx, const uint8_t v[4])
{
    return peak_lorax_write(lx, P_BRIGHTNESS, 0, v, 4);
}

static int write_float(peak_lorax *lx, const char *path, float v)
{
    uint8_t raw[4];

    if (!peak_finite((double)v))
        return BT_ERR_PARAM;
    peak_wr_float(raw, v);
    return peak_lorax_write(lx, path, 0, raw, 4);
}

static int add_once(peak_lorax *lx, const char *path, float v)
{
    uint8_t raw[4];

    if (!(v > 0.0f && v < 1000.0f))
        return BT_ERR_PARAM;
    peak_wr_float(raw, v);
    return peak_lorax_write_once(lx, path, raw, 4);
}

int peak_add_heat(peak_lorax *lx, float celsius) { return add_once(lx, P_ADD_HEAT, celsius); }
int peak_add_time(peak_lorax *lx, float seconds) { return add_once(lx, P_ADD_TIME, seconds); }

int peak_write_lantern_time(peak_lorax *lx, float seconds)
{
    return seconds > 0.0f ? write_float(lx, P_LANTERN_TIME, seconds) : BT_ERR_PARAM;
}

int peak_write_charge_limit(peak_lorax *lx, float percent)
{
    if (!(percent >= PEAK_LIMIT_MIN && percent <= 100.0f))
        return BT_ERR_PARAM;
    return write_float(lx, P_LIMIT, percent);
}

int peak_write_ready_mode(peak_lorax *lx, int n)
{
    if (n < -1 || n >= PEAK_PROFILES)
        return BT_ERR_PARAM;
    return write_float(lx, P_READY_MODE, (float)n);
}

/* ---- stored profiles ------------------------------------------------------------------ */

#define PROFILE_PATH 24

static bool profile_path(char out[PROFILE_PATH], int n, const char *what)
{
    if (n < 0 || n >= PEAK_PROFILES)
        return false;
    snprintf(out, PROFILE_PATH, "/u/app/hc/%d/%s", n, what);
    return true;
}

int peak_read_profile(peak_lorax *lx, int n, peak_profile *out)
{
    char path[PROFILE_PATH];
    uint8_t v[64];
    size_t len;
    int rc;

    memset(out, 0, sizeof *out);
    if (!profile_path(path, n, "temp"))
        return BT_ERR_PARAM;
    rc = peak_lorax_read_float(lx, path, &out->temp);
    if (rc != 0)
        return rc;
    profile_path(path, n, "time");
    rc = peak_lorax_read_float(lx, path, &out->time);
    if (rc != 0)
        return rc;
    profile_path(path, n, "name");
    rc = peak_lorax_read_short(lx, path, v, sizeof v, &len);
    if (rc != 0)
        return rc;
    peak_text_clean(out->name, sizeof out->name, v, len);
    /* written so that a NaN fails too */
    out->valid = out->temp > 0.0f && out->temp < 1000.0f && out->time > 0.0f && out->time < 3600.0f;
    return out->valid ? 0 : PEAK_ERR_VALUE;
}

int peak_write_profile_name(peak_lorax *lx, int n, const char *name)
{
    char path[PROFILE_PATH];
    size_t len = peak_text_fit((const uint8_t *)name, strlen(name), PEAK_PROFILE_NAME_MAX);

    if (!profile_path(path, n, "name") || len == 0)
        return BT_ERR_PARAM;
    return peak_lorax_write(lx, path, PEAK_LORAX_TRUNCATE, (const uint8_t *)name, len);
}

static int write_clamped(peak_lorax *lx, int n, const char *what, float v, float least, float most)
{
    char path[PROFILE_PATH];
    uint8_t raw[4];

    if (!profile_path(path, n, what) || v != v)
        return BT_ERR_PARAM;
    peak_wr_float(raw, v < least ? least : v > most ? most : v);
    return peak_lorax_write(lx, path, 0, raw, 4);
}

int peak_write_profile_temp(peak_lorax *lx, int n, float celsius)
{
    return write_clamped(lx, n, "temp", celsius, PEAK_TEMP_MIN_C, PEAK_TEMP_MAX_C);
}

int peak_write_profile_time(peak_lorax *lx, int n, float seconds)
{
    return write_clamped(lx, n, "time", seconds, PEAK_TIME_MIN_S, PEAK_TIME_MAX_S);
}

int peak_read_boost(peak_lorax *lx, int n, peak_profile *p)
{
    char path[PROFILE_PATH];
    float temp = 0, time = 0;
    int rc;

    if (!profile_path(path, n, "btmp"))
        return BT_ERR_PARAM;
    rc = peak_lorax_read_float(lx, path, &temp);
    if (rc == 0) {
        profile_path(path, n, "btim");
        rc = peak_lorax_read_float(lx, path, &time);
    }
    if (rc < 0 && rc != PEAK_ERR_VALUE && rc != BT_ERR_PROTOCOL)
        return rc; /* no answer: not known */
    /* written so that a NaN fails too */
    p->has_boost = rc == 0 && temp >= 0.0f && temp < 100.0f && time >= 0.0f && time < 600.0f;
    p->no_boost = !p->has_boost;
    p->boost_temp = p->has_boost ? temp : 0;
    p->boost_time = p->has_boost ? time : 0;
    return 0;
}

int peak_write_boost(peak_lorax *lx, int n, float celsius, float seconds)
{
    int rc;

    if (celsius != celsius || seconds != seconds)
        return BT_ERR_PARAM;
    rc = write_clamped(lx, n, "btmp", celsius, PEAK_BOOST_TEMP_MIN_C, PEAK_BOOST_TEMP_MAX_C);
    if (rc == 0)
        rc = write_clamped(lx, n, "btim", seconds, PEAK_BOOST_TIME_MIN_S, PEAK_BOOST_TIME_MAX_S);
    return rc;
}
