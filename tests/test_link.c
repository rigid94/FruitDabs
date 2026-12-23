/*
 * The link: every way a connect attempt can go, against simulated Peak Pros.
 */
#include "peakkit.h"

static const sim_peak_config BY_UUID = {.by_uuid = true};

static uint32_t pairings(struct bench *b, int n)
{
    return sim_periph_get_stats(bench_periph(b, n))->pairing_requests;
}

/* ---- pairing and coming back ------------------------------------------------------ */

static void first_pairing(void)
{
    struct bench b;
    uint8_t key[16], rnd[8];
    uint16_t ediv;

    bench_begin(&b, 1);
    bench_add(&b, "Old Peaky", SIM_PEAK_TABLE, NULL); /* renamed: company id, no UUID */
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    CHECK_EQ(pairings(&b, 0), 1);
    CHECK(sim_periph_encrypted(bench_periph(&b, 0)));
    CHECK(b.link.bonded && b.link.store_changed);
    CHECK_EQ(b.store.count, 1);
    CHECK(b.store.in_use && b.store.device[0].has_key);
    CHECK_EQ(sim_periph_bond_count(bench_periph(&b, 0)), 1);
    CHECK(sim_periph_bond(bench_periph(&b, 0), 0, key, &ediv, rnd));
    CHECK_MEM(b.store.device[0].key, key, 16);
    CHECK_EQ(b.store.device[0].ediv, ediv);
    CHECK_MEM(b.store.device[0].rand, rnd, 8);
    CHECK_EQ(b.store.device[0].address_type, 1);
    CHECK(strcmp(b.link.name, "Old Peaky") == 0);
    CHECK(strcmp(b.link.firmware, "AR") == 0);
    CHECK_EQ(b.steps[PEAK_STEP_OPENING], 1);
    CHECK_EQ(b.steps[PEAK_STEP_SCANNING], 1);
    CHECK_EQ(b.steps[PEAK_STEP_PAIRING], 1);
    CHECK_EQ(b.steps[PEAK_STEP_UNLOCKING], 1);
    CHECK_EQ(b.steps[PEAK_STEP_ENCRYPTING], 0);
    bench_end(&b);
}

static void coming_back_by_key(void)
{
    struct bench b;
    uint32_t scans, reads;
    uint64_t t;

    bench_connected(&b, 2, SIM_PEAK_PROGRAM, NULL);
    peak_link_close(&b.link);
    sim_periph_set_pairable(bench_periph(&b, 0), false);
    scans = sim_ctrl_command_count(b.s, OP_SCAN_ENABLE);
    reads = sim_periph_att_count(bench_periph(&b, 0), 0x08); /* Read By Type: discovery */
    t = sim_now(b.s);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    CHECK_EQ(pairings(&b, 0), 1); /* the first time's */
    CHECK_EQ(sim_ctrl_command_count(b.s, OP_SCAN_ENABLE), scans);
    CHECK_EQ(sim_periph_att_count(bench_periph(&b, 0), 0x08), reads);
    CHECK(!b.link.store_changed && b.link.bonded);
    CHECK(sim_periph_encrypted(bench_periph(&b, 0)));
    CHECK(sim_now(b.s) - t < 2000);
    CHECK_EQ(sim_peak_get_stats(b.d[0])->first_seq, 0); /* numbers start over */
    bench_end(&b);
}

static void it_forgot_the_key(void)
{
    struct bench b;
    peak_remembered old;

    bench_connected(&b, 3, SIM_PEAK_TABLE, NULL);
    old = b.store.device[0];
    peak_link_close(&b.link);

    /* outside pairing mode: told to the user, and the old record kept */
    sim_periph_forget_bonds(bench_periph(&b, 0));
    sim_periph_set_pairable(bench_periph(&b, 0), false);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_NEEDS_PAIRING);
    CHECK_MEM(&b.store.device[0], &old, sizeof old);
    CHECK(!b.link.store_changed && b.store.in_use);
    CHECK(!bt_link_up(b.h));

    /* in it: pairs by itself, and the new key replaces the old */
    sim_periph_set_pairable(bench_periph(&b, 0), true);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    CHECK_EQ(pairings(&b, 0), 3);
    CHECK(b.link.store_changed);
    CHECK(memcmp(b.store.device[0].key, old.key, 16) != 0);
    CHECK_EQ(b.store.count, 1);
    bench_end(&b);
}

