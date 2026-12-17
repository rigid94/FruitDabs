/*
 * The session: what the pages talk to.
 *
 * Two threads meet here. The pages' thread posts commands and copies the
 * snapshot, under one mutex that is never held across anything slow. The
 * worker owns everything else: the Bluetooth stack, the link, the list of
 * remembered devices, the logs, and a snapshot of its own that it copies
 * out whenever it has something new.
 *
 * The worker never sleeps on its own: it waits in the stack (bt_wait), so
 * that the device's requests are answered and a simulator's clock moves.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "peak_internal.h"

#define IDLE_WAIT_MS 50 /* how often the worker looks for a command */
#define FAST_MS 1000
#define FAST_AWAY_MS 5000
#define FULL_MS 10000
#define FULL_AWAY_MS 30000
#define RETRY_LOST_MS 5000        /* after the link dropped                 */
#define RETRY_UNREACHABLE_MS 15000 /* while the device in use does not answer */
#define RETRY_CONTROLLER_MS 2000  /* while the controller cannot be opened  */
#define CONTROLLER_RETRIES 15
#define SAME_BOOT_S 120 /* how far the clock may be set and it is still the same boot */
#define LEAVE_PAIRING_MS 3000 /* how long it may take to leave pairing mode */
#define START_PROOF_MS 4000 /* how long after a Start its state may take to say so */
#define START_POLL_MS 300
#define POWER_OFF_MS 10000 /* how long a drop counts as the power-off asked for */
#define READ_TRIES 3       /* for a profile or light whose answers get lost */

#define BRIGHTNESS_STEP 51
#define BRIGHTNESS_MIN 13
#define BRIGHTNESS_UNKNOWN 200

#define LOG_SIZE_MAX (2 * 1024 * 1024)

/* What the worker is on its way to. */
typedef enum { GOAL_NONE, GOAL_OFFER, GOAL_PICK, GOAL_CONNECT } goal_kind;

struct queued {
    peak_command cmd;
    uint32_t connection; /* the one it was meant for; 0: posted while offline */
};

struct peak_session {
    pthread_mutex_t mutex;
    /* under the mutex */
    peak_snapshot shared;
    uint32_t shared_connection; /* 0 unless shared.link is online */
    struct queued queue[PEAK_QUEUE_MAX];
    int queue_head, queue_count;
    bool on_screen;
    bool quit;

    /* set once, before the worker starts */
    peak_host host;
    char folder[400];
    char app[64];
    bool has_folder;
    bool started;
    pthread_t thread;

    /* the worker's own */
    bt_host *bt;
    peak_store store;
    peak_link link;
    peak_log log;
    FILE *log_file;
    peak_snapshot now; /* what will be published next */
    peak_watch watch;

    bool online;
    uint32_t connection; /* counts connections; names the present one */
    bool had_device;
    uint8_t last_address[6]; /* of the device connected last in this run */

    goal_kind goal;
    uint64_t goal_at;
    peak_found goal_pick;
    int controller_retries;

    uint64_t last_fast, last_full;
    bool want_fast, want_full;
    bool off_asked;
    uint64_t off_until;
    uint64_t start_until; /* a Start went out and its heating is not seen yet; 0: none */
    int state_noted;      /* the last state written to bt.log, -1: none */
    bool lantern_readable;

    peak_light_map map[PEAK_LIGHTS];
    uint8_t read_tries[PEAK_PROFILES + PEAK_LIGHTS]; /* left; 0: nothing to read */
};

/* ---- logs --------------------------------------------------------------------- */

void peak_session_bt_line(void *session, const char *line)
{
    peak_session *ps = session;

    if (ps->log_file)
        fprintf(ps->log_file, "[%10.3f] %s\n", ps->bt ? (double)bt_now(ps->bt) / 1000.0 : 0.0, line);
}

static void log_line(void *arg, bool to_host, const char *text)
{
    peak_session *ps = arg;

    peak_session_bt_line(ps, text);
    if (to_host && ps->host.log)
        ps->host.log(ps->host.arg, text);
}

static bool file_path(const peak_session *ps, const char *name, char *out, size_t cap)
{
    return ps->has_folder && (size_t)snprintf(out, cap, "%s/%s", ps->folder, name) < cap;
}

/* ---- the link's own note ------------------------------------------------------- */

/* A link outlives the process that made it: the controller keeps it, the
 * device goes on believing in it and stops advertising, and the next run
 * cannot connect. So its handle is on file while it is up. The handle means
 * nothing after the console restarts, when it may name somebody else's link;
 * the time of the boot goes with it. */
static long long boot_time(void)
{
    struct timespec up;

    if (clock_gettime(CLOCK_MONOTONIC, &up) != 0)
        return 0;
    return (long long)time(NULL) - (long long)up.tv_sec;
}

static void note_link_up(const peak_session *ps)
{
    char path[480];
    FILE *f;

    if (!file_path(ps, PEAK_LINK_FILE, path, sizeof path) || !(f = fopen(path, "wb")))
        return;
    fprintf(f, "%u %lld\n", (unsigned)bt_link_handle(ps->bt), boot_time());
    fclose(f);
}

static void note_link_closed(const peak_session *ps)
{
    char path[480];

    if (file_path(ps, PEAK_LINK_FILE, path, sizeof path))
        unlink(path);
}

static int link_left_behind(const peak_session *ps)
{
    char path[480];
    unsigned handle = 0;
    long long boot = 0, off;
    int n;
    FILE *f;

    if (!file_path(ps, PEAK_LINK_FILE, path, sizeof path) || !(f = fopen(path, "rb")))
        return -1;
    n = fscanf(f, "%u %lld", &handle, &boot);
    fclose(f);
    off = boot - boot_time();
    return n == 2 && handle < 0x0F00 && off > -SAME_BOOT_S && off < SAME_BOOT_S ? (int)handle : -1;
}

static void open_log(peak_session *ps)
{
    char path[480], old[480];
    struct stat st;

    if (!file_path(ps, PEAK_LOG_FILE, path, sizeof path))
        return;
    /* A console stays on for weeks: keep the file from growing for ever. */
    if (stat(path, &st) == 0 && st.st_size > LOG_SIZE_MAX &&
        file_path(ps, "bt.old.log", old, sizeof old))
        rename(path, old);
    ps->log_file = fopen(path, "ab");
    if (!ps->log_file)
        return;
    setvbuf(ps->log_file, NULL, _IOLBF, 1024);
    fprintf(ps->log_file, "---- %s ----\n", ps->app);
}

