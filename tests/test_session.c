/*
 * The session as it runs on the console: its worker on a thread of its own,
 * against simulated Peak Pros. The virtual clock is held, so that the worker
 * moves only while the test lets time pass, and every run is the same.
 */
#include <dirent.h>
#include <math.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bt.h"
#include "fixture.h"
#include "peak.h"
#include "sim_peak.h"
#include "testkit.h"

#define CLOCK_START 5000.0 /* the host's clock has a zero of its own */

struct room {
    sim *s;
    sim_peak *d[4];
    int n;
    peak_session *ps;
    peak_snapshot snap;
    char folder[64];

    pthread_mutex_t mutex; /* the worker writes the log, the test reads it */
    char said[400][160];
    int said_count;

    /* the chip among the apps, as FruitBasket's claims have it */
    const char *user; /* another app that has it, NULL: none */
    bool nobody_knows, ours;
    int takes, gives, wrong;
};

/* ---- the room --------------------------------------------------------------------- */

static void host_log(void *arg, const char *line)
{
    struct room *r = arg;

    fx_log(NULL, line);
    pthread_mutex_lock(&r->mutex);
    snprintf(r->said[r->said_count++ % 400], sizeof r->said[0], "%s", line);
    pthread_mutex_unlock(&r->mutex);
}

static double host_clock(void *arg)
{
    struct room *r = arg;

    return CLOCK_START + (double)sim_now(r->s) / 1000.0;
}

static int host_take_chip(void *arg, char *who, size_t cap)
{
    struct room *r = arg;
    int rc = 0;

    pthread_mutex_lock(&r->mutex);
    r->wrong += r->ours; /* asked for what it has */
    if (r->nobody_knows)
        rc = -1;
    else if (r->user)
        rc = 1;
    else
        r->ours = true, r->takes++;
    if (rc == 1)
        snprintf(who, cap, "%s", r->user);
    pthread_mutex_unlock(&r->mutex);
    return rc;
}

static void host_give_chip(void *arg)
{
    struct room *r = arg;

    pthread_mutex_lock(&r->mutex);
    r->wrong += !r->ours || sim_is_open(r->s); /* not its to give, or not closed yet */
    r->ours = false;
    r->gives++;
    pthread_mutex_unlock(&r->mutex);
}

/* Another app takes the chip if it is free, or lets go of it (NULL). */
static bool other_app(struct room *r, const char *name)
{
    bool got;

    pthread_mutex_lock(&r->mutex);
    got = !name || !r->ours;
    if (got)
        r->user = name;
    pthread_mutex_unlock(&r->mutex);
    return got;
}

static void open_room(struct room *r, uint32_t seed)
{
    memset(r, 0, sizeof *r);
    pthread_mutex_init(&r->mutex, NULL);
    strcpy(r->folder, "/tmp/peak_session_XXXXXX");
    CHECK(mkdtemp(r->folder) != NULL);
    r->s = sim_new(seed);
    sim_set_time_limit(r->s, 3ull * 3600 * 1000);
}

static sim_peak *add_peak(struct room *r, const char *name, sim_peak_form form)
{
    sim_peak_config c;

    memset(&c, 0, sizeof c);
    memcpy(c.addr, "\x01\x55\x44\x33\x22\xC1", 6);
    c.addr[0] = (uint8_t)(1 + r->n);
    c.addr_type = 1;
    c.name = name;
    c.form = form;
    c.rssi = (int8_t)(-45 - 10 * r->n);
    return r->d[r->n++] = sim_peak_new(r->s, &c);
}

static void start(struct room *r)
{
    peak_host host = {r, host_log, host_clock, host_take_chip, host_give_chip,
                      r->folder, "FruitDabs test"};
    bt_transport tp = sim_transport(r->s);

    sim_hold_clock(r->s, true);
    r->ps = peak_session_new(&host);
    CHECK(r->ps != NULL);
    CHECK_EQ(peak_session_start(r->ps, &tp), 0);
    CHECK_EQ(peak_session_start(r->ps, &tp), -1); /* once */
}

static void stop(struct room *r)
{
    sim_hold_clock(r->s, false);
    peak_session_end(r->ps);
    r->ps = NULL;
    CHECK(!r->ours); /* an orderly end leaves the chip to others */
    CHECK_EQ(r->wrong, 0);
}

static void file_in(const struct room *r, const char *name, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s", r->folder, name);
}

static void close_room(struct room *r)
{
    static const char *const files[] = {PEAK_STORE_FILE, PEAK_LOG_FILE, "bt.old.log", PEAK_LINK_FILE, PEAK_BRIGHT_FILE};
    char path[160];

    if (r->ps)
        stop(r);
    fx_check_host(r->s);
    for (int i = 0; i < r->n; i++) {
        CHECK_EQ(sim_peak_get_stats(r->d[i])->oversize, 0);
        CHECK_EQ(sim_peak_get_stats(r->d[i])->locked, 0);
    }
    sim_free(r->s);
    for (int i = 0; i < r->n; i++)
        sim_peak_free(r->d[i]);
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        file_in(r, files[i], path, sizeof path);
        unlink(path);
    }
    CHECK_EQ(rmdir(r->folder), 0); /* nothing else was left in it */
    pthread_mutex_destroy(&r->mutex);
}

static peak_snapshot *run(struct room *r, uint32_t ms)
{
    sim_run(r->s, ms);
    peak_read(r->ps, &r->snap);
    return &r->snap;
}

static void post(struct room *r, peak_command_kind kind)
{
    CHECK(peak_post_kind(r->ps, kind));
}

/* How many lines of the app's log have this in them. */
static int said(struct room *r, const char *text)
{
    int n = 0;

    pthread_mutex_lock(&r->mutex);
    for (int i = 0; i < r->said_count && i < 400; i++)
        n += strstr(r->said[i], text) != NULL;
    pthread_mutex_unlock(&r->mutex);
    return n;
}

#define CHECK_STATUS(r, text)                                                           \
    do {                                                                                \
        tk_checks++;                                                                    \
        if (!strstr((r)->snap.status, text)) {                                          \
            tk_failed++;                                                                \
            printf("  FAIL %s:%d: the status is \"%s\", expected \"%s\"\n", __FILE__,   \
                   __LINE__, (r)->snap.status, text);                                   \
        }                                                                               \
    } while (0)

/* A session with one Peak Pro found, picked, paired and read to the end. */
static sim_peak *connected_room(struct room *r, uint32_t seed, sim_peak_form form)
{
    peak_command c;

    open_room(r, seed);
    add_peak(r, "Old Peaky", form);
    start(r);
    post(r, PEAK_CMD_OFFER);
    run(r, 7000);
    CHECK_EQ(r->snap.found_count, 1);
    memset(&c, 0, sizeof c);
    c.kind = PEAK_CMD_PICK;
    c.pick = r->snap.found[0];
    CHECK(peak_post(r->ps, &c));
    run(r, 8000);
    CHECK_EQ(r->snap.link, PEAK_LINK_ONLINE);
    return r->d[0];
}

static uint32_t connections(struct room *r, int n)
{
    return sim_periph_get_stats(sim_peak_periph(r->d[n]))->connections;
}

/* ---- finding one, and what is then shown --------------------------------------------- */

static void nothing_remembered(void)
{
    struct room r;

    open_room(&r, 1);
    add_peak(&r, "Peak", SIM_PEAK_TABLE);
    start(&r);
    run(&r, 60000);
    CHECK_EQ(r.snap.link, PEAK_LINK_IDLE);
    CHECK_STATUS(&r, "No Puffco in use");
    CHECK_EQ(sim_get_stats(r.s)->opens, 0); /* the chip is left alone until asked for */
    post(&r, PEAK_CMD_RESUME);              /* nothing to go back to */
    run(&r, 20000);
    CHECK_EQ(r.snap.link, PEAK_LINK_IDLE);
    CHECK_EQ(sim_get_stats(r.s)->opens, 0);
    close_room(&r);
}

static void scan_pick_and_read(void)
{
    struct room r;
    sim_peak *d;
    peak_snapshot *s;
    peak_command c;
    uint32_t change;

    open_room(&r, 2);
    d = add_peak(&r, "Old Peaky", SIM_PEAK_TABLE);
    start(&r);
    run(&r, 100);
    change = peak_change(r.ps);
    post(&r, PEAK_CMD_OFFER);
    s = run(&r, 200);
    CHECK_EQ(s->link, PEAK_LINK_BUSY);
    CHECK_STATUS(&r, "Scanning");
    CHECK(peak_change(r.ps) != change);
    CHECK_EQ(s->offer, 0);
    run(&r, 6000);
    CHECK_EQ(s->offer, 1);
    CHECK_EQ(s->found_count, 1);
    CHECK_EQ(s->link, PEAK_LINK_IDLE);
    CHECK_STATUS(&r, "1 Puffco found");
    CHECK(strcmp(s->found[0].name, "Old Peaky") == 0);

    memset(&c, 0, sizeof c);
    c.kind = PEAK_CMD_PICK;
    c.pick = s->found[0];
    CHECK(peak_post(r.ps, &c));
    run(&r, 8000);
    CHECK_EQ(s->link, PEAK_LINK_ONLINE);
    CHECK_STATUS(&r, "Connected");
    CHECK(strcmp(s->name, "Old Peaky") == 0 && strcmp(s->firmware, "AR") == 0);
    CHECK_MEM(s->address, c.pick.address, 6);
    CHECK_EQ(s->have, 0x1BFFF);
    CHECK(s->battery == 73.0f && s->profile == 1 && s->dabs == 1234);
    CHECK(s->dabs_base_valid && s->dabs_base == 1234);
    for (int i = 0; i < PEAK_PROFILES; i++)
        CHECK(s->profiles[i].valid);
    CHECK(strcmp(s->profiles[3].name, "Peak") == 0);
    for (int i = 0; i < PEAK_LIGHTS; i++)
        CHECK(s->lights[i].readable);
    CHECK(s->lights[2].played == 15 && s->lights[0].tempo == 40);
    CHECK(said(&r, "Connecting") && said(&r, "Pairing") && said(&r, "Unlocking"));

    /* with nothing going on nothing is written, nothing changes, and what
     * never changes is not read again */
    change = peak_change(r.ps);
    run(&r, 120000);
    CHECK_EQ(peak_change(r.ps), change);
    CHECK_EQ(sim_peak_get_stats(d)->writes, 0);
    CHECK_EQ(sim_peak_reads(d, "/u/app/hc/2/temp"), 1);
    CHECK_EQ(sim_peak_reads(d, "/p/app/ltrn/colr"), 1);
    close_room(&r);
}

static void an_empty_offer(void)
{
    struct room r;

    open_room(&r, 3);
    start(&r);
    post(&r, PEAK_CMD_OFFER);
    run(&r, 16000);
    CHECK_EQ(r.snap.offer, 1);
    CHECK_EQ(r.snap.found_count, 0);
    CHECK_STATUS(&r, "No Bluetooth device heard");
    add_peak(&r, "Peak", SIM_PEAK_TABLE);
    post(&r, PEAK_CMD_OFFER);
    run(&r, 6000);
    CHECK_EQ(r.snap.offer, 2);
    CHECK_EQ(r.snap.found_count, 1);
    sim_periph_set_powered(sim_peak_periph(r.d[0]), false);
    post(&r, PEAK_CMD_OFFER);
    run(&r, 16000);
    CHECK_EQ(r.snap.offer, 3);
    CHECK_EQ(r.snap.found_count, 0); /* the old list is gone */
    close_room(&r);
}