/* The same, but the news that the key is gone never arrives. Only the
 * version read shows that the link is plain. */
static void the_keys_refusal_is_lost(void)
{
    struct bench b;

    bench_connected(&b, 4, SIM_PEAK_TABLE, NULL);
    peak_link_close(&b.link);
    sim_periph_forget_bonds(bench_periph(&b, 0));
    sim_fault_drop_event(b.s, 0x08, SIM_ANY, 0, 1);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    CHECK_EQ(pairings(&b, 0), 2);
    CHECK(b.link.store_changed);

    /* and once more with the device out of pairing mode: no endless loop */
    peak_link_close(&b.link);
    sim_periph_forget_bonds(bench_periph(&b, 0));
    sim_periph_set_pairable(bench_periph(&b, 0), false);
    sim_fault_drop_event(b.s, 0x08, SIM_ANY, 0, 1);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_NEEDS_PAIRING);
    CHECK_EQ(pairings(&b, 0), 3);
    bench_end(&b);
}

/* Encryption came on, its event did not: no harm done. */
static void the_encryption_event_is_lost(void)
{
    struct bench b;

    bench_connected(&b, 5, SIM_PEAK_TABLE, NULL);
    peak_link_close(&b.link);
    sim_fault_drop_event(b.s, 0x08, SIM_ANY, 0, 1);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    CHECK_EQ(pairings(&b, 0), 1);
    CHECK_EQ(bench_poll(&b), 0);
    bench_end(&b);
}

static void not_in_pairing_mode(void)
{
    struct bench b;

    for (int code = 0x05; code <= 0x0F; code += 0x0A) {
        bench_begin(&b, 6);
        bench_add(&b, "Peak", SIM_PEAK_TABLE, NULL);
        sim_periph_set_pairable(bench_periph(&b, 0), false);
        sim_periph_set_insufficient_code(bench_periph(&b, 0), (uint8_t)code);
        CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_NEEDS_PAIRING);
        CHECK_EQ(b.store.count, 0);
        CHECK(!b.store.in_use && !b.link.store_changed);
        CHECK(!bt_link_up(b.h));
        CHECK_EQ(sim_ctrl_link_count(b.s), 0);
        bench_end(&b);
    }
}

static void paired_without_a_key(void)
{
    struct bench b;

    bench_begin(&b, 7);
    bench_add(&b, "Peak", SIM_PEAK_TABLE, NULL);
    sim_periph_set_key_mode(bench_periph(&b, 0), SIM_KEYS_NOT_OFFERED);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    CHECK(!b.link.bonded);
    CHECK_EQ(b.store.count, 1);
    CHECK(!b.store.device[0].has_key);
    CHECK_EQ(bench_poll(&b), 0);
    peak_link_close(&b.link);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED); /* pairs again */
    CHECK_EQ(pairings(&b, 0), 2);
    bench_end(&b);
}

/* ---- scanning and choosing ------------------------------------------------------------ */