/* ---- the snapshot ---------------------------------------------------------------- */

static void publish(peak_session *ps)
{
    unsigned events = peak_watch_step(&ps->watch, &ps->now);

    if (events & PEAK_EVENT_READY) {
        ps->now.ready++;
        peak_tell(&ps->log, "ready to dab");
    }
    if (events & PEAK_EVENT_LOW_BATTERY) {
        ps->now.low_battery++;
        peak_tell(&ps->log, "battery low: %.0f %%", (double)ps->now.battery);
    }
    pthread_mutex_lock(&ps->mutex);
    ps->now.change = ps->shared.change;
    if (memcmp(&ps->now, &ps->shared, sizeof ps->now) != 0) {
        ps->now.change++;
        memcpy(&ps->shared, &ps->now, sizeof ps->now);
    }
    ps->shared_connection = ps->now.link == PEAK_LINK_ONLINE ? ps->connection : 0;
    pthread_mutex_unlock(&ps->mutex);
}

/* Text fields are cleared to the end: snapshots are compared as bytes. */
static void __attribute__((format(printf, 3, 4))) put_text(char *out, size_t cap, const char *fmt,
                                                           ...)
{
    va_list ap;

    memset(out, 0, cap);
    va_start(ap, fmt);
    vsnprintf(out, cap, fmt, ap);
    va_end(ap);
}

/* The status line: shown, logged, published. */
#define status(ps, ...)                                                                \
    do {                                                                               \
        put_text((ps)->now.status, sizeof (ps)->now.status, __VA_ARGS__);              \
        peak_tell(&(ps)->log, "%s", (ps)->now.status);                                 \
        publish(ps);                                                                   \
    } while (0)

static double host_now(const peak_session *ps)
{
    return ps->host.clock ? ps->host.clock(ps->host.arg) : (double)bt_now(ps->bt) / 1000.0;
}

/* Nothing read from the device is true any more. */
static void clear_fields(peak_session *ps)
{
    ps->now.have = 0;
    ps->now.cycle_start = 0.0;
    ps->now.cycle_length = 0.0f;
    memset(ps->now.profiles, 0, sizeof ps->now.profiles);
    memset(ps->now.lights, 0, sizeof ps->now.lights);
    memset(ps->map, 0, sizeof ps->map);
    memset(ps->read_tries, 0, sizeof ps->read_tries);
}

/* ---- polling ------------------------------------------------------------------------ */

/* When "at temperature" began, and for how long it will last. */
static void track_cycle(peak_session *ps)
{
    peak_snapshot *s = &ps->now;

    if (!peak_has(s, PEAK_HAVE_STATE) || s->state != PEAK_STATE_ACTIVE) {
        s->cycle_start = 0.0;
        s->cycle_length = 0.0f;
        return;
    }
    if (s->cycle_start == 0.0) {
        s->cycle_start = host_now(ps);
        if (s->cycle_start == 0.0)
            s->cycle_start = 0.001; /* 0 says "none" */
    }
    if (s->cycle_length == 0.0f && peak_has(s, PEAK_HAVE_PROFILE_TIME))
        s->cycle_length = s->profile_time;
}

/* Read the operating state and tell the pages at once if it moved. */
static int poll_state(peak_session *ps)
{
    int rc = peak_read_state(&ps->link.lorax, &ps->now);

    if (rc == 0) {
        if (ps->state_noted != ps->now.state)
            peak_note(&ps->log, "state %u", ps->now.state);
        ps->state_noted = ps->now.state;
        track_cycle(ps);
        if (ps->start_until && peak_is_heating(ps->now.state)) {
            ps->start_until = 0;
            status(ps, "Heating up.");
        }
        publish(ps);
    }
    return rc;
}

/* The lantern's switch was made to be written, and whether every device
 * lets it be read as well is not known. Believe it until it is refused, or
 * until it contradicts what was just written. */
static void poll_lantern(peak_session *ps)
{
    uint8_t on;
    int rc;

    if (!ps->lantern_readable)
        return;
    rc = peak_read_lantern(&ps->link.lorax, &on);
    if (rc == 0) {
        ps->now.lantern = on != 0;
    } else if (rc > 0 || rc == PEAK_ERR_VALUE) {
        ps->lantern_readable = false;
        peak_note(&ps->log, "the lantern's switch cannot be read; following our own writes");
    }
}

static void poll(peak_session *ps, bool full)
{
    peak_snapshot *s = &ps->now;
    int rc;

    ps->want_fast = false;
    if (full)
        ps->want_full = false;
    rc = poll_state(ps);
    /* A device that does not answer the first question, four times over, is
     * not asked the others: a command may be waiting. */
    if (rc != BT_ERR_TIMEOUT && !peak_link_lost(rc))
        rc = full ? peak_poll_full_rest(&ps->link.lorax, s) : peak_poll_fast_rest(&ps->link.lorax, s);
    if (full && rc == 0)
        poll_lantern(ps);
    track_cycle(ps);
    if (peak_has(s, PEAK_HAVE_DABS) && (!s->dabs_base_valid || s->dabs < s->dabs_base)) {
        s->dabs_base = s->dabs;
        s->dabs_base_valid = true;
    }
    publish(ps);
    ps->last_fast = bt_now(ps->bt);
    if (full)
        ps->last_full = ps->last_fast;
}

static bool on_screen(peak_session *ps)
{
    bool v;

    pthread_mutex_lock(&ps->mutex);
    v = ps->on_screen;
    pthread_mutex_unlock(&ps->mutex);
    return v;
}

/* Poll if it is time to. */
static bool poll_if_due(peak_session *ps)
{
    uint64_t now = bt_now(ps->bt);
    bool here = on_screen(ps);
    /* "Ready to dab" must not come seconds late, phone put away or not. */
    bool heating = peak_has(&ps->now, PEAK_HAVE_STATE) && ps->now.state == PEAK_STATE_PREHEAT;
    uint64_t fast = ps->start_until ? START_POLL_MS : here || heating ? FAST_MS : FAST_AWAY_MS;
    uint64_t full = here ? FULL_MS : FULL_AWAY_MS;

    if (ps->want_full || now >= ps->last_full + full)
        poll(ps, true);
    else if (ps->want_fast || now >= ps->last_fast + fast)
        poll(ps, false);
    else
        return false;
    return true;
}

