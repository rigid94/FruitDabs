/*
 * The Lorax client, the device's values and its lights, against the
 * simulated Peak Pro.
 */
#include <math.h>

#include "peakkit.h"

static const sim_peak_config ROOMY = {.max_payload = 179};
static const sim_peak_config NARROW = {.mtu = 131};

/* ---- framing, resending, limits ---------------------------------------------------- */

static void numbers_count_up(void)
{
    struct bench b;
    sim_peak *d = bench_connected(&b, 1, SIM_PEAK_TABLE, &ROOMY);
    const sim_peak_stats *st = sim_peak_get_stats(d);

    CHECK_EQ(st->first_seq, 0);
    CHECK_EQ(st->seq_jumps, 0);
    CHECK_EQ(st->unlocks, 1);
    CHECK_EQ(b.link.lorax.payload, 179);
    CHECK_EQ(bt_att_mtu(b.h), 185);
    CHECK_EQ(bench_poll(&b), 0);
    CHECK_EQ(st->seq_jumps, 0);
    CHECK_EQ(st->last_seq + 1, st->commands);
    bench_end(&b);
}

static void limits(void)
{
    struct bench b;

    bench_connected(&b, 2, SIM_PEAK_TABLE, &NARROW);
    CHECK_EQ(b.link.lorax.payload, 125);
    CHECK_EQ(bt_att_mtu(b.h), 131);
    CHECK_EQ(peak_lorax_room(&b.link.lorax), 125);
    bench_end(&b);

    /* a device that has no such command keeps the default */
    bench_begin(&b, 3);
    bench_add(&b, "Peak", SIM_PEAK_TABLE, &ROOMY);
    sim_peak_set_limits_reply(b.d[0], false);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    CHECK_EQ(b.link.lorax.payload, 125);
    bench_end(&b);
}

static void a_lost_reply_is_asked_for_again(void)
{
    struct bench b;
    sim_peak *d = bench_connected(&b, 4, SIM_PEAK_TABLE, NULL);
    const sim_peak_stats *st = sim_peak_get_stats(d);
    uint32_t before = st->commands;
    uint64_t t = sim_now(b.s);
    uint8_t v = 0;

    sim_peak_lose_replies(d, 0, 3);
    CHECK_EQ(peak_lorax_read_byte(&b.link.lorax, "/p/app/stat/id", &v), 0);
    CHECK_EQ(v, 5);
    CHECK_EQ(st->commands - before, 4);
    CHECK(sim_now(b.s) - t >= 4500 && sim_now(b.s) - t < 5200);

    /* four copies and no more */
    before = st->commands;
    sim_peak_set_silent(d, true);
    CHECK_EQ(peak_lorax_read_byte(&b.link.lorax, "/p/app/stat/id", &v), BT_ERR_TIMEOUT);
    CHECK_EQ(st->commands - before, 4);
    CHECK(bt_link_up(b.h));
    sim_peak_set_silent(d, false);
    CHECK_EQ(peak_lorax_read_byte(&b.link.lorax, "/p/app/stat/id", &v), 0);
    bench_end(&b);
}

/* The first copy's reply comes while the second one's is awaited. */
static void a_late_reply_is_not_mistaken(void)
{
    struct bench b;
    sim_peak *d = bench_connected(&b, 5, SIM_PEAK_TABLE, NULL);
    float f = 0;
    uint8_t v = 0;

    sim_peak_delay_replies(d, 1600, 1);
    CHECK_EQ(peak_lorax_read_byte(&b.link.lorax, "/p/app/stat/id", &v), 0);
    CHECK_EQ(v, 5);
    sim_peak_delay_replies(d, 7000, 4); /* all four copies of this one are late */
    CHECK_EQ(peak_lorax_read_byte(&b.link.lorax, "/p/app/stat/id", &v), BT_ERR_TIMEOUT);
    CHECK_EQ(peak_lorax_read_float(&b.link.lorax, "/p/bat/soc", &f), 0);
    CHECK(f == 73.0f);
    bt_wait(b.h, 8000);
    CHECK_EQ(peak_lorax_read_float(&b.link.lorax, "/p/app/thc/time", &f), 0);
    CHECK(f == 50.0f);
    CHECK(b.link.lorax.count.late >= 1);
    bench_end(&b);
}