/* Devices that must not be taken for Puffcos, one named like one. */
static void add_neighbours(struct bench *b)
{
    static const uint8_t a1[6] = {1, 2, 3, 4, 5, 6}, a2[6] = {2, 2, 3, 4, 5, 6};
    uint8_t adv[31];
    sim_periph *p;
    size_t n;

    p = sim_periph_new(b->s, a1, 0);
    n = sim_ad_flags(adv, 0, 6);
    n = sim_ad_name(adv, n, "Peak Pro", true);
    sim_periph_set_adv(p, adv, n, NULL, 0);
    sim_periph_set_rssi(p, -30);
    p = sim_periph_new(b->s, a2, 1);
    n = sim_ad_flags(adv, 0, 6);
    n = sim_ad_company(adv, n, 0x004C, (const uint8_t *)"abc", 3);
    sim_periph_set_adv(p, adv, n, NULL, 0);
}

static void who_is_a_puffco(void)
{
    struct bench b;

    bench_begin(&b, 8);
    CHECK_OUTCOME(peak_link_offer(&b.link), PEAK_NOTHING_HEARD);
    CHECK_EQ(b.link.heard, 0);
    add_neighbours(&b);
    CHECK_OUTCOME(peak_link_offer(&b.link), PEAK_NO_PUFFCO);
    CHECK_EQ(b.link.heard, 2);
    CHECK_EQ(b.link.found_count, 0);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_NO_PUFFCO);
    bench_add(&b, "Peak", SIM_PEAK_TABLE, &BY_UUID);
    CHECK_OUTCOME(peak_link_offer(&b.link), PEAK_CHOICE);
    CHECK_EQ(b.link.found_count, 1);
    CHECK_EQ(b.link.heard, 3);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    bench_end(&b);
}

static void how_long_a_scan_takes(void)
{
    struct bench b;
    uint64_t t;

    bench_begin(&b, 9);
    add_neighbours(&b);
    CHECK_EQ(bt_open(b.h), 0);
    t = sim_now(b.s);
    peak_link_offer(&b.link);
    CHECK(sim_now(b.s) - t >= 15000 && sim_now(b.s) - t < 15600);
    /* four seconds from the first Puffco */
    bench_add(&b, "Peak", SIM_PEAK_TABLE, NULL);
    t = sim_now(b.s);
    CHECK_OUTCOME(peak_link_offer(&b.link), PEAK_CHOICE);
    CHECK(sim_now(b.s) - t >= 4000 && sim_now(b.s) - t < 5500);
    /* one heard once a second, and a second one later still */
    sim_periph_set_adv_interval(bench_periph(&b, 0), 1000);
    bench_add(&b, "Far", SIM_PEAK_TABLE, NULL);
    sim_periph_set_adv_interval(bench_periph(&b, 1), 2000);
    CHECK_OUTCOME(peak_link_offer(&b.link), PEAK_CHOICE);
    CHECK_EQ(b.link.found_count, 2);
    CHECK(strcmp(b.link.found[1].name, "Far") == 0);
    bench_end(&b);
}

static void two_puffcos(void)
{
    struct bench b;
    peak_found first, second;

    bench_begin(&b, 10);
    bench_add(&b, "Near", SIM_PEAK_TABLE, NULL);
    bench_add(&b, "Away", SIM_PEAK_PROGRAM, NULL);
    sim_periph_set_answers_connections(bench_periph(&b, 1), false);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CHOICE);
    CHECK_EQ(b.link.found_count, 2);
    first = b.link.found[0];
    second = b.link.found[1];
    CHECK(strcmp(first.name, "Near") == 0 && strcmp(second.name, "Away") == 0);
    CHECK_EQ(first.rssi, -45);
    CHECK_EQ(second.rssi, -55);
    CHECK_EQ(first.address_type, 1);
    CHECK(!first.remembered && !second.remembered);
    CHECK_EQ(b.store.count, 0);
    CHECK_EQ(sim_ctrl_command_count(b.s, OP_CREATE_CONNECTION), 0);

    CHECK_OUTCOME(peak_link_pick(&b.link, &second), PEAK_UNREACHABLE);
    CHECK_EQ(b.store.count, 0);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CHOICE); /* scans again */
    CHECK_OUTCOME(peak_link_pick(&b.link, &first), PEAK_CONNECTED);
    CHECK_EQ(b.store.count, 1);
    CHECK(strcmp(b.link.name, "Near") == 0);
    bench_end(&b);
}