/* ---- profiles and lights: read once, and after a save ---------------------------------- */

static int load_profile(peak_session *ps, int n)
{
    peak_profile p;
    char text[40];
    int rc = peak_read_profile(&ps->link.lorax, n, &p);

    if (rc == 0) {
        ps->now.profiles[n] = p;
        peak_note(&ps->log, "profile %d: \"%s\", %.1f C, %.0f s", n + 1, p.name, (double)p.temp,
                  (double)p.time);
        publish(ps);
    } else {
        peak_note(&ps->log, "profile %d could not be read: %s", n + 1, peak_err_text(rc, text));
    }
    return rc;
}

static int load_light(peak_session *ps, int slot)
{
    peak_light_map map;
    peak_light light;
    char text[40];
    int rc = peak_light_read(&ps->link.lorax, slot, &light, &map);

    if (rc == 0) {
        ps->now.lights[slot] = light;
        ps->map[slot] = map;
        peak_note(&ps->log, "light %d: %s form, %s, plays %d, %s, tempo %d", slot,
                  map.table ? "table" : "program", peak_colour_text(light.colour, text),
                  light.played, peak_mood_name(peak_light_mood(&light)),
                  light.has_tempo ? light.tempo : -1);
        publish(ps);
    } else {
        peak_note(&ps->log, "light %d could not be read: %s", slot, peak_err_text(rc, text));
        if (rc > 0 || rc == PEAK_ERR_FORM) {
            memset(&ps->now.lights[slot], 0, sizeof ps->now.lights[slot]);
            memset(&ps->map[slot], 0, sizeof ps->map[slot]);
            publish(ps);
        }
    }
    return rc;
}

/* Read the next profile or light still missing. False: none is. */
static bool read_one(peak_session *ps)
{
    for (int i = 0; i < PEAK_PROFILES + PEAK_LIGHTS; i++) {
        int rc;

        if (ps->read_tries[i] == 0)
            continue;
        rc = i < PEAK_PROFILES ? load_profile(ps, i) : load_light(ps, i - PEAK_PROFILES);
        if (rc == BT_ERR_TIMEOUT)
            ps->read_tries[i]--; /* its answers got lost; it has another go */
        else
            ps->read_tries[i] = 0;
        return true;
    }
    return false;
}

/* ---- scanning and connecting ----------------------------------------------------------- */

static void plan(peak_session *ps, goal_kind goal, uint32_t in_ms)
{
    ps->goal = goal;
    ps->goal_at = bt_now(ps->bt) + in_ms;
}

static void publish_offer(peak_session *ps, bool empty)
{
    peak_snapshot *s = &ps->now;

    memset(s->found, 0, sizeof s->found);
    s->found_count = empty ? 0 : ps->link.found_count;
    for (int i = 0; i < s->found_count; i++)
        s->found[i] = ps->link.found[i];
    s->offer++;
}

static void on_step(void *arg, peak_step step)
{
    static const char *const text[] = {
        [PEAK_STEP_OPENING] = "Starting Bluetooth...",
        [PEAK_STEP_REOPENING] = "Bluetooth was lost. Opening it again...",
        [PEAK_STEP_SCANNING] = "Scanning... Wake the Puffco with its button.",
        [PEAK_STEP_CONNECTING] = "Connecting...",
        [PEAK_STEP_ENCRYPTING] = "Connected. Securing the link...",
        [PEAK_STEP_PAIRING] = "Pairing...",
        [PEAK_STEP_SERVICE] = "Opening the Puffco's service...",
        [PEAK_STEP_UNLOCKING] = "Unlocking the Puffco...",
    };
    peak_session *ps = arg;

    ps->now.link = PEAK_LINK_BUSY;
    status(ps, "%s", text[step]);
}

static void save_store(peak_session *ps)
{
    char path[480];

    if (!file_path(ps, PEAK_STORE_FILE, path, sizeof path))
        return;
    if (!peak_store_save(&ps->store, path))
        peak_tell(&ps->log, "the remembered Puffcos could not be written to %s", path);
}

static void on_connected(peak_session *ps)
{
    peak_snapshot *s = &ps->now;
    const uint8_t *address = ps->link.peer.address;
    uint64_t now = bt_now(ps->bt);

    if (!ps->had_device || memcmp(ps->last_address, address, 6) != 0) {
        /* Another device: counts and flags of the last one mean nothing. */
        s->dabs_base_valid = false;
        s->dabs_base = 0;
        s->lantern = false;
        memset(&ps->watch, 0, sizeof ps->watch);
    }
    ps->had_device = true;
    memcpy(ps->last_address, address, 6);
    ps->online = true;
    if (++ps->connection == 0) /* 0 stands for "offline" */
        ps->connection = 1;
    ps->off_asked = false;
    ps->start_until = 0;
    ps->state_noted = -1;
    ps->lantern_readable = true;

    clear_fields(ps);
    s->link = PEAK_LINK_ONLINE;
    memcpy(s->address, address, 6);
    put_text(s->name, sizeof s->name, "%s", ps->link.name);
    put_text(s->firmware, sizeof s->firmware, "%s", ps->link.firmware);
    if (ps->link.bonded)
        status(ps, "Connected");
    else
        status(ps, "Connected, but not paired for good: it gave no key");
    peak_tell(&ps->log, "connected to \"%s\", firmware \"%s\"", s->name, s->firmware);

    ps->last_fast = ps->last_full = now;
    ps->want_fast = ps->want_full = true;
    for (int i = 0; i < PEAK_PROFILES + PEAK_LIGHTS; i++)
        ps->read_tries[i] = READ_TRIES;
}

/* Whether the device the last attempt went for is the one in use: that one
 * is worth waiting for. */
static bool went_for_device_in_use(const peak_session *ps)
{
    const peak_found *p = &ps->link.peer;

    return ps->store.in_use && peak_store_find(&ps->store, p->address, p->address_type) == 0;
}

static void leave_pairing(peak_session *ps, bool off_too);