/* A connect without a pick: one is taken, two are offered. */
static void a_plain_connect(void)
{
    struct room r;

    open_room(&r, 4);
    add_peak(&r, "One", SIM_PEAK_TABLE);
    add_peak(&r, "Two", SIM_PEAK_TABLE);
    start(&r);
    post(&r, PEAK_CMD_CONNECT);
    run(&r, 7000);
    CHECK_EQ(r.snap.offer, 1);
    CHECK_EQ(r.snap.found_count, 2);
    CHECK_STATUS(&r, "2 Puffcos found");
    sim_periph_set_powered(sim_peak_periph(r.d[0]), false);
    post(&r, PEAK_CMD_CONNECT);
    run(&r, 9000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK(strcmp(r.snap.name, "Two") == 0);
    CHECK_EQ(r.snap.offer, 1);
    close_room(&r);
}

/* ---- starting again -------------------------------------------------------------------- */

static void a_restart(void)
{
    struct room r;
    char path[160];
    struct stat st;
    FILE *f;

    connected_room(&r, 5, SIM_PEAK_PROGRAM);
    stop(&r);
    CHECK(!sim_periph_connected(sim_peak_periph(r.d[0]))); /* an orderly goodbye */
    file_in(&r, PEAK_STORE_FILE, path, sizeof path);
    CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);

    sim_periph_set_pairable(sim_peak_periph(r.d[0]), false);
    start(&r);
    run(&r, 2000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK_EQ(sim_periph_get_stats(sim_peak_periph(r.d[0]))->pairing_requests, 1);
    stop(&r);

    /* the file damaged: nobody is remembered, and nothing else happens */
    f = fopen(path, "r+b");
    CHECK(f != NULL);
    if (f) {
        fseek(f, 60, SEEK_SET);
        fputc('?', f);
        fclose(f);
    }
    start(&r);
    run(&r, 30000);
    CHECK_EQ(r.snap.link, PEAK_LINK_IDLE);
    CHECK_STATUS(&r, "No Puffco in use");
    CHECK_EQ(connections(&r, 0), 2);

    /* and the next pairing makes it whole again */
    sim_periph_set_pairable(sim_peak_periph(r.d[0]), true);
    post(&r, PEAK_CMD_CONNECT);
    run(&r, 9000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    stop(&r);
    start(&r);
    run(&r, 2000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    close_room(&r);
}

static void the_log(void)
{
    struct room r;
    char path[160], line[500] = "";
    bool scan = false, battery = false, counters = false;
    FILE *f;

    open_room(&r, 6);
    file_in(&r, PEAK_LOG_FILE, path, sizeof path);
    f = fopen(path, "wb"); /* three megabytes from last month */
    CHECK(f != NULL);
    if (f) {
        for (int i = 0; i < 3 * 1024; i++)
            fprintf(f, "%1023s\n", "x");
        fclose(f);
    }
    add_peak(&r, "Old Peaky", SIM_PEAK_TABLE);
    start(&r);
    post(&r, PEAK_CMD_CONNECT);
    run(&r, 9000);
    post(&r, PEAK_CMD_DISCONNECT);
    run(&r, 1000);
    f = fopen(path, "rb"); /* readable while the app runs */
    CHECK(f && fgets(line, sizeof line, f));
    CHECK(strstr(line, "FruitDabs test") != NULL);
    while (f && fgets(line, sizeof line, f)) {
        scan |= strstr(line, "company 0C03") != NULL;
        battery |= strstr(line, "/p/bat/soc: 4 bytes: 00 00 92 42") != NULL;
        counters |= strstr(line, "lorax:") && strstr(line, "sent again");
    }
    CHECK(scan && battery && counters);
    if (f)
        fclose(f);
    close_room(&r);
}

/* ---- losing it and getting it back -------------------------------------------------------- */

static void a_drop(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 7, SIM_PEAK_TABLE);

    sim_periph_disconnect(sim_peak_periph(d), 0x08);
    run(&r, 200);
    CHECK_EQ(r.snap.link, PEAK_LINK_IDLE);
    CHECK_STATUS(&r, "Connection lost");
    CHECK(strcmp(r.snap.name, "Old Peaky") == 0 && r.snap.battery == 73.0f); /* last values stay */
    run(&r, 4600);
    CHECK_EQ(connections(&r, 0), 1);
    run(&r, 1500);
    CHECK_EQ(connections(&r, 0), 2);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK_STATUS(&r, "Connected");
    run(&r, 5000);
    CHECK_EQ(r.snap.have, 0x1BFFF);
    CHECK(r.snap.lights[4].readable);
    CHECK_EQ(r.snap.dabs_base, 1234); /* the same device: the session goes on */
    close_room(&r);
}

/* The link dies and nobody says so. The next read finds out. */
static void an_unseen_drop(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 8, SIM_PEAK_TABLE);

    sim_fault_link_vanish(sim_peak_periph(d));
    run(&r, 5000 + 2500); /* a poll's pace, and a reply's patience */
    CHECK_EQ(r.snap.link, PEAK_LINK_IDLE);
    CHECK_STATUS(&r, "Connection lost");
    run(&r, 6000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    close_room(&r);
}

static void out_of_range_for_a_while(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 9, SIM_PEAK_TABLE);
    int tries;

    sim_periph_set_in_range(sim_peak_periph(d), false);
    run(&r, 60000);
    CHECK(r.snap.link != PEAK_LINK_ONLINE);
    tries = said(&r, "out of reach");
    CHECK(tries >= 2 && tries <= 4); /* every 15 s, each taking up to 18 */
    run(&r, 10 * 60000);
    CHECK(said(&r, "out of reach") > tries + 15); /* and it never gives up */
    sim_periph_set_in_range(sim_peak_periph(d), true);
    run(&r, 35000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    close_room(&r);
}

static void powering_off(void)
{
    /* plainly; the reply lost; the news of the drop lost; both lost */
    for (int how = 0; how < 4; how++) {
        struct room r;
        sim_peak *d = connected_room(&r, 10, SIM_PEAK_TABLE);

        if (how & 1)
            sim_peak_lose_replies(d, 0, 1);
        if (how & 2)
            sim_fault_drop_event(r.s, 0x05, SIM_ANY, 0, 1);
        post(&r, PEAK_CMD_POWER_OFF);
        run(&r, 6000);
        CHECK_EQ(sim_peak_get_stats(d)->offs, 1);
        CHECK_EQ(r.snap.link, PEAK_LINK_IDLE);
        CHECK_STATUS(&r, "Powered off");
        sim_periph_set_powered(sim_peak_periph(d), true);
        run(&r, 60000);
        CHECK_EQ(connections(&r, 0), 1); /* it was turned off for a reason */
        CHECK_STATUS(&r, "Powered off");
        post(&r, PEAK_CMD_RESUME);
        run(&r, 2000);
        CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
        /* and from now on a drop is a drop */
        sim_periph_disconnect(sim_peak_periph(d), 0x13);
        run(&r, 300);
        CHECK_STATUS(&r, "Connection lost");
        close_room(&r);
    }
}

/* The command itself never arrives: still on, and said so. */
static void powering_off_fails(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 11, SIM_PEAK_TABLE);

    sim_peak_lose_commands(d, 0, 1);
    post(&r, PEAK_CMD_POWER_OFF);
    run(&r, 5000);
    CHECK_EQ(sim_peak_get_stats(d)->offs, 0);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK_STATUS(&r, "Could not power it off");
    run(&r, 15000);
    sim_periph_disconnect(sim_peak_periph(d), 0x08); /* much later: not the same thing */
    run(&r, 7000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    close_room(&r);
}

static void disconnecting_and_forgetting(void)
{
    struct room r;

    connected_room(&r, 12, SIM_PEAK_TABLE);
    post(&r, PEAK_CMD_DISCONNECT);
    run(&r, 60000);
    CHECK_EQ(r.snap.link, PEAK_LINK_IDLE);
    CHECK_STATUS(&r, "Disconnected");
    CHECK_EQ(connections(&r, 0), 1);
    CHECK(!sim_periph_connected(sim_peak_periph(r.d[0])));
    post(&r, PEAK_CMD_RESUME);
    run(&r, 6000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    post(&r, PEAK_CMD_RESUME); /* online already: nothing to do */
    run(&r, 3000);
    CHECK_EQ(connections(&r, 0), 2);

    post(&r, PEAK_CMD_FORGET);
    run(&r, 60000);
    CHECK_EQ(r.snap.link, PEAK_LINK_IDLE);
    CHECK_STATUS(&r, "forgotten");
    CHECK_EQ(connections(&r, 0), 2);
    CHECK(r.snap.name[0] == 0 && r.snap.have == 0 && !r.snap.dabs_base_valid);
    CHECK(!r.snap.profiles[0].valid && !r.snap.lights[0].readable);
    post(&r, PEAK_CMD_RESUME);
    run(&r, 5000);
    CHECK_EQ(connections(&r, 0), 2);
    stop(&r);
    start(&r); /* the file knows */
    run(&r, 10000);
    CHECK_STATUS(&r, "No Puffco in use");
    CHECK_EQ(connections(&r, 0), 2);
    close_room(&r);
}

/* One of two Peak Pros asks for a timing of its own and hangs up 30 s later if it does not get it: in the middle of a
 * heat cycle, as it happened. */
static void it_keeps_its_timing(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 61, SIM_PEAK_TABLE);

    sim_periph_set_timing_request(sim_peak_periph(d), 1000, 12, 24, 0, 400);
    sim_periph_disconnect(sim_peak_periph(d), 0x08); /* from the next connection on */
    run(&r, 15000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    uint32_t links = connections(&r, 0);
    post(&r, PEAK_CMD_START);
    run(&r, 60000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK_EQ(connections(&r, 0), links);
    CHECK_EQ(said(&r, "Connection lost"), 1); /* the one above */
    CHECK_EQ(sim_peak_get_stats(d)->starts, 1);
    close_room(&r);
}

/* A device that was just paired is still in pairing mode, where it takes a
 * Start, says yes and does not heat. */
static void out_of_pairing_mode(void)
{
    for (int kind = 0; kind < 3; kind++) { /* it leaves; it was off too; it will not leave */
        struct room r;
        peak_command c;
        sim_peak *d;

        open_room(&r, 22 + (uint32_t)kind);
        d = add_peak(&r, "Peak", SIM_PEAK_TABLE);
        sim_peak_rest_state(d, kind == 1 ? PEAK_STATE_OFF : PEAK_STATE_PAIRING);
        sim_peak_ignore_idle(d, kind == 2);
        start(&r);
        post(&r, PEAK_CMD_OFFER);
        run(&r, 7000);
        memset(&c, 0, sizeof c);
        c.kind = PEAK_CMD_PICK;
        c.pick = r.snap.found[0];
        CHECK(peak_post(r.ps, &c));
        run(&r, 8000);
        CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
        CHECK_EQ(r.snap.state, kind == 2 ? PEAK_STATE_PAIRING : PEAK_STATE_IDLE);
        CHECK_EQ(sim_peak_get_stats(d)->starts, 0); /* nothing heats by itself */

        /* put back into it with its button, then Start */
        sim_peak_rest_state(d, PEAK_STATE_PAIRING);
        post(&r, PEAK_CMD_START);
        run(&r, kind == 2 ? 3500 : 800);
        CHECK_EQ(sim_peak_get_stats(d)->starts, 1);
        CHECK_STATUS(&r, kind == 2 ? "Starting" : "Heating up");
        run(&r, 5000);
        CHECK_EQ(r.snap.start_failed, kind == 2);
        CHECK_EQ(sim_peak_get_stats(d)->starts, 1); /* never sent again by itself */
        if (kind == 2) {
            CHECK_STATUS(&r, "Still in pairing mode");
            CHECK_EQ(said(&r, "Heating up"), 0);
        }
        close_room(&r);
    }
}

static void it_forgot_us(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 13, SIM_PEAK_TABLE);

    sim_periph_forget_bonds(sim_peak_periph(d));
    sim_periph_set_pairable(sim_peak_periph(d), false);
    sim_periph_disconnect(sim_peak_periph(d), 0x13);
    run(&r, 60000);
    CHECK_EQ(r.snap.link, PEAK_LINK_IDLE);
    CHECK_STATUS(&r, "Needs pairing");
    CHECK(r.snap.pair_failed);
    CHECK_EQ(connections(&r, 0), 2); /* the user has something to do first */
    sim_periph_set_pairable(sim_peak_periph(d), true);
    post(&r, PEAK_CMD_RESUME);
    run(&r, 5000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK(!r.snap.pair_failed);
    close_room(&r);
}

/* Picked from the list without being put in pairing mode first. */
static void a_new_one_not_in_pairing_mode(void)
{
    struct room r;
    peak_command c;
    sim_peak *d;

    open_room(&r, 21);
    d = add_peak(&r, "Peak", SIM_PEAK_TABLE);
    sim_periph_set_pairable(sim_peak_periph(d), false);
    start(&r);
    for (int i = 0; i < 2; i++) {
        post(&r, PEAK_CMD_OFFER);
        run(&r, 7000);
        CHECK(!r.snap.pair_failed); /* the new try begins clean */
        CHECK_EQ(r.snap.found_count, 1);
        memset(&c, 0, sizeof c);
        c.kind = PEAK_CMD_PICK;
        c.pick = r.snap.found[0];
        CHECK(peak_post(r.ps, &c));
        if (i == 1)
            sim_periph_set_pairable(sim_peak_periph(d), true);
        run(&r, 30000);
        CHECK_EQ(r.snap.link, i ? PEAK_LINK_ONLINE : PEAK_LINK_IDLE);
        CHECK_EQ(r.snap.pair_failed, i == 0);
    }
    close_room(&r);
}

static void refused_unlock(void)
{
    struct room r;

    open_room(&r, 14);
    sim_peak_refuse_unlock(add_peak(&r, "Peak", SIM_PEAK_TABLE), true);
    start(&r);
    post(&r, PEAK_CMD_CONNECT);
    run(&r, 60000);
    CHECK_STATUS(&r, "refused the unlock");
    CHECK_EQ(connections(&r, 0), 1);
    close_room(&r);
}

static void paired_but_not_bonded(void)
{
    struct room r;

    open_room(&r, 15);
    sim_periph_set_key_mode(sim_peak_periph(add_peak(&r, "Peak", SIM_PEAK_TABLE)),
                            SIM_KEYS_NOT_OFFERED);
    start(&r);
    post(&r, PEAK_CMD_CONNECT);
    run(&r, 8000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK_STATUS(&r, "not paired for good");
    close_room(&r);
}

/* ---- the controller ------------------------------------------------------------------------------ */

static void the_chip_is_busy_at_first(void)
{
    struct room r;

    connected_room(&r, 16, SIM_PEAK_TABLE);
    stop(&r);
    sim_fault_open_failures(r.s, 3);
    start(&r);
    run(&r, 5000);
    CHECK_EQ(sim_get_stats(r.s)->open_refusals, 3);
    CHECK_STATUS(&r, "Trying again in 2 s");
    run(&r, 3000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    close_room(&r);
}

static bool link_file(const struct room *r, unsigned *handle, long long *boot)
{
    char path[160];
    FILE *f;
    bool ok;

    file_in(r, PEAK_LINK_FILE, path, sizeof path);
    f = fopen(path, "rb");
    if (!f)
        return false;
    ok = fscanf(f, "%u %lld", handle, boot) == 2;
    fclose(f);
    return ok;
}

/* The app is killed while connected. The controller keeps the link and does
 * not mention it; the device stays silent. The handle on file is the way out,
 * unless the console was restarted since. */
static void a_run_that_was_killed(void)
{
    for (int restarted = 0; restarted < 2; restarted++) {
        struct room r;
        bt_transport tp;
        bt_host *h;
        unsigned handle = 0;
        long long boot = 0;
        char path[160];
        FILE *f;

        connected_room(&r, 18 + (uint32_t)restarted, SIM_PEAK_TABLE);
        CHECK(link_file(&r, &handle, &boot)); /* there while it is connected */
        post(&r, PEAK_CMD_DISCONNECT);
        run(&r, 1000);
        CHECK_EQ(r.snap.link, PEAK_LINK_IDLE);
        CHECK_EQ(sim_ctrl_link_count(r.s), 0);
        CHECK(!link_file(&r, &handle, &boot)); /* and gone after hanging up */
        stop(&r);

        tp = sim_transport(r.s);
        h = bt_host_new(&tp, NULL, NULL);
        CHECK_EQ(bt_open(h), BT_OK);
        CHECK_EQ(bt_connect(h, r.snap.address, 1), BT_OK);
        handle = bt_link_handle(h);
        bt_host_free(h);
        CHECK_EQ(sim_ctrl_link_count(r.s), 1);
        file_in(&r, PEAK_LINK_FILE, path, sizeof path);
        f = fopen(path, "wb");
        CHECK(f != NULL);
        fprintf(f, "%u %lld\n", handle, restarted ? boot - 4000 : boot);
        fclose(f);

        sim_ctrl_set_exists_silently(r.s, true);
        start(&r);
        run(&r, 3000);
        CHECK_EQ(r.snap.link, restarted ? PEAK_LINK_BUSY : PEAK_LINK_ONLINE);
        CHECK_EQ(sim_ctrl_link_count(r.s), 1);
        close_room(&r);
    }
}

/* A newer run starts while the old one still has the link and the chip; the
 * old one hangs up before the chip is free. Nothing is left to close then. */
static void the_earlier_run_hangs_up_in_time(void)
{
    struct room r;
    unsigned handle;
    long long boot;
    char path[160];
    uint32_t closed;
    FILE *f;

    connected_room(&r, 20, SIM_PEAK_TABLE);
    CHECK(link_file(&r, &handle, &boot));
    stop(&r);
    {
        unsigned none;
        long long no_boot;

        CHECK(!link_file(&r, &none, &no_boot)); /* an orderly end removes it */
    }
    file_in(&r, PEAK_LINK_FILE, path, sizeof path);
    f = fopen(path, "wb");
    CHECK(f != NULL);
    fprintf(f, "%u %lld\n", handle, boot);
    fclose(f);
    closed = sim_ctrl_command_count(r.s, 0x0406);
    sim_fault_open_failures(r.s, 1);
    start(&r);
    run(&r, 1000);
    CHECK_STATUS(&r, "Bluetooth is busy");
    unlink(path);
    run(&r, 3000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK_EQ(sim_ctrl_command_count(r.s, 0x0406), closed);
    CHECK_EQ(sim_ctrl_command_count(r.s, 0x1405), 0); /* not even asked about */
    close_room(&r);
}

static void the_chip_stays_busy(void)
{
    struct room r;

    open_room(&r, 17);
    add_peak(&r, "Peak", SIM_PEAK_TABLE);
    sim_fault_open_failures(r.s, -1);
    start(&r);
    post(&r, PEAK_CMD_OFFER);
    run(&r, 29000);
    CHECK_EQ(sim_get_stats(r.s)->open_refusals, 15);
    CHECK_EQ(r.snap.offer, 0); /* the list page goes on waiting */
    run(&r, 2000);
    CHECK_EQ(sim_get_stats(r.s)->open_refusals, 16);
    CHECK_EQ(r.snap.offer, 1);
    CHECK_EQ(r.snap.found_count, 0);
    CHECK_STATUS(&r, "could not be opened");
    run(&r, 120000);
    CHECK_EQ(sim_get_stats(r.s)->open_refusals, 16); /* settled */

    /* the user asks again: a new count, and this time it works out */
    post(&r, PEAK_CMD_OFFER);
    run(&r, 11000);
    CHECK_EQ(sim_get_stats(r.s)->open_refusals, 22);
    sim_fault_open_failures(r.s, 0);
    run(&r, 11000);
    CHECK_EQ(r.snap.offer, 2);
    CHECK_EQ(r.snap.found_count, 1);

    /* the list is left while the chip is being waited for */
    stop(&r);
    sim_fault_open_failures(r.s, -1);
    start(&r);
    post(&r, PEAK_CMD_OFFER);
    run(&r, 1000);
    post(&r, PEAK_CMD_RESUME);
    run(&r, 1000);
    CHECK_EQ(r.snap.offer, 1);
    CHECK_EQ(r.snap.found_count, 0);
    sim_fault_open_failures(r.s, 0);
    run(&r, 30000);
    CHECK_EQ(r.snap.offer, 1);
    close_room(&r);
}

static void the_chip_is_taken_away(void)
{
    struct room r;

    connected_room(&r, 18, SIM_PEAK_TABLE);
    sim_fault_take_away(r.s);
    run(&r, 5500);
    CHECK_EQ(r.snap.link, PEAK_LINK_IDLE);
    CHECK_STATUS(&r, "Connection lost");
    run(&r, 8000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK_EQ(sim_get_stats(r.s)->opens, 2);
    CHECK_EQ(said(&r, "Bluetooth was lost"), 1);
    CHECK_EQ(r.snap.have, 0x1BFFF);

    /* while nothing is connected: found out by the scan, and put right */
    post(&r, PEAK_CMD_DISCONNECT);
    run(&r, 1000);
    sim_fault_take_away(r.s);
    post(&r, PEAK_CMD_OFFER);
    run(&r, 12000);
    CHECK_EQ(r.snap.offer, 1 + 1); /* one answer to one question */
    CHECK_EQ(r.snap.found_count, 1);
    CHECK_EQ(sim_get_stats(r.s)->opens, 3);
    close_room(&r);
}

/* ---- the chip among other apps -------------------------------------------------------------------- */

static void another_app_has_the_chip(void)
{
    struct room r;
    uint32_t opens;

    connected_room(&r, 70, SIM_PEAK_TABLE);
    CHECK(!other_app(&r, "Other App")); /* ours while connected */
    stop(&r);
    opens = sim_get_stats(r.s)->opens;
    CHECK(other_app(&r, "Other App"));
    start(&r);
    run(&r, 10 * 60000);
    CHECK_EQ(r.snap.link, PEAK_LINK_IDLE);
    CHECK_STATUS(&r, "Bluetooth is in use by Other App.");
    CHECK(strcmp(r.snap.in_use_by, "Other App") == 0);
    CHECK_EQ(sim_get_stats(r.s)->opens, opens); /* not touched */
    CHECK_EQ(said(&r, "in use by"), 1);         /* and said once */
    other_app(&r, NULL);
    run(&r, 6000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK_EQ(r.snap.in_use_by[0], 0);
    CHECK_STATUS(&r, "Connected");
    close_room(&r);
}

static void a_scan_waits_for_the_chip(void)
{
    struct room r;

    open_room(&r, 71);
    add_peak(&r, "Peak", SIM_PEAK_TABLE);
    other_app(&r, "Other App");
    start(&r);
    post(&r, PEAK_CMD_OFFER);
    run(&r, 90000);
    CHECK_EQ(r.snap.offer, 0); /* the list goes on waiting */
    CHECK(strcmp(r.snap.in_use_by, "Other App") == 0);
    other_app(&r, "Second"); /* from one to the next */
    run(&r, 3000);
    CHECK(strcmp(r.snap.in_use_by, "Second") == 0);
    other_app(&r, NULL);
    run(&r, 9000);
    CHECK_EQ(r.snap.offer, 1);
    CHECK_EQ(r.snap.found_count, 1);
    CHECK_EQ(r.snap.in_use_by[0], 0);

    /* the list is left while it waits */
    post(&r, PEAK_CMD_DISCONNECT);
    run(&r, 1000);
    other_app(&r, "Other App");
    post(&r, PEAK_CMD_OFFER);
    run(&r, 5000);
    CHECK_EQ(r.snap.offer, 1);
    post(&r, PEAK_CMD_RESUME);
    run(&r, 1000);
    CHECK_EQ(r.snap.offer, 2);
    CHECK_EQ(r.snap.found_count, 0);
    CHECK_EQ(r.snap.in_use_by[0], 0);
    CHECK_STATUS(&r, "No Puffco in use");
    other_app(&r, NULL);
    run(&r, 30000);
    CHECK(!r.ours); /* nothing more to want it for */
    close_room(&r);
}

static void the_chip_is_given_back(void)
{
    struct room r;

    connected_room(&r, 72, SIM_PEAK_TABLE);
    run(&r, 60000);
    CHECK_EQ(r.takes, 1); /* the scan and the connection were one use */
    CHECK_EQ(r.gives, 0);
    post(&r, PEAK_CMD_DISCONNECT);
    run(&r, 1000);
    CHECK_EQ(r.gives, 1);
    CHECK_STATUS(&r, "Disconnected");
    CHECK_EQ(sim_ctrl_link_count(r.s), 0); /* hung up first */
    CHECK(other_app(&r, "Other App"));
    post(&r, PEAK_CMD_CONNECT);
    run(&r, 3000);
    CHECK_STATUS(&r, "in use by Other App");
    post(&r, PEAK_CMD_DISCONNECT); /* no more waiting */
    run(&r, 1000);
    CHECK_STATUS(&r, "Disconnected");
    CHECK_EQ(r.snap.in_use_by[0], 0);
    other_app(&r, NULL);
    run(&r, 60000);
    CHECK_EQ(r.takes, 1);
    post(&r, PEAK_CMD_CONNECT);
    run(&r, 6000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    post(&r, PEAK_CMD_POWER_OFF);
    run(&r, 6000);
    CHECK_STATUS(&r, "Powered off");
    CHECK(!r.ours);
    close_room(&r);
}

/* A Puffco out of reach keeps nobody else from the chip, and one that only
 * dropped keeps it. */
static void a_turn_between_two_tries(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 73, SIM_PEAK_TABLE);
    bool got = false;

    sim_periph_disconnect(sim_peak_periph(d), 0x08);
    run(&r, 2000);
    CHECK_STATUS(&r, "Connection lost");
    CHECK(!other_app(&r, "Other App"));
    run(&r, 8000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK_EQ(r.takes, 1);

    sim_periph_set_in_range(sim_peak_periph(d), false);
    for (int i = 0; i < 120 && !got; i++) {
        run(&r, 1000);
        got = other_app(&r, "Other App");
    }
    CHECK(got);
    CHECK_STATUS(&r, "out of reach");
    run(&r, 60000);
    CHECK_STATUS(&r, "in use by Other App");
    sim_periph_set_in_range(sim_peak_periph(d), true);
    other_app(&r, NULL);
    run(&r, 8000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    close_room(&r);
}

/* The chip is kept for somebody choosing from the list, but not for ever. */
static void a_list_left_open(void)
{
    struct room r;
    peak_command c;

    open_room(&r, 74);
    add_peak(&r, "Peak", SIM_PEAK_TABLE);
    start(&r);
    post(&r, PEAK_CMD_OFFER);
    run(&r, 7000);
    CHECK_EQ(r.snap.found_count, 1);
    CHECK(!other_app(&r, "Other App"));
    run(&r, 60000);
    CHECK(!r.ours);
    memset(&c, 0, sizeof c);
    c.kind = PEAK_CMD_PICK;
    c.pick = r.snap.found[0];
    CHECK(peak_post(r.ps, &c));
    run(&r, 8000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK_EQ(r.takes, 2);
    close_room(&r);
}

/* The controller goes away while connected, and the user has had enough: the
 * link that may be up still is closed at the next use. */
static void given_back_after_it_went_away(void)
{
    struct room r;

    connected_room(&r, 75, SIM_PEAK_TABLE);
    sim_fault_take_away(r.s);
    run(&r, 5500);
    CHECK_STATUS(&r, "Connection lost");
    post(&r, PEAK_CMD_DISCONNECT);
    run(&r, 1000);
    CHECK(!r.ours);
    post(&r, PEAK_CMD_RESUME);
    run(&r, 8000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK_EQ(sim_ctrl_link_count(r.s), 1);
    close_room(&r);
}

/* No answer about the chip: it is used as it was before there were claims. */
static void nobody_can_say(void)
{
    struct room r;

    open_room(&r, 76);
    r.nobody_knows = true;
    add_peak(&r, "Peak", SIM_PEAK_TABLE);
    start(&r);
    post(&r, PEAK_CMD_CONNECT);
    run(&r, 12000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK_EQ(r.snap.in_use_by[0], 0);
    post(&r, PEAK_CMD_DISCONNECT);
    run(&r, 60000);
    CHECK_EQ(r.gives, 0);
    close_room(&r);
}

static void odd_names(void)
{
    static const char *const name[][2] = {
        {"", "another app"},
        {"A\tB~C", "A B C"},
        {"An app with a name much longer than fits", "An app with a name much longer"},
    };

    for (size_t i = 0; i < sizeof name / sizeof name[0]; i++) {
        struct room r;
        char text[80];

        open_room(&r, 77);
        other_app(&r, name[i][0]);
        start(&r);
        post(&r, PEAK_CMD_OFFER);
        run(&r, 3000);
        CHECK(strcmp(r.snap.in_use_by, name[i][1]) == 0);
        snprintf(text, sizeof text, "Bluetooth is in use by %s.", name[i][1]);
        CHECK(strcmp(r.snap.status, text) == 0);
        close_room(&r);
    }
}

/* ---- polling -------------------------------------------------------------------------------------- */

static void the_pace(void)
{
    static const char state[] = "/p/app/stat/id", battery[] = "/p/bat/soc";
    struct room r;
    sim_peak *d = connected_room(&r, 19, SIM_PEAK_TABLE);
    uint32_t a, b;

    CHECK(!peak_on_screen(r.ps));
    a = sim_peak_reads(d, state);
    b = sim_peak_reads(d, battery);
    run(&r, 120000);
    a = sim_peak_reads(d, state) - a;
    b = sim_peak_reads(d, battery) - b;
    CHECK(a >= 22 && a <= 25); /* every 5 s */
    CHECK(b >= 3 && b <= 4);   /* every 30 s */

    peak_set_on_screen(r.ps, true);
    run(&r, 1000);
    a = sim_peak_reads(d, state);
    b = sim_peak_reads(d, battery);
    run(&r, 60000);
    a = sim_peak_reads(d, state) - a;
    b = sim_peak_reads(d, battery) - b;
    CHECK(a >= 52 && a <= 61); /* every second */
    CHECK(b >= 5 && b <= 7);   /* every 10 s */

    /* put away, but heating up: every second all the same */
    peak_set_on_screen(r.ps, false);
    sim_peak_set_preheat(d, 30000);
    post(&r, PEAK_CMD_START);
    run(&r, 1000);
    a = sim_peak_reads(d, state);
    run(&r, 20000);
    a = sim_peak_reads(d, state) - a;
    CHECK(a >= 17 && a <= 21);
    run(&r, 12000); /* at temperature: back to every 5 s */
    CHECK_EQ(r.snap.state, PEAK_STATE_ACTIVE);
    a = sim_peak_reads(d, state);
    run(&r, 20000);
    a = sim_peak_reads(d, state) - a;
    CHECK(a >= 3 && a <= 5);
    CHECK_EQ(sim_peak_get_stats(d)->writes, 1); /* the start */
    close_room(&r);
}

static void a_cycle(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 20, SIM_PEAK_TABLE);
    double began, hot;

    began = host_clock(&r);
    post(&r, PEAK_CMD_START);
    run(&r, 300);
    CHECK_STATUS(&r, "Heating up");
    CHECK_EQ(r.snap.state, PEAK_STATE_PREHEAT); /* seen at once, not in 5 s */
    CHECK(r.snap.cycle_start == 0.0);
    run(&r, 2000);
    CHECK(r.snap.heater > 60.0f && r.snap.target > 200.0f);
    CHECK_EQ(r.snap.ready, 0);
    run(&r, 5000);
    CHECK_EQ(r.snap.state, PEAK_STATE_ACTIVE);
    CHECK_EQ(r.snap.ready, 1);
    hot = began + 6.0;
    CHECK(r.snap.cycle_start >= hot - 0.1 && r.snap.cycle_start <= hot + 1.3);
    CHECK(r.snap.cycle_length == 50.0f);
    post(&r, PEAK_CMD_BOOST);
    run(&r, 300);
    CHECK_STATUS(&r, "Boosted");
    CHECK_EQ(sim_peak_get_stats(d)->boosts, 0); /* added the way the profile says, not with the button's boost */
    CHECK_EQ(sim_peak_writes(d, "/p/app/tmpo"), 1);
    CHECK_EQ(sim_peak_writes(d, "/p/app/timo"), 1);
    run(&r, 2000);
    CHECK(r.snap.cycle_told && fabsf(r.snap.cycle_length - 65.0f) < 0.1f);
    run(&r, 53000); /* longer than without the boost */
    CHECK_EQ(r.snap.state, PEAK_STATE_ACTIVE);
    CHECK_EQ(r.snap.ready, 1);
    run(&r, 30000);
    CHECK_EQ(r.snap.state, PEAK_STATE_IDLE);
    CHECK(r.snap.cycle_start == 0.0 && r.snap.cycle_length == 0.0f);
    CHECK_EQ(r.snap.dabs, 1235);
    CHECK_EQ(r.snap.dabs - r.snap.dabs_base, 1);

    post(&r, PEAK_CMD_START);
    run(&r, 2000);
    post(&r, PEAK_CMD_STOP);
    run(&r, 300);
    CHECK_STATUS(&r, "Stopped");
    CHECK_EQ(r.snap.state, PEAK_STATE_IDLE);
    run(&r, 10000);
    CHECK_EQ(r.snap.ready, 1);
    CHECK_EQ(sim_peak_get_stats(d)->starts, 2);
    close_room(&r);
}

/* Started on the device itself, and already hot when the app finds it. */
static void hot_when_found(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 21, SIM_PEAK_TABLE);

    post(&r, PEAK_CMD_DISCONNECT);
    run(&r, 1000);
    sim_peak_set_preheat(d, 1000);
    sim_peak_start_cycle(d);
    run(&r, 3000);
    post(&r, PEAK_CMD_RESUME);
    run(&r, 3000);
    CHECK_EQ(r.snap.state, PEAK_STATE_ACTIVE);
    CHECK_EQ(r.snap.ready, 0);
    CHECK(r.snap.cycle_start > CLOCK_START);
    CHECK(r.snap.cycle_length == 50.0f); /* filled in once the duration was read */
    run(&r, 70000);
    sim_peak_start_cycle(d);
    run(&r, 8000);
    CHECK_EQ(r.snap.ready, 1); /* this one was seen to happen */
    close_room(&r);
}

static void the_battery_runs_low(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 22, SIM_PEAK_TABLE);

    sim_peak_set_float(d, "/p/bat/soc", 14.0f);
    run(&r, 31000);
    CHECK_EQ(r.snap.low_battery, 1);
    sim_peak_set_float(d, "/p/bat/soc", 9.0f);
    sim_periph_disconnect(sim_peak_periph(d), 0x08);
    run(&r, 40000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK_EQ(r.snap.low_battery, 1); /* once per discharge, dropped link or not */
    sim_peak_set_byte(d, "/p/bat/chg/stat", 0);
    run(&r, 31000);
    sim_peak_set_byte(d, "/p/bat/chg/stat", 3);
    run(&r, 31000);
    CHECK_EQ(r.snap.low_battery, 2);
    close_room(&r);
}

static void the_dab_count_goes_back(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 23, SIM_PEAK_TABLE);

    sim_peak_set_float(d, "/p/app/odom/0/nc", 1240.0f);
    run(&r, 31000);
    CHECK_EQ(r.snap.dabs - r.snap.dabs_base, 6);
    sim_peak_set_float(d, "/p/app/odom/0/nc", 100.0f);
    run(&r, 31000);
    CHECK(r.snap.dabs == 100 && r.snap.dabs_base == 100);
    close_room(&r);
}

/* ---- commands --------------------------------------------------------------------------------------- */

static void the_switches(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 24, SIM_PEAK_TABLE);

    post(&r, PEAK_CMD_STEALTH);
    run(&r, 300);
    CHECK_STATUS(&r, "Stealth mode on");
    CHECK(r.snap.stealth == 1 && sim_peak_get_byte(d, "/u/app/ui/stlm") == 1);
    post(&r, PEAK_CMD_STEALTH);
    run(&r, 300);
    CHECK_STATUS(&r, "Stealth mode off");
    CHECK(r.snap.stealth == 0 && sim_peak_get_byte(d, "/u/app/ui/stlm") == 0);

    post(&r, PEAK_CMD_LANTERN);
    run(&r, 300);
    CHECK_STATUS(&r, "Lantern on");
    CHECK(r.snap.lantern && sim_peak_get_byte(d, "/p/app/ltrn/cmd") == 1);
    sim_peak_set_byte(d, "/p/app/ltrn/cmd", 0); /* switched off on the device */
    run(&r, 31000);
    CHECK(!r.snap.lantern);

    CHECK_MEM(r.snap.brightness, "\x99\x99\x99\x99", 4);
    post(&r, PEAK_CMD_BRIGHTER);
    run(&r, 300);
    CHECK_MEM(r.snap.brightness, "\xCC\xCC\xCC\xCC", 4); /* 153 + 51 */
    post(&r, PEAK_CMD_BRIGHTER);
    post(&r, PEAK_CMD_BRIGHTER);
    run(&r, 600);
    CHECK_MEM(r.snap.brightness, "\xFF\xFF\xFF\xFF", 4);
    for (int i = 0; i < 6; i++)
        post(&r, PEAK_CMD_DIMMER);
    run(&r, 1500);
    CHECK_MEM(r.snap.brightness, "\x0D\x0D\x0D\x0D", 4);
    CHECK_EQ(sim_peak_get_byte(d, "/u/app/ui/lbrt"), 13);

    {
        peak_command c = {.kind = PEAK_CMD_SELECT, .profile = 3};

        CHECK(peak_post(r.ps, &c));
        run(&r, 500);
        CHECK_STATUS(&r, "Profile 4 selected");
        CHECK_EQ(r.snap.profile, 3); /* a full poll at once */
        CHECK(strcmp(r.snap.profile_name, "Peak") == 0 && r.snap.profile_time == 40.0f);
        c.profile = 9;
        CHECK(peak_post(r.ps, &c));
        run(&r, 500);
        CHECK_STATUS(&r, "Could not select the profile");
        CHECK_EQ(sim_peak_get_byte(d, "/p/app/hcs"), 3);
    }
    close_room(&r);
}

static void a_lantern_that_cannot_be_read(void)
{
    /* the path is refused; it reads 0 whatever was written */
    for (int how = 0; how < 2; how++) {
        struct room r;
        sim_peak *d;

        open_room(&r, 25);
        d = add_peak(&r, "Peak", SIM_PEAK_TABLE);
        start(&r);
        post(&r, PEAK_CMD_CONNECT);
        run(&r, 9000);
        post(&r, PEAK_CMD_LANTERN);
        run(&r, 300);
        CHECK(r.snap.lantern);
        post(&r, PEAK_CMD_LANTERN);
        run(&r, 300);
        CHECK(!r.snap.lantern);
        if (how == 0)
            sim_peak_fail(d, "/p/app/ltrn/cmd", 2);
        run(&r, 31000);
        sim_peak_fail(d, "/p/app/ltrn/cmd", 0);
        post(&r, PEAK_CMD_LANTERN);
        run(&r, 300);
        CHECK(r.snap.lantern);
        if (how == 0) {
            sim_peak_set_byte(d, "/p/app/ltrn/cmd", 0);
            run(&r, 61000);
            CHECK(r.snap.lantern); /* not asked any more: our own flag stands */
        }
        close_room(&r);
    }
}

static void commands_that_fail(void)
{
    static const struct {
        peak_command_kind kind;
        const char *path, *says;
    } cases[] = {
        {PEAK_CMD_START, "/p/app/mc", "Could not start the heat cycle"},
        {PEAK_CMD_LANTERN_TIME, "/p/app/stat/id", ""}, /* nothing to do: it is off */
        {PEAK_CMD_CHARGE_LIMIT, "/u/bat/msoc", "Could not set the charge limit"},
        {PEAK_CMD_READY_MODE, "/u/app/rdym/hc", "Could not set Ready Mode"},
        {PEAK_CMD_STOP, "/p/app/mc", "Could not stop the heat cycle"},
        {PEAK_CMD_POWER_OFF, "/p/app/mc", "Could not power it off"},
        {PEAK_CMD_SELECT, "/p/app/hcs", "Could not select the profile"},
        {PEAK_CMD_STEALTH, "/u/app/ui/stlm", "Could not change stealth mode"},
        {PEAK_CMD_BRIGHTER, "/u/app/ui/lbrt", "Could not change the brightness"},
        {PEAK_CMD_LANTERN, "/p/app/ltrn/cmd", "Could not switch the lantern"},
        {PEAK_CMD_LANTERN_LIGHT, "/u/app/led/ca/5", "Lantern color not saved"},
        {PEAK_CMD_LANTERN_TEMPO, "/p/app/ltrn/colr", "Lantern tempo not saved"},
    };
    struct room r;
    sim_peak *d = connected_room(&r, 26, SIM_PEAK_TABLE);

    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        sim_peak_fail(d, cases[i].path, 3);
        post(&r, cases[i].kind);
        run(&r, 1000);
        CHECK_STATUS(&r, cases[i].says);
        CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
        sim_peak_fail(d, cases[i].path, 0);
    }
    CHECK_EQ(sim_peak_get_stats(d)->writes, 0);
    CHECK(!r.snap.lantern && r.snap.stealth == 0);
    close_room(&r);
}

/* A start whose reply is lost has happened or not: the state tells. Neither
 * it nor a boost is ever sent again. */
static void a_new_name(void)
{
    static const char want[] = "Peaky \xF0\x9F\x8C\x8B";
    struct room r;
    sim_peak *d = connected_room(&r, 31, SIM_PEAK_TABLE);
    peak_command c;

    memset(&c, 0, sizeof c);
    c.kind = PEAK_CMD_RENAME;
    strcpy(c.name, want);
    CHECK(peak_post(r.ps, &c));
    run(&r, 800);
    CHECK_STATUS(&r, "Renamed");
    CHECK(strcmp(r.snap.name, want) == 0); /* read back from the device, shorter than the old one */

    /* at most 29 bytes, and never half a character: 28 of them and then a two-byte one */
    strcpy(c.name, "1234567890123456789012345678\xC3\xA9");
    CHECK(peak_post(r.ps, &c));
    run(&r, 800);
    CHECK(strcmp(r.snap.name, "1234567890123456789012345678") == 0);

    c.name[0] = 0; /* it keeps a name */
    CHECK(peak_post(r.ps, &c));
    run(&r, 800);
    CHECK_STATUS(&r, "Could not rename");
    CHECK_EQ(strlen(r.snap.name), 28);

    sim_peak_start_cycle(d);
    strcpy(c.name, "Hot");
    CHECK(peak_post(r.ps, &c));
    run(&r, 800);
    CHECK_STATUS(&r, "Not renamed");
    CHECK_EQ(strlen(r.snap.name), 28);
    CHECK_EQ(sim_peak_writes(d, "/u/sys/name"), 2);
    close_room(&r);
}

static void never_twice(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 27, SIM_PEAK_TABLE);
    const sim_peak_stats *st = sim_peak_get_stats(d);

    sim_peak_lose_replies(d, 1, 1); /* not the state's, asked first */
    post(&r, PEAK_CMD_START);
    run(&r, 2500);
    CHECK_EQ(st->starts, 1);
    CHECK_STATUS(&r, "Heating up");
    run(&r, 6000);
    sim_peak_lose_replies(d, 3, 1); /* asked first: the state, the heat, the target */
    post(&r, PEAK_CMD_BOOST);
    run(&r, 2500);
    CHECK_STATUS(&r, "Could not boost");
    CHECK_EQ(sim_peak_writes(d, "/p/app/tmpo"), 1);
    CHECK_EQ(sim_peak_writes(d, "/p/app/timo"), 0);
    CHECK_EQ(st->boosts, 0);
    post(&r, PEAK_CMD_STOP);
    run(&r, 500);

    sim_peak_lose_commands(d, 1, 1);
    post(&r, PEAK_CMD_START);
    run(&r, 20000);
    CHECK_EQ(st->starts, 1);
    CHECK_EQ(st->mode_commands, 2);
    CHECK_EQ(said(&r, "Could not start"), 1);
    close_room(&r);
}

static void commands_while_offline(void)
{
    static const peak_command_kind device[] = {
        PEAK_CMD_START, PEAK_CMD_BOOST, PEAK_CMD_STOP, PEAK_CMD_SELECT, PEAK_CMD_STEALTH,
        PEAK_CMD_LANTERN, PEAK_CMD_POWER_OFF, PEAK_CMD_LANTERN_LIGHT, PEAK_CMD_LANTERN_TEMPO,
        PEAK_CMD_ADD_HEAT, PEAK_CMD_ADD_TIME, PEAK_CMD_EXTRA_BRIGHT,
    };
    struct room r;
    sim_peak *d = connected_room(&r, 28, SIM_PEAK_TABLE);

    /* posted during the reconnect, and for the connection that has just gone */
    sim_periph_disconnect(sim_peak_periph(d), 0x08);
    for (size_t i = 0; i < sizeof device / sizeof device[0]; i++)
        post(&r, device[i]);
    run(&r, 5100);
    CHECK_EQ(r.snap.link, PEAK_LINK_BUSY);
    for (size_t i = 0; i < sizeof device / sizeof device[0]; i++)
        post(&r, device[i]);
    post(&r, PEAK_CMD_SAVE);
    run(&r, 10000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK_EQ(peak_waiting(r.ps), 0);
    CHECK_EQ(sim_peak_get_stats(d)->writes, 0);
    CHECK_EQ(sim_peak_get_stats(d)->starts, 0);
    CHECK(r.snap.save == 1 && !r.snap.save_ok); /* a save always gets an answer */
    close_room(&r);
}

static void a_full_queue(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 29, SIM_PEAK_TABLE);

    for (int i = 0; i < PEAK_QUEUE_MAX; i++)
        CHECK(peak_post_kind(r.ps, PEAK_CMD_STEALTH));
    CHECK(!peak_post_kind(r.ps, PEAK_CMD_START));
    CHECK_EQ(peak_waiting(r.ps), PEAK_QUEUE_MAX);
    run(&r, 5000);
    CHECK_EQ(peak_waiting(r.ps), 0);
    CHECK_EQ(sim_peak_writes(d, "/u/app/ui/stlm"), PEAK_QUEUE_MAX);
    CHECK_EQ(sim_peak_get_stats(d)->starts, 0);
    CHECK(!peak_post_kind(r.ps, PEAK_CMD_NONE));
    CHECK(!peak_post_kind(r.ps, (peak_command_kind)99));
    close_room(&r);
}

/* ---- saving ------------------------------------------------------------------------------------------------ */

static peak_command a_save(int profile, unsigned parts)
{
    peak_command c;

    memset(&c, 0, sizeof c);
    c.kind = PEAK_CMD_SAVE;
    c.profile = (uint8_t)profile;
    c.parts = (uint8_t)parts;
    strcpy(c.name, "Velvet");
    c.temp = 240.0f;
    c.time = 35.0f;
    c.colour = (peak_rgb){0, 200, 255};
    c.mood = PEAK_MOOD_BREATHE;
    c.tempo = 72;
    return c;
}

static void a_whole_save(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 30, SIM_PEAK_TABLE);
    peak_command c = a_save(1, 31);
    const peak_light *l = &r.snap.lights[1];

    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK(r.snap.save == 1 && r.snap.save_ok);
    CHECK_STATUS(&r, "Profile 2 saved");
    CHECK(strcmp(r.snap.profiles[1].name, "Velvet") == 0);
    CHECK(r.snap.profiles[1].temp == 240.0f && r.snap.profiles[1].time == 35.0f);
    CHECK_EQ(peak_light_mood(l), PEAK_MOOD_BREATHE);
    CHECK(peak_rgb_same(l->colour, c.colour));
    CHECK_EQ(l->tempo, 72);
    /* it was the one in use, so the device was made to take it again */
    CHECK_EQ(sim_peak_writes(d, "/p/app/hcs"), 1);
    CHECK(strcmp(r.snap.profile_name, "Velvet") == 0 && r.snap.profile_temp == 240.0f);
    CHECK_EQ(sim_peak_get_stats(d)->profile_writes, 3);

    /* one that is not in use: exactly what was asked for, and no selection */
    c = a_save(2, PEAK_SAVE_TIME);
    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK(r.snap.save == 2 && r.snap.save_ok);
    CHECK_EQ(sim_peak_get_stats(d)->profile_writes, 4);
    CHECK(strcmp(r.snap.profiles[2].name, "High") == 0 && r.snap.profiles[2].time == 35.0f);
    CHECK_EQ(sim_peak_writes(d, "/p/app/hcs"), 1);
    CHECK_EQ(r.snap.lights[2].played, 15);

    /* its light plays 15 colours: the run is made to that measure */
    c = a_save(2, PEAK_SAVE_LIGHT);
    c.mood = PEAK_MOOD_EMBER;
    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK(r.snap.save == 3 && r.snap.save_ok);
    CHECK_EQ(r.snap.lights[2].played, 15);
    CHECK_EQ(peak_light_mood(&r.snap.lights[2]), PEAK_MOOD_EMBER);
    /* and one plain colour */
    c.mood = PEAK_MOOD_OFF;
    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK(r.snap.lights[2].steady && peak_rgb_same(r.snap.lights[2].colour, c.colour));
    close_room(&r);
}

static void saves_that_fail(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 31, SIM_PEAK_TABLE);
    const sim_peak_stats *st = sim_peak_get_stats(d);
    peak_command c = a_save(0, 31);

    /* it stops at the first thing that goes wrong, and shows what is there */
    sim_peak_fail(d, "/u/app/hc/0/time", 3);
    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK(r.snap.save == 1 && !r.snap.save_ok);
    CHECK_STATUS(&r, "Profile 1 not saved");
    CHECK_EQ(st->profile_writes, 2);
    CHECK_EQ(st->light_writes, 0);
    sim_peak_fail(d, "/u/app/hc/0/time", 0);

    c = a_save(PEAK_PROFILES, PEAK_SAVE_NAME);
    CHECK(peak_post(r.ps, &c));
    run(&r, 1000);
    CHECK(r.snap.save == 2 && !r.snap.save_ok);
    c = a_save(1, PEAK_SAVE_LIGHT);
    c.mood = PEAK_MOOD_CUSTOM; /* never generated */
    CHECK(peak_post(r.ps, &c));
    run(&r, 1000);
    CHECK(r.snap.save == 3 && !r.snap.save_ok);
    c = a_save(1, PEAK_SAVE_TEMP);
    c.temp = NAN;
    CHECK(peak_post(r.ps, &c));
    run(&r, 1000);
    CHECK(r.snap.save == 4 && !r.snap.save_ok);
    CHECK_EQ(st->profile_writes, 2);

    /* the link goes in the middle */
    c = a_save(1, 31);
    CHECK(peak_post(r.ps, &c));
    sim_fault_link_vanish(sim_peak_periph(d));
    run(&r, 5000);
    CHECK(r.snap.save == 5 && !r.snap.save_ok);
    CHECK_EQ(r.snap.link, PEAK_LINK_IDLE);
    run(&r, 10000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);

    /* it answers nothing: still an answer within the pages' 20 s */
    sim_peak_set_silent(d, true);
    run(&r, 25000);
    CHECK(peak_post(r.ps, &c));
    run(&r, 20000);
    CHECK_EQ(r.snap.save, 6);
    CHECK(!r.snap.save_ok);
    close_room(&r);
}

/* What a boost adds: read with each profile, written with a save, and simply absent on a device without it. */
static void boost_settings(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 33, SIM_PEAK_TABLE);
    const peak_profile *p = r.snap.profiles;
    peak_command c = a_save(1, PEAK_SAVE_BOOST);

    run(&r, 4000);
    for (int i = 0; i < PEAK_PROFILES; i++)
        CHECK(p[i].has_boost && !p[i].no_boost && fabsf(p[i].boost_temp - 5.5556f) < 0.01f && p[i].boost_time == 15.0f);
    c.boost_temp = 10.0f;
    c.boost_time = 25.0f;
    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK(r.snap.save == 1 && r.snap.save_ok);
    CHECK(p[1].has_boost && p[1].boost_temp == 10.0f && p[1].boost_time == 25.0f);
    CHECK(p[2].boost_time == 15.0f);
    CHECK(strcmp(p[1].name, "Medium") == 0 && p[1].time == 50.0f); /* the rest stays */
    CHECK_EQ(sim_peak_writes(d, "/p/app/hcs"), 1); /* the profile in use is taken again */
    /* brought into what the device accepts */
    c.boost_temp = 90.0f;
    c.boost_time = 0.0f;
    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK(r.snap.save_ok && p[1].boost_temp == PEAK_BOOST_TEMP_MAX_C && p[1].boost_time == PEAK_BOOST_TIME_MIN_S);
    c.boost_time = NAN;
    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK(r.snap.save == 3 && !r.snap.save_ok);
    /* another save leaves them alone, and what is known of them */
    c = a_save(1, PEAK_SAVE_NAME);
    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK(r.snap.save_ok && p[1].has_boost && p[1].boost_temp == PEAK_BOOST_TEMP_MAX_C);
    close_room(&r);
}

static void no_boost_settings(void)
{
    struct room r;
    sim_peak *d;
    char path[40];
    peak_command c = a_save(0, PEAK_SAVE_BOOST);

    open_room(&r, 34);
    d = add_peak(&r, "Peak", SIM_PEAK_TABLE);
    for (int i = 0; i < PEAK_PROFILES; i++) {
        snprintf(path, sizeof path, "/u/app/hc/%d/btmp", i);
        sim_peak_remove(d, path);
        snprintf(path, sizeof path, "/u/app/hc/%d/btim", i);
        sim_peak_remove(d, path);
    }
    start(&r);
    post(&r, PEAK_CMD_CONNECT);
    run(&r, 14000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    for (int i = 0; i < PEAK_PROFILES; i++)
        CHECK(r.snap.profiles[i].valid && r.snap.profiles[i].no_boost && !r.snap.profiles[i].has_boost);
    CHECK(r.snap.lights[3].readable);
    c.boost_temp = 5.0f;
    c.boost_time = 20.0f;
    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK(r.snap.save == 1 && !r.snap.save_ok && r.snap.profiles[0].no_boost);
    close_room(&r);
}

/* A light's own colours put back one by one, on a light that plays as many and on one that plays fewer. */
static void a_run_put_back(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 35, SIM_PEAK_TABLE);
    const peak_light *l = r.snap.lights;
    peak_command c = a_save(0, PEAK_SAVE_RUN);
    uint32_t writes;

    c.run_count = 32;
    for (int i = 0; i < 32; i++)
        c.run[i] = (peak_rgb){(uint8_t)(8 * i), 40, (uint8_t)(255 - 8 * i)};
    CHECK_EQ(l[0].played, 32);
    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK(r.snap.save == 1 && r.snap.save_ok);
    CHECK(memcmp(l[0].run, c.run, 32 * sizeof c.run[0]) == 0);
    CHECK_EQ(peak_light_mood(&l[0]), PEAK_MOOD_CUSTOM);
    c.profile = 2;
    CHECK_EQ(l[2].played, 15);
    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK(r.snap.save == 2 && r.snap.save_ok);
    CHECK(peak_rgb_same(l[2].run[0], c.run[0]) && peak_rgb_same(l[2].run[14], c.run[29]));
    writes = sim_peak_get_stats(d)->light_writes;
    c.run_count = 0;
    CHECK(peak_post(r.ps, &c));
    c.run_count = 33;
    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK(r.snap.save == 4 && !r.snap.save_ok);
    CHECK_EQ(sim_peak_get_stats(d)->light_writes, writes);
    close_room(&r);
}

static void post_with(struct room *r, peak_command_kind kind, float v, int profile)
{
    peak_command c;

    memset(&c, 0, sizeof c);
    c.kind = kind;
    c.temp = c.time = c.percent = v;
    c.profile = (uint8_t)profile;
    CHECK(peak_post(r->ps, &c));
}

/* The countdown is the device's own, also for a cycle found half way. */
static void the_real_countdown(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 40, SIM_PEAK_TABLE);
    double left;

    sim_peak_start_cycle(d);
    run(&r, 4000);
    CHECK(!r.snap.cycle_told);
    run(&r, 12000); /* at temperature for about ten seconds */
    CHECK_EQ(r.snap.state, PEAK_STATE_ACTIVE);
    CHECK(r.snap.cycle_told && r.snap.cycle_length == 50.0f);
    left = r.snap.cycle_length - (host_clock(&r) - r.snap.cycle_start);
    CHECK(fabs(left - 40.0) < 0.8);
    post_with(&r, PEAK_CMD_ADD_TIME, 10.0f, 0);
    run(&r, 1500);
    CHECK_STATUS(&r, "Time added");
    CHECK(fabsf(r.snap.cycle_length - 60.0f) < 0.01f);
    CHECK(fabs(r.snap.cycle_length - (host_clock(&r) - r.snap.cycle_start) - (left + 10.0 - 1.5)) < 1.3);
    run(&r, 60000);
    CHECK_EQ(r.snap.state, PEAK_STATE_IDLE);
    CHECK(!r.snap.cycle_told && r.snap.cycle_length == 0.0f);
    close_room(&r);
}

/* A device that keeps its count to itself: the estimate, with what is added. */
static void an_estimated_countdown(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 41, SIM_PEAK_TABLE);

    sim_peak_remove(d, "/p/app/stat/elap");
    sim_peak_remove(d, "/p/app/stat/tott");
    sim_peak_start_cycle(d);
    run(&r, 10000);
    CHECK_EQ(r.snap.state, PEAK_STATE_ACTIVE);
    CHECK(!r.snap.cycle_told && r.snap.cycle_length == 50.0f);
    post_with(&r, PEAK_CMD_ADD_TIME, 10.0f, 0);
    run(&r, 3000);
    CHECK(r.snap.cycle_length == 60.0f);
    CHECK_EQ(said(&r, "does not tell how far"), 1); /* asked once, not at every look */
    close_room(&r);
}

static void heat_added(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 42, SIM_PEAK_TABLE);
    float was;

    post_with(&r, PEAK_CMD_ADD_HEAT, 5.0f, 0);
    run(&r, 800);
    CHECK_STATUS(&r, "Not heating");
    sim_peak_start_cycle(d);
    run(&r, 1000);
    post_with(&r, PEAK_CMD_ADD_TIME, 10.0f, 0);
    run(&r, 800);
    CHECK_STATUS(&r, "Not at temperature yet");
    post_with(&r, PEAK_CMD_BOOST, 0, 0);
    run(&r, 800);
    CHECK_STATUS(&r, "Not at temperature yet");
    CHECK_EQ(sim_peak_get_stats(d)->writes, 0);
    run(&r, 7000);
    was = r.snap.target;
    post_with(&r, PEAK_CMD_ADD_HEAT, 5.0f, 0);
    post_with(&r, PEAK_CMD_ADD_HEAT, 5.0f, 0);
    run(&r, 2000);
    CHECK_STATUS(&r, "Heat added");
    CHECK(fabsf(r.snap.target - was - 10.0f) < 0.1f);
    /* never hotter than Puffco's own app would have it, however often it is pressed */
    for (int i = 0; i < 20; i++) {
        post_with(&r, PEAK_CMD_ADD_HEAT, 5.0f, 0);
        run(&r, 600);
    }
    CHECK(r.snap.target <= PEAK_HOTTEST_C + 0.1f && r.snap.target > PEAK_HOTTEST_C - 1.0f);
    CHECK_STATUS(&r, "As hot as it goes");
    close_room(&r);
}

/* No boost settings, or a device that refuses heat: its own button's boost. */
static void the_other_boost(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 43, SIM_PEAK_TABLE);

    sim_peak_fail(d, "/p/app/tmpo", 3);
    sim_peak_start_cycle(d);
    run(&r, 8000);
    post(&r, PEAK_CMD_BOOST);
    run(&r, 1500);
    CHECK_STATUS(&r, "Boosted");
    CHECK_EQ(sim_peak_get_stats(d)->boosts, 1);
    CHECK_EQ(sim_peak_writes(d, "/p/app/timo"), 0);
    close_room(&r);
}

static void settings_of_the_device(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 44, SIM_PEAK_TABLE);
    peak_snapshot *s = &r.snap;

    CHECK(peak_has(s, PEAK_HAVE_DABS_LEFT | PEAK_HAVE_CHARGE_LIMIT | PEAK_HAVE_READY_MODE));
    CHECK(fabsf(s->dabs_left - 17.4f) < 0.01f && s->charge_limit == 100.0f && s->ready_mode == -1);
    CHECK(!peak_has(s, PEAK_HAVE_TO_FULL));
    sim_peak_set_byte(d, "/p/bat/chg/stat", 0);
    run(&r, 40000);
    CHECK(peak_has(s, PEAK_HAVE_TO_FULL) && s->to_full == 2700.0f);

    post_with(&r, PEAK_CMD_CHARGE_LIMIT, 80.0f, 0);
    run(&r, 800);
    CHECK_STATUS(&r, "Charge limit: 80%");
    CHECK(s->charge_limit == 80.0f && sim_peak_get_float(d, "/u/bat/msoc") == 80.0f);
    post_with(&r, PEAK_CMD_CHARGE_LIMIT, 20.0f, 0); /* it must stay usable */
    run(&r, 800);
    CHECK(sim_peak_get_float(d, "/u/bat/msoc") == 80.0f);

    post_with(&r, PEAK_CMD_READY_MODE, 0, 2);
    run(&r, 800);
    CHECK_STATUS(&r, "Ready Mode: profile 3");
    CHECK(s->ready_mode == 2 && sim_peak_get_float(d, "/u/app/rdym/hc") == 2.0f);
    post_with(&r, PEAK_CMD_READY_MODE, 0, PEAK_READY_OFF);
    run(&r, 800);
    CHECK_STATUS(&r, "Ready Mode off");
    CHECK(s->ready_mode == -1 && sim_peak_get_float(d, "/u/app/rdym/hc") == -1.0f);

    post_with(&r, PEAK_CMD_LANTERN, 3600.0f, 0);
    run(&r, 1000);
    CHECK(s->lantern && fabsf(s->lantern_left - 3600.0f) < 5.0f);
    post_with(&r, PEAK_CMD_LANTERN_TIME, 900.0f, 0);
    run(&r, 1000);
    CHECK_STATUS(&r, "Lantern timer set");
    CHECK(fabsf(s->lantern_left - 900.0f) < 5.0f);
    run(&r, 940000);
    CHECK(!s->lantern && s->lantern_left == 0.0f); /* it went out by itself */
    CHECK_EQ(sim_peak_get_stats(d)->starts, 0);
    close_room(&r);
}