static void a_puffco_without_a_name(void)
{
    uint8_t adv[31];
    struct bench b;
    size_t n;

    bench_begin(&b, 11);
    bench_add(&b, "Peak", SIM_PEAK_TABLE, NULL);
    n = sim_ad_company(adv, 0, 0x0C03, NULL, 0);
    sim_periph_set_adv(bench_periph(&b, 0), adv, n, NULL, 0);
    CHECK_OUTCOME(peak_link_offer(&b.link), PEAK_CHOICE);
    CHECK(strcmp(b.link.found[0].name, "Puffco") == 0);
    bench_end(&b);
}

static void more_than_the_list_holds(void)
{
    struct bench b;

    bench_begin(&b, 12);
    for (int i = 0; i < 8; i++) {
        sim_peak_config c = {.rssi = (int8_t)(-90 + 5 * i)};

        bench_add(&b, "Peak", SIM_PEAK_TABLE, &c);
    }
    CHECK_OUTCOME(peak_link_offer(&b.link), PEAK_CHOICE);
    CHECK_EQ(b.link.found_count, PEAK_FOUND_MAX);
    for (int i = 0; i < PEAK_FOUND_MAX; i++)
        CHECK_EQ(b.link.found[i].rssi, -55 - 5 * i);
    bench_end(&b);
}

static void switching(void)
{
    struct bench b;
    peak_found f;
    uint8_t second[6];

    bench_connected(&b, 13, SIM_PEAK_TABLE, NULL);
    bench_add(&b, "Second", SIM_PEAK_PROGRAM, NULL);
    bench_address(second, 1);

    /* the offer closes the link, lists both, and changes nothing */
    CHECK_OUTCOME(peak_link_offer(&b.link), PEAK_CHOICE);
    CHECK_EQ(b.link.found_count, 2);
    CHECK(b.link.found[0].remembered && !b.link.found[1].remembered);
    CHECK(b.store.in_use);
    CHECK_EQ(b.store.count, 1);
    f = b.link.found[1];

    /* a pick that fails changes nothing either */
    sim_periph_set_pairable(bench_periph(&b, 1), false);
    CHECK_OUTCOME(peak_link_pick(&b.link, &f), PEAK_NEEDS_PAIRING);
    CHECK_EQ(b.store.count, 1);
    CHECK(b.store.in_use && memcmp(b.store.device[0].address, second, 6) != 0);
    sim_periph_set_pairable(bench_periph(&b, 1), true);
    CHECK_OUTCOME(peak_link_pick(&b.link, &f), PEAK_CONNECTED);
    CHECK_EQ(b.store.count, 2);
    CHECK_MEM(b.store.device[0].address, second, 6);

    /* back to the first: by its key */
    sim_periph_set_pairable(bench_periph(&b, 0), false);
    CHECK_OUTCOME(peak_link_offer(&b.link), PEAK_CHOICE);
    CHECK(b.link.found[0].remembered && b.link.found[1].remembered);
    f = b.link.found[0];
    CHECK_OUTCOME(peak_link_pick(&b.link, &f), PEAK_CONNECTED);
    CHECK_EQ(pairings(&b, 0), 1);
    CHECK(b.link.store_changed); /* only who comes first */
    peak_link_close(&b.link);
    CHECK_OUTCOME(peak_link_pick(&b.link, &f), PEAK_CONNECTED);
    CHECK(!b.link.store_changed);

    /* forgotten: a plain connect scans; the other, alone, comes by its key */
    peak_link_close(&b.link);
    peak_store_forget(&b.store);
    CHECK_EQ(b.store.count, 1);
    sim_periph_set_in_range(bench_periph(&b, 0), false);
    sim_periph_set_pairable(bench_periph(&b, 1), false);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    CHECK_EQ(pairings(&b, 1), 2); /* the refused one and the first */
    CHECK_MEM(b.store.device[0].address, second, 6);
    CHECK(b.store.in_use);

    CHECK_OUTCOME(peak_link_offer(&b.link), PEAK_CHOICE);
    CHECK_EQ(b.link.found_count, 1);
    sim_periph_set_in_range(bench_periph(&b, 1), false);
    CHECK_OUTCOME(peak_link_offer(&b.link), PEAK_NOTHING_HEARD);
    CHECK_EQ(b.link.found_count, 0);
    CHECK(b.store.in_use);
    bench_end(&b);
}