static void attempt(peak_session *ps)
{
    goal_kind goal = ps->goal;
    bool left = ps->link.left_handle >= 0;
    peak_outcome o;

    /* Read again: the run before this one may have hung up since. */
    if (left)
        ps->link.left_handle = link_left_behind(ps);
    ps->goal = GOAL_NONE;
    ps->online = false;
    ps->now.link = PEAK_LINK_BUSY;
    ps->now.pair_failed = false;
    if (goal == GOAL_OFFER)
        o = peak_link_offer(&ps->link);
    else if (goal == GOAL_PICK)
        o = peak_link_pick(&ps->link, &ps->goal_pick);
    else
        o = peak_link_connect(&ps->link);
    if (ps->link.store_changed)
        save_store(ps);
    if (left && ps->link.left_handle < 0 && !bt_is_gone(ps->bt))
        note_link_closed(ps);
    if (o != PEAK_NO_CONTROLLER)
        ps->controller_retries = 0;
    if (o == PEAK_CONNECTED) {
        note_link_up(ps);
        on_connected(ps);
        leave_pairing(ps, goal == GOAL_PICK && !ps->goal_pick.remembered);
        return;
    }

    ps->now.link = PEAK_LINK_IDLE;
    if (o == PEAK_CHOICE)
        publish_offer(ps, false);
    else if (goal == GOAL_OFFER &&
             (o != PEAK_NO_CONTROLLER || ps->controller_retries >= CONTROLLER_RETRIES))
        publish_offer(ps, true); /* the list page is waiting for an answer */

    switch (o) {
    case PEAK_NO_CONTROLLER:
        if (ps->controller_retries < CONTROLLER_RETRIES) {
            ps->controller_retries++;
            plan(ps, goal, RETRY_CONTROLLER_MS);
            status(ps, "Bluetooth is busy. Trying again in 2 s...");
        } else {
            status(ps, "Bluetooth could not be opened. See bt.log.");
        }
        break;
    case PEAK_CHOICE:
        if (ps->link.found_count == 1)
            status(ps, "1 Puffco found. Pick it from the list.");
        else
            status(ps, "%d Puffcos found. Pick one from the list.", ps->link.found_count);
        break;
    case PEAK_NOTHING_HEARD:
        status(ps, "No Bluetooth device heard at all. Scan again.");
        break;
    case PEAK_NO_PUFFCO:
        status(ps, "No Puffco among %d devices. Wake it and scan again.", ps->link.heard);
        break;
    case PEAK_UNREACHABLE:
        if (went_for_device_in_use(ps)) {
            plan(ps, GOAL_CONNECT, RETRY_UNREACHABLE_MS);
            status(ps, "Puffco out of reach or asleep. Trying again soon.");
        } else {
            /* heard a moment ago, and never paired with */
            ps->now.pair_failed = goal == GOAL_PICK;
            status(ps, "Puffco out of reach or asleep.");
        }
        break;
    case PEAK_NEEDS_PAIRING:
        ps->now.pair_failed = true;
        status(ps, "Needs pairing: hold its button 6 s until it pulses blue.");
        break;
    case PEAK_NO_SERVICE:
        status(ps, "That device does not answer like a Peak Pro.");
        break;
    default:
        status(ps, "The Puffco refused the unlock.");
        break;
    }
}

/* The link is closed, or has closed: the last values stay, marked offline. */
static void go_offline(peak_session *ps)
{
    ps->online = false;
    ps->start_until = 0;
    ps->off_asked = false;
    peak_link_close(&ps->link);
    if (bt_is_gone(ps->bt)) /* not closed, then, and it may well be up still */
        ps->link.left_handle = bt_link_handle(ps->bt);
    else
        note_link_closed(ps);
    ps->now.link = PEAK_LINK_IDLE;
    memset(ps->read_tries, 0, sizeof ps->read_tries);
    peak_note(&ps->log, "lorax: %u commands, %u sent again, %u without an answer, %u late replies, %u refused",
              ps->link.lorax.count.commands, ps->link.lorax.count.resends,
              ps->link.lorax.count.unanswered, ps->link.lorax.count.late,
              ps->link.lorax.count.refused);
    bt_log_counters(ps->bt);
}

static void on_dropped(peak_session *ps)
{
    bool asked = ps->off_asked && bt_now(ps->bt) < ps->off_until && !bt_is_gone(ps->bt);

    peak_note(&ps->log, "the link is down, reason %d", bt_link_down_reason(ps->bt));
    go_offline(ps);
    if (asked) {
        ps->goal = GOAL_NONE;
        status(ps, "Powered off.");
    } else {
        plan(ps, GOAL_CONNECT, RETRY_LOST_MS);
        status(ps, "Connection lost. Reconnecting in 5 s...");
    }
}

/* ---- commands about the connection ------------------------------------------------------- */

static void cmd_connection(peak_session *ps, const peak_command *c)
{
    /* An offer still waiting for the controller is answered now, unless
     * another takes its place. */
    bool unanswered = ps->goal == GOAL_OFFER && c->kind != PEAK_CMD_OFFER;

    if (c->kind == PEAK_CMD_RESUME && ps->online)
        return;
    if (ps->online)
        go_offline(ps);
    ps->goal = GOAL_NONE;
    ps->now.pair_failed = false;
    ps->controller_retries = 0;
    if (unanswered)
        publish_offer(ps, true);

    switch (c->kind) {
    case PEAK_CMD_OFFER:
        plan(ps, GOAL_OFFER, 0);
        break;
    case PEAK_CMD_PICK:
        ps->goal_pick = c->pick;
        plan(ps, GOAL_PICK, 0);
        break;
    case PEAK_CMD_CONNECT:
        plan(ps, GOAL_CONNECT, 0);
        break;
    case PEAK_CMD_RESUME:
        if (ps->store.in_use)
            plan(ps, GOAL_CONNECT, 0);
        publish(ps);
        break;
    case PEAK_CMD_DISCONNECT:
        status(ps, "Disconnected.");
        break;
    default: /* PEAK_CMD_FORGET */
        if (!ps->store.in_use) {
            status(ps, "No Puffco in use.");
            break;
        }
        peak_store_forget(&ps->store);
        save_store(ps);
        clear_fields(ps);
        memset(ps->now.name, 0, sizeof ps->now.name);
        memset(ps->now.firmware, 0, sizeof ps->now.firmware);
        memset(ps->now.address, 0, sizeof ps->now.address);
        ps->now.dabs_base_valid = false;
        ps->now.dabs_base = 0;
        ps->now.lantern = false;
        ps->had_device = false;
        status(ps, "Puffco forgotten. Scan to pair it again.");
        break;
    }
}