static void statuses_reach_the_caller(void)
{
    struct bench b;
    sim_peak *d = bench_connected(&b, 6, SIM_PEAK_TABLE, NULL);
    uint32_t before = sim_peak_get_stats(d)->commands;
    char path[160];
    uint8_t v = 77;
    float f = 1;

    CHECK_EQ(peak_lorax_read_byte(&b.link.lorax, "/no/such/path", &v), 2);
    sim_peak_fail(d, "/p/app/stat/id", 0x42);
    CHECK_EQ(peak_lorax_read_byte(&b.link.lorax, "/p/app/stat/id", &v), 0x42);
    CHECK_EQ(v, 77);
    CHECK_EQ(sim_peak_get_stats(d)->commands - before, 2); /* an answer is an answer */
    sim_peak_set(d, "/p/bat/soc", "\x01\x02", 2);
    CHECK_EQ(peak_lorax_read_float(&b.link.lorax, "/p/bat/soc", &f), PEAK_ERR_VALUE);
    sim_peak_set(d, "/p/htr/chmt", "", 0);
    CHECK_EQ(peak_lorax_read_byte(&b.link.lorax, "/p/htr/chmt", &v), PEAK_ERR_VALUE);
    memset(path, 'a', sizeof path);
    path[sizeof path - 1] = 0;
    CHECK_EQ(peak_lorax_read_byte(&b.link.lorax, path, &v), BT_ERR_PARAM);
    CHECK_EQ(peak_lorax_read_byte(&b.link.lorax, "", &v), BT_ERR_PARAM);
    bench_end(&b);
}

static void a_dead_link_ends_the_wait(void)
{
    struct bench b;
    sim_peak *d = bench_connected(&b, 7, SIM_PEAK_TABLE, NULL);
    uint64_t t = sim_now(b.s);
    uint8_t v;

    sim_fault_link_vanish(sim_peak_periph(d));
    CHECK_EQ(peak_lorax_read_byte(&b.link.lorax, "/p/app/stat/id", &v), BT_ERR_LINK_DOWN);
    CHECK(sim_now(b.s) - t < 2500);
    t = sim_now(b.s);
    CHECK_EQ(peak_lorax_read_byte(&b.link.lorax, "/p/app/stat/id", &v), BT_ERR_LINK_DOWN);
    CHECK_EQ(sim_now(b.s), t);
    bench_end(&b);
}

static void the_unlock(void)
{
    struct bench b;
    uint8_t seed[16], mine[16];

    bench_begin(&b, 8);
    bench_add(&b, "Peak", SIM_PEAK_TABLE, NULL);
    sim_peak_refuse_unlock(b.d[0], true);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_UNLOCK_REJECTED);
    CHECK_EQ(b.store.count, 0);
    CHECK(!bt_link_up(b.h));
    /* every seed's reply lost once, so the answer must fit the later seed */
    sim_peak_refuse_unlock(b.d[0], false);
    sim_peak_lose_replies(b.d[0], 0, 1);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    CHECK_EQ(sim_peak_get_stats(b.d[0])->bad_unlocks, 1);
    bench_end(&b);

    /* a seed of sixteen zeros, worked out with another SHA-256 (Python's) */
    memset(seed, 0, sizeof seed);
    peak_lorax_answer(seed, mine);
    CHECK_MEM(mine, "\xb3\x8a\xf8\x58\x57\x89\x66\xe2\xc2\x8e\x5a\xfb\xdc\xa3\x4a\xdd", 16);
}

/* ---- long values ------------------------------------------------------------------------ */