static void five_puffcos_four_places(void)
{
    struct bench b;
    uint8_t a[6];

    bench_begin(&b, 14);
    for (int i = 0; i < 5; i++) {
        peak_found f;

        bench_add(&b, "Peak", SIM_PEAK_TABLE, NULL);
        memset(&f, 0, sizeof f);
        bench_address(f.address, i);
        f.address_type = 1;
        CHECK_OUTCOME(peak_link_pick(&b.link, &f), PEAK_CONNECTED); /* heard or not */
    }
    CHECK_EQ(b.store.count, 4);
    for (int i = 0; i < 4; i++) {
        bench_address(a, 4 - i);
        CHECK_MEM(b.store.device[i].address, a, 6);
    }
    bench_end(&b);
}

/* ---- what goes wrong ------------------------------------------------------------------------ */

static void out_of_range(void)
{
    struct bench b;
    uint64_t t;

    bench_connected(&b, 15, SIM_PEAK_TABLE, NULL);
    CHECK_EQ(peak_mode_command(&b.link.lorax, PEAK_MODE_OFF), 0);
    for (int i = 0; i < 4 && bt_link_up(b.h); i++) {
        bt_wait(b.h, 100);
        peak_read_state(&b.link.lorax, &b.snap);
    }
    CHECK(!bt_link_up(b.h));
    CHECK_EQ(sim_peak_get_stats(b.d[0])->offs, 1);
    t = sim_now(b.s);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_UNREACHABLE);
    CHECK(sim_now(b.s) - t < 20000);
    CHECK(b.store.in_use && b.store.device[0].has_key);
    sim_periph_set_powered(bench_periph(&b, 0), true);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    bench_end(&b);
}

static void the_connection_event_is_lost(void)
{
    static const uint16_t first[] = {0x0000, 0x0040, 0x0080, 0x0100, 0x0E00};
    struct bench b;

    for (size_t i = 0; i < sizeof first / sizeof first[0]; i++) {
        bench_begin(&b, 16 + (uint32_t)i);
        sim_ctrl_set_first_handle(b.s, first[i]);
        bench_add(&b, "Peak", SIM_PEAK_TABLE, NULL);
        sim_fault_drop_event(b.s, 0x3E, 0x01, 0, 1);
        CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
        CHECK(sim_ctrl_command_count(b.s, OP_READ_RSSI) >= 1);
        CHECK_EQ(bench_poll(&b), 0);
        bench_end(&b);
    }
}

/* The app is restarted while connected: the link outlives it. */
static void a_link_from_an_earlier_run(void)
{
    for (int in_event = 0; in_event < 2; in_event++) {
        struct bench b;

        bench_connected(&b, 22, SIM_PEAK_TABLE, NULL);
        sim_ctrl_set_exists_in_event(b.s, in_event);
        bt_host_free(b.h);
        b.h = bt_host_new(&b.tp, fx_log, NULL);
        CHECK_EQ(sim_ctrl_link_count(b.s), 1);
        peak_link_init(&b.link, b.h, &b.log, &b.store);
        CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
        CHECK_EQ(sim_ctrl_link_count(b.s), 1);
        CHECK_EQ(pairings(&b, 0), 1);
        CHECK_EQ(bench_poll(&b), 0);
        bench_end(&b);
    }
}