/* ---- commands for the device ---------------------------------------------------------------- */

static void failed(peak_session *ps, const char *what, int rc)
{
    char text[40];

    peak_tell(&ps->log, "could not %s: %s", what, peak_err_text(rc, text));
    status(ps, "Could not %s.", what);
}

/* Is a heat cycle running? Asked afresh, since one may have been started on
 * the device itself. 1 yes, 0 no, negative: it cannot be told, and then
 * nothing is written either. */
static int heating(peak_session *ps)
{
    int rc = poll_state(ps);

    if (rc == 0)
        return peak_is_heating(ps->now.state) ? 1 : 0;
    return rc < 0 ? rc : PEAK_ERR_VALUE;
}

/* In pairing mode the device takes a Start, says yes and does not heat. It
 * stays there for a while after a pairing, so it is told to go idle. off_too:
 * the same for one that says it is off. */
static void leave_pairing(peak_session *ps, bool off_too)
{
    uint64_t until = bt_now(ps->bt) + LEAVE_PAIRING_MS;
    int rc = poll_state(ps);

#define STUCK(ps) ((ps)->now.state == PEAK_STATE_PAIRING || (off_too && (ps)->now.state == PEAK_STATE_OFF))
    if (rc != 0 || !STUCK(ps))
        return;
    rc = peak_mode_command(&ps->link.lorax, PEAK_MODE_IDLE);
    while (rc == 0 && STUCK(ps) && bt_link_up(ps->bt) && bt_now(ps->bt) < until) {
        bt_wait(ps->bt, 100);
        rc = poll_state(ps);
    }
    peak_tell(&ps->log, rc == 0 && !STUCK(ps) ? "taken out of pairing mode" : "it stays in pairing mode");
#undef STUCK
}

static void cmd_start(peak_session *ps)
{
    int rc;

    leave_pairing(ps, true);
    if (!bt_link_up(ps->bt))
        return;
    rc = peak_mode_command(&ps->link.lorax, PEAK_MODE_START);

    /* Never sent twice. If its reply was lost, the state tells. */
    if (rc == BT_ERR_TIMEOUT && poll_state(ps) == 0 && peak_is_heating(ps->now.state))
        rc = 0;
    if (rc != 0) {
        failed(ps, "start the heat cycle", rc);
        return;
    }
    /* "Yes" is not heating: the state has to say it (poll_state). */
    ps->start_until = bt_now(ps->bt) + START_PROOF_MS;
    status(ps, "Starting...");
}

static void start_came_to_nothing(peak_session *ps)
{
    ps->start_until = 0;
    ps->now.start_failed++;
    peak_tell(&ps->log, "the Puffco took the start and is not heating, state %u", ps->now.state);
    status(ps, ps->now.state == PEAK_STATE_PAIRING ? "Still in pairing mode. Press its button, then Start."
                                                   : "The Puffco did not start heating. Try again.");
}

static void cmd_power_off(peak_session *ps)
{
    int rc;

    if (!bt_link_up(ps->bt))
        return;
    ps->off_asked = true;
    ps->off_until = bt_now(ps->bt) + POWER_OFF_MS;
    rc = peak_mode_command(&ps->link.lorax, PEAK_MODE_OFF);
    /* It answers, then hangs up. The answer can be lost, and so can the news
     * that it hung up. */
    if (rc == 0 || rc == BT_ERR_TIMEOUT)
        bt_wait(ps->bt, 2000);
    if (rc == BT_ERR_TIMEOUT)
        bt_link_check(ps->bt);
    if (rc == 0 || !bt_link_up(ps->bt)) {
        if (rc == 0)
            peak_link_close(&ps->link);
        on_dropped(ps);
        return;
    }
    if (rc > 0)
        ps->off_asked = false;
    failed(ps, "power it off", rc);
}

static void cmd_rename(peak_session *ps, const char *name)
{
    char now[PEAK_DEVICE_NAME_MAX + 1] = "";
    int rc = heating(ps);

    if (rc == 1) {
        status(ps, "Not renamed: a heat cycle is running.");
        return;
    }
    if (rc == 0)
        rc = peak_write_name(&ps->link.lorax, name);
    /* Show what the device now holds, whatever came of it. */
    if (!peak_link_lost(rc) && peak_read_name(&ps->link.lorax, now, sizeof now) == 0 && now[0])
        put_text(ps->now.name, sizeof ps->now.name, "%s", now);
    if (rc == 0)
        status(ps, "Renamed.");
    else
        failed(ps, "rename it", rc);
}

static void cmd_stealth(peak_session *ps)
{
    bool on;
    int rc = 0;

    if (!peak_has(&ps->now, PEAK_HAVE_STEALTH))
        rc = peak_read_stealth(&ps->link.lorax, &ps->now);
    on = rc != 0 || !ps->now.stealth;
    if (!peak_link_lost(rc))
        rc = peak_write_stealth(&ps->link.lorax, on);
    if (rc != 0) {
        failed(ps, "change stealth mode", rc);
        return;
    }
    ps->now.stealth = on;
    ps->now.have |= PEAK_HAVE_STEALTH;
    status(ps, "Stealth mode %s.", on ? "on" : "off");
}

static void cmd_lantern(peak_session *ps)
{
    bool on = !ps->now.lantern;
    uint8_t reads = on;
    int rc = peak_write_lantern(&ps->link.lorax, on);

    if (rc != 0) {
        failed(ps, "switch the lantern", rc);
        return;
    }
    ps->now.lantern = on;
    if (ps->lantern_readable && peak_read_lantern(&ps->link.lorax, &reads) == 0 &&
        (reads != 0) != on) {
        /* It can be read, but what it says is not whether the lantern is on. */
        ps->lantern_readable = false;
        peak_note(&ps->log, "the lantern's switch reads %u after writing %u; not read any more",
                  reads, on);
    }
    status(ps, "Lantern %s.", on ? "on" : "off");
}