/* One that does not tell whether its lantern is on: the end of the timer does. */
static void the_lantern_goes_out(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 49, SIM_PEAK_TABLE);

    post_with(&r, PEAK_CMD_LANTERN, 900.0f, 0);
    run(&r, 1000);
    CHECK(r.snap.lantern && r.snap.lantern_left > 890.0f);
    sim_peak_fail(d, "/p/app/ltrn/cmd", 3);
    run(&r, 60000);
    CHECK(r.snap.lantern);
    post_with(&r, PEAK_CMD_LANTERN_TIME, 1800.0f, 0);
    run(&r, 1500000);
    CHECK(r.snap.lantern && r.snap.lantern_left > 0.0f);
    run(&r, 400000);
    CHECK(!r.snap.lantern && r.snap.lantern_left == 0.0f);
    CHECK_EQ(sim_peak_get_stats(d)->mode_commands, 0);
    close_room(&r);
}

/* A device that has none of it goes on as before. */
static void a_device_without_them(void)
{
    static const char *const gone[] = {"/p/app/info/drem", "/p/bat/chg/etf", "/u/bat/msoc", "/u/app/rdym/hc",
                                       "/p/app/ltrn/time", "/p/app/ltrn/remt"};
    struct room r;
    sim_peak *d;

    open_room(&r, 45);
    d = add_peak(&r, "Peak", SIM_PEAK_TABLE);
    for (size_t i = 0; i < sizeof gone / sizeof gone[0]; i++)
        sim_peak_remove(d, gone[i]);
    start(&r);
    post(&r, PEAK_CMD_CONNECT);
    run(&r, 14000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK(!(r.snap.have & (PEAK_HAVE_DABS_LEFT | PEAK_HAVE_TO_FULL | PEAK_HAVE_CHARGE_LIMIT | PEAK_HAVE_READY_MODE)));
    CHECK(peak_has(&r.snap, PEAK_HAVE_BATTERY | PEAK_HAVE_DABS | PEAK_HAVE_BRIGHTNESS));
    post_with(&r, PEAK_CMD_LANTERN, 3600.0f, 0);
    run(&r, 1000);
    CHECK(r.snap.lantern && r.snap.lantern_left == 0.0f);
    close_room(&r);
}

/* Every light gets paler colours and shows the ones chosen; off, each has to
 * the byte what it had. */
static void extra_bright(sim_peak_form form, uint32_t seed)
{
    static const char *const at[] = {"/u/app/led/ca/", "/u/app/hc/%d/colr", "/p/app/ltrn/colr"};
    struct room r;
    sim_peak *d = connected_room(&r, seed, form);
    uint8_t was[14][400], now[14][400];
    int len[14], n = 0;
    peak_light lights[PEAK_LIGHTS];
    peak_command c = a_save(1, PEAK_SAVE_LIGHT);
    char path[40];

    run(&r, 3000);
    CHECK(peak_post(r.ps, &c)); /* a mood of ours among them */
    run(&r, 2500);
    CHECK(r.snap.save_ok);
    memcpy(lights, r.snap.lights, sizeof lights);
#define ALL_LIGHTS(into, count) do { \
        for (n = 0; n < 14; n++) { \
            if (n < 9) snprintf(path, sizeof path, "%s%d", at[0], n); \
            else if (n < 13) snprintf(path, sizeof path, at[1], n - 9); \
            else snprintf(path, sizeof path, "%s", at[2]); \
            memset(into[n], 0, 400); \
            count = sim_peak_get(d, path, into[n], 400); \
        } } while (0)
    ALL_LIGHTS(was, len[n]);
    CHECK(!r.snap.extra_bright);
    post(&r, PEAK_CMD_EXTRA_BRIGHT);
    run(&r, 15000);
    CHECK_STATUS(&r, "Extra Bright on");
    CHECK(r.snap.extra_bright);
    CHECK(memcmp(lights, r.snap.lights, sizeof lights) == 0); /* the pages show what was chosen */
    ALL_LIGHTS(now, len[n]);
    CHECK(memcmp(was, now, sizeof was) != 0);

    /* the app is started again: it still knows */
    stop(&r);
    start(&r);
    post(&r, PEAK_CMD_CONNECT);
    run(&r, 20000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK(r.snap.extra_bright && memcmp(lights, r.snap.lights, sizeof lights) == 0);

    /* a light saved meanwhile is paler too, and shown as chosen */
    c = a_save(0, PEAK_SAVE_LIGHT);
    c.mood = form == SIM_PEAK_TABLE ? PEAK_MOOD_SHIFT : PEAK_MOOD_OFF;
    c.colour = (peak_rgb){0, 90, 255};
    CHECK(peak_post(r.ps, &c));
    run(&r, 3000);
    CHECK(r.snap.save_ok);
    CHECK_EQ(peak_light_mood(&r.snap.lights[0]), c.mood);
    CHECK(peak_rgb_same(r.snap.lights[0].colour, c.colour));
    memcpy(&lights[0], &r.snap.lights[0], sizeof lights[0]);

    /* not during a dab */
    sim_peak_start_cycle(d);
    post(&r, PEAK_CMD_EXTRA_BRIGHT);
    run(&r, 1000);
    CHECK_STATUS(&r, "a heat cycle is running");
    CHECK(r.snap.extra_bright);
    post(&r, PEAK_CMD_STOP);
    run(&r, 1000);

    post(&r, PEAK_CMD_EXTRA_BRIGHT);
    run(&r, 15000);
    CHECK_STATUS(&r, "Extra Bright off");
    CHECK(!r.snap.extra_bright && memcmp(lights, r.snap.lights, sizeof lights) == 0);
    c.kind = PEAK_CMD_SAVE;
    ALL_LIGHTS(now, len[n]);
    for (int i = 0; i < 14; i++)
        if (i != 9 && form == SIM_PEAK_PROGRAM)
            CHECK_MEM(now[i], was[i], 400);
    stop(&r);
    start(&r);
    post(&r, PEAK_CMD_CONNECT);
    run(&r, 20000);
    CHECK(!r.snap.extra_bright && memcmp(lights, r.snap.lights, sizeof lights) == 0);
    (void)len;
    close_room(&r);
}
static void extra_bright_table(void) { extra_bright(SIM_PEAK_TABLE, 46); }
static void extra_bright_program(void) { extra_bright(SIM_PEAK_PROGRAM, 47); }

/* The link drops half way: nothing is lost, and the switch finishes it. */
static void extra_bright_cut_short(void)
{
    for (int ms = 100; ms < 5000; ms += 700) {
        struct room r;
        sim_peak *d = connected_room(&r, 48, SIM_PEAK_TABLE);
        peak_light lights[PEAK_LIGHTS];

        run(&r, 3000);
        memcpy(lights, r.snap.lights, sizeof lights);
        post(&r, PEAK_CMD_EXTRA_BRIGHT);
        run(&r, (uint32_t)ms);
        sim_periph_disconnect(sim_peak_periph(d), 0x08);
        run(&r, 30000);
        CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
        CHECK(memcmp(lights, r.snap.lights, sizeof lights) == 0);
        if (r.snap.extra_bright) {
            post(&r, PEAK_CMD_EXTRA_BRIGHT);
            run(&r, 15000);
        }
        CHECK(!r.snap.extra_bright && memcmp(lights, r.snap.lights, sizeof lights) == 0);
        close_room(&r);
    }
}

static void nothing_is_saved_while_heating(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 32, SIM_PEAK_TABLE);
    const sim_peak_stats *st = sim_peak_get_stats(d);
    peak_command c = a_save(1, 31);

    /* started with the button just now: the last poll still says idle */
    sim_peak_start_cycle(d);
    CHECK_EQ(r.snap.state, PEAK_STATE_IDLE);
    CHECK(peak_post(r.ps, &c));
    run(&r, 500);
    CHECK(r.snap.save == 1 && !r.snap.save_ok);
    CHECK_STATUS(&r, "not saved: a heat cycle is running");
    c.kind = PEAK_CMD_LANTERN_LIGHT;
    CHECK(peak_post(r.ps, &c));
    run(&r, 500);
    CHECK_STATUS(&r, "Lantern mood not set: a heat cycle is running");
    c.mood = PEAK_MOOD_OFF;
    CHECK(peak_post(r.ps, &c));
    run(&r, 500);
    CHECK_STATUS(&r, "Lantern color not set: a heat cycle is running");
    c.kind = PEAK_CMD_LANTERN_TEMPO;
    CHECK(peak_post(r.ps, &c));
    run(&r, 500);
    CHECK_STATUS(&r, "Lantern tempo not set: a heat cycle is running");
    CHECK_EQ(st->writes, 0);

    /* the state cannot be read: then it is not known to be safe */
    run(&r, 75000);
    sim_peak_fail(d, "/p/app/stat/id", 3);
    sim_periph_disconnect(sim_peak_periph(d), 0x08);
    run(&r, 15000);
    c = a_save(1, 31);
    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK(r.snap.save == 2 && !r.snap.save_ok);
    CHECK_EQ(st->writes, 0);
    close_room(&r);
}