static void long_values(void)
{
    struct bench b;
    sim_peak *d = bench_connected(&b, 9, SIM_PEAK_PROGRAM, NULL);
    uint8_t all[1024], mine[1024], back[512];
    size_t n = 0;
    uint32_t opens;

    CHECK_EQ(sim_peak_get(d, "/u/app/hc/0/colr", all, sizeof all), 379);
    CHECK_EQ(peak_lorax_read(&b.link.lorax, "/u/app/hc/0/colr", mine, sizeof mine, &n), 0);
    CHECK_EQ(n, 379);
    CHECK_MEM(mine, all, 379);
    /* into less room: exactly that much */
    memset(mine, 0xEE, sizeof mine);
    CHECK_EQ(peak_lorax_read(&b.link.lorax, "/u/app/hc/0/colr", mine, 200, &n), 0);
    CHECK_EQ(n, 200);
    CHECK_MEM(mine, all, 200);
    CHECK_EQ(mine[200], 0xEE);
    /* a length that is a whole number of parts ends with an empty one */
    sim_peak_set(d, "/u/app/hc/0/colr", all, 250);
    CHECK_EQ(peak_lorax_read(&b.link.lorax, "/u/app/hc/0/colr", mine, sizeof mine, &n), 0);
    CHECK_EQ(n, 250);

    /* written in parts, with a part, the open and the close each lost once */
    for (size_t i = 0; i < 379; i++)
        mine[i] = (uint8_t)(i * 7);
    for (unsigned lost = 0; lost < 6; lost++) {
        opens = sim_peak_get_stats(d)->opens;
        memset(back, 0, sizeof back);
        sim_peak_set(d, "/u/app/hc/0/colr", all, 379);
        sim_peak_lose_replies(d, lost, 1);
        CHECK_EQ(peak_lorax_write(&b.link.lorax, "/u/app/hc/0/colr", 0, mine, 379), 0);
        CHECK_EQ(sim_peak_get(d, "/u/app/hc/0/colr", back, sizeof back), 379);
        CHECK_MEM(back, mine, 379);
        CHECK(sim_peak_get_stats(d)->opens > opens);
        sim_peak_lose_replies(d, 0, 0);
    }
    /* shorter than what was there: the tail stays without the flag, goes with it */
    CHECK_EQ(peak_lorax_write(&b.link.lorax, "/u/app/hc/0/colr", 0, all, 300), 0);
    CHECK_EQ(sim_peak_get(d, "/u/app/hc/0/colr", back, sizeof back), 379);
    CHECK_EQ(peak_lorax_write(&b.link.lorax, "/u/app/hc/0/colr", PEAK_LORAX_TRUNCATE, all, 300), 0);
    CHECK_EQ(sim_peak_get(d, "/u/app/hc/0/colr", back, sizeof back), 300);
    /* another value open elsewhere: refused, and said so */
    CHECK_EQ(peak_lorax_write(&b.link.lorax, "/no/such/path", 0, all, 300), 2);
    bench_end(&b);
}

/* On a poor link a reply of many packets hardly ever comes whole; smaller
 * parts do. */
static void long_values_on_a_poor_link(void)
{
    struct bench b;
    sim_peak *d = bench_connected(&b, 10, SIM_PEAK_PROGRAM, NULL);
    uint8_t all[1024], mine[1024];
    size_t n;
    int good = 0;

    sim_peak_get(d, "/u/app/hc/1/colr", all, sizeof all);
    sim_fault_loss(b.s, 0, 25, 0);
    for (int i = 0; i < 20; i++)
        if (peak_lorax_read(&b.link.lorax, "/u/app/hc/1/colr", mine, sizeof mine, &n) == 0) {
            CHECK_EQ(n, 379);
            CHECK_MEM(mine, all, 379);
            good++;
        }
    CHECK(good >= 16);
    sim_fault_clear(b.s);
    bench_end(&b);
}

/* ---- values ------------------------------------------------------------------------------- */

static void a_full_poll(void)
{
    struct bench b;
    sim_peak *d = bench_connected(&b, 11, SIM_PEAK_TABLE, NULL);
    peak_snapshot *s = &b.snap;

    CHECK_EQ(bench_poll(&b), 0);
    CHECK_EQ(s->have, 0x1BFFF); /* every field there is, but the time to full: it isn't charging */
    CHECK(s->battery == 73.0f);
    CHECK_EQ(s->charge, 3);
    CHECK_EQ(s->state, PEAK_STATE_IDLE);
    CHECK(s->heater == 24.0f);
    CHECK(s->target == 0.0f);
    CHECK_EQ(s->profile, 1);
    CHECK(fabsf(s->profile_temp - 265.56f) < 0.01f);
    CHECK(s->profile_time == 50.0f);
    CHECK(strcmp(s->profile_name, "Medium") == 0);
    CHECK_EQ(s->stealth, 0);
    CHECK_EQ(s->chamber, PEAK_CHAMBER_3D);
    CHECK_EQ(s->dabs, 1234);
    CHECK_MEM(s->brightness, "\x99\x99\x99\x99", 4);
    CHECK_EQ(sim_peak_get_stats(d)->writes, 0); /* looking changes nothing */
    bench_end(&b);
}