static void cmd_brightness(peak_session *ps, int by)
{
    uint8_t v[4];
    int rc = 0;

    if (!peak_has(&ps->now, PEAK_HAVE_BRIGHTNESS))
        rc = peak_read_brightness(&ps->link.lorax, &ps->now);
    for (int i = 0; i < 4; i++) {
        int b = (rc == 0 ? ps->now.brightness[i] : BRIGHTNESS_UNKNOWN) + by;

        v[i] = (uint8_t)(b < BRIGHTNESS_MIN ? BRIGHTNESS_MIN : b > 255 ? 255 : b);
    }
    if (!peak_link_lost(rc))
        rc = peak_write_brightness(&ps->link.lorax, v);
    if (rc != 0) {
        failed(ps, "change the brightness", rc);
        return;
    }
    memcpy(ps->now.brightness, v, 4);
    ps->now.have |= PEAK_HAVE_BRIGHTNESS;
    peak_tell(&ps->log, "brightness %u %u %u %u", v[0], v[1], v[2], v[3]);
    publish(ps);
}

/* ---- lights and saves ---------------------------------------------------------------------------- */

/* Put a colour (mood 0) or a mood made from it on a light, and publish what
 * the light then is. */
static int set_light(peak_session *ps, int slot, peak_rgb colour, int mood)
{
    peak_rgb run[PEAK_RUN_MAX];
    int rc;

    if (mood < 0 || mood >= PEAK_MOODS)
        return BT_ERR_PARAM;
    if (!ps->map[slot].known) {
        rc = load_light(ps, slot);
        if (rc != 0)
            return rc;
    }
    if (mood == PEAK_MOOD_OFF)
        rc = peak_light_write_colour(&ps->link.lorax, slot, &ps->map[slot], colour);
    else if (!peak_mood_make(mood, colour, run, ps->map[slot].played))
        rc = PEAK_ERR_NO_RUN;
    else
        rc = peak_light_write_run(&ps->link.lorax, slot, &ps->map[slot], run, ps->map[slot].played);
    if (!peak_link_lost(rc))
        load_light(ps, slot);
    return rc;
}

static int set_tempo(peak_session *ps, int slot, uint8_t tempo)
{
    int rc;

    if (!ps->map[slot].known) {
        rc = load_light(ps, slot);
        if (rc != 0)
            return rc;
    }
    rc = peak_light_write_tempo(&ps->link.lorax, slot, &ps->map[slot], tempo);
    if (!peak_link_lost(rc))
        load_light(ps, slot);
    return rc;
}

static int write_parts(peak_session *ps, const peak_command *c)
{
    peak_lorax *lx = &ps->link.lorax;
    int rc = 0;

    if (c->parts & PEAK_SAVE_NAME)
        rc = peak_write_profile_name(lx, c->profile, c->name);
    if (rc == 0 && (c->parts & PEAK_SAVE_TEMP))
        rc = peak_write_profile_temp(lx, c->profile, c->temp);
    if (rc == 0 && (c->parts & PEAK_SAVE_TIME))
        rc = peak_write_profile_time(lx, c->profile, c->time);
    if (rc == 0 && (c->parts & PEAK_SAVE_LIGHT))
        rc = set_light(ps, c->profile, c->colour, c->mood);
    if (rc == 0 && (c->parts & PEAK_SAVE_TEMPO))
        rc = set_tempo(ps, c->profile, c->tempo);
    return rc;
}

/* Every save ends here: the pages wait for the counter to move. */
static void __attribute__((format(printf, 3, 4))) save_done(peak_session *ps, bool ok,
                                                            const char *fmt, ...)
{
    va_list ap;

    memset(ps->now.status, 0, sizeof ps->now.status);
    va_start(ap, fmt);
    vsnprintf(ps->now.status, sizeof ps->now.status, fmt, ap);
    va_end(ap);
    ps->now.save++;
    ps->now.save_ok = ok;
    peak_tell(&ps->log, "%s", ps->now.status);
    publish(ps);
}

static void cmd_save(peak_session *ps, const peak_command *c)
{
    int n = c->profile, shown = n + 1, hot, rc;
    char text[40];

    if (n >= PEAK_PROFILES) {
        save_done(ps, false, "Not saved: there is no profile %d.", shown);
        return;
    }
    hot = heating(ps);
    if (hot > 0) {
        save_done(ps, false, "Profile %d not saved: a heat cycle is running.", shown);
        return;
    }
    peak_tell(&ps->log, "saving profile %d:%s%s%s%s%s", shown,
              c->parts & PEAK_SAVE_NAME ? " name" : "", c->parts & PEAK_SAVE_TEMP ? " temperature" : "",
              c->parts & PEAK_SAVE_TIME ? " duration" : "", c->parts & PEAK_SAVE_LIGHT ? " light" : "",
              c->parts & PEAK_SAVE_TEMPO ? " tempo" : "");
    rc = hot < 0 ? hot : write_parts(ps, c);
    if (hot == 0 && !peak_link_lost(rc)) {
        /* Show what the device now holds, all of it or part of it. */
        int back = load_profile(ps, n);

        if (peak_link_lost(back))
            rc = back;
        /* The profile in use is a copy; have the device take it again. */
        if (rc == 0 && !peak_has(&ps->now, PEAK_HAVE_PROFILE))
            peak_read_selected(&ps->link.lorax, &ps->now);
        if (rc == 0 && peak_has(&ps->now, PEAK_HAVE_PROFILE) && ps->now.profile == n)
            rc = peak_select_profile(&ps->link.lorax, n);
    }
    ps->want_full = true;
    if (rc == 0) {
        save_done(ps, true, "Profile %d saved.", shown);
        return;
    }
    peak_tell(&ps->log, "profile %d: %s", shown, peak_err_text(rc, text));
    if (rc == PEAK_ERR_CHANGED)
        save_done(ps, false, "Profile %d not saved: its light was changed elsewhere.", shown);
    else if (rc == PEAK_ERR_NO_RUN)
        save_done(ps, false, "Profile %d not saved: its light takes one color only.", shown);
    else
        save_done(ps, false, "Profile %d not saved.", shown);
}