static void the_link_vanishes_silently(void)
{
    struct bench b;
    peak_remembered old;
    uint64_t t;

    /* with a key */
    bench_connected(&b, 23, SIM_PEAK_TABLE, NULL);
    peak_link_close(&b.link);
    old = b.store.device[0];
    sim_fault_link_vanish_next(b.s);
    t = sim_now(b.s);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_UNREACHABLE);
    CHECK(sim_now(b.s) - t < 3000);
    CHECK_MEM(&b.store.device[0], &old, sizeof old);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    CHECK_EQ(pairings(&b, 0), 1);
    bench_end(&b);

    /* without one */
    bench_begin(&b, 24);
    bench_add(&b, "Peak", SIM_PEAK_TABLE, NULL);
    CHECK_OUTCOME(peak_link_offer(&b.link), PEAK_CHOICE);
    sim_fault_link_vanish_next(b.s);
    t = sim_now(b.s);
    CHECK_OUTCOME(peak_link_pick(&b.link, &b.link.found[0]), PEAK_UNREACHABLE);
    CHECK(sim_now(b.s) - t < 25000);
    CHECK_EQ(b.store.count, 0);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    bench_end(&b);
}

struct drop {
    struct bench *b;
    uint32_t after; /* commands */
    bool done;
};

static void drop_hook(void *ctx, sim_peak *d, uint8_t opcode, const char *path)
{
    struct drop *x = ctx;

    (void)opcode;
    (void)path;
    if (!x->done && sim_peak_get_stats(d)->commands > x->after) {
        x->done = true;
        sim_periph_disconnect(sim_peak_periph(d), 0x08);
    }
}

/* Cut off in the middle of the handshake, at every one of its commands. */
static void cut_off_in_the_handshake(void)
{
    for (uint32_t after = 0; after < 5; after++) {
        struct bench b;
        struct drop x = {&b, after, false};

        bench_begin(&b, 25 + after);
        bench_add(&b, "Peak", SIM_PEAK_TABLE, NULL);
        sim_peak_set_hook(b.d[0], drop_hook, &x);
        CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_UNREACHABLE);
        CHECK(x.done);
        CHECK_EQ(b.store.count, 0);
        CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
        bench_end(&b);
    }
}

static void the_controller_is_taken_away(void)
{
    struct bench b;

    /* while connected */
    bench_connected(&b, 31, SIM_PEAK_TABLE, NULL);
    sim_fault_take_away(b.s);
    CHECK_EQ(peak_read_state(&b.link.lorax, &b.snap), BT_ERR_GONE);
    CHECK(bt_is_gone(b.h) && !bt_link_up(b.h));
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    CHECK_EQ(sim_get_stats(b.s)->opens, 2);
    CHECK_EQ(b.steps[PEAK_STEP_REOPENING], 1);
    CHECK(sim_periph_encrypted(bench_periph(&b, 0)));
    CHECK_EQ(bench_poll(&b), 0);

    /* while idle: one scan finds out, the next works */
    peak_link_close(&b.link);
    sim_fault_take_away(b.s);
    CHECK_OUTCOME(peak_link_offer(&b.link), PEAK_NO_CONTROLLER);
    CHECK_OUTCOME(peak_link_offer(&b.link), PEAK_CHOICE);
    CHECK_EQ(sim_get_stats(b.s)->opens, 3);
    bench_end(&b);
}

static void take_away(void *arg)
{
    sim_fault_take_away(arg);
}