static void fields_are_independent(void)
{
    struct bench b;
    sim_peak *d = bench_connected(&b, 12, SIM_PEAK_TABLE, NULL);
    peak_snapshot *s = &b.snap;

    sim_peak_remove(d, "/p/app/htr/tcmd"); /* falls back to ttag */
    sim_peak_remove(d, "/p/app/htr/temp");
    sim_peak_remove(d, "/p/app/odom/0/nc"); /* falls back to dtot */
    sim_peak_remove(d, "/p/bat/soc");       /* falls back to the capacity, which is no percentage */
    sim_peak_fail(d, "/p/htr/chmt", 9);
    CHECK_EQ(bench_poll(&b), 0);
    CHECK(!peak_has(s, PEAK_HAVE_HEATER) && !peak_has(s, PEAK_HAVE_BATTERY));
    CHECK(!peak_has(s, PEAK_HAVE_CHAMBER));
    CHECK(peak_has(s, PEAK_HAVE_TARGET) && fabsf(s->target - 265.56f) < 0.01f);
    CHECK(peak_has(s, PEAK_HAVE_DABS) && s->dabs == 1234);
    CHECK(peak_has(s, PEAK_HAVE_STEALTH | PEAK_HAVE_BRIGHTNESS | PEAK_HAVE_PROFILE_NAME));

    /* and one that fails later keeps what it last read */
    sim_peak_fail(d, "/p/htr/chmt", 0);
    CHECK_EQ(bench_poll(&b), 0);
    CHECK_EQ(s->chamber, 3);
    sim_peak_fail(d, "/p/htr/chmt", 9);
    CHECK_EQ(bench_poll(&b), 0);
    CHECK(peak_has(s, PEAK_HAVE_CHAMBER) && s->chamber == 3);
    bench_end(&b);
}

static void the_heat_cycle(void)
{
    struct bench b;
    sim_peak *d = bench_connected(&b, 13, SIM_PEAK_TABLE, NULL);
    const sim_peak_stats *st = sim_peak_get_stats(d);
    peak_lorax *lx = &b.link.lorax;

    CHECK_EQ(peak_mode_command(lx, PEAK_MODE_START), 0);
    CHECK_EQ(st->starts, 1);
    bt_wait(b.h, 3000);
    CHECK_EQ(peak_read_state(lx, &b.snap), 0);
    CHECK_EQ(peak_poll_fast_rest(lx, &b.snap), 0);
    CHECK_EQ(b.snap.state, PEAK_STATE_PREHEAT);
    CHECK(b.snap.heater > 100.0f && b.snap.heater < 200.0f);
    CHECK(fabsf(b.snap.target - 265.56f) < 0.01f);
    bt_wait(b.h, 3500);
    peak_read_state(lx, &b.snap);
    peak_poll_fast_rest(lx, &b.snap);
    CHECK_EQ(b.snap.state, PEAK_STATE_ACTIVE);
    CHECK(fabsf(b.snap.heater - 265.56f) < 0.01f);
    /* a boost whose reply is lost has happened all the same, once */
    sim_peak_lose_replies(d, 0, 1);
    CHECK_EQ(peak_mode_command(lx, PEAK_MODE_BOOST), BT_ERR_TIMEOUT);
    CHECK_EQ(st->boosts, 1);
    CHECK_EQ(peak_mode_command(lx, PEAK_MODE_ABORT), 0);
    CHECK_EQ(peak_read_state(lx, &b.snap), 0);
    CHECK_EQ(b.snap.state, PEAK_STATE_IDLE);
    /* start and power off are sent once too; a stop may be repeated */
    sim_peak_lose_commands(d, 0, 1);
    CHECK_EQ(peak_mode_command(lx, PEAK_MODE_START), BT_ERR_TIMEOUT);
    CHECK_EQ(st->starts, 1);
    sim_peak_lose_replies(d, 0, 1);
    CHECK_EQ(peak_mode_command(lx, PEAK_MODE_ABORT), 0);
    CHECK_EQ(st->stops, 3);
    bench_end(&b);
}

static void boost_under_loss(void)
{
    struct bench b;
    sim_peak *d = bench_connected(&b, 14, SIM_PEAK_TABLE, NULL);

    sim_fault_loss(b.s, 30, 30, 30);
    for (uint32_t i = 1; i <= 25; i++) {
        uint32_t before = sim_peak_get_stats(d)->boosts;

        peak_mode_command(&b.link.lorax, PEAK_MODE_BOOST);
        CHECK(sim_peak_get_stats(d)->boosts - before <= 1);
    }
    sim_fault_clear(b.s);
    bench_end(&b);
}