static void cmd_lantern_light(peak_session *ps, const peak_command *c)
{
    const char *what = c->mood == PEAK_MOOD_OFF ? "color" : "mood";
    char text[40];
    int hot = heating(ps);
    int rc;

    if (hot > 0) {
        status(ps, "Lantern %s not set: a heat cycle is running.", what);
        return;
    }
    rc = hot < 0 ? hot : set_light(ps, PEAK_LIGHT_LANTERN, c->colour, c->mood);
    if (rc == 0 && c->mood == PEAK_MOOD_OFF) {
        status(ps, "Lantern color set: %s.", peak_colour_text(c->colour, text));
    } else if (rc == 0) {
        status(ps, "Lantern mood set: %s.", peak_mood_name(c->mood));
    } else {
        peak_tell(&ps->log, "lantern %s: %s", what, peak_err_text(rc, text));
        if (rc == PEAK_ERR_NO_RUN)
            status(ps, "The lantern holds a single color: no mood for it.");
        else if (rc == PEAK_ERR_CHANGED)
            status(ps, "Lantern %s not saved: changed elsewhere meanwhile.", what);
        else
            status(ps, "Lantern %s not saved.", what);
    }
}

static void cmd_lantern_tempo(peak_session *ps, const peak_command *c)
{
    char text[40];
    int hot = heating(ps);
    int rc;

    if (hot > 0) {
        status(ps, "Lantern tempo not set: a heat cycle is running.");
        return;
    }
    rc = hot < 0 ? hot : set_tempo(ps, PEAK_LIGHT_LANTERN, c->tempo);
    if (rc == 0) {
        status(ps, "Lantern tempo set: %u.", c->tempo);
        return;
    }
    peak_tell(&ps->log, "lantern tempo: %s", peak_err_text(rc, text));
    if (rc == PEAK_ERR_CHANGED)
        status(ps, "Lantern tempo not saved: changed elsewhere meanwhile.");
    else
        status(ps, "Lantern tempo not saved.");
}

static const char *command_name(peak_command_kind k)
{
    static const char *const names[] = {
        "none",   "offer",     "pick",       "resume", "connect", "disconnect", "forget",
        "start",  "boost",     "stop",       "select", "stealth", "brighter",   "dimmer",
        "lantern", "power off", "save",      "lantern light", "lantern tempo", "rename",
    };

    return (unsigned)k < sizeof names / sizeof names[0] ? names[k] : "?";
}

static void run_command(peak_session *ps, const struct queued *q)
{
    const peak_command *c = &q->cmd;
    int rc;

    peak_tell(&ps->log, "command: %s", command_name(c->kind));
    if (c->kind <= PEAK_CMD_FORGET) {
        cmd_connection(ps, c);
        return;
    }
    /* A command acts on the connection it was posted on and on no other: a
     * Start pressed before the link dropped must not fire once it is back. */
    if (!ps->online || q->connection != ps->connection) {
        peak_note(&ps->log, "ignored: posted while offline, or on an earlier connection");
        if (c->kind == PEAK_CMD_SAVE)
            save_done(ps, false, "Profile %d not saved: not connected.", c->profile + 1);
        return;
    }

    ps->want_fast = true; /* look at once at what it did */
    switch (c->kind) {
    case PEAK_CMD_START:
        cmd_start(ps);
        break;
    case PEAK_CMD_BOOST:
        rc = peak_mode_command(&ps->link.lorax, PEAK_MODE_BOOST);
        if (rc == 0)
            status(ps, "Boosted.");
        else
            failed(ps, "boost", rc);
        break;
    case PEAK_CMD_STOP:
        ps->start_until = 0;
        rc = peak_mode_command(&ps->link.lorax, PEAK_MODE_ABORT);
        if (rc == 0)
            status(ps, "Stopped.");
        else
            failed(ps, "stop the heat cycle", rc);
        break;
    case PEAK_CMD_SELECT:
        rc = peak_select_profile(&ps->link.lorax, c->profile);
        ps->want_full = true;
        if (rc == 0)
            status(ps, "Profile %d selected.", c->profile + 1);
        else
            failed(ps, "select the profile", rc);
        break;
    case PEAK_CMD_STEALTH:
        cmd_stealth(ps);
        break;
    case PEAK_CMD_BRIGHTER:
        cmd_brightness(ps, BRIGHTNESS_STEP);
        break;
    case PEAK_CMD_DIMMER:
        cmd_brightness(ps, -BRIGHTNESS_STEP);
        break;
    case PEAK_CMD_LANTERN:
        cmd_lantern(ps);
        break;
    case PEAK_CMD_POWER_OFF:
        cmd_power_off(ps);
        break;
    case PEAK_CMD_SAVE:
        cmd_save(ps, c);
        break;
    case PEAK_CMD_LANTERN_LIGHT:
        cmd_lantern_light(ps, c);
        break;
    case PEAK_CMD_RENAME:
        cmd_rename(ps, c->name);
        break;
    case PEAK_CMD_LANTERN_TEMPO:
        cmd_lantern_tempo(ps, c);
        break;
    default:
        break;
    }
}

/* ---- the queue -------------------------------------------------------------------------------------- */

static bool take(peak_session *ps, struct queued *out)
{
    bool got = false;

    pthread_mutex_lock(&ps->mutex);
    if (ps->queue_count > 0) {
        *out = ps->queue[ps->queue_head];
        ps->queue_head = (ps->queue_head + 1) % PEAK_QUEUE_MAX;
        ps->queue_count--;
        got = true;
    }
    pthread_mutex_unlock(&ps->mutex);
    return got;
}

bool peak_post(peak_session *ps, const peak_command *cmd)
{
    bool room;

    if (cmd->kind <= PEAK_CMD_NONE || cmd->kind > PEAK_CMD_RENAME)
        return false;
    pthread_mutex_lock(&ps->mutex);
    room = ps->queue_count < PEAK_QUEUE_MAX;
    if (room) {
        struct queued *q = &ps->queue[(ps->queue_head + ps->queue_count) % PEAK_QUEUE_MAX];

        q->cmd = *cmd;
        q->cmd.name[sizeof q->cmd.name - 1] = 0;
        q->cmd.pick.name[sizeof q->cmd.pick.name - 1] = 0;
        q->connection = ps->shared_connection;
        ps->queue_count++;
    }
    pthread_mutex_unlock(&ps->mutex);
    return room;
}

bool peak_post_kind(peak_session *ps, peak_command_kind kind)
{
    peak_command c;

    memset(&c, 0, sizeof c);
    c.kind = kind;
    return peak_post(ps, &c);
}

bool peak_take(peak_session *ps, peak_command *out)
{
    struct queued q;

    if (!take(ps, &q))
        return false;
    *out = q.cmd;
    return true;
}