/* ---- the lantern's light ------------------------------------------------------------------------------------- */

static void the_lanterns_light(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 33, SIM_PEAK_TABLE);
    peak_command c = a_save(0, 0);
    const peak_light *l = &r.snap.lights[PEAK_LIGHT_LANTERN];
    uint32_t change, writes;

    c.kind = PEAK_CMD_LANTERN_LIGHT;
    c.mood = PEAK_MOOD_AURORA;
    CHECK(peak_post(r.ps, &c));
    run(&r, 1000);
    CHECK_STATUS(&r, "Lantern mood set: Aurora");
    CHECK_EQ(peak_light_mood(l), PEAK_MOOD_AURORA);
    c.mood = PEAK_MOOD_OFF;
    CHECK(peak_post(r.ps, &c));
    run(&r, 1000);
    CHECK_STATUS(&r, "Lantern color set: Cyan");
    CHECK(l->steady && peak_rgb_same(l->colour, c.colour));
    c.kind = PEAK_CMD_LANTERN_TEMPO;
    CHECK(peak_post(r.ps, &c));
    run(&r, 1000);
    CHECK_STATUS(&r, "Lantern tempo set: 72");
    CHECK_EQ(l->tempo, 72);
    CHECK_EQ(r.snap.save, 0);

    /* Puffco's own app has been at it: refused, and the pages see why */
    {
        uint8_t head[8];

        sim_peak_get(d, "/p/app/ltrn/colr", head, 8);
        head[1] = 30;
        head[7] = 12;
        sim_peak_set(d, "/p/app/ltrn/colr", head, 8);
    }
    writes = sim_peak_get_stats(d)->writes;
    change = peak_change(r.ps);
    c.kind = PEAK_CMD_LANTERN_LIGHT;
    c.mood = PEAK_MOOD_OCEAN;
    CHECK(peak_post(r.ps, &c));
    run(&r, 1000);
    CHECK_STATUS(&r, "changed elsewhere");
    CHECK_EQ(sim_peak_get_stats(d)->writes, writes);
    CHECK(peak_change(r.ps) != change);
    CHECK(l->played == 12 && l->tempo == 30);
    CHECK(peak_post(r.ps, &c)); /* a second press knows better */
    run(&r, 1000);
    CHECK_STATUS(&r, "Lantern mood set: Ocean");
    CHECK_EQ(l->played, 12);
    CHECK_EQ(peak_light_mood(l), PEAK_MOOD_OCEAN);
    close_room(&r);
}