static void switches(void)
{
    struct bench b;
    sim_peak *d = bench_connected(&b, 15, SIM_PEAK_TABLE, NULL);
    peak_lorax *lx = &b.link.lorax;
    uint8_t v[4], on = 9;

    CHECK_EQ(peak_select_profile(lx, 3), 0);
    CHECK_EQ(sim_peak_get_byte(d, "/p/app/hcs"), 3);
    CHECK_EQ(peak_write_stealth(lx, true), 0);
    CHECK_EQ(peak_write_lantern(lx, true), 0);
    CHECK_EQ(peak_write_brightness(lx, (const uint8_t *)"\x0D\x20\x30\xFF"), 0);
    CHECK_EQ(bench_poll(&b), 0);
    CHECK_EQ(b.snap.profile, 3);
    CHECK(strcmp(b.snap.profile_name, "Peak") == 0);
    CHECK_EQ(b.snap.stealth, 1);
    CHECK_MEM(b.snap.brightness, "\x0D\x20\x30\xFF", 4);
    sim_peak_get(d, "/u/app/ui/lbrt", v, 4);
    CHECK_MEM(v, "\x0D\x20\x30\xFF", 4);
    CHECK_EQ(peak_read_lantern(lx, &on), 0);
    CHECK_EQ(on, 1);
    CHECK_EQ(peak_select_profile(lx, 4), BT_ERR_PARAM);
    CHECK_EQ(peak_select_profile(lx, -1), BT_ERR_PARAM);
    bench_end(&b);
}

static void profiles(void)
{
    static const char *const names[4] = {"Low", "Medium", "High", "Peak"};
    struct bench b;
    sim_peak *d = bench_connected(&b, 16, SIM_PEAK_TABLE, NULL);
    peak_lorax *lx = &b.link.lorax;
    const sim_peak_stats *st = sim_peak_get_stats(d);
    peak_profile p;
    char longer[64];

    for (int i = 0; i < 4; i++) {
        CHECK_EQ(peak_read_profile(lx, i, &p), 0);
        CHECK(p.valid && strcmp(p.name, names[i]) == 0);
        CHECK(fabsf(p.temp - sim_peak_get_float(d, (char[]){"/u/app/hc/0/temp"})) < 100.0f);
    }
    CHECK_EQ(peak_read_profile(lx, 4, &p), BT_ERR_PARAM);
    CHECK_EQ(peak_read_profile(lx, -1, &p), BT_ERR_PARAM);

    CHECK_EQ(peak_write_profile_name(lx, 1, "Hi"), 0); /* shorter than "Medium" */
    CHECK_EQ(peak_write_profile_temp(lx, 1, 250.0f), 0);
    CHECK_EQ(peak_write_profile_time(lx, 1, 35.0f), 0);
    CHECK_EQ(st->profile_writes, 3);
    CHECK_EQ(peak_read_profile(lx, 1, &p), 0);
    CHECK(strcmp(p.name, "Hi") == 0 && p.temp == 250.0f && p.time == 35.0f);
    /* profile 1 is in use: what is in use is a copy, until selected again */
    CHECK_EQ(bench_poll(&b), 0);
    CHECK(strcmp(b.snap.profile_name, "Medium") == 0 && b.snap.profile_time == 50.0f);
    CHECK_EQ(peak_select_profile(lx, 1), 0);
    CHECK_EQ(bench_poll(&b), 0);
    CHECK(strcmp(b.snap.profile_name, "Hi") == 0 && b.snap.profile_time == 35.0f);

    CHECK_EQ(peak_write_profile_temp(lx, 2, 5000.0f), 0);
    CHECK(fabsf(peak_fahrenheit(sim_peak_get_float(d, "/u/app/hc/2/temp")) - 620.0f) < 0.01f);
    CHECK_EQ(peak_write_profile_temp(lx, 2, -5.0f), 0);
    CHECK(fabsf(peak_fahrenheit(sim_peak_get_float(d, "/u/app/hc/2/temp")) - 400.0f) < 0.01f);
    CHECK_EQ(peak_write_profile_time(lx, 2, 1.0f), 0);
    CHECK(sim_peak_get_float(d, "/u/app/hc/2/time") == 15.0f);
    CHECK_EQ(peak_write_profile_time(lx, 2, INFINITY), 0);
    CHECK(sim_peak_get_float(d, "/u/app/hc/2/time") == 120.0f);
    CHECK_EQ(peak_write_profile_time(lx, 2, NAN), BT_ERR_PARAM);
    CHECK_EQ(peak_write_profile_temp(lx, 2, NAN), BT_ERR_PARAM);
    CHECK_EQ(peak_write_profile_temp(lx, 4, 250.0f), BT_ERR_PARAM);
    CHECK_EQ(peak_write_profile_time(lx, -1, 30.0f), BT_ERR_PARAM);
    CHECK_EQ(peak_write_profile_name(lx, 4, "x"), BT_ERR_PARAM);
    CHECK_EQ(peak_write_profile_name(lx, 2, ""), BT_ERR_PARAM);

    /* 29 letters and a four-byte character: 33 bytes; the character goes */
    memset(longer, 'a', 29);
    strcpy(longer + 29, "\xF0\x9F\x8D\x93");
    CHECK_EQ(peak_write_profile_name(lx, 2, longer), 0);
    CHECK_EQ(peak_read_profile(lx, 2, &p), 0);
    CHECK_EQ(strlen(p.name), 29);

    /* values no profile has */
    sim_peak_set_float(d, "/u/app/hc/3/temp", NAN);
    CHECK_EQ(peak_read_profile(lx, 3, &p), PEAK_ERR_VALUE);
    CHECK(!p.valid);
    bench_end(&b);
}