/* Taken away at some moment of a connect attempt: always the same answer. */
static void taken_away_on_the_way(void)
{
    int early = 0;

    for (uint32_t ms = 5; ms < 1500; ms += ms < 400 ? 7 : 100) {
        struct bench b;
        peak_outcome o;
        uint64_t at;

        bench_connected(&b, 32, SIM_PEAK_TABLE, NULL);
        peak_link_close(&b.link);
        at = sim_now(b.s) + ms;
        sim_after(b.s, ms, take_away, b.s);
        o = peak_link_connect(&b.link);
        /* unless it was through before its time came */
        CHECK_OUTCOME(o, sim_now(b.s) < at ? PEAK_CONNECTED : PEAK_NO_CONTROLLER);
        early += o == PEAK_NO_CONTROLLER;
        bt_wait(b.h, 2000);
        CHECK(b.store.in_use && b.store.device[0].has_key);
        CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
        bench_end(&b);
    }
    CHECK(early >= 10); /* it did happen on the way */
}

static void the_controller_cannot_be_opened(void)
{
    struct bench b;

    bench_begin(&b, 33);
    bench_add(&b, "Peak", SIM_PEAK_TABLE, NULL);
    sim_fault_open_failures(b.s, 1);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_NO_CONTROLLER);
    CHECK(!bt_is_open(b.h));
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    bench_end(&b);
}

static void not_a_peak_pro(void)
{
    static const uint8_t addr[6] = {9, 9, 9, 9, 9, 0xC9}, gap[2] = {0x00, 0x18};
    struct bench b;
    sim_periph *p;
    uint8_t adv[31];
    size_t n;

    bench_begin(&b, 34);
    p = sim_periph_new(b.s, addr, 1);
    n = sim_ad_company(adv, 0, 0x0C03, NULL, 0);
    sim_periph_set_adv(p, adv, n, NULL, 0);
    sim_gatt_service(p, gap, 2);
    sim_periph_set_pairable(p, true);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_NO_SERVICE);
    CHECK_EQ(b.store.count, 0);
    CHECK_EQ(sim_ctrl_link_count(b.s), 0);
    /* and if it would not pair, that is what the user hears about */
    sim_periph_set_pairable(p, false);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_NEEDS_PAIRING);
    bench_end(&b);
}

/* After a firmware update the handles have moved. */
static void the_handles_have_moved(void)
{
    static const int moves[] = {1, 2, 4, 7, -2, -4};

    for (size_t i = 0; i < sizeof moves / sizeof moves[0]; i++) {
        struct bench b;
        peak_handles right, *h;

        bench_connected(&b, 35, SIM_PEAK_TABLE, NULL);
        peak_link_close(&b.link);
        h = &b.store.device[0].handles;
        right = *h;
        h->command = (uint16_t)(h->command + moves[i]);
        h->reply = (uint16_t)(h->reply + moves[i]);
        h->event = (uint16_t)(h->event + moves[i]);
        h->version = (uint16_t)(h->version + moves[i]);
        h->reply_cccd = (uint16_t)(h->reply_cccd + moves[i]);
        h->event_cccd = (uint16_t)(h->event_cccd + moves[i]);
        CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
        CHECK_MEM(&b.store.device[0].handles, &right, sizeof right);
        CHECK(b.link.store_changed);
        CHECK_EQ(pairings(&b, 0), 1);
        bench_end(&b);
    }
}

/* Only the command handle is wrong: everything opens, nothing answers. */
static void commands_into_the_void(void)
{
    struct bench b;

    bench_connected(&b, 36, SIM_PEAK_TABLE, NULL);
    peak_link_close(&b.link);
    b.store.device[0].handles.command += 1;
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
    CHECK(b.link.store_changed);
    bench_end(&b);
}

/* Encrypted, and not a word from its Lorax server: that is reception, and
 * worth trying again; it is no verdict on the device. */
static void silence_is_unreachable(void)
{
    struct bench b;

    bench_connected(&b, 37, SIM_PEAK_TABLE, NULL);
    peak_link_close(&b.link);
    sim_peak_set_silent(b.d[0], true);
    CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_UNREACHABLE);
    CHECK(b.store.in_use && b.store.device[0].has_key);
    bench_end(&b);
}