static void program_form_refusals(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 34, SIM_PEAK_PROGRAM);
    peak_command c = a_save(0, PEAK_SAVE_LIGHT);
    uint8_t was[400], is[400];

    CHECK(!peak_light_takes_mood(&r.snap.lights[0]));
    CHECK(peak_light_takes_mood(&r.snap.lights[PEAK_LIGHT_LANTERN]));
    sim_peak_get(d, "/u/app/hc/0/colr", was, sizeof was);
    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK(r.snap.save == 1 && !r.snap.save_ok);
    CHECK_STATUS(&r, "one color only");
    c.mood = PEAK_MOOD_OFF;
    c.parts = PEAK_SAVE_TEMPO;
    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK(r.snap.save == 2 && !r.snap.save_ok);
    sim_peak_get(d, "/u/app/hc/0/colr", is, sizeof is);
    CHECK_MEM(was, is, 379);
    c.parts = PEAK_SAVE_LIGHT;
    CHECK(peak_post(r.ps, &c));
    run(&r, 3000);
    CHECK(r.snap.save == 3 && r.snap.save_ok);
    CHECK(peak_rgb_same(r.snap.lights[0].colour, c.colour) && r.snap.lights[0].steady);

    c.kind = PEAK_CMD_LANTERN_LIGHT;
    c.mood = PEAK_MOOD_SUNSET;
    CHECK(peak_post(r.ps, &c));
    run(&r, 3000);
    CHECK_STATUS(&r, "Lantern mood set: Sunset");
    CHECK_EQ(peak_light_mood(&r.snap.lights[4]), PEAK_MOOD_SUNSET);
    close_room(&r);

    /* a lantern that holds one colour */
    open_room(&r, 35);
    d = add_peak(&r, "Peak", SIM_PEAK_PROGRAM);
    sim_peak_get(d, "/u/app/hc/0/colr", was, sizeof was);
    sim_peak_set(d, "/p/app/ltrn/colr", was, 379);
    start(&r);
    post(&r, PEAK_CMD_CONNECT);
    run(&r, 12000);
    CHECK_EQ(r.snap.lights[4].played, 0);
    CHECK(peak_post(r.ps, &c));
    run(&r, 2000);
    CHECK_STATUS(&r, "holds a single color");
    close_room(&r);
}