static void names_and_firmware(void)
{
    static const char emoji[] = "Dab \xF0\x9F\x94\xA5~Rig\x01 ";
    struct bench b;

    bench_begin(&b, 17);
    bench_add(&b, "Peak", SIM_PEAK_TABLE, NULL);
    sim_peak_set(b.d[0], "/u/sys/name", emoji, sizeof emoji - 1);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    CHECK(strcmp(b.link.name, "Dab \xF0\x9F\x94\xA5 Rig") == 0);
    CHECK(strcmp(b.link.firmware, "AR") == 0);
    peak_link_close(&b.link);
    sim_peak_remove(b.d[0], "/u/sys/name");
    sim_peak_remove(b.d[0], "/p/sys/fw/ver");
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED); /* neither is fatal */
    CHECK(strcmp(b.link.name, "Puffco") == 0);
    CHECK(strcmp(b.link.firmware, "") == 0);
    bench_end(&b);
}

/* ---- lights in program form ------------------------------------------------------------------- */

static void program_lights(void)
{
    static const peak_rgb teal = {0, 255, 140};
    struct bench b;
    sim_peak *d = bench_connected(&b, 18, SIM_PEAK_PROGRAM, NULL);
    const sim_peak_stats *st = sim_peak_get_stats(d);
    peak_lorax *lx = &b.link.lorax;
    uint8_t before[400], after[400];
    peak_light l, again;
    peak_light_map m, lantern;
    peak_rgb run[PEAK_RUN_MAX];
    int changed = 0;

    /* a steady one: one colour, no run, no tempo */
    CHECK_EQ(peak_light_read(lx, 0, &l, &m), 0);
    CHECK(l.readable && l.steady && !l.has_tempo);
    CHECK_EQ(l.played, 0);
    CHECK(peak_rgb_same(l.colour, (peak_rgb){255, 80, 0}));
    CHECK_EQ(m.plain, 1);
    CHECK_EQ(m.length, 379);
    sim_peak_get(d, "/u/app/hc/0/colr", before, sizeof before);
    CHECK_EQ(peak_light_write_colour(lx, 0, &m, teal), 0);
    CHECK_EQ(st->opens, 1);
    CHECK_EQ(st->closes, 1);
    CHECK_EQ(sim_peak_get(d, "/u/app/hc/0/colr", after, sizeof after), 379);
    for (int i = 0; i < 379; i++)
        if (before[i] != after[i]) {
            changed++;
            CHECK(i >= m.at && i < m.at + 3);
        }
    CHECK_EQ(changed, 3); /* 255, 80, 0 became 0, 255, 140 */
    CHECK_EQ(peak_light_read(lx, 0, &l, &m), 0);
    CHECK(peak_rgb_same(l.colour, teal) && l.steady && l.played == 0);

    /* it takes no mood, of any length */
    peak_mood_make(PEAK_MOOD_RAINBOW, teal, run, 32);
    CHECK_EQ(peak_light_write_run(lx, 0, &m, run, 32), PEAK_ERR_NO_RUN);
    CHECK_EQ(peak_light_write_run(lx, 0, &m, run, 1), PEAK_ERR_NO_RUN);
    CHECK_EQ(peak_light_write_tempo(lx, 0, &m, 40), PEAK_ERR_FORM);
    sim_peak_get(d, "/u/app/hc/0/colr", before, sizeof before);
    CHECK_MEM(before, after, 379);

    /* the lantern plays 32 colours */
    CHECK_EQ(peak_light_read(lx, PEAK_LIGHT_LANTERN, &l, &lantern), 0);
    CHECK(!l.steady);
    CHECK_EQ(l.played, 32);
    CHECK_EQ(lantern.length, 349);
    CHECK_EQ(peak_light_mood(&l), PEAK_MOOD_RAINBOW); /* Puffco's own rainbow, rounded its own way */
    CHECK_EQ(peak_light_write_colour(lx, 4, &lantern, teal), 0);
    CHECK_EQ(peak_light_read(lx, 4, &l, &m), 0);
    CHECK(l.steady && l.played == 32 && peak_rgb_same(l.run[31], teal));
    /* the earlier reading still says where the colours are */
    CHECK_EQ(peak_light_write_run(lx, 4, &lantern, run, 32), 0);
    CHECK_EQ(peak_light_read(lx, 4, &again, &m), 0);
    CHECK_MEM(again.run, run, sizeof run);
    CHECK_EQ(peak_light_mood(&again), PEAK_MOOD_RAINBOW);
    CHECK_EQ(peak_light_write_run(lx, 4, &m, run, 31), PEAK_ERR_LENGTH);

    /* a reading that no longer fits: nothing is written */
    m.length--;
    changed = (int)st->light_writes;
    CHECK_EQ(peak_light_write_colour(lx, 4, &m, teal), PEAK_ERR_CHANGED);
    CHECK_EQ(peak_light_write_run(lx, 4, &m, run, 32), PEAK_ERR_CHANGED);
    sim_peak_set(d, "/p/app/ltrn/colr", "\xF6garbage....", 12);
    CHECK_EQ(peak_light_write_colour(lx, 4, &lantern, teal), PEAK_ERR_CHANGED);
    CHECK_EQ(peak_light_read(lx, 4, &l, &m), PEAK_ERR_FORM);
    CHECK(!l.readable && !m.known);
    CHECK_EQ(peak_light_write_colour(lx, 4, &m, teal), BT_ERR_PARAM);
    CHECK_EQ((int)st->light_writes, changed);

    CHECK_EQ(peak_light_read(lx, 5, &l, &m), BT_ERR_PARAM);
    CHECK_EQ(peak_light_read(lx, -1, &l, &m), BT_ERR_PARAM);
    CHECK_EQ(peak_light_write_colour(lx, 5, &lantern, teal), BT_ERR_PARAM);
    CHECK_EQ(peak_light_write_run(lx, -1, &lantern, run, 32), BT_ERR_PARAM);
    CHECK_EQ(peak_light_write_tempo(lx, 5, &lantern, 8), BT_ERR_PARAM);
    bench_end(&b);
}