static void its_own_mtu_request(void)
{
    struct bench b;

    bench_connected(&b, 38, SIM_PEAK_TABLE, NULL);
    bt_wait(b.h, 31000);
    CHECK(bt_link_up(b.h));
    CHECK_EQ(sim_periph_get_stats(bench_periph(&b, 0))->att_timeouts, 0);
    CHECK_EQ(bench_poll(&b), 0);
    bench_end(&b);
}

/* ---- loss ------------------------------------------------------------------------------------- */

static int runs_under_loss(unsigned percent, int *polls)
{
    int good = 0;

    *polls = 0;
    for (uint32_t run = 0; run < 40; run += 2) {
        struct bench b;

        bench_begin(&b, 1000 + run);
        sim_fault_reseed(b.s, 77 * run + percent);
        bench_add(&b, "Peak", run % 4 ? SIM_PEAK_TABLE : SIM_PEAK_PROGRAM, NULL);
        for (int again = 0; again < 2; again++) {
            peak_outcome o;

            if (again && !b.store.in_use) {
                /* the pairing failed: do it in peace, to have a reconnect to try */
                sim_fault_clear(b.s);
                CHECK_OUTCOME(peak_link_connect(&b.link), PEAK_CONNECTED);
            }
            peak_link_close(&b.link);
            sim_fault_loss(b.s, percent, percent, 0);
            o = peak_link_connect(&b.link);
            fx_log(NULL, peak_outcome_name(o));
            if (o != PEAK_CONNECTED)
                continue;
            good++;
            memset(&b.snap, 0, sizeof b.snap);
            if (bench_poll(&b) == 0 && b.snap.have == 0x1BFFF)
                (*polls)++;
            peak_mode_command(&b.link.lorax, PEAK_MODE_START);
            peak_mode_command(&b.link.lorax, PEAK_MODE_ABORT);
            peak_write_stealth(&b.link.lorax, true);
            CHECK(sim_peak_get_stats(b.d[0])->starts <= (uint32_t)again + 1);
        }
        sim_fault_clear(b.s);
        fx_check_host(b.s);
        bt_host_free(b.h);
        sim_free(b.s);
        sim_peak_free(b.d[0]);
    }
    return good;
}

static void a_fifth_lost(void)
{
    int polls, good = runs_under_loss(20, &polls);

    printf("     20 %% lost: %d of 40 connected, %d whole polls\n", good, polls);
    CHECK(good >= 38);
    CHECK(polls >= 30);
}

static void a_third_lost(void)
{
    int polls, good = runs_under_loss(35, &polls);

    printf("     35 %% lost: %d of 40 connected, %d whole polls\n", good, polls);
    CHECK(good >= 32);
}

int main(void)
{
    RUN(first_pairing);
    RUN(coming_back_by_key);
    RUN(it_forgot_the_key);
    RUN(the_keys_refusal_is_lost);
    RUN(the_encryption_event_is_lost);
    RUN(not_in_pairing_mode);
    RUN(paired_without_a_key);
    RUN(who_is_a_puffco);
    RUN(how_long_a_scan_takes);
    RUN(two_puffcos);
    RUN(a_puffco_without_a_name);
    RUN(more_than_the_list_holds);
    RUN(switching);
    RUN(five_puffcos_four_places);
    RUN(out_of_range);
    RUN(the_connection_event_is_lost);
    RUN(a_link_from_an_earlier_run);
    RUN(the_link_vanishes_silently);
    RUN(cut_off_in_the_handshake);
    RUN(the_controller_is_taken_away);
    RUN(taken_away_on_the_way);
    RUN(the_controller_cannot_be_opened);
    RUN(not_a_peak_pro);
    RUN(the_handles_have_moved);
    RUN(commands_into_the_void);
    RUN(silence_is_unreachable);
    RUN(its_own_mtu_request);
    RUN(a_fifth_lost);
    RUN(a_third_lost);
    return tk_finish("link");
}