/* ---- two devices ------------------------------------------------------------------------------------------------ */

static void switching_devices(void)
{
    struct room r;
    peak_command c;

    connected_room(&r, 36, SIM_PEAK_TABLE);
    sim_peak_set_float(add_peak(&r, "Second", SIM_PEAK_PROGRAM), "/p/app/odom/0/nc", 50.0f);
    post(&r, PEAK_CMD_LANTERN);
    run(&r, 500);
    CHECK(r.snap.lantern);

    /* the list opens and is left again: back to the one in use */
    post(&r, PEAK_CMD_OFFER);
    run(&r, 6000);
    CHECK_EQ(r.snap.offer, 2);
    CHECK_EQ(r.snap.found_count, 2);
    CHECK(r.snap.found[0].remembered && !r.snap.found[1].remembered);
    CHECK_EQ(r.snap.link, PEAK_LINK_IDLE);
    post(&r, PEAK_CMD_RESUME);
    run(&r, 2000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK(strcmp(r.snap.name, "Old Peaky") == 0);

    /* a pick that fails: nothing is retried, nothing is forgotten */
    memset(&c, 0, sizeof c);
    c.kind = PEAK_CMD_PICK;
    c.pick = r.snap.found[1];
    sim_periph_set_in_range(sim_peak_periph(r.d[1]), false);
    CHECK(peak_post(r.ps, &c));
    run(&r, 60000);
    CHECK_EQ(r.snap.link, PEAK_LINK_IDLE);
    CHECK_STATUS(&r, "out of reach");
    CHECK_EQ(said(&r, "out of reach"), 1);
    post(&r, PEAK_CMD_RESUME);
    run(&r, 2000);
    CHECK(strcmp(r.snap.name, "Old Peaky") == 0 && r.snap.link == PEAK_LINK_ONLINE);

    /* and one that works */
    sim_periph_set_in_range(sim_peak_periph(r.d[1]), true);
    CHECK(peak_post(r.ps, &c));
    run(&r, 10000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK(strcmp(r.snap.name, "Second") == 0);
    CHECK_MEM(r.snap.address, c.pick.address, 6);
    CHECK(r.snap.dabs == 50 && r.snap.dabs_base == 50);
    CHECK(!r.snap.lantern);
    CHECK_EQ(r.snap.lights[0].has_tempo, false);

    /* after a restart it is this one */
    stop(&r);
    start(&r);
    run(&r, 2000);
    CHECK(strcmp(r.snap.name, "Second") == 0);
    close_room(&r);
}

/* A pick while a scan is running waits for the scan to end, and then counts. */
static void impatient_presses(void)
{
    struct room r;
    peak_command c;

    connected_room(&r, 37, SIM_PEAK_TABLE);
    memset(&c, 0, sizeof c);
    c.kind = PEAK_CMD_PICK;
    c.pick = r.snap.found[0];
    post(&r, PEAK_CMD_OFFER);
    run(&r, 500);
    post(&r, PEAK_CMD_OFFER);
    CHECK(peak_post(r.ps, &c));
    run(&r, 12000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    CHECK(r.snap.offer >= 2);
    close_room(&r);
}

/* ---- no folder, no hooks ------------------------------------------------------------------------------------------- */

static void without_a_host(void)
{
    struct room r;
    bt_transport tp;

    open_room(&r, 38);
    add_peak(&r, "Peak", SIM_PEAK_TABLE);
    tp = sim_transport(r.s);
    sim_hold_clock(r.s, true);
    r.ps = peak_session_new(NULL);
    CHECK_EQ(peak_session_start(r.ps, &tp), 0);
    post(&r, PEAK_CMD_CONNECT);
    run(&r, 9000);
    CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
    post(&r, PEAK_CMD_START);
    run(&r, 8000);
    CHECK_EQ(r.snap.state, PEAK_STATE_ACTIVE);
    CHECK(r.snap.cycle_start > 10.0 && r.snap.cycle_start < 30.0); /* the transport's clock */
    close_room(&r);
}

/* ---- bad reception --------------------------------------------------------------------------------------------------- */

static void bad_reception(void)
{
    for (uint32_t seed = 0; seed < 6; seed++) {
        struct room r;
        sim_peak *d = connected_room(&r, 40 + seed, seed & 1 ? SIM_PEAK_TABLE : SIM_PEAK_PROGRAM);
        uint32_t presses = 0, saves = r.snap.save;
        int online = 0;

        sim_fault_reseed(r.s, seed);
        sim_fault_loss(r.s, 20, 20, 5);
        for (int i = 0; i < 12; i++) {
            peak_command c = a_save(i & 3, 31 & ~PEAK_SAVE_TEMPO);

            post(&r, PEAK_CMD_START);
            presses++;
            run(&r, 4000);
            post(&r, PEAK_CMD_STOP);
            CHECK(peak_post(r.ps, &c));
            run(&r, 26000);
            saves++;
            online += r.snap.link == PEAK_LINK_ONLINE;
        }
        run(&r, 60000);
        CHECK_EQ(r.snap.save, saves);
        CHECK(sim_peak_get_stats(d)->starts <= presses);
        CHECK(online >= 9);
        sim_fault_clear(r.s);
        run(&r, 60000);
        CHECK_EQ(r.snap.link, PEAK_LINK_ONLINE);
        close_room(&r);
    }
}

/* ---- both threads at full speed ----------------------------------------------------------------------------------------- */

/* No held clock: the worker runs as fast as it can while the pages' side
 * posts and copies. What is checked is that nothing tears and nothing
 * stops; the thread sanitizer checks the rest. */
static void at_full_speed(void)
{
    struct room r;
    sim_peak *d = connected_room(&r, 50, SIM_PEAK_TABLE);
    uint32_t change = 0, moves = 0;
    unsigned dice = 1;

    sim_set_time_limit(r.s, 100000ull * 3600 * 1000); /* it runs ahead of us by hours */
    sim_hold_clock(r.s, false);
    for (int i = 0; i < 4000; i++) {
        dice = dice * 1103515245u + 12345u;
        if (i % 40 == 0)
            peak_post_kind(r.ps, (peak_command_kind)(PEAK_CMD_START + (dice >> 16) % 8));
        if (i % 900 == 899)
            peak_post_kind(r.ps, i & 1024 ? PEAK_CMD_DISCONNECT : PEAK_CMD_RESUME);
        if (i % 100 == 0)
            peak_set_on_screen(r.ps, i % 200 == 0);
        for (int k = 0; k < 20; k++) { /* at any moment, the worker's busiest included */
            uint32_t now = peak_read(r.ps, &r.snap);

            CHECK(now >= change && r.snap.change == now);
            moves += now != change;
            change = now;
        }
        CHECK(memchr(r.snap.status, 0, sizeof r.snap.status) != NULL);
        CHECK(r.snap.found_count <= PEAK_FOUND_MAX);
        usleep(50);
    }
    CHECK(moves > 20);
    post(&r, PEAK_CMD_RESUME);
    for (int i = 0; i < 2000 && peak_waiting(r.ps); i++)
        usleep(1000);
    CHECK_EQ(peak_waiting(r.ps), 0);
    stop(&r); /* the simulator's counters are the worker's until it has ended */
    CHECK(sim_peak_get_stats(d)->commands > 100);
    close_room(&r);
}

/* Ended at any moment, in whatever it is doing. */
static void ending_in_the_middle(void)
{
    for (uint32_t ms = 1; ms < 9000; ms = ms * 3 / 2 + 1) {
        struct room r;

        open_room(&r, 60);
        add_peak(&r, "Peak", SIM_PEAK_TABLE);
        start(&r);
        post(&r, PEAK_CMD_CONNECT);
        run(&r, ms);
        close_room(&r);
    }
}

int main(void)
{
    RUN(nothing_remembered);
    RUN(scan_pick_and_read);
    RUN(an_empty_offer);
    RUN(a_plain_connect);
    RUN(a_restart);
    RUN(the_log);
    RUN(a_drop);
    RUN(an_unseen_drop);
    RUN(out_of_range_for_a_while);
    RUN(powering_off);
    RUN(powering_off_fails);
    RUN(disconnecting_and_forgetting);
    RUN(it_keeps_its_timing);
    RUN(out_of_pairing_mode);
    RUN(it_forgot_us);
    RUN(a_new_one_not_in_pairing_mode);
    RUN(refused_unlock);
    RUN(paired_but_not_bonded);
    RUN(the_chip_is_busy_at_first);
    RUN(a_run_that_was_killed);
    RUN(the_earlier_run_hangs_up_in_time);
    RUN(the_chip_stays_busy);
    RUN(the_chip_is_taken_away);
    RUN(another_app_has_the_chip);
    RUN(a_scan_waits_for_the_chip);
    RUN(the_chip_is_given_back);
    RUN(a_turn_between_two_tries);
    RUN(a_list_left_open);
    RUN(given_back_after_it_went_away);
    RUN(nobody_can_say);
    RUN(odd_names);
    RUN(the_pace);
    RUN(a_cycle);
    RUN(hot_when_found);
    RUN(the_battery_runs_low);
    RUN(the_dab_count_goes_back);
    RUN(the_switches);
    RUN(a_lantern_that_cannot_be_read);
    RUN(commands_that_fail);
    RUN(a_new_name);
    RUN(never_twice);
    RUN(commands_while_offline);
    RUN(a_full_queue);
    RUN(a_whole_save);
    RUN(saves_that_fail);
    RUN(boost_settings);
    RUN(no_boost_settings);
    RUN(a_run_put_back);
    RUN(the_real_countdown);
    RUN(an_estimated_countdown);
    RUN(heat_added);
    RUN(the_other_boost);
    RUN(settings_of_the_device);
    RUN(the_lantern_goes_out);
    RUN(a_device_without_them);
    RUN(extra_bright_table);
    RUN(extra_bright_program);
    RUN(extra_bright_cut_short);
    RUN(nothing_is_saved_while_heating);
    RUN(the_lanterns_light);
    RUN(program_form_refusals);
    RUN(switching_devices);
    RUN(impatient_presses);
    RUN(without_a_host);
    RUN(bad_reception);
    RUN(at_full_speed);
    RUN(ending_in_the_middle);
    return tk_finish("session");
}