/* ---- lights in table form ------------------------------------------------------------------------ */

static void check_array(sim_peak *d, int array, const peak_rgb *run, int n)
{
    uint8_t a[128];
    char path[24];

    snprintf(path, sizeof path, "/u/app/led/ca/%d", array);
    CHECK_EQ(sim_peak_get(d, path, a, sizeof a), 128);
    for (int i = 0; i < 32; i++) {
        peak_rgb want = {0, 0, 0}, is = {a[4 * i], a[4 * i + 1], a[4 * i + 2]};

        if (i < n)
            want = run[i];
        CHECK(peak_rgb_same(is, want));
        CHECK_EQ(a[4 * i + 3], i == 5 ? 0x5A : 0); /* the fourth byte is not ours */
    }
}

static void table_lights(const sim_peak_config *more, bool in_parts)
{
    static const peak_rgb pink = {255, 0, 160};
    struct bench b;
    sim_peak *d = bench_connected(&b, 19, SIM_PEAK_TABLE, more);
    const sim_peak_stats *st = sim_peak_get_stats(d);
    peak_lorax *lx = &b.link.lorax;
    uint8_t head[8], now[8];
    peak_rgb run[PEAK_RUN_MAX], all[PEAK_RUN_MAX];
    peak_light l;
    peak_light_map m, old;
    uint32_t writes;

    for (int i = 0; i < PEAK_RUN_MAX; i++)
        all[i] = pink;

    CHECK_EQ(peak_light_read(lx, 0, &l, &m), 0);
    CHECK(l.readable && l.steady && l.has_tempo);
    CHECK_EQ(l.played, 32);
    CHECK_EQ(l.tempo, 40);
    CHECK(peak_rgb_same(l.colour, (peak_rgb){255, 80, 0}));
    CHECK(peak_light_takes_mood(&l));

    /* a count of 0 stands for 32 */
    CHECK_EQ(peak_light_read(lx, 1, &l, &m), 0);
    CHECK(!l.steady && l.played == 32);
    sim_peak_get(d, "/u/app/hc/1/colr", head, 8);
    CHECK_EQ(head[7], 0);
    CHECK_EQ(peak_light_write_colour(lx, 1, &m, pink), 0);
    check_array(d, 2, all, 32);
    sim_peak_get(d, "/u/app/hc/1/colr", now, 8);
    CHECK_MEM(now, head, 8);
    CHECK_EQ(st->opens, in_parts ? 1 : 0);
    CHECK_EQ(st->closes, in_parts ? 1 : 0);

    /* one that plays 15 */
    CHECK_EQ(peak_light_read(lx, 2, &l, &m), 0);
    CHECK_EQ(l.played, 15);
    sim_peak_get(d, "/u/app/hc/2/colr", head, 8);
    peak_mood_make(PEAK_MOOD_DUO, pink, run, 32);
    CHECK_EQ(peak_light_write_run(lx, 2, &m, run, 32), PEAK_ERR_LENGTH);
    peak_mood_make(PEAK_MOOD_DUO, pink, run, 15);
    CHECK_EQ(peak_light_write_run(lx, 2, &m, run, 15), 0);
    check_array(d, 3, run, 15);
    sim_peak_get(d, "/u/app/hc/2/colr", now, 8);
    CHECK_MEM(now, head, 8);
    CHECK_EQ(peak_light_read(lx, 2, &l, &m), 0);
    CHECK_EQ(peak_light_mood(&l), PEAK_MOOD_DUO);
    CHECK(peak_rgb_same(l.colour, pink));

    /* the lantern's are in array 5 */
    CHECK_EQ(peak_light_read(lx, PEAK_LIGHT_LANTERN, &l, &m), 0);
    CHECK_EQ(peak_light_write_colour(lx, PEAK_LIGHT_LANTERN, &m, pink), 0);
    check_array(d, 5, all, 32);

    /* tempo: the same writes nothing; another changes one byte */
    CHECK_EQ(peak_light_read(lx, 2, &l, &m), 0);
    old = m;
    writes = st->writes;
    CHECK_EQ(peak_light_write_tempo(lx, 2, &m, 65), 0);
    CHECK_EQ(st->writes, writes);
    CHECK_EQ(peak_light_write_tempo(lx, 2, &m, 96), 0);
    CHECK_EQ(st->writes, writes + 1);
    sim_peak_get(d, "/u/app/hc/2/colr", now, 8);
    head[1] = 96;
    CHECK_MEM(now, head, 8);
    CHECK_EQ(peak_light_write_tempo(lx, 2, &old, 20), PEAK_ERR_CHANGED);
    CHECK_EQ(st->writes, writes + 1);
    CHECK_EQ(peak_light_read(lx, 3, &l, &m), 0);
    CHECK_EQ(l.tempo, 50);
    /* a changed tempo does not move the colours */
    CHECK_EQ(peak_light_write_colour(lx, 2, &old, pink), 0);

    /* Puffco's app has meanwhile made it play another number of colours */
    CHECK_EQ(peak_light_read(lx, 2, &l, &m), 0);
    now[7] = 20;
    sim_peak_set(d, "/u/app/hc/2/colr", now, 8);
    writes = st->writes;
    CHECK_EQ(peak_light_write_run(lx, 2, &m, run, 15), PEAK_ERR_CHANGED);
    /* a byte 6 that does not fit the pattern: hands off */
    for (int i = 0; i < 3; i++) {
        now[6] = (uint8_t[]){0x9A, 0x11, 0x88}[i];
        sim_peak_set(d, "/u/app/hc/2/colr", now, 8);
        CHECK_EQ(peak_light_read(lx, 2, &l, &m), PEAK_ERR_FORM);
        CHECK(!l.readable);
    }
    CHECK_EQ(st->writes, writes);
    /* an array of a length that cannot be */
    sim_peak_set(d, "/u/app/led/ca/1", now, 6);
    CHECK_EQ(peak_light_read(lx, 0, &l, &m), PEAK_ERR_FORM);
    /* and one shorter than what it is said to play */
    sim_peak_set(d, "/u/app/led/ca/1", now, 8);
    CHECK_EQ(peak_light_read(lx, 0, &l, &m), 0);
    CHECK_EQ(l.played, 2);
    CHECK_EQ(peak_light_write_run(lx, 0, &m, run, 2), PEAK_ERR_NO_RUN);
    bench_end(&b);
}

static void table_lights_in_one_go(void) { table_lights(&ROOMY, false); }
static void table_lights_in_parts(void) { table_lights(NULL, true); }

int main(void)
{
    RUN(numbers_count_up);
    RUN(limits);
    RUN(a_lost_reply_is_asked_for_again);
    RUN(a_late_reply_is_not_mistaken);
    RUN(statuses_reach_the_caller);
    RUN(a_dead_link_ends_the_wait);
    RUN(the_unlock);
    RUN(long_values);
    RUN(long_values_on_a_poor_link);
    RUN(a_full_poll);
    RUN(fields_are_independent);
    RUN(the_heat_cycle);
    RUN(boost_under_loss);
    RUN(switches);
    RUN(profiles);
    RUN(names_and_firmware);
    RUN(program_lights);
    RUN(table_lights_in_one_go);
    RUN(table_lights_in_parts);
    return tk_finish("lorax");
}