int peak_waiting(peak_session *ps)
{
    int n;

    pthread_mutex_lock(&ps->mutex);
    n = ps->queue_count;
    pthread_mutex_unlock(&ps->mutex);
    return n;
}

/* ---- the pages' side of the snapshot ------------------------------------------------------------------ */

uint32_t peak_change(peak_session *ps)
{
    uint32_t v;

    pthread_mutex_lock(&ps->mutex);
    v = ps->shared.change;
    pthread_mutex_unlock(&ps->mutex);
    return v;
}

uint32_t peak_read(peak_session *ps, peak_snapshot *out)
{
    pthread_mutex_lock(&ps->mutex);
    memcpy(out, &ps->shared, sizeof *out);
    pthread_mutex_unlock(&ps->mutex);
    return out->change;
}

void peak_publish(peak_session *ps, const peak_snapshot *s)
{
    pthread_mutex_lock(&ps->mutex);
    {
        uint32_t change = ps->shared.change + 1;

        memcpy(&ps->shared, s, sizeof *s);
        ps->shared.change = change;
    }
    pthread_mutex_unlock(&ps->mutex);
}

void peak_set_on_screen(peak_session *ps, bool on)
{
    pthread_mutex_lock(&ps->mutex);
    ps->on_screen = on;
    pthread_mutex_unlock(&ps->mutex);
}

bool peak_on_screen(peak_session *ps)
{
    return on_screen(ps);
}

/* ---- notifications --------------------------------------------------------------------------------------- */

unsigned peak_watch_step(peak_watch *w, const peak_snapshot *s)
{
    unsigned events = 0;

    if (s->link != PEAK_LINK_ONLINE) {
        w->state_known = false;
        return 0;
    }
    if (peak_has(s, PEAK_HAVE_STATE)) {
        /* only a change that was seen: not a cycle found already at
         * temperature when the link came up */
        if (w->state_known && w->state != PEAK_STATE_ACTIVE && s->state == PEAK_STATE_ACTIVE)
            events |= PEAK_EVENT_READY;
        w->state = s->state;
        w->state_known = true;
    } else {
        w->state_known = false;
    }
    if (peak_has(s, PEAK_HAVE_BATTERY)) {
        bool on_charger = peak_has(s, PEAK_HAVE_CHARGE) && s->charge <= PEAK_CHARGE_FULL;

        if (on_charger || s->battery >= 20.0f) {
            w->battery_told = false;
        } else if (s->battery <= 15.0f && !w->battery_told) {
            w->battery_told = true;
            events |= PEAK_EVENT_LOW_BATTERY;
        }
    }
    return events;
}

/* ---- the worker --------------------------------------------------------------------------------------------- */

static bool quitting(peak_session *ps)
{
    bool v;

    pthread_mutex_lock(&ps->mutex);
    v = ps->quit;
    pthread_mutex_unlock(&ps->mutex);
    return v;
}

static void *worker(void *arg)
{
    peak_session *ps = arg;

    if (ps->store.in_use)
        plan(ps, GOAL_CONNECT, 0);
    else
        status(ps, "No Puffco in use. Scan to find yours.");

    while (!quitting(ps)) {
        struct queued q;

        /* One thing at a time, the most pressing first, then look again. */
        if (ps->online && !bt_link_up(ps->bt))
            on_dropped(ps);
        else if (take(ps, &q))
            run_command(ps, &q);
        else if (ps->start_until && bt_now(ps->bt) >= ps->start_until)
            start_came_to_nothing(ps);
        else if (ps->goal != GOAL_NONE && bt_now(ps->bt) >= ps->goal_at)
            attempt(ps);
        else if (!ps->online || (!poll_if_due(ps) && !read_one(ps)))
            bt_wait(ps->bt, IDLE_WAIT_MS);
    }
    if (ps->online)
        go_offline(ps);
    return NULL;
}

/* ---- life and death ------------------------------------------------------------------------------------------- */

peak_session *peak_session_new(const peak_host *host)
{
    peak_session *ps = calloc(1, sizeof *ps);

    if (!ps)
        return NULL;
    if (pthread_mutex_init(&ps->mutex, NULL) != 0) {
        free(ps);
        return NULL;
    }
    if (host)
        ps->host = *host;
    if (ps->host.folder && strlen(ps->host.folder) < sizeof ps->folder) {
        snprintf(ps->folder, sizeof ps->folder, "%s", ps->host.folder);
        ps->has_folder = true;
    }
    snprintf(ps->app, sizeof ps->app, "%s", ps->host.app ? ps->host.app : "FruitDabs");
    ps->host.folder = NULL; /* copied: the caller's may go away */
    ps->host.app = NULL;
    ps->log = (peak_log){ps, log_line};
    return ps;
}

int peak_session_start(peak_session *ps, const struct bt_transport *transport)
{
    pthread_attr_t attr;
    char path[480];
    int failed_to;

    if (ps->started || ps->bt)
        return -1;
    open_log(ps);
    ps->bt = bt_host_new(transport, peak_session_bt_line, ps);
    if (!ps->bt)
        return -1;
    if (file_path(ps, PEAK_STORE_FILE, path, sizeof path)) {
        bool there = peak_store_load(&ps->store, path);

        peak_tell(&ps->log, "%d remembered Puffcos%s", ps->store.count,
                  there ? "" : " (no usable file)");
    }
    peak_link_init(&ps->link, ps->bt, &ps->log, &ps->store);
    ps->link.left_handle = link_left_behind(ps);
    ps->link.arg = ps;
    ps->link.step = on_step;

    if (pthread_attr_init(&attr) != 0)
        return -1;
    pthread_attr_setstacksize(&attr, 512 * 1024);
    failed_to = pthread_create(&ps->thread, &attr, worker, ps);
    pthread_attr_destroy(&attr);
    if (failed_to) {
        peak_tell(&ps->log, "the worker could not be started (%d)", failed_to);
        return -1;
    }
    ps->started = true;
    return 0;
}

void peak_session_end(peak_session *ps)
{
    if (!ps)
        return;
    if (ps->started) {
        pthread_mutex_lock(&ps->mutex);
        ps->quit = true;
        pthread_mutex_unlock(&ps->mutex);
        pthread_join(ps->thread, NULL);
    }
    bt_host_free(ps->bt);
    if (ps->log_file)
        fclose(ps->log_file);
    pthread_mutex_destroy(&ps->mutex);
    free(ps);
}
