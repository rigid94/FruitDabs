/*
 * The stack against the simulator, part one: bring-up, scanning, making
 * and closing the link, encryption, pairing, ATT and GATT. Part two
 * (test_faults.c) holds the transport-level faults and the loss runs.
 */
#include "fixture.h"

/* ---- bring-up ------------------------------------------------------------ */

static void test_bring_up(void)
{
    static const uint8_t mask[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x1F, 0x00, 0x20};
    static const uint8_t le_mask[8] = {0x1F, 0, 0, 0, 0, 0, 0, 0};
    static const uint8_t own[6] = {0x21, 0x43, 0x65, 0x87, 0xA9, 0xCB};
    struct world w;
    uint8_t p[16], addr[6];

    fx_world(&w, 1);
    sim_ctrl_set_address(w.s, own);
    CHECK_EQ(bt_open(w.h), BT_OK);
    CHECK(bt_is_open(w.h));
    /* exactly the four commands, once each, and nothing else */
    CHECK_EQ(sim_ctrl_opcodes_seen(w.s), 4);
    CHECK_EQ(fx_commands(&w, 0x1009), 1);
    CHECK_EQ(fx_commands(&w, 0x0C01), 1);
    CHECK_EQ(fx_commands(&w, 0x2001), 1);
    CHECK_EQ(fx_commands(&w, 0x2002), 1);
    CHECK_EQ(fx_commands(&w, 0x1005), 0);
    CHECK_EQ(fx_commands(&w, 0x0C03), 0);
    CHECK_EQ(sim_ctrl_last_command(w.s, 0x0C01, p, sizeof p), 8);
    CHECK_MEM(p, mask, 8);
    CHECK_EQ(sim_ctrl_last_command(w.s, 0x2001, p, sizeof p), 8);
    CHECK_MEM(p, le_mask, 8);
    CHECK(bt_own_address(w.h, addr));
    CHECK_MEM(addr, own, 6);
    CHECK_EQ(bt_acl_length(w.h), 27);
    CHECK_EQ(sim_get_stats(w.s)->opens, 1);
    /* opening an open stack does nothing */
    CHECK_EQ(bt_open(w.h), BT_OK);
    CHECK_EQ(sim_get_stats(w.s)->opens, 1);
    CHECK_EQ(sim_get_stats(w.s)->commands, 4);
    fx_end(&w);
}

/* A controller that shares its BR/EDR buffers reports an LE length of 0. */
static void test_bring_up_shared_buffers(void)
{
    struct world w;
    uint8_t value[120];

    fx_world(&w, 2);
    sim_ctrl_set_le_buffers(w.s, 0, 0);
    sim_ctrl_set_classic_buffers(w.s, 64, 2);
    CHECK_EQ(bt_open(w.h), BT_OK);
    CHECK_EQ(fx_commands(&w, 0x1005), 1);
    CHECK_EQ(bt_acl_length(w.h), 64);
    /* and the length is really used: a long write arrives whole, in
     * packets the controller accepts (fx_end checks length and window) */
    fx_connect(&w);
    CHECK_EQ(bt_att_mtu(w.h), 185);
    for (size_t i = 0; i < sizeof value; i++)
        value[i] = (uint8_t)(i ^ 0x5A);
    CHECK_EQ(bt_gatt_write(w.h, H_BIG, value, sizeof value), BT_OK);
    CHECK_EQ(w.g.big_len, sizeof value);
    CHECK_MEM(w.g.big, value, sizeof value);
    CHECK(sim_get_stats(w.s)->acl_from_host < 8); /* 27-byte packets would take more */
    fx_end(&w);

    /* a length beyond what LE allows is capped at 251 */
    fx_world(&w, 2);
    sim_ctrl_set_le_buffers(w.s, 0, 0);
    sim_ctrl_set_classic_buffers(w.s, 1021, 6);
    CHECK_EQ(bt_open(w.h), BT_OK);
    CHECK_EQ(bt_acl_length(w.h), 251);
    fx_end(&w);

    /* a length below the LE minimum is not believed */
    fx_world(&w, 2);
    sim_ctrl_set_le_buffers(w.s, 12, 3);
    CHECK_EQ(bt_open(w.h), BT_OK);
    CHECK_EQ(bt_acl_length(w.h), 27);
    fx_end(&w);
}

/* No answer is fatal: with every one lost the defaults stand, and the
 * address is asked for again when pairing needs it. */
static void test_bring_up_all_answers_lost(void)
{
    struct world w;
    bt_bond bond;
    uint8_t addr[6];
    uint64_t t0;

    fx_world(&w, 3);
    sim_fault_drop_event(w.s, 0x0E, SIM_ANY, 0, SIM_FOREVER);
    t0 = fx_now(&w);
    CHECK_EQ(bt_open(w.h), BT_OK);
    CHECK(fx_now(&w) - t0 <= 4000);
    CHECK(bt_is_open(w.h));
    CHECK_EQ(bt_acl_length(w.h), 27);
    CHECK(!bt_own_address(w.h, addr));
    CHECK_EQ(fx_commands(&w, 0x1009), 3);
    CHECK_EQ(fx_commands(&w, 0x0C01), 3);
    CHECK_EQ(fx_commands(&w, 0x2001), 3);
    CHECK_EQ(fx_commands(&w, 0x2002), 3);
    CHECK_EQ(fx_commands(&w, 0x1005), 0);
    CHECK_EQ(bt_get_counters(w.h)->commands_unanswered, 4);

    sim_fault_clear(w.s);
    fx_connect(&w);
    fx_pair(&w, &bond);
    CHECK_EQ(fx_commands(&w, 0x1009), 4);
    CHECK(bt_own_address(w.h, addr));
    CHECK_EQ(sim_periph_get_stats(w.g.p)->confirm_failures, 0);
    fx_end(&w);
}

static void test_bring_up_first_answers_lost(void)
{
    struct world w;
    uint8_t addr[6];

    fx_world(&w, 4);
    sim_ctrl_set_le_buffers(w.s, 27, 2);
    sim_fault_drop_every(w.s, 2, 0, 0); /* every second event */
    CHECK_EQ(bt_open(w.h), BT_OK);
    CHECK(bt_own_address(w.h, addr));
    CHECK(bt_get_counters(w.h)->commands_resent >= 1);
    CHECK_EQ(bt_get_counters(w.h)->commands_unanswered, 0);
    fx_end(&w);
}

/* ---- scanning -------------------------------------------------------------- */

static const bt_scan_device *scan_find(struct world *w, const uint8_t addr[6])
{
    for (int i = 0; i < bt_scan_count(w->h); i++)
        if (memcmp(bt_scan_get(w->h, i)->addr, addr, 6) == 0)
            return bt_scan_get(w->h, i);
    return NULL;
}

static void test_scan_merges_what_it_hears(void)
{
    static const uint8_t a_uuid[6] = {0x11, 0, 0, 0, 0, 0xE1}, a_name[6] = {0x12, 0, 0, 0, 0, 0xE2};
    static const uint8_t a_other[6] = {0x13, 0, 0, 0, 0, 0xE3};
    static const uint8_t params[7] = {0x01, 0x60, 0x00, 0x30, 0x00, 0x00, 0x00};
    static const uint8_t on[2] = {0x01, 0x00}, off[2] = {0x00, 0x00};
    struct world w;
    struct gadget weak;
    sim_periph *with_uuid, *speaker, *beacon;
    const bt_scan_device *d;
    uint8_t adv[31], rsp[31], uuid[16], p[8];
    size_t n, r;

    fx_start(&w, 10);
    fx_uuid(uuid, 0);
    /* a second gadget, further away, with a name of its own in UTF-8 */
    fx_gadget(&w, &weak, FX_ADDR_OTHER, 1, "Zo\xC3\xAB's");
    sim_periph_set_rssi(weak.p, -80);
    /* a device that shows the service UUID and no company id */
    with_uuid = sim_periph_new(w.s, a_uuid, 0);
    n = sim_ad_flags(adv, 0, 0x06);
    n = sim_ad_uuid128(adv, n, uuid);
    n = sim_ad_name(adv, n, "Beta", false);
    sim_periph_set_adv(with_uuid, adv, n, NULL, 0);
    /* a name and nothing else, both reports in one event */
    speaker = sim_periph_new(w.s, a_name, 0);
    n = sim_ad_flags(adv, 0, 0x06);
    r = sim_ad_name(rsp, 0, "Speaker", true);
    sim_periph_set_adv(speaker, adv, n, rsp, r);
    sim_periph_set_reports_combined(speaker, true);
    /* another maker's beacon, not connectable */
    beacon = sim_periph_new(w.s, a_other, 1);
    n = sim_ad_company(adv, 0, 0x004C, (const uint8_t *)"\x02\x15", 2);
    sim_periph_set_adv(beacon, adv, n, NULL, 0);
    sim_periph_set_connectable(beacon, false);

    CHECK_EQ(bt_scan_start(w.h, uuid), BT_OK);
    CHECK(sim_ctrl_scanning(w.s));
    /* off first, then the parameters, then on with duplicates wanted */
    CHECK_EQ(fx_commands(&w, 0x200C), 2);
    CHECK_EQ(fx_commands(&w, 0x200B), 1);
    CHECK_EQ(sim_ctrl_last_command(w.s, 0x200B, p, sizeof p), 7);
    CHECK_MEM(p, params, 7);
    CHECK_EQ(sim_ctrl_last_command(w.s, 0x200C, p, sizeof p), 2);
    CHECK_MEM(p, on, 2);

    CHECK_EQ(bt_scan_listen(w.h, 1000), 5);
    CHECK_EQ(bt_scan_count(w.h), 5);

    d = scan_find(&w, FX_ADDR_GADGET);
    CHECK(d != NULL);
    if (d) {
        /* company id and name came in different reports */
        CHECK(d->has_company);
        CHECK_EQ(d->company, 0x0C03);
        CHECK(strcmp(d->name, "Gadget") == 0);
        CHECK(!d->has_uuid);
        CHECK(d->connectable);
        CHECK_EQ(d->addr_type, 1);
        CHECK_EQ(d->rssi, -48); /* the best of reports that varied */
        CHECK(d->reports >= 10);
    }
    d = scan_find(&w, FX_ADDR_OTHER);
    CHECK(d != NULL);
    if (d) {
        CHECK(strcmp(d->name, "Zo\xC3\xAB's") == 0);
        CHECK_EQ(d->rssi, -80);
        CHECK(d->has_company);
    }
    d = scan_find(&w, a_uuid);
    CHECK(d != NULL);
    if (d) {
        CHECK(d->has_uuid);
        CHECK(!d->has_company);
        CHECK(strcmp(d->name, "Beta") == 0);
        CHECK_EQ(d->addr_type, 0);
    }
    d = scan_find(&w, a_name);
    CHECK(d != NULL);
    if (d) {
        CHECK(strcmp(d->name, "Speaker") == 0);
        CHECK(!d->has_company);
        CHECK(!d->has_uuid);
    }
    d = scan_find(&w, a_other);
    CHECK(d != NULL);
    if (d) {
        CHECK(d->has_company);
        CHECK_EQ(d->company, 0x004C);
        CHECK(!d->connectable);
        CHECK_EQ(d->name[0], 0);
    }

    bt_scan_stop(w.h);
    CHECK(!sim_ctrl_scanning(w.s));
    CHECK_EQ(sim_ctrl_last_command(w.s, 0x200C, p, sizeof p), 2);
    CHECK_MEM(p, off, 2);
    /* the result stays readable until the next scan */
    CHECK_EQ(bt_scan_count(w.h), 5);

    /* without a UUID to watch for, nobody has "the" UUID */
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_OK);
    CHECK_EQ(bt_scan_count(w.h), 0);
    CHECK_EQ(bt_scan_listen(w.h, 500), 5);
    d = scan_find(&w, a_uuid);
    CHECK(d && !d->has_uuid);
    bt_scan_stop(w.h);
    fx_end(&w);
}

/* A lost report: the name can be missing while the rest is there. */
static void test_scan_with_reports_lost(void)
{
    struct world w;
    const bt_scan_device *d;

    fx_start(&w, 11);
    sim_periph_set_in_range(w.g.p, false);
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_OK);
    /* the gadget's two reports alternate; every second event is lost,
     * which is every scan response */
    sim_fault_drop_every(w.s, 2, 0, 0);
    sim_periph_set_in_range(w.g.p, true);
    CHECK_EQ(bt_scan_listen(w.h, 1000), 1);
    d = bt_scan_get(w.h, 0);
    CHECK(d && d->has_company && d->name[0] == 0);
    /* with other reports lost instead, the name comes in later */
    sim_fault_drop_every(w.s, 3, 0, 0);
    CHECK_EQ(bt_scan_listen(w.h, 1000), 1);
    CHECK(d && d->has_company && strcmp(d->name, "Gadget") == 0);
    bt_scan_stop(w.h);
    fx_end(&w);
}

/* Reports left in the receive path by an earlier scan say who was there
 * then. The device has gone since; the new scan must not list it. */
static void test_scan_discards_stale_reports(void)
{
    struct world w;
    uint8_t report[14] = {0x02, 0x01, 0x00, 0x01, 9, 9, 9, 9, 9, 9, 0x02, 0x01, 0x06, 0xC0};

    fx_start(&w, 12);
    sim_ctrl_leave_scan_running(w.s);
    sim_advance(w.s, 400); /* reports pile up while nobody listens */
    sim_periph_set_powered(w.g.p, false);
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_OK);
    CHECK_EQ(bt_scan_listen(w.h, 800), 0);
    CHECK(bt_get_counters(w.h)->adv_reports_stale >= 4);
    CHECK_EQ(bt_get_counters(w.h)->adv_reports, 0);
    bt_scan_stop(w.h);

    /* and a report that turns up after the scan was stopped is not kept
     * for the next one either */
    fx_inject_event(&w, 0x3E, report, sizeof report);
    bt_wait(w.h, 20);
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_OK);
    CHECK_EQ(bt_scan_listen(w.h, 300), 0);
    bt_scan_stop(w.h);
    fx_end(&w);
}

static void test_scan_tolerates_lost_answers(void)
{
    struct world w;

    /* the enable's first answer is lost; the resend is told "already scanning" */
    fx_start(&w, 13);
    sim_fault_drop_event(w.s, 0x0E, 0x200C, 1, 1);
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_OK);
    CHECK_EQ(fx_commands(&w, 0x200C), 3);
    CHECK_EQ(bt_scan_listen(w.h, 500), 1);
    bt_scan_stop(w.h);
    fx_end(&w);

    /* no answer to any of the three: the reports show that it runs */
    fx_start(&w, 13);
    sim_fault_drop_event(w.s, 0x0E, SIM_ANY, 0, SIM_FOREVER);
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_OK);
    CHECK_EQ(bt_scan_listen(w.h, 500), 1);
    bt_scan_stop(w.h);
    CHECK(!sim_ctrl_scanning(w.s));
    fx_end(&w);

    /* a scan left running by an earlier run does not get in the way */
    fx_start(&w, 13);
    sim_ctrl_leave_scan_running(w.s);
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_OK);
    CHECK_EQ(bt_scan_listen(w.h, 500), 1);
    bt_scan_stop(w.h);
    fx_end(&w);
}

/* Any error on the enable other than Command Disallowed fails the scan. */
static void test_scan_enable_refused(void)
{
    struct world w;
    struct fx_later refusal = {&w, {0x0E, 0x04, 0x01, 0x0C, 0x20, 0x0D}, 6};

    fx_start(&w, 14);
    sim_fault_drop_event(w.s, 0x0E, 0x200C, 1, SIM_FOREVER);
    sim_after(w.s, 50, fx_later_event, &refusal);
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_ERR_REFUSED);
    CHECK_EQ(bt_last_hci_status(w.h), 0x0D);
    CHECK_EQ(bt_scan_listen(w.h, 300), 0);
    fx_end(&w);
}

/* Zero devices of any kind is its own answer (the sign of a dead radio). */
static void test_scan_hears_nothing(void)
{
    struct world w;

    fx_start(&w, 15);
    sim_periph_set_in_range(w.g.p, false);
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_OK);
    CHECK_EQ(bt_scan_listen(w.h, 2000), 0);
    CHECK_EQ(bt_get_counters(w.h)->adv_reports, 0);
    bt_scan_stop(w.h);
    fx_end(&w);
}

static size_t put_report(uint8_t *ev, size_t at, uint8_t type, uint8_t last_addr_byte,
                         const uint8_t *data, uint8_t dlen, int8_t rssi)
{
    ev[at++] = type;
    ev[at++] = 0x01;
    memset(ev + at, 0x77, 5);
    ev[at + 5] = last_addr_byte;
    at += 6;
    ev[at++] = dlen;
    memcpy(ev + at, data, dlen);
    at += dlen;
    ev[at++] = (uint8_t)rssi;
    return at;
}

static const bt_scan_device *scan_find_last(struct world *w, uint8_t last_addr_byte)
{
    uint8_t addr[6] = {0x77, 0x77, 0x77, 0x77, 0x77, last_addr_byte};
    return scan_find(w, addr);
}

/* Every length in a report is checked against the event's own. */
static void test_scan_malformed_reports(void)
{
    static const uint8_t flags[3] = {0x02, 0x01, 0x06};
    static const uint8_t runs_past[4] = {0x05, 0x09, 'A', 'B'};
    static const uint8_t zero_len[6] = {0x02, 0x01, 0x06, 0x00, 0x09, 'X'};
    struct world w;
    const bt_scan_device *d;
    uint8_t ev[200], longname[40];
    size_t n;

    fx_start(&w, 16);
    sim_periph_set_powered(w.g.p, false);
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_OK);

    /* two reports announced, one present: the one is kept */
    ev[0] = 0x02;
    ev[1] = 2;
    n = put_report(ev, 2, 0x00, 1, flags, 3, -50);
    fx_inject_event(&w, 0x3E, ev, n);
    bt_scan_listen(w.h, 10);
    CHECK(scan_find_last(&w, 1) != NULL);
    CHECK_EQ(bt_get_counters(w.h)->adv_reports_bad, 1);

    /* a data length that runs past the event */
    ev[1] = 1;
    n = put_report(ev, 2, 0x00, 2, flags, 3, -50);
    ev[2 + 8] = 40;
    fx_inject_event(&w, 0x3E, ev, n);
    bt_scan_listen(w.h, 10);
    CHECK(scan_find_last(&w, 2) == NULL);
    CHECK_EQ(bt_get_counters(w.h)->adv_reports_bad, 2);

    /* the report cut off before its RSSI */
    n = put_report(ev, 2, 0x00, 3, flags, 3, -50);
    fx_inject_event(&w, 0x3E, ev, n - 1);
    bt_scan_listen(w.h, 10);
    CHECK(scan_find_last(&w, 3) == NULL);
    CHECK_EQ(bt_get_counters(w.h)->adv_reports_bad, 3);

    /* nothing but the subevent code, and a count of zero */
    fx_inject_event(&w, 0x3E, ev, 1);
    ev[1] = 0;
    fx_inject_event(&w, 0x3E, ev, 2);
    bt_scan_listen(w.h, 10);
    CHECK_EQ(bt_get_counters(w.h)->adv_reports_bad, 3);

    /* a structure that runs past the data: the device is heard, nameless */
    ev[1] = 1;
    n = put_report(ev, 2, 0x00, 4, runs_past, sizeof runs_past, -50);
    fx_inject_event(&w, 0x3E, ev, n);
    /* a zero length ends the list */
    n = put_report(ev, 2, 0x00, 5, zero_len, sizeof zero_len, -50);
    fx_inject_event(&w, 0x3E, ev, n);
    /* a name longer than any name may be */
    longname[0] = 39;
    longname[1] = 0x09;
    memset(longname + 2, 'n', 38);
    n = put_report(ev, 2, 0x04, 6, longname, 40, 127);
    fx_inject_event(&w, 0x3E, ev, n);
    bt_scan_listen(w.h, 10);
    d = scan_find_last(&w, 4);
    CHECK(d && d->name[0] == 0);
    d = scan_find_last(&w, 5);
    CHECK(d && d->name[0] == 0 && d->connectable);
    d = scan_find_last(&w, 6);
    CHECK(d && strlen(d->name) == 31);
    CHECK(d && !d->connectable);       /* only a scan response was heard       */
    CHECK(d && d->rssi == -127);       /* 127 means "no reading", not the best */
    CHECK_EQ(bt_scan_count(w.h), 4);
    bt_scan_stop(w.h);
    fx_end(&w);
}

static void test_scan_table_full(void)
{
    static const uint8_t flags[3] = {0x02, 0x01, 0x06};
    struct world w;
    uint8_t ev[40];

    fx_start(&w, 17);
    sim_periph_set_powered(w.g.p, false);
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_OK);
    for (int i = 0; i < 45; i++) {
        size_t n;

        ev[0] = 0x02;
        ev[1] = 1;
        n = put_report(ev, 2, 0x00, (uint8_t)i, flags, 3, -60);
        fx_inject_event(&w, 0x3E, ev, n);
        bt_scan_listen(w.h, 2);
    }
    CHECK_EQ(bt_scan_count(w.h), BT_SCAN_MAX_DEVICES);
    CHECK_EQ(bt_scan_overflow(w.h), 5);
    CHECK(bt_scan_get(w.h, 40) == NULL);
    CHECK(bt_scan_get(w.h, -1) == NULL);
    bt_scan_stop(w.h);
    fx_end(&w);
}

/* ---- connecting ---------------------------------------------------------------- */

static void test_connect(void)
{
    struct world w;
    const bt_scan_device *d;
    uint8_t want[25] = {0x60, 0x00, 0x30, 0x00, 0x00, 0x01, 0, 0, 0, 0, 0, 0, 0x00,
                        0x18, 0x00, 0x28, 0x00, 0x00, 0x00, 0xC8, 0x00, 0x00, 0x00, 0x00, 0x00};
    uint8_t p[32];

    fx_start(&w, 20);
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_OK);
    CHECK_EQ(bt_scan_listen(w.h, 300), 1);
    d = bt_scan_get(w.h, 0);
    /* the address and its type go from the report into the command */
    CHECK_EQ(bt_connect(w.h, d->addr, d->addr_type), BT_OK);
    CHECK(!sim_ctrl_scanning(w.s)); /* connecting ends the scan */
    CHECK(bt_link_up(w.h));
    CHECK(!bt_link_encrypted(w.h));
    CHECK_EQ(bt_link_handle(w.h), 0x0040);
    CHECK_EQ(sim_periph_handle(w.g.p), 0x0040);
    CHECK(sim_periph_connected(w.g.p));
    memcpy(want + 6, FX_ADDR_GADGET, 6);
    CHECK_EQ(sim_ctrl_last_command(w.s, 0x200D, p, sizeof p), 25);
    CHECK_MEM(p, want, 25);
    CHECK_EQ(fx_commands(&w, 0x200D), 1);
    CHECK_EQ(fx_commands(&w, 0x200E), 0);
    CHECK_EQ(bt_get_counters(w.h)->links_made, 1);
    CHECK_EQ(bt_get_counters(w.h)->links_found_by_asking, 0);
    /* one link at a time */
    CHECK_EQ(bt_connect(w.h, FX_ADDR_OTHER, 1), BT_ERR_BUSY);
    CHECK_EQ(fx_commands(&w, 0x200D), 1);
    fx_end(&w);
}

/* The device's own MTU request leaves before the host hears of the link.
 * It must be answered all the same: 31 s later the link is still there. */
static void test_device_request_before_the_link_is_known(void)
{
    static const uint8_t answer[3] = {0x03, 185, 0};
    struct world w;
    uint8_t pdu[8];

    fx_start(&w, 21);
    sim_periph_set_mtu_request(w.g.p, true, 131);
    fx_connect(&w);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->mtu_requests_sent, 1); /* sent already */
    CHECK_EQ(bt_wait(w.h, 20), BT_OK);
    CHECK_EQ(sim_periph_host_answers(w.g.p), 1);
    CHECK_EQ(sim_periph_host_answer(w.g.p, 0, pdu, sizeof pdu), 3);
    CHECK_MEM(pdu, answer, 3);
    CHECK_EQ(bt_att_mtu(w.h), 131); /* the smaller of the two */
    CHECK_EQ(sim_periph_mtu(w.g.p), 131);
    CHECK_EQ(bt_wait(w.h, 31000), BT_OK);
    CHECK(bt_link_up(w.h));
    CHECK(sim_periph_connected(w.g.p));
    CHECK_EQ(sim_periph_get_stats(w.g.p)->att_timeouts, 0);
    fx_end(&w);

    /* the simulator does drop a link whose request goes unanswered: here
     * the host's answer never reaches the device */
    fx_start(&w, 21);
    sim_fault_drop_acl_to_device(w.s, 0, SIM_FOREVER);
    fx_connect(&w);
    CHECK_EQ(bt_wait(w.h, 31000), BT_ERR_LINK_DOWN);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->att_timeouts, 1);
    CHECK_EQ(bt_link_down_reason(w.h), 0x13);
    fx_end(&w);
}

/* The controller has the link and the host never hears of it. */
static void test_connect_event_lost(void)
{
    struct world w;
    uint8_t buf[8];
    size_t len = 0;
    uint64_t t0;

    /* the handle is learned from the data that already came on it */
    fx_start(&w, 22);
    sim_fault_drop_event(w.s, 0x3E, 0x01, 0, 1);
    t0 = fx_now(&w);
    fx_connect(&w);
    CHECK(fx_now(&w) - t0 < 10000);
    CHECK_EQ(bt_get_counters(w.h)->links_found_by_asking, 1);
    CHECK(sim_get_stats(w.s)->rssi_probes >= 1);
    CHECK_EQ(fx_commands(&w, 0x200E), 1);
    CHECK_EQ(bt_link_handle(w.h), sim_periph_handle(w.g.p));
    /* what the device asked before we knew of the link is answered now */
    CHECK(bt_get_counters(w.h)->att_served >= 1);
    CHECK_EQ(bt_att_mtu(w.h), 185);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(len, 4);
    CHECK_EQ(bt_wait(w.h, 31000), BT_OK);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->att_timeouts, 0);
    fx_end(&w);

    /* a silent device: the handle is found by sweeping, wherever the
     * controller keeps its handles */
    {
        static const uint16_t first[] = {0x0003, 0x0040, 0x0085, 0x010A, 0x0200, 0x080F, 0x0E05};

        for (size_t i = 0; i < sizeof first / sizeof first[0]; i++) {
            fx_start(&w, 22);
            sim_ctrl_set_first_handle(w.s, first[i]);
            sim_periph_set_mtu_request(w.g.p, false, 0);
            sim_periph_set_security_request(w.g.p, false);
            sim_fault_drop_event(w.s, 0x3E, 0x01, 0, 1);
            fx_connect(&w);
            CHECK_EQ(bt_link_handle(w.h), first[i]);
            CHECK_EQ(bt_get_counters(w.h)->links_found_by_asking, 1);
            CHECK_EQ(sim_get_stats(w.s)->rssi_probes, 16 * i + (first[i] & 0x0F) + 1);
            CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
            fx_end(&w);
        }
    }

    /* the sweep itself loses answers */
    fx_start(&w, 22);
    sim_periph_set_mtu_request(w.g.p, false, 0);
    sim_periph_set_security_request(w.g.p, false);
    sim_fault_drop_event(w.s, 0x3E, 0x01, 0, 1);
    sim_fault_drop_event(w.s, 0x0E, 0x1405, 16, 1); /* the answer for the right handle */
    fx_connect(&w);
    CHECK_EQ(bt_link_handle(w.h), 0x0040);
    fx_end(&w);
}

/* The Command Status of the creation is lost, and the command goes out twice. */
static void test_connect_command_status_lost(void)
{
    struct world w;

    /* the first copy is still pending: the second is told Command Disallowed */
    fx_start(&w, 23);
    sim_periph_set_in_range(w.g.p, false);
    sim_after(w.s, 700, fx_later_in_range, &w);
    sim_fault_drop_event(w.s, 0x0F, 0x200D, 0, 1);
    fx_connect(&w);
    CHECK_EQ(fx_commands(&w, 0x200D), 2);
    CHECK_EQ(fx_commands(&w, 0x200E), 0);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->connections, 1);
    fx_end(&w);

    /* the first copy has made the link already: the second is told the
     * connection exists, and it is our own, not a stale one */
    fx_start(&w, 23);
    sim_fault_drop_event(w.s, 0x0F, 0x200D, 0, 1);
    fx_connect(&w);
    CHECK_EQ(fx_commands(&w, 0x200D), 2);
    CHECK_EQ(bt_get_counters(w.h)->stale_links_dropped, 0);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->connections, 1);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->disconnections, 0);
    fx_end(&w);

    /* no Command Status at all: the creation ran all the same */
    fx_start(&w, 23);
    sim_fault_drop_event(w.s, 0x0F, 0x200D, 0, SIM_FOREVER);
    fx_connect(&w);
    fx_end(&w);
}

/* The first copy made the link, and both its status and its Connection
 * Complete were lost. All the second copy hears is "the connection
 * exists", which is also what a link left by an earlier run sounds like.
 * It is closed, and the attempt that follows is not counted. */
static void test_connect_own_copy_cannot_be_told_from_a_stale_link(void)
{
    struct world w;
    uint8_t buf[8];
    size_t len = 0;

    fx_start(&w, 26);
    sim_fault_drop_event(w.s, 0x0F, 0x200D, 0, 1);
    sim_fault_drop_event(w.s, 0x3E, 0x01, 0, 1);
    fx_connect(&w);
    CHECK_EQ(fx_commands(&w, 0x200D), 3);
    CHECK_EQ(bt_get_counters(w.h)->stale_links_dropped, 1);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->connections, 2);
    CHECK_EQ(sim_ctrl_link_count(w.s), 1);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    fx_end(&w);

    /* after a real stale link, which used up the one restart there is: a
     * third attempt */
    fx_start(&w, 26);
    fx_connect(&w);
    bt_close(w.h); /* walk away from the link */
    CHECK_EQ(bt_open(w.h), BT_OK);
    sim_fault_drop_event(w.s, 0x0F, 0x200D, 1, 1);
    sim_fault_drop_event(w.s, 0x3E, 0x01, 0, 1);
    fx_connect(&w);
    CHECK_EQ(fx_commands(&w, 0x200D), 1 + 1 + 2 + 1);
    CHECK_EQ(bt_get_counters(w.h)->stale_links_dropped, 2);
    CHECK_EQ(sim_ctrl_link_count(w.s), 1);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    fx_end(&w);

    /* but not a fourth: when it happens every time the attempt fails, and
     * no link is left */
    fx_start(&w, 26);
    sim_fault_drop_event(w.s, 0x0F, 0x200D, 0, 1); /* the 1st status */
    sim_fault_drop_event(w.s, 0x0F, 0x200D, 1, 1); /* the 3rd        */
    sim_fault_drop_event(w.s, 0x0F, 0x200D, 2, 1); /* the 5th        */
    sim_fault_drop_event(w.s, 0x3E, 0x01, 0, SIM_FOREVER);
    CHECK_EQ(bt_connect(w.h, w.g.addr, w.g.addr_type), BT_ERR_REFUSED);
    CHECK_EQ(bt_last_hci_status(w.h), 0x0B);
    CHECK_EQ(fx_commands(&w, 0x200D), 6);
    CHECK(!bt_link_up(w.h));
    CHECK_EQ(sim_ctrl_link_count(w.s), 0);
    CHECK(!sim_periph_connected(w.g.p));
    fx_end(&w);
}

/* Looking for a link by asking: a handle whose answer was lost is asked
 * about again. "No answer" is not "no link". */
static void test_connect_search_asks_again(void)
{
    struct world w;

    fx_start(&w, 27);
    sim_periph_set_mtu_request(w.g.p, false, 0); /* no data to give the handle away */
    sim_periph_set_security_request(w.g.p, false);
    sim_fault_drop_event(w.s, 0x3E, 0x01, 0, 1);
    /* sixteen handles from 0x0000 answer; both answers about 0x0040 are lost */
    sim_fault_drop_event(w.s, 0x0E, 0x1405, 16, 2);
    fx_connect(&w);
    CHECK_EQ(bt_link_handle(w.h), 0x0040);
    CHECK_EQ(bt_get_counters(w.h)->links_found_by_asking, 1);
    /* the whole sweep, 0x0040 twice in it, and then 0x0040 once more */
    CHECK_EQ(sim_get_stats(w.s)->rssi_probes, 7 * 16 + 1 + 1);
    fx_end(&w);

    /* lost four times over: the search gives up, as it must at some point */
    fx_start(&w, 27);
    sim_periph_set_mtu_request(w.g.p, false, 0);
    sim_periph_set_security_request(w.g.p, false);
    sim_fault_drop_event(w.s, 0x3E, 0x01, 0, 1);
    sim_fault_drop_event(w.s, 0x0E, 0x1405, 16, 2);  /* first pass  */
    sim_fault_drop_event(w.s, 0x0E, 0x1405, 16 + 95, SIM_FOREVER); /* and every later pass */
    CHECK_EQ(bt_connect(w.h, w.g.addr, w.g.addr_type), BT_ERR_NO_ANSWER);
    CHECK_EQ(sim_get_stats(w.s)->rssi_probes, 7 * 16 + 1 + 3 * 2);
    /* the link is there all the same, and the next attempt deals with it */
    CHECK(sim_periph_connected(w.g.p));
    sim_fault_clear(w.s);
    fx_connect(&w);
    CHECK_EQ(bt_get_counters(w.h)->stale_links_dropped, 1);
    fx_end(&w);
}

static void test_connect_no_answer(void)
{
    struct world w;
    uint64_t t0;

    /* out of range */
    fx_start(&w, 24);
    sim_periph_set_in_range(w.g.p, false);
    t0 = fx_now(&w);
    CHECK_EQ(bt_connect(w.h, w.g.addr, w.g.addr_type), BT_ERR_NO_ANSWER);
    CHECK(fx_now(&w) - t0 >= 8000 && fx_now(&w) - t0 <= 9200);
    CHECK(!bt_link_up(w.h));
    CHECK_EQ(fx_commands(&w, 0x200D), 1); /* one attempt: there is nothing to start over */
    CHECK_EQ(fx_commands(&w, 0x200E), 1);
    CHECK(!sim_ctrl_creating(w.s)); /* nothing is left pending */
    CHECK_EQ(sim_get_stats(w.s)->rssi_probes, 0);
    /* back in range, the next attempt works */
    sim_periph_set_in_range(w.g.p, true);
    fx_connect(&w);
    fx_end(&w);

    /* advertising, but never answering a connection */
    fx_start(&w, 24);
    sim_periph_set_answers_connections(w.g.p, false);
    CHECK_EQ(bt_connect(w.h, w.g.addr, w.g.addr_type), BT_ERR_NO_ANSWER);
    CHECK(!sim_ctrl_creating(w.s));
    fx_end(&w);

    /* an address nobody has */
    fx_start(&w, 24);
    CHECK_EQ(bt_connect(w.h, FX_ADDR_ABSENT, 0), BT_ERR_NO_ANSWER);
    fx_end(&w);

    /* the cancel's answers are lost as well: no link is found by asking
     * either, so it is still "no answer" */
    fx_start(&w, 24);
    sim_periph_set_in_range(w.g.p, false);
    sim_fault_drop_event(w.s, 0x0E, 0x200E, 0, SIM_FOREVER);
    sim_fault_drop_event(w.s, 0x3E, 0x01, 0, SIM_FOREVER);
    t0 = fx_now(&w);
    CHECK_EQ(bt_connect(w.h, w.g.addr, w.g.addr_type), BT_ERR_NO_ANSWER);
    CHECK(fx_now(&w) - t0 < 12000);
    CHECK_EQ(sim_get_stats(w.s)->rssi_probes, 7 * 16);
    CHECK(!sim_ctrl_creating(w.s));
    fx_end(&w);
}

/* A creation left pending by an earlier run stands in the way of ours. */
static void test_connect_with_a_creation_left_pending(void)
{
    struct world w;
    struct gadget other;
    uint64_t t0;

    /* for a device that is not there: cancel it, then make ours */
    fx_start(&w, 25);
    sim_ctrl_leave_creation_pending(w.s, FX_ADDR_ABSENT, 0);
    t0 = fx_now(&w);
    fx_connect(&w);
    CHECK(fx_now(&w) - t0 < 10000);
    CHECK_EQ(fx_commands(&w, 0x200D), 2);
    CHECK_EQ(fx_commands(&w, 0x200E), 1);
    fx_end(&w);

    /* for a device that is there: the controller connects to it, which is
     * of no use to us; that link is closed and ours made */
    fx_start(&w, 25);
    fx_gadget(&w, &other, FX_ADDR_OTHER, 0, "Other");
    sim_ctrl_leave_creation_pending(w.s, FX_ADDR_OTHER, 0);
    t0 = fx_now(&w);
    fx_connect(&w);
    CHECK(fx_now(&w) - t0 < 2000);
    bt_wait(w.h, 100);
    CHECK(bt_link_up(w.h));
    CHECK(sim_periph_connected(w.g.p));
    CHECK(!sim_periph_connected(other.p));
    CHECK_EQ(sim_periph_get_stats(other.p)->connections, 1);
    CHECK_EQ(sim_ctrl_link_count(w.s), 1);
    CHECK_EQ(bt_link_handle(w.h), sim_periph_handle(w.g.p));
    fx_end(&w);
}

/* A link the controller still holds from an earlier run of the app. */
static void run_stale_link(bool in_event, uint16_t first_handle)
{
    struct world w;
    uint8_t buf[8];
    size_t len = 0;

    fx_start(&w, 26);
    sim_ctrl_set_exists_in_event(w.s, in_event);
    sim_ctrl_set_first_handle(w.s, first_handle);
    fx_connect(&w);
    /* the app is restarted: its state is gone, the controller's is not */
    bt_host_free(w.h);
    CHECK(sim_periph_connected(w.g.p));
    w.h = bt_host_new(&w.tp, fx_log, NULL);
    CHECK_EQ(bt_open(w.h), BT_OK);
    CHECK(!bt_link_up(w.h));

    fx_connect(&w);
    CHECK_EQ(bt_last_hci_status(w.h), BT_HCI_CONNECTION_EXISTS);
    CHECK_EQ(bt_get_counters(w.h)->stale_links_dropped, 1);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->connections, 2);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->disconnections, 1);
    CHECK_EQ(sim_ctrl_link_count(w.s), 1);
    CHECK_EQ(fx_commands(&w, 0x0406), 1);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    fx_end(&w);
}

static void test_connect_stale_link(void)
{
    run_stale_link(false, 0x0040);
    run_stale_link(true, 0x0040);
    run_stale_link(false, 0x0E03);
    run_stale_link(true, 0x0001);
}

/* Any other failure reported for the creation is the caller's to see. */
static void test_connect_refused(void)
{
    struct world w;
    struct fx_later failure = {&w, {0x3E, 19, 0x01, 0x07}, 21};

    fx_start(&w, 27);
    sim_periph_set_in_range(w.g.p, false);
    sim_after(w.s, 200, fx_later_event, &failure);
    CHECK_EQ(bt_connect(w.h, w.g.addr, w.g.addr_type), BT_ERR_REFUSED);
    CHECK_EQ(bt_last_hci_status(w.h), 0x07);
    CHECK(!bt_link_up(w.h));
    fx_end(&w);
}

/* A controller that reports with the Enhanced Connection Complete event. */
static void test_connect_enhanced_event(void)
{
    struct world w;
    struct fx_later enhanced = {&w, {0x3E, 31, 0x0A, 0x00, 0x40, 0x00, 0x00, 0x01}, 33};
    uint8_t buf[8];
    size_t len = 0;

    fx_start(&w, 28);
    memcpy(enhanced.bytes + 8, FX_ADDR_GADGET, 6);
    sim_fault_drop_event(w.s, 0x3E, 0x01, 0, 1);
    sim_after(w.s, 300, fx_later_event, &enhanced);
    fx_connect(&w);
    CHECK_EQ(bt_link_handle(w.h), 0x0040);
    CHECK_EQ(bt_get_counters(w.h)->links_found_by_asking, 0);
    CHECK_EQ(fx_commands(&w, 0x200E), 0);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    fx_end(&w);
}

/* ---- disconnecting, and knowing whether the link is alive ------------------------ */

static void test_disconnect(void)
{
    struct world w;
    uint8_t p[4];
    uint64_t t0;

    fx_start(&w, 30);
    CHECK_EQ(bt_link_down_reason(w.h), BT_DOWN_NEVER);
    fx_connect(&w);
    CHECK_EQ(bt_disconnect(w.h), BT_OK);
    CHECK(!bt_link_up(w.h));
    CHECK_EQ(bt_link_down_reason(w.h), BT_DOWN_BY_US);
    CHECK(!sim_periph_connected(w.g.p));
    CHECK_EQ(sim_ctrl_last_command(w.s, 0x0406, p, sizeof p), 3);
    CHECK_EQ(p[0] | (p[1] << 8), 0x0040);
    CHECK_EQ(p[2], 0x13);
    /* again is harmless and sends nothing */
    CHECK_EQ(bt_disconnect(w.h), BT_OK);
    CHECK_EQ(fx_commands(&w, 0x0406), 1);
    /* the same handle is given out again; the old news about it is forgotten */
    fx_connect(&w);
    CHECK_EQ(bt_link_handle(w.h), 0x0040);
    CHECK_EQ(bt_wait(w.h, 500), BT_OK);
    CHECK(bt_link_up(w.h));

    /* its Disconnection Complete is lost: down all the same, after a bounded wait */
    sim_fault_drop_event(w.s, 0x05, SIM_ANY, 0, SIM_FOREVER);
    t0 = fx_now(&w);
    CHECK_EQ(bt_disconnect(w.h), BT_OK);
    CHECK(fx_now(&w) - t0 >= 2000 && fx_now(&w) - t0 < 2700);
    CHECK(!bt_link_up(w.h));
    CHECK(!sim_periph_connected(w.g.p));

    /* every answer lost: still down, still bounded */
    sim_fault_clear(w.s);
    fx_connect(&w);
    sim_fault_drop_event(w.s, SIM_ANY, SIM_ANY, 0, SIM_FOREVER);
    t0 = fx_now(&w);
    CHECK_EQ(bt_disconnect(w.h), BT_OK);
    CHECK(fx_now(&w) - t0 < 4000);
    CHECK(!bt_link_up(w.h));
    CHECK(!sim_periph_connected(w.g.p));
    fx_end(&w);
}

/* The device ends the link: every wait ends at once with "link down". */
static void test_peer_disconnects(void)
{
    struct world w;
    bt_notification n;
    uint8_t buf[8];
    size_t len;
    uint64_t t0;

    fx_start(&w, 31);
    fx_connect(&w);
    sim_periph_disconnect(w.g.p, 0x13);
    t0 = fx_now(&w);
    CHECK_EQ(bt_wait(w.h, 5000), BT_ERR_LINK_DOWN);
    CHECK(fx_now(&w) - t0 < 50);
    CHECK_EQ(bt_link_down_reason(w.h), 0x13);
    t0 = fx_now(&w);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_ERR_LINK_DOWN);
    CHECK_EQ(bt_gatt_write(w.h, H_BIG, buf, 1), BT_ERR_LINK_DOWN);
    CHECK_EQ(bt_gatt_write_cmd(w.h, H_COMMAND, buf, 1), BT_ERR_LINK_DOWN);
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 1000), BT_ERR_LINK_DOWN);
    CHECK_EQ(bt_att_exchange_mtu(w.h), BT_ERR_LINK_DOWN);
    CHECK_EQ(bt_link_check(w.h), BT_ERR_LINK_DOWN);
    CHECK_EQ(fx_now(&w), t0); /* none of them waited for anything */

    /* the event arrives while nobody is waiting for it, and is acted on
     * the moment the stack next receives */
    fx_connect(&w);
    sim_periph_disconnect(w.g.p, 0x15);
    sim_advance(w.s, 300);
    t0 = fx_now(&w);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_ERR_LINK_DOWN);
    CHECK(fx_now(&w) - t0 < 50);
    CHECK_EQ(bt_link_down_reason(w.h), 0x15);

    /* in the middle of a request */
    fx_connect(&w);
    sim_periph_set_mute(w.g.p, true);
    sim_after(w.s, 2000, fx_later_peer_disconnects, &w);
    t0 = fx_now(&w);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_ERR_LINK_DOWN);
    CHECK(fx_now(&w) - t0 >= 2000 && fx_now(&w) - t0 < 2100);
    sim_periph_set_mute(w.g.p, false);

    /* out of range: the supervision timeout brings the news */
    fx_connect(&w);
    sim_periph_set_in_range(w.g.p, false);
    t0 = fx_now(&w);
    CHECK_EQ(bt_wait(w.h, 10000), BT_ERR_LINK_DOWN);
    CHECK(fx_now(&w) - t0 < 2500);
    CHECK_EQ(bt_link_down_reason(w.h), BT_HCI_CONNECTION_TIMEOUT);
    fx_end(&w);
}

/* A dead link whose Disconnection Complete went to the other reader. */
static void test_link_vanishes(void)
{
    struct world w;
    uint8_t buf[8];
    size_t len;
    uint64_t t0;

    fx_start(&w, 32);
    fx_connect(&w);
    CHECK_EQ(bt_link_check(w.h), BT_OK);
    sim_fault_link_vanish(w.g.p);
    CHECK_EQ(bt_wait(w.h, 1000), BT_OK); /* nothing tells the host */
    CHECK(bt_link_up(w.h));
    /* asking does */
    CHECK_EQ(bt_link_check(w.h), BT_ERR_LINK_DOWN);
    CHECK(!bt_link_up(w.h));
    CHECK_EQ(bt_link_down_reason(w.h), BT_DOWN_VANISHED);
    CHECK_EQ(bt_get_counters(w.h)->links_found_dead, 1);

    /* a request on such a link ends as "link down", not as a timeout */
    fx_connect(&w);
    sim_fault_link_vanish(w.g.p);
    t0 = fx_now(&w);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_ERR_LINK_DOWN);
    CHECK(fx_now(&w) - t0 < 9000);
    CHECK_EQ(bt_link_down_reason(w.h), BT_DOWN_VANISHED);

    /* no answer to the question leaves it open: the link is not declared dead */
    fx_connect(&w);
    sim_fault_drop_event(w.s, 0x0E, 0x1405, 0, SIM_FOREVER);
    CHECK_EQ(bt_link_check(w.h), BT_ERR_TIMEOUT);
    CHECK(bt_link_up(w.h));
    fx_end(&w);
}

/* ---- encryption with a stored key ------------------------------------------------ */

static void test_encrypt_with_stored_key(void)
{
    struct world w;
    bt_bond bond;
    uint8_t p[32], buf[8];
    size_t len = 0;

    fx_start(&w, 40);
    fx_bonded_reconnect(&w, &bond);
    CHECK(!sim_periph_encrypted(w.g.p));
    CHECK_EQ(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len), BT_ATT_INSUFFICIENT_ENCRYPTION);

    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY), BT_ENC_ON);
    CHECK(bt_link_encrypted(w.h));
    CHECK(sim_periph_encrypted(w.g.p));
    /* handle, Rand, EDIV, key */
    CHECK_EQ(sim_ctrl_last_command(w.s, 0x2019, p, sizeof p), 28);
    CHECK_EQ(p[0] | (p[1] << 8), bt_link_handle(w.h));
    CHECK_MEM(p + 2, bond.rand, 8);
    CHECK_EQ(p[10] | (p[11] << 8), bond.ediv);
    CHECK_MEM(p + 12, bond.key, 16);
    /* no new pairing: the one Pairing Request was the first connection's */
    CHECK_EQ(sim_periph_get_stats(w.g.p)->pairing_requests, 1);
    CHECK_EQ(fx_commands(&w, 0x2019), 2);
    CHECK_EQ(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(len, 4);
    CHECK_MEM(buf, "v1.2", 4);

    /* asking again on an encrypted link: Key Refresh Complete also means "on" */
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY), BT_ENC_ON);
    CHECK(bt_link_encrypted(w.h));

    /* the link's end clears it */
    bt_disconnect(w.h);
    CHECK(!bt_link_encrypted(w.h));
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, 1000), BT_ERR_LINK_DOWN);
    fx_end(&w);
}

/* Encryption is on and the host was not told. */
static void test_encrypt_event_lost(void)
{
    struct world w;
    bt_bond bond;
    uint8_t buf[8];
    size_t len = 0;
    uint64_t t0;

    fx_start(&w, 41);
    fx_bonded_reconnect(&w, &bond);
    sim_fault_drop_event(w.s, 0x08, SIM_ANY, 0, 1);
    t0 = fx_now(&w);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY),
             BT_ENC_PROBABLY_ON);
    CHECK(fx_now(&w) - t0 >= 4000 && fx_now(&w) - t0 < 4600);
    CHECK(bt_link_up(w.h));
    CHECK_EQ(bt_get_counters(w.h)->encryptions_unconfirmed, 1);
    /* the next encrypted-only operation proves it */
    CHECK_EQ(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len), BT_OK);
    fx_end(&w);
}

/* The device no longer has the key. The link stays up for a new pairing. */
static void test_encrypt_key_missing(void)
{
    struct world w;
    bt_bond bond, fresh;
    uint8_t buf[8];
    size_t len = 0;

    fx_start(&w, 42);
    fx_bonded_reconnect(&w, &bond);
    sim_periph_forget_bonds(w.g.p);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY),
             BT_ENC_KEY_MISSING);
    CHECK(bt_link_up(w.h));
    CHECK(!bt_link_encrypted(w.h));
    CHECK(sim_periph_connected(w.g.p));
    /* pairing again on the same link gives a new key */
    CHECK_EQ(bt_pair(w.h, &fresh), BT_OK);
    CHECK(fresh.bonded);
    CHECK(memcmp(fresh.key, bond.key, 16) != 0);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->pairing_requests, 2);
    CHECK_EQ(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len), BT_OK);
    fx_end(&w);
}

static void test_encrypt_refused(void)
{
    struct world w;
    struct fx_later refusal = {&w, {0x08, 0x04, 0x1F, 0x40, 0x00, 0x00}, 6};
    struct fx_later off = {&w, {0x08, 0x04, 0x00, 0x40, 0x00, 0x00}, 6};
    bt_bond bond;

    /* a key that is not the device's: the link layer ends the link */
    fx_start(&w, 43);
    fx_bonded_reconnect(&w, &bond);
    bond.key[3] ^= 0x10;
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY),
             BT_ERR_LINK_DOWN);
    CHECK(!bt_link_up(w.h));
    CHECK_EQ(bt_link_down_reason(w.h), 0x3D);
    fx_end(&w);

    /* any other status with the link still up */
    fx_start(&w, 43);
    fx_bonded_reconnect(&w, &bond);
    sim_fault_drop_event(w.s, 0x08, SIM_ANY, 0, 1);
    sim_after(w.s, 100, fx_later_event, &refusal);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY),
             BT_ENC_REFUSED);
    CHECK_EQ(bt_last_hci_status(w.h), 0x1F);
    CHECK(bt_link_up(w.h));
    CHECK(!bt_link_encrypted(w.h));
    fx_end(&w);

    /* Encryption Change reporting "off" is the missing key as well */
    fx_start(&w, 43);
    fx_bonded_reconnect(&w, &bond);
    sim_fault_drop_event(w.s, 0x08, SIM_ANY, 0, 1);
    sim_after(w.s, 100, fx_later_event, &off);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY),
             BT_ENC_KEY_MISSING);
    CHECK(bt_link_up(w.h));
    fx_end(&w);
}

/* The Command Status of LE Start Encryption is lost and the command resent. */
static void test_encrypt_command_status_lost(void)
{
    struct world w;
    bt_bond bond;

    uint32_t before;

    /* the first copy has finished by then, and its event says so: that is
     * the outcome, and no second copy goes out */
    fx_start(&w, 44);
    fx_bonded_reconnect(&w, &bond);
    before = fx_commands(&w, 0x2019);
    sim_fault_drop_event(w.s, 0x0F, 0x2019, 0, 1);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY), BT_ENC_ON);
    CHECK_EQ(fx_commands(&w, 0x2019), before + 1);
    CHECK(sim_periph_encrypted(w.g.p));
    CHECK_EQ(bt_wait(w.h, 500), BT_OK);
    CHECK(bt_link_encrypted(w.h));
    fx_end(&w);

    /* the event is lost as well: the second copy refreshes the key, and
     * the end of that is heard */
    fx_start(&w, 44);
    fx_bonded_reconnect(&w, &bond);
    before = fx_commands(&w, 0x2019);
    sim_fault_drop_event(w.s, 0x0F, 0x2019, 0, 1);
    sim_fault_drop_event(w.s, 0x08, SIM_ANY, 0, 1);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY), BT_ENC_ON);
    CHECK_EQ(fx_commands(&w, 0x2019), before + 2);
    CHECK(sim_periph_encrypted(w.g.p));
    CHECK(bt_link_encrypted(w.h));
    fx_end(&w);

    /* the first copy is still at work: the second is told Command
     * Disallowed, which is no refusal */
    fx_start(&w, 44);
    fx_bonded_reconnect(&w, &bond);
    sim_ctrl_set_encryption_delay(w.s, 800);
    sim_fault_drop_event(w.s, 0x0F, 0x2019, 0, 1);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY), BT_ENC_ON);
    CHECK(bt_link_encrypted(w.h));
    fx_end(&w);

    /* nothing comes back at all, neither status nor event: the link is
     * asked about, found alive, and the caller goes on to probe */
    fx_start(&w, 44);
    fx_bonded_reconnect(&w, &bond);
    sim_fault_drop_event(w.s, 0x0F, 0x2019, 0, SIM_FOREVER);
    sim_fault_drop_event(w.s, 0x08, SIM_ANY, 0, SIM_FOREVER);
    sim_fault_drop_event(w.s, 0x30, SIM_ANY, 0, SIM_FOREVER);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY),
             BT_ENC_PROBABLY_ON);
    CHECK(sim_periph_encrypted(w.g.p));
    fx_end(&w);
}

/* The short-term key of a pairing is good for one start. A second LE Start
 * Encryption with it, after the first has finished, would undo the
 * encryption it made: so that command goes out once, whatever is heard. */
static void test_pair_starts_encryption_once(void)
{
    struct world w;
    bt_bond bond;
    uint8_t buf[8];
    size_t len = 0;

    /* its Command Status is lost */
    fx_start(&w, 47);
    sim_periph_set_pairable(w.g.p, true);
    fx_connect(&w);
    sim_fault_drop_event(w.s, 0x0F, 0x2019, 0, SIM_FOREVER);
    CHECK_EQ(bt_pair(w.h, &bond), BT_OK);
    CHECK(bond.bonded);
    CHECK_EQ(fx_commands(&w, 0x2019), 1);
    CHECK(sim_periph_encrypted(w.g.p));
    CHECK_EQ(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len), BT_OK);
    fx_end(&w);

    /* and the Encryption Change too: the keys that arrive are the proof */
    fx_start(&w, 47);
    sim_periph_set_pairable(w.g.p, true);
    fx_connect(&w);
    sim_fault_drop_event(w.s, 0x0F, 0x2019, 0, SIM_FOREVER);
    sim_fault_drop_event(w.s, 0x08, SIM_ANY, 0, SIM_FOREVER);
    CHECK_EQ(bt_pair(w.h, &bond), BT_OK);
    CHECK(bond.bonded);
    CHECK_EQ(fx_commands(&w, 0x2019), 1);
    CHECK(sim_periph_encrypted(w.g.p));
    CHECK_EQ(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len), BT_OK);
    /* the key it brought is good */
    sim_fault_clear(w.s);
    CHECK_EQ(bt_disconnect(w.h), BT_OK);
    fx_connect(&w);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY), BT_ENC_ON);
    fx_end(&w);

    /* what a start with a key the device does not hold does to a link
     * that is encrypted: the encryption is gone, and both ends know */
    fx_start(&w, 47);
    fx_connect(&w);
    fx_pair(&w, &bond);
    CHECK(bt_link_encrypted(w.h));
    CHECK_EQ(bt_encrypt(w.h, bond.key, (uint16_t)(bond.ediv ^ 1), bond.rand, BT_ENC_WAIT_STORED_KEY),
             BT_ENC_KEY_MISSING);
    CHECK(bt_link_up(w.h));
    CHECK(!bt_link_encrypted(w.h));
    CHECK(!sim_periph_encrypted(w.g.p));
    CHECK(bt_att_needs_pairing(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len)));
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY), BT_ENC_ON);
    CHECK_EQ(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len), BT_OK);
    fx_end(&w);
}

/* The link is gone the moment it is made and
 * no Disconnection Complete ever comes. Noticed in under 3 s. */
static void test_encrypt_on_a_vanished_link(void)
{
    struct world w;
    bt_bond bond;
    uint64_t t0;

    fx_start(&w, 45);
    fx_bonded_reconnect(&w, &bond);
    bt_disconnect(w.h);

    sim_fault_link_vanish_next(w.s);
    t0 = fx_now(&w);
    fx_connect(&w);
    CHECK(!sim_periph_connected(w.g.p));
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY),
             BT_ERR_LINK_DOWN);
    CHECK(fx_now(&w) - t0 < 3000);
    CHECK(!bt_link_up(w.h));
    CHECK_EQ(bt_link_down_reason(w.h), BT_DOWN_VANISHED);
    /* the key is as good as before: the next attempt connects with it */
    fx_connect(&w);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY), BT_ENC_ON);
    bt_disconnect(w.h);

    /* the same with the command's first answer lost */
    sim_fault_link_vanish_next(w.s);
    t0 = fx_now(&w);
    fx_connect(&w);
    sim_fault_drop_event(w.s, 0x0F, 0x2019, 0, 1);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY),
             BT_ERR_LINK_DOWN);
    CHECK(fx_now(&w) - t0 < 3000);
    bt_disconnect(w.h);

    /* and with every answer to it lost: the link is asked about, and the
     * answer is "down", not "probably on"; still under 3 s */
    sim_fault_link_vanish_next(w.s);
    t0 = fx_now(&w);
    fx_connect(&w);
    sim_fault_drop_event(w.s, 0x0F, 0x2019, 0, SIM_FOREVER);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY),
             BT_ERR_LINK_DOWN);
    CHECK(fx_now(&w) - t0 < 3000);
    fx_end(&w);
}

/* ---- pairing ------------------------------------------------------------------------ */

static void counting_random(void *arg, uint8_t *out, size_t n)
{
    int *drawn = arg;

    for (size_t i = 0; i < n; i++)
        out[i] = (uint8_t)(0xA5 + 7 * (*drawn)++);
}

/* A whole first connection, at the level of the stack. */
static void test_pair_first_time(void)
{
    static const uint8_t request[7] = {0x01, 0x03, 0x00, 0x01, 0x10, 0x00, 0x01};
    static const uint8_t response[7] = {0x02, 0x03, 0x00, 0x09, 0x10, 0x00, 0x01};
    struct world w;
    const sim_periph_stats *ps;
    bt_bond bond;
    uint8_t key[16], rand[8], buf[8];
    uint16_t ediv = 0;
    size_t len = 0;

    fx_start(&w, 50);
    ps = sim_periph_get_stats(w.g.p);
    sim_periph_set_pairable(w.g.p, true);
    fx_connect(&w);
    /* a plain link: protected attributes say "encrypt first", and a
     * command is dropped without a word */
    CHECK_EQ(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len), BT_ATT_INSUFFICIENT_ENCRYPTION);
    CHECK(bt_att_needs_pairing(BT_ATT_INSUFFICIENT_ENCRYPTION));
    CHECK_EQ(bt_gatt_subscribe(w.h, H_REPLY_CCCD, false), BT_ATT_INSUFFICIENT_ENCRYPTION);
    CHECK_EQ(ps->insufficient, 2);
    CHECK_EQ(bt_gatt_write_cmd(w.h, H_COMMAND, (const uint8_t *)"go", 2), BT_OK);
    bt_wait(w.h, 100);
    CHECK_EQ(w.g.commands, 0);
    CHECK_EQ(ps->commands_dropped, 1);

    CHECK_EQ(bt_pair(w.h, &bond), BT_OK);
    CHECK_EQ(ps->pairing_requests, 1); /* exactly one */
    CHECK_MEM(ps->last_request, request, 7);
    CHECK_MEM(bond.response, response, 7);
    CHECK_EQ(ps->pairings_completed, 1);
    CHECK_EQ(ps->confirm_failures, 0);
    CHECK_EQ(ps->pairing_failed_received, 0);
    CHECK(bt_link_encrypted(w.h));
    CHECK(sim_periph_encrypted(w.g.p));
    /* bonded, with the key the device handed over */
    CHECK(bond.bonded);
    CHECK_EQ(bond.key_size, 16);
    CHECK_EQ(sim_periph_bond_count(w.g.p), 1);
    CHECK(sim_periph_bond(w.g.p, 0, key, &ediv, rand));
    CHECK_MEM(bond.key, key, 16);
    CHECK_EQ(bond.ediv, ediv);
    CHECK_MEM(bond.rand, rand, 8);
    /* the Security Request the device sent after connecting started nothing */
    CHECK_EQ(ps->security_requests_sent, 1);

    CHECK_EQ(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(bt_gatt_subscribe(w.h, H_REPLY_CCCD, false), BT_OK);
    w.g.echo = true;
    CHECK_EQ(bt_gatt_write_cmd(w.h, H_COMMAND, (const uint8_t *)"go", 2), BT_OK);
    {
        bt_notification n;

        CHECK_EQ(bt_gatt_next_notification(w.h, &n, 1000), BT_OK);
        CHECK_EQ(n.value_handle, H_REPLY);
        CHECK_EQ(n.len, 2);
        CHECK_MEM(n.data, "go", 2);
    }
    CHECK_EQ(w.g.commands, 1);
    fx_end(&w);

    /* a device with a public address, and a host given its own random source */
    {
        struct gadget pub;

        int drawn = 0;

        fx_start(&w, 50);
        fx_gadget(&w, &pub, FX_ADDR_OTHER, 0, "Public");
        sim_periph_set_pairable(pub.p, true);
        bt_set_random(w.h, counting_random, &drawn);
        CHECK_EQ(bt_connect(w.h, pub.addr, 0), BT_OK);
        CHECK_EQ(bt_pair(w.h, &bond), BT_OK);
        CHECK(bond.bonded);
        CHECK_EQ(drawn, 16); /* one random value of 16 bytes per pairing */
        CHECK_EQ(sim_periph_get_stats(pub.p)->confirm_failures, 0);
        fx_end(&w);
    }
}

/* A device that asks for another timing gets an answer and the timing: one that does not hangs up. */
static void test_the_device_asks_for_its_timing(void)
{
    static const struct { uint16_t min, max, latency, timeout, interval; int answer; } T[] = {
        {12, 24, 0, 400, 24, 0},    /* faster than ours, up to where they meet */
        {16, 32, 0, 400, 32, 0},    /* they overlap */
        {6, 12, 0, 200, 12, 0},     /* all of it faster */
        {80, 160, 0, 400, 80, 0},   /* all of it slower: its fast end */
        {24, 40, 4, 600, 40, 0},    /* with a latency */
        {40, 24, 0, 400, 0, 1},     /* upside down */
        {80, 160, 9, 100, 0, 1},    /* a timeout shorter than its own pauses */
    };
    static const uint8_t other[8] = {0x17, 0x21, 4, 0, 0, 0, 0, 0}, cut[5] = {0x12, 0x22, 8, 0, 1};

    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) {
        struct world w;

        fx_start(&w, 60 + (uint32_t)i);
        sim_periph_set_timing_request(w.g.p, 1000, T[i].min, T[i].max, T[i].latency, T[i].timeout);
        fx_connect(&w);
        CHECK_EQ(bt_wait(w.h, 20000), BT_OK);
        CHECK_EQ(sim_periph_timing_answer(w.g.p), T[i].answer);
        CHECK_EQ(sim_periph_interval(w.g.p), T[i].interval);
        CHECK_EQ(fx_commands(&w, 0x2013), T[i].answer == 0);
        sim_periph_send_l2cap(w.g.p, 5, other, sizeof other);
        sim_periph_send_l2cap(w.g.p, 5, cut, sizeof cut);
        CHECK_EQ(bt_wait(w.h, 20000), T[i].answer ? BT_ERR_LINK_DOWN : BT_OK);
        if (T[i].answer)
            CHECK_EQ(bt_link_down_reason(w.h), 0x3B);
        fx_end(&w);
    }
}

/* Its request is lost on the way in: it gets no answer, and the timing all the same. */
static void test_a_lost_timing_request(void)
{
    struct world w;

    fx_start(&w, 71);
    sim_periph_set_timing_request(w.g.p, 1000, 12, 12, 0, 200);
    fx_connect(&w);
    sim_fault_drop_acl_to_host(w.s, 0, 1);
    CHECK_EQ(bt_wait(w.h, 40000), BT_OK);
    CHECK_EQ(sim_periph_timing_answer(w.g.p), -1);
    CHECK_EQ(sim_periph_interval(w.g.p), 12);
    CHECK_EQ(fx_commands(&w, 0x2013), 1);
    fx_end(&w);
}

/* The Security Request is ignored whenever it comes. */
static void test_security_request_is_ignored(void)
{
    static const uint8_t request[2] = {0x0B, 0x09};
    struct world w;
    bt_bond bond;

    fx_start(&w, 51);
    sim_periph_set_pairable(w.g.p, true);
    fx_connect(&w);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->security_requests_sent, 1);
    CHECK_EQ(bt_wait(w.h, 3000), BT_OK);
    sim_periph_send_l2cap(w.g.p, 6, request, 2);
    CHECK_EQ(bt_wait(w.h, 3000), BT_OK);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->pairing_requests, 0);
    CHECK_EQ(fx_commands(&w, 0x2019), 0);
    CHECK(bt_get_counters(w.h)->pdus_ignored >= 2);
    /* one that lands in the middle of a pairing is passed over */
    sim_periph_send_l2cap(w.g.p, 6, request, 2);
    CHECK_EQ(bt_pair(w.h, &bond), BT_OK);
    CHECK(bond.bonded);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->pairing_requests, 1);
    fx_end(&w);
}

/* Not in pairing mode. The caller can tell this refusal
 * from every other failure. */
static void test_pair_refused(void)
{
    struct world w;
    bt_bond bond;
    uint64_t t0;

    fx_start(&w, 52);
    fx_connect(&w);
    t0 = fx_now(&w);
    CHECK_EQ(bt_pair(w.h, &bond), BT_SMP_NOT_SUPPORTED);
    CHECK(fx_now(&w) - t0 < 200);
    CHECK(!bond.bonded);
    CHECK(bt_link_up(w.h));
    CHECK(!bt_link_encrypted(w.h));
    CHECK_EQ(sim_periph_get_stats(w.g.p)->pairing_requests, 1);
    CHECK_EQ(fx_commands(&w, 0x2019), 0);
    CHECK_EQ(sim_periph_bond_count(w.g.p), 0);
    /* put into pairing mode, it pairs on the same link */
    sim_periph_set_pairable(w.g.p, true);
    CHECK_EQ(bt_pair(w.h, &bond), BT_OK);
    CHECK(bond.bonded);
    fx_end(&w);

    /* a device that fails a repeated PDU instead of answering it again */
    fx_start(&w, 52);
    sim_periph_set_pairable(w.g.p, true);
    sim_periph_set_strict_repeats(w.g.p, true);
    fx_connect(&w);
    sim_fault_drop_acl_to_host(w.s, 0, 1); /* its Pairing Response */
    CHECK_EQ(bt_pair(w.h, &bond), BT_SMP_UNSPECIFIED);
    CHECK(bt_link_up(w.h));
    fx_end(&w);
}

static void test_pair_keys(void)
{
    struct world w;
    bt_bond bond;
    uint8_t buf[8];
    size_t len = 0;
    uint64_t t0;

    /* the device offers its key and never sends it: paired, encrypted,
     * usable now, not bonded */
    fx_start(&w, 53);
    sim_periph_set_pairable(w.g.p, true);
    sim_periph_set_key_mode(w.g.p, SIM_KEYS_OFFERED_NOT_SENT);
    fx_connect(&w);
    t0 = fx_now(&w);
    CHECK_EQ(bt_pair(w.h, &bond), BT_OK);
    CHECK(fx_now(&w) - t0 >= 6000 && fx_now(&w) - t0 < 6500);
    CHECK(!bond.bonded);
    CHECK(bt_link_encrypted(w.h));
    CHECK_EQ(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len), BT_OK);
    fx_end(&w);

    /* the device offers none: there is nothing to wait for */
    fx_start(&w, 53);
    sim_periph_set_pairable(w.g.p, true);
    sim_periph_set_key_mode(w.g.p, SIM_KEYS_NOT_OFFERED);
    fx_connect(&w);
    t0 = fx_now(&w);
    CHECK_EQ(bt_pair(w.h, &bond), BT_OK);
    CHECK(fx_now(&w) - t0 < 500);
    CHECK(!bond.bonded);
    CHECK(bt_link_encrypted(w.h));
    fx_end(&w);

    /* one of the two key PDUs is lost: no bond without both */
    fx_start(&w, 53);
    sim_periph_set_pairable(w.g.p, true);
    sim_periph_set_mtu_request(w.g.p, false, 0);
    sim_periph_set_security_request(w.g.p, false);
    fx_connect(&w);
    sim_fault_drop_acl_to_host(w.s, 4, 1); /* response, confirm, random, key; then this */
    CHECK_EQ(bt_pair(w.h, &bond), BT_OK);
    CHECK(!bond.bonded);
    CHECK(bt_link_encrypted(w.h));
    fx_end(&w);
}

static void test_pair_key_size(void)
{
    struct world w;
    bt_bond bond;
    uint8_t zero[9] = {0};

    /* below 7: the host stops the pairing with reason 0x06 */
    fx_start(&w, 54);
    sim_periph_set_pairable(w.g.p, true);
    sim_periph_set_max_key_size(w.g.p, 6);
    fx_connect(&w);
    CHECK_EQ(bt_pair(w.h, &bond), BT_ERR_PAIRING);
    CHECK_EQ(bt_pair_own_reason(w.h), BT_SMP_KEY_SIZE);
    bt_wait(w.h, 50);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->pairing_failed_received, 1);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->pairing_failed_reason, 0x06);
    CHECK_EQ(fx_commands(&w, 0x2019), 0);
    CHECK(!bt_link_encrypted(w.h));
    fx_end(&w);

    /* 7 is enough; the bytes above the size are zero, and the key works */
    fx_start(&w, 54);
    sim_periph_set_pairable(w.g.p, true);
    sim_periph_set_max_key_size(w.g.p, 7);
    fx_connect(&w);
    CHECK_EQ(bt_pair(w.h, &bond), BT_OK);
    CHECK(bond.bonded);
    CHECK_EQ(bond.key_size, 7);
    CHECK_MEM(bond.key + 7, zero, 9);
    bt_disconnect(w.h);
    fx_connect(&w);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY), BT_ENC_ON);
    fx_end(&w);
}

/* The device's confirm value does not check out: reason 0x04, from us. */
static void test_pair_confirm_mismatch(void)
{
    struct world w;
    bt_bond bond;

    fx_start(&w, 55);
    sim_periph_set_pairable(w.g.p, true);
    sim_periph_set_wrong_confirm(w.g.p, true);
    fx_connect(&w);
    CHECK_EQ(bt_pair(w.h, &bond), BT_ERR_PAIRING);
    CHECK_EQ(bt_pair_own_reason(w.h), BT_SMP_CONFIRM_FAILED);
    bt_wait(w.h, 50);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->pairing_failed_received, 1);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->pairing_failed_reason, 0x04);
    CHECK_EQ(fx_commands(&w, 0x2019), 0); /* no key was ever used */
    CHECK(!bt_link_encrypted(w.h));
    CHECK(bt_link_up(w.h));
    fx_end(&w);
}

/* Each step is "send, wait, send the same again". */
static void test_pair_with_lost_pdus(void)
{
    struct world w;
    bt_bond bond;
    uint64_t t0;

    for (unsigned step = 0; step < 3; step++) {
        /* the device's answer to step `step` is lost */
        fx_start(&w, 56);
        sim_periph_set_pairable(w.g.p, true);
        sim_periph_set_mtu_request(w.g.p, false, 0);
        sim_periph_set_security_request(w.g.p, false);
        fx_connect(&w);
        sim_fault_drop_acl_to_host(w.s, step, 1);
        t0 = fx_now(&w);
        CHECK_EQ(bt_pair(w.h, &bond), BT_OK);
        CHECK(fx_now(&w) - t0 >= 3000 && fx_now(&w) - t0 < 3500);
        CHECK(bond.bonded);
        CHECK_EQ(bt_get_counters(w.h)->smp_resends, 1);
        CHECK_EQ(sim_periph_get_stats(w.g.p)->smp_repeats, 1);
        CHECK_EQ(sim_periph_get_stats(w.g.p)->pairing_requests, step == 0 ? 2 : 1);
        fx_end(&w);

        /* the host's own PDU of that step is lost */
        fx_start(&w, 56);
        sim_periph_set_pairable(w.g.p, true);
        sim_periph_set_mtu_request(w.g.p, false, 0);
        sim_periph_set_security_request(w.g.p, false);
        fx_connect(&w);
        sim_fault_drop_acl_to_device(w.s, step, 1);
        CHECK_EQ(bt_pair(w.h, &bond), BT_OK);
        CHECK(bond.bonded);
        CHECK_EQ(bt_get_counters(w.h)->smp_resends, 1);
        CHECK_EQ(sim_periph_get_stats(w.g.p)->smp_repeats, 0);
        CHECK_EQ(sim_periph_get_stats(w.g.p)->pairing_requests, 1);
        fx_end(&w);
    }

    /* the Encryption Change for the short-term key is lost: the keys that
     * follow prove the encryption, and no time is wasted waiting */
    fx_start(&w, 56);
    sim_periph_set_pairable(w.g.p, true);
    fx_connect(&w);
    sim_fault_drop_event(w.s, 0x08, SIM_ANY, 0, 1);
    t0 = fx_now(&w);
    CHECK_EQ(bt_pair(w.h, &bond), BT_OK);
    CHECK(fx_now(&w) - t0 < 1500);
    CHECK(bond.bonded);
    CHECK(sim_periph_encrypted(w.g.p));
    fx_end(&w);
}

/* Silence with the link still there is a timeout, told apart from "down". */
static void test_pair_no_answer(void)
{
    struct world w;
    bt_bond bond;
    uint64_t t0;

    fx_start(&w, 57);
    sim_periph_set_pairable(w.g.p, true);
    fx_connect(&w);
    sim_fault_drop_acl_to_device(w.s, 0, SIM_FOREVER);
    t0 = fx_now(&w);
    CHECK_EQ(bt_pair(w.h, &bond), BT_ERR_TIMEOUT);
    CHECK(fx_now(&w) - t0 >= 9000 && fx_now(&w) - t0 < 10000);
    CHECK(bt_link_up(w.h));
    CHECK_EQ(bt_get_counters(w.h)->smp_resends, 2);
    /* the caller may run it again from the top */
    sim_fault_clear(w.s);
    CHECK_EQ(bt_pair(w.h, &bond), BT_OK);
    CHECK(bond.bonded);
    fx_end(&w);
}

/* The same without a key: under 25 s, and the next attempt pairs. */
static void test_pair_on_a_vanished_link(void)
{
    struct world w;
    bt_bond bond;
    uint64_t t0;

    fx_start(&w, 58);
    sim_periph_set_pairable(w.g.p, true);
    sim_fault_link_vanish_next(w.s);
    t0 = fx_now(&w);
    fx_connect(&w);
    CHECK_EQ(bt_pair(w.h, &bond), BT_ERR_LINK_DOWN);
    CHECK(fx_now(&w) - t0 < 25000);
    CHECK(!bt_link_up(w.h));
    CHECK_EQ(bt_link_down_reason(w.h), BT_DOWN_VANISHED);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->pairing_requests, 0);
    fx_connect(&w);
    CHECK_EQ(bt_pair(w.h, &bond), BT_OK);
    CHECK(bond.bonded);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->pairing_requests, 1);
    fx_end(&w);

    /* the device ends the link in the middle of a pairing */
    fx_start(&w, 58);
    sim_periph_set_pairable(w.g.p, true);
    fx_connect(&w);
    sim_fault_drop_acl_to_device(w.s, 0, SIM_FOREVER);
    sim_after(w.s, 4000, fx_later_peer_disconnects, &w);
    t0 = fx_now(&w);
    CHECK_EQ(bt_pair(w.h, &bond), BT_ERR_LINK_DOWN);
    CHECK(fx_now(&w) - t0 >= 4000 && fx_now(&w) - t0 < 4100);
    fx_end(&w);
}

/* The other channel keeps flowing while a pairing runs. */
static void test_att_is_served_during_pairing(void)
{
    static const uint8_t read_request[3] = {0x0A, 0x05, 0x00};
    static const uint8_t answer[5] = {0x01, 0x0A, 0x05, 0x00, 0x01};
    struct world w;
    bt_bond bond;
    bt_notification n;
    uint8_t pdu[8];

    fx_start(&w, 59);
    sim_periph_set_pairable(w.g.p, true);
    fx_connect(&w);
    CHECK_EQ(bt_gatt_subscribe(w.h, H_STATUS_CCCD, false), BT_OK);
    sim_periph_clear_host_answers(w.g.p);
    /* both of these reach the host while it is busy pairing */
    CHECK_EQ(sim_periph_send_att(w.g.p, read_request, 3), 0);
    CHECK_EQ(sim_gatt_notify(w.g.p, H_STATUS, (const uint8_t *)"busy", 4), 0);
    CHECK_EQ(bt_pair(w.h, &bond), BT_OK);
    CHECK(bond.bonded);
    CHECK_EQ(sim_periph_host_answers(w.g.p), 1);
    CHECK_EQ(sim_periph_host_answer(w.g.p, 0, pdu, sizeof pdu), 5);
    CHECK_MEM(pdu, answer, 5);
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 0), BT_OK);
    CHECK_EQ(n.len, 4);
    CHECK_MEM(n.data, "busy", 4);
    fx_end(&w);
}

/* ---- ATT and GATT --------------------------------------------------------------------- */

static void test_mtu(void)
{
    static const struct {
        uint16_t device, agreed;
    } c[] = {{185, 185}, {131, 131}, {23, 23}, {500, 185}, {10, 23}};
    struct world w;
    uint8_t value[200] = {0};

    fx_start(&w, 60);
    sim_periph_set_mtu_request(w.g.p, false, 0);
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        sim_periph_set_server_mtu(w.g.p, c[i].device);
        fx_connect(&w);
        CHECK_EQ(bt_att_mtu(w.h), 23); /* a new link starts at the default */
        CHECK_EQ(bt_gatt_write(w.h, H_BIG, value, 21), BT_ERR_PARAM);
        CHECK_EQ(bt_att_exchange_mtu(w.h), BT_OK);
        CHECK_EQ(bt_att_mtu(w.h), c[i].agreed);
        CHECK_EQ(sim_periph_att_count(w.g.p, 0x02), i + 1);
        /* a value and its 3-byte header must fit the MTU, exactly */
        CHECK_EQ(bt_gatt_write(w.h, H_BIG, value, c[i].agreed - 3u), BT_OK);
        CHECK_EQ(w.g.big_len, c[i].agreed - 3u);
        CHECK_EQ(bt_gatt_write(w.h, H_BIG, value, c[i].agreed - 2u), BT_ERR_PARAM);
        CHECK_EQ(bt_gatt_write_cmd(w.h, H_BIG, value, c[i].agreed - 2u), BT_ERR_PARAM);
        bt_disconnect(w.h);
    }
    fx_end(&w);
}

static void check_chars(const bt_gatt_char *c, int n)
{
    static const struct {
        uint16_t decl, value, end;
        uint8_t props;
    } want[7] = {
        {17, H_VERSION, 18, 0x02}, {19, H_COMMAND, 20, 0x0C}, {21, H_REPLY, 23, 0x10},
        {24, H_STATUS, 27, 0x12},  {28, H_ALERT, 30, 0x20},   {31, H_BIG, 32, 0x0A},
        {33, H_BATTERY, 34, 0x02},
    };
    uint8_t u[16];

    CHECK_EQ(n, 7);
    for (int i = 0; i < n && i < 7; i++) {
        CHECK_EQ(c[i].decl_handle, want[i].decl);
        CHECK_EQ(c[i].value_handle, want[i].value);
        CHECK_EQ(c[i].end_handle, want[i].end);
        CHECK_EQ(c[i].props, want[i].props);
        if (i < 6) {
            fx_uuid(u, (uint8_t)(i + 1));
            CHECK_EQ(c[i].uuid_len, 16);
            CHECK_MEM(c[i].uuid, u, 16);
        } else {
            CHECK_EQ(c[i].uuid_len, 2);
            CHECK_MEM(c[i].uuid, "\x19\x2A", 2);
        }
    }
}

static void test_discovery(void)
{
    struct world w;
    bt_gatt_char c[12];
    uint8_t uuid[16];
    uint16_t first = 0, last = 0, cccd = 0;
    int n = 0;

    /* at the default MTU: one declaration per response, many rounds */
    fx_start(&w, 61);
    sim_periph_set_mtu_request(w.g.p, false, 0);
    fx_connect(&w);
    fx_uuid(uuid, 0);
    CHECK_EQ(bt_gatt_find_service(w.h, uuid, &first, &last), BT_OK);
    CHECK_EQ(first, H_MAIN_FIRST);
    CHECK_EQ(last, H_MAIN_LAST);
    CHECK_EQ(sim_periph_att_count(w.g.p, 0x06), 1);
    fx_uuid(uuid, 99);
    CHECK_EQ(bt_gatt_find_service(w.h, uuid, &first, &last), BT_ERR_NOT_FOUND);

    CHECK_EQ(bt_gatt_find_chars(w.h, H_MAIN_FIRST, H_MAIN_LAST, c, 12, &n), BT_OK);
    check_chars(c, n);
    CHECK_EQ(sim_periph_att_count(w.g.p, 0x08), 8);

    CHECK_EQ(bt_gatt_find_cccd(w.h, &c[2], &cccd), BT_OK);
    CHECK_EQ(cccd, H_REPLY_CCCD);
    CHECK_EQ(bt_gatt_find_cccd(w.h, &c[3], &cccd), BT_OK); /* past another descriptor */
    CHECK_EQ(cccd, H_STATUS_CCCD);
    CHECK_EQ(bt_gatt_find_cccd(w.h, &c[4], &cccd), BT_OK);
    CHECK_EQ(cccd, H_ALERT_CCCD);
    CHECK_EQ(sim_periph_att_count(w.g.p, 0x04), 3);
    /* a characteristic with nothing after its value has none, and no
     * request is needed to know */
    CHECK_EQ(bt_gatt_find_cccd(w.h, &c[0], &cccd), BT_ERR_NOT_FOUND);
    CHECK_EQ(bt_gatt_find_cccd(w.h, &c[6], &cccd), BT_ERR_NOT_FOUND);
    CHECK_EQ(sim_periph_att_count(w.g.p, 0x04), 3);

    /* less room than characteristics: the first ones, with correct ends */
    CHECK_EQ(bt_gatt_find_chars(w.h, H_MAIN_FIRST, H_MAIN_LAST, c, 3, &n), BT_OK);
    CHECK_EQ(n, 3);
    CHECK_EQ(c[2].value_handle, H_REPLY);
    CHECK_EQ(c[2].end_handle, 23);
    /* a range with no declaration in it */
    CHECK_EQ(bt_gatt_find_chars(w.h, 8, 15, c, 12, &n), BT_OK);
    CHECK_EQ(n, 0);
    CHECK_EQ(bt_gatt_find_chars(w.h, 0, 15, c, 12, &n), BT_ERR_PARAM);
    CHECK_EQ(bt_gatt_find_chars(w.h, 20, 15, c, 12, &n), BT_ERR_PARAM);
    fx_end(&w);

    /* at MTU 185, from a device that puts two in a response; the responses
     * come in fragments */
    fx_start(&w, 61);
    sim_periph_set_entries_per_response(w.g.p, 2);
    fx_connect(&w);
    CHECK_EQ(bt_att_mtu(w.h), 185);
    CHECK_EQ(bt_gatt_find_chars(w.h, H_MAIN_FIRST, H_MAIN_LAST, c, 12, &n), BT_OK);
    check_chars(c, n);
    CHECK_EQ(sim_periph_att_count(w.g.p, 0x08), 5);
    fx_end(&w);

    /* as many as fit: six in one response of 128 bytes */
    fx_start(&w, 61);
    fx_connect(&w);
    CHECK_EQ(bt_gatt_find_chars(w.h, H_MAIN_FIRST, H_MAIN_LAST, c, 12, &n), BT_OK);
    check_chars(c, n);
    CHECK_EQ(sim_periph_att_count(w.g.p, 0x08), 3);
    fx_end(&w);
}

/* Discovery's long responses are what loses fragments; every round is
 * retried until it comes through whole. */
static void test_discovery_with_fragments_lost(void)
{
    struct world w;
    bt_gatt_char c[12];
    uint8_t uuid[16];
    uint16_t first = 0, last = 0, cccd = 0;
    int n = 0;

    uint32_t before;

    fx_start(&w, 62);
    fx_connect(&w);
    before = bt_get_counters(w.h)->pdus_discarded + bt_get_counters(w.h)->pdus_ignored;
    /* the first six declarations come in five fragments; with every sixth
     * inbound packet lost the first copy misses its tail and the second is
     * whole. Every fifth request is lost on its way out as well. */
    sim_fault_drop_every(w.s, 0, 6, 5);
    fx_uuid(uuid, 0);
    CHECK_EQ(bt_gatt_find_service(w.h, uuid, &first, &last), BT_OK);
    CHECK_EQ(first, H_MAIN_FIRST);
    CHECK_EQ(last, H_MAIN_LAST);
    CHECK_EQ(bt_gatt_find_chars(w.h, first, last, c, 12, &n), BT_OK);
    check_chars(c, n);
    CHECK_EQ(bt_gatt_find_cccd(w.h, &c[3], &cccd), BT_OK);
    CHECK_EQ(cccd, H_STATUS_CCCD);
    CHECK(bt_get_counters(w.h)->att_resends >= 1);
    /* an incomplete PDU was thrown away, not delivered */
    CHECK(bt_get_counters(w.h)->pdus_discarded + bt_get_counters(w.h)->pdus_ignored > before);
    CHECK(bt_link_up(w.h));
    fx_end(&w);
}

static void test_read_and_write(void)
{
    struct world w;
    uint8_t buf[300], value[200];
    size_t len = 0;

    fx_start(&w, 63);
    sim_periph_set_mtu_request(w.g.p, false, 0);
    fx_connect(&w);
    CHECK_EQ(bt_gatt_read(w.h, H_NAME, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(len, 6);
    CHECK_MEM(buf, "Gadget", 6);
    CHECK_EQ(bt_gatt_read(w.h, H_BATTERY, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(len, 1);
    CHECK_EQ(buf[0], 0x57);
    /* a small buffer gets exactly what it holds */
    memset(buf, 0xEE, sizeof buf);
    CHECK_EQ(bt_gatt_read(w.h, H_NAME, buf, 3, &len), BT_OK);
    CHECK_EQ(len, 3);
    CHECK_EQ(buf[3], 0xEE);
    /* at MTU 23 a long value comes cut to 22 bytes */
    CHECK_EQ(bt_gatt_read(w.h, H_BIG, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(len, 22);
    CHECK_MEM(buf, w.g.big, 22);

    /* the device's error codes come back as they are */
    CHECK_EQ(bt_gatt_read(w.h, 0x0FFF, buf, sizeof buf, &len), BT_ATT_INVALID_HANDLE);
    CHECK_EQ(bt_gatt_read(w.h, H_COMMAND, buf, sizeof buf, &len), 0x02);
    CHECK_EQ(bt_gatt_write(w.h, H_NAME, buf, 2), 0x03);
    sim_periph_set_insufficient_code(w.g.p, BT_ATT_INSUFFICIENT_AUTHENTICATION);
    CHECK_EQ(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len),
             BT_ATT_INSUFFICIENT_AUTHENTICATION);
    CHECK(bt_att_needs_pairing(BT_ATT_INSUFFICIENT_AUTHENTICATION));
    CHECK(!bt_att_needs_pairing(BT_ATT_INVALID_HANDLE));
    CHECK(!bt_att_needs_pairing(BT_ERR_TIMEOUT));
    CHECK(!bt_att_needs_pairing(BT_OK));

    /* at MTU 185: a read in three fragments, a write in seven */
    CHECK_EQ(bt_att_exchange_mtu(w.h), BT_OK);
    CHECK_EQ(bt_gatt_read(w.h, H_BIG, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(len, 60);
    CHECK_MEM(buf, w.g.big, 60);
    for (size_t i = 0; i < sizeof value; i++)
        value[i] = (uint8_t)(i * 3 + 1);
    CHECK_EQ(bt_gatt_write(w.h, H_BIG, value, 182), BT_OK);
    CHECK_EQ(w.g.big_len, 182);
    CHECK_MEM(w.g.big, value, 182);
    CHECK_EQ(bt_gatt_read(w.h, H_BIG, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(len, 182);
    CHECK_MEM(buf, value, 182);
    /* an empty value is a value */
    CHECK_EQ(bt_gatt_write(w.h, H_BIG, value, 0), BT_OK);
    CHECK_EQ(w.g.big_len, 0);
    CHECK_EQ(bt_gatt_read(w.h, H_BIG, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(len, 0);
    fx_end(&w);
}

static void test_notifications(void)
{
    struct world w;
    bt_notification n;
    uint8_t value[182];
    uint64_t t0;

    fx_start(&w, 64);
    fx_connect(&w);
    /* nothing is sent before the CCCD asks for it */
    CHECK_EQ(sim_gatt_notify(w.g.p, H_STATUS, (const uint8_t *)"x", 1), -1);
    CHECK_EQ(bt_gatt_subscribe(w.h, H_STATUS_CCCD, false), BT_OK);
    CHECK_EQ(sim_gatt_cccd_state(w.g.p, H_STATUS_CCCD), 0x0001);
    CHECK_EQ(sim_gatt_notify(w.g.p, H_STATUS, (const uint8_t *)"heat", 4), 0);
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 1000), BT_OK);
    CHECK_EQ(n.value_handle, H_STATUS);
    CHECK(!n.indication);
    CHECK_EQ(n.len, 4);
    CHECK_MEM(n.data, "heat", 4);
    /* none waiting: the wait lasts its time and says so */
    t0 = fx_now(&w);
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 700), BT_ERR_TIMEOUT);
    CHECK_EQ(fx_now(&w) - t0, 700);
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 0), BT_ERR_TIMEOUT);

    /* an indication is confirmed and delivered */
    CHECK_EQ(bt_gatt_subscribe(w.h, H_ALERT_CCCD, true), BT_OK);
    CHECK_EQ(sim_gatt_cccd_state(w.g.p, H_ALERT_CCCD), 0x0002);
    CHECK_EQ(sim_gatt_indicate(w.g.p, H_ALERT, (const uint8_t *)"!", 1), 0);
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 1000), BT_OK);
    CHECK_EQ(n.value_handle, H_ALERT);
    CHECK(n.indication);
    bt_wait(w.h, 50);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->confirmations, 1);

    /* one that arrives while a request waits for its response is kept */
    w.g.big_notifies = true;
    CHECK_EQ(bt_gatt_write(w.h, H_BIG, (const uint8_t *)"abc", 3), BT_OK);
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 0), BT_OK);
    CHECK_EQ(n.value_handle, H_STATUS);
    CHECK_MEM(n.data, "w", 1);
    w.g.big_notifies = false;

    /* as long as the MTU allows: 182 bytes, in seven fragments */
    for (size_t i = 0; i < sizeof value; i++)
        value[i] = (uint8_t)(255 - i);
    CHECK_EQ(sim_gatt_notify(w.g.p, H_STATUS, value, sizeof value), 0);
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 1000), BT_OK);
    CHECK_EQ(n.len, 182);
    CHECK_MEM(n.data, value, 182);

    /* nobody asks for a while: the latest sixteen are kept, in order */
    for (uint8_t i = 0; i < 20; i++)
        CHECK_EQ(sim_gatt_notify(w.g.p, H_STATUS, &i, 1), 0);
    CHECK_EQ(bt_wait(w.h, 500), BT_OK);
    CHECK_EQ(bt_get_counters(w.h)->notifications_dropped, 4);
    for (uint8_t i = 4; i < 20; i++) {
        CHECK_EQ(bt_gatt_next_notification(w.h, &n, 0), BT_OK);
        CHECK_EQ(n.data[0], i);
    }
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 0), BT_ERR_TIMEOUT);

    /* thrown away on request */
    sim_gatt_notify(w.g.p, H_STATUS, (const uint8_t *)"old", 3);
    bt_wait(w.h, 50);
    bt_gatt_drop_notifications(w.h);
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 0), BT_ERR_TIMEOUT);

    /* and a new link starts with none: CCCDs and queue are the old link's */
    sim_gatt_notify(w.g.p, H_STATUS, (const uint8_t *)"old", 3);
    bt_wait(w.h, 50);
    bt_disconnect(w.h);
    fx_connect(&w);
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 100), BT_ERR_TIMEOUT);
    CHECK_EQ(sim_gatt_cccd_state(w.g.p, H_STATUS_CCCD), 0);
    fx_end(&w);
}

/* A request whose response does not come is sent again: 1.5 s, five times. */
static void test_att_retries(void)
{
    struct world w;
    uint8_t buf[8];
    size_t len = 0;
    uint64_t t0;

    /* the response is lost */
    fx_start(&w, 65);
    fx_connect(&w);
    sim_fault_drop_acl_to_host(w.s, 0, 1);
    t0 = fx_now(&w);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(len, 4);
    CHECK(fx_now(&w) - t0 >= 1500 && fx_now(&w) - t0 < 1600);
    CHECK_EQ(bt_get_counters(w.h)->att_resends, 1);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->reads, 2);

    /* the request is lost */
    sim_fault_drop_acl_to_device(w.s, 0, 1);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->reads, 3);
    CHECK_EQ(bt_get_counters(w.h)->att_resends, 2);

    /* four responses lost: the fifth send still gets through */
    sim_fault_drop_acl_to_host(w.s, 0, 4);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(bt_get_counters(w.h)->att_timeouts, 0);

    /* a device that answers nothing: a timeout, with the link still up */
    sim_periph_set_mute(w.g.p, true);
    t0 = fx_now(&w);
    CHECK_EQ(bt_gatt_read(w.h, H_BATTERY, buf, sizeof buf, &len), BT_ERR_TIMEOUT);
    CHECK(fx_now(&w) - t0 >= 7500 && fx_now(&w) - t0 < 8000);
    CHECK_EQ(sim_periph_att_count(w.g.p, 0x0A), 2 + 1 + 5 + 5); /* five sends, no more */
    CHECK_EQ(bt_get_counters(w.h)->att_timeouts, 1);
    CHECK(bt_link_up(w.h));
    CHECK(bt_get_counters(w.h)->link_checks >= 1);
    /* and the next request works again */
    sim_periph_set_mute(w.g.p, false);
    CHECK_EQ(bt_gatt_read(w.h, H_BATTERY, buf, sizeof buf, &len), BT_OK);
    fx_end(&w);
}

/* A response is taken only if it answers the request in flight. */
static void test_att_stray_responses(void)
{
    static const uint8_t read_rsp[3] = {0x0B, 'n', 'o'};
    static const uint8_t other_error[5] = {0x01, 0x0A, 0x20, 0x00, 0x0A};
    static const uint8_t write_rsp[1] = {0x13};
    struct world w;
    bt_gatt_char c[12];
    uint8_t late[23] = {0x09, 21, 17, 0, 0x02, 18, 0};
    uint8_t late_error[5] = {0x01, 0x08, 17, 0x00, 0x0A};
    uint8_t buf[8];
    size_t len = 0;
    int n = 0;
    uint32_t ignored;

    fx_start(&w, 66);
    fx_connect(&w);
    ignored = bt_get_counters(w.h)->pdus_ignored;

    /* the late answer to an earlier discovery round, for handles before
     * the ones now asked about */
    sim_periph_send_att(w.g.p, late, sizeof late);
    sim_periph_send_att(w.g.p, late_error, sizeof late_error);
    CHECK_EQ(bt_gatt_find_chars(w.h, 28, H_MAIN_LAST, c, 12, &n), BT_OK);
    CHECK_EQ(n, 3);
    CHECK_EQ(c[0].value_handle, H_ALERT);
    CHECK_EQ(c[1].value_handle, H_BIG);
    CHECK_EQ(c[2].value_handle, H_BATTERY);
    CHECK_EQ(bt_get_counters(w.h)->pdus_ignored, ignored + 2);

    /* a response of another kind, and an error naming another request */
    sim_periph_send_att(w.g.p, read_rsp, sizeof read_rsp);
    sim_periph_send_att(w.g.p, other_error, sizeof other_error);
    CHECK_EQ(bt_gatt_write(w.h, H_BIG, (const uint8_t *)"zz", 2), BT_OK);
    CHECK_EQ(w.g.big_len, 2);
    CHECK_EQ(bt_get_counters(w.h)->pdus_ignored, ignored + 4);

    /* a response when nothing was asked */
    sim_periph_send_att(w.g.p, write_rsp, 1);
    bt_wait(w.h, 50);
    CHECK_EQ(bt_get_counters(w.h)->pdus_ignored, ignored + 5);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(len, 4);
    fx_end(&w);
}

/* The central's server face: what the device asks is answered, always. */
static void test_server_face(void)
{
    static const struct {
        uint8_t pdu[8];
        size_t len;
        uint8_t answer[5];
        size_t answer_len; /* 0: nothing may be sent */
    } c[] = {
        {{0x04, 0x01, 0x00, 0xFF, 0xFF}, 5, {0x01, 0x04, 0x01, 0x00, 0x0A}, 5},
        {{0x06, 0x02, 0x00, 0xFF, 0xFF, 0x00, 0x28}, 7, {0x01, 0x06, 0x02, 0x00, 0x0A}, 5},
        {{0x08, 0x03, 0x00, 0xFF, 0xFF, 0x03, 0x28}, 7, {0x01, 0x08, 0x03, 0x00, 0x0A}, 5},
        {{0x10, 0x01, 0x00, 0xFF, 0xFF, 0x00, 0x28}, 7, {0x01, 0x10, 0x01, 0x00, 0x0A}, 5},
        {{0x0A, 0x05, 0x00}, 3, {0x01, 0x0A, 0x05, 0x00, 0x01}, 5},
        {{0x0C, 0x06, 0x00, 0x00, 0x00}, 5, {0x01, 0x0C, 0x06, 0x00, 0x01}, 5},
        {{0x12, 0x07, 0x00, 0xAA}, 4, {0x01, 0x12, 0x07, 0x00, 0x01}, 5},
        {{0x16, 0x08, 0x00, 0x00, 0x00, 0xAA}, 6, {0x01, 0x16, 0x08, 0x00, 0x01}, 5},
        {{0x0E, 0x01, 0x00, 0x02, 0x00}, 5, {0x01, 0x0E, 0x00, 0x00, 0x06}, 5},
        {{0x18, 0x01}, 2, {0x01, 0x18, 0x00, 0x00, 0x06}, 5},
        {{0x20, 0x01, 0x00, 0x02, 0x00}, 5, {0x01, 0x20, 0x00, 0x00, 0x06}, 5},
        {{0x3A, 0x01, 0x00}, 3, {0x01, 0x3A, 0x00, 0x00, 0x06}, 5}, /* a request nobody knows */
        {{0x02, 131, 0x00}, 3, {0x03, 185, 0x00}, 3},
        {{0x52, 0x05, 0x00, 0xAA}, 4, {0}, 0}, /* a command    */
        {{0xD2, 0x05, 0x00, 0xAA}, 4, {0}, 0}, /* a signed one */
        {{0x1E}, 1, {0}, 0},                   /* a confirmation */
        {{0x0A}, 1, {0x01, 0x0A, 0x00, 0x00, 0x01}, 5}, /* too short to name a handle */
    };
    struct world w;
    uint8_t pdu[8], buf[8];
    size_t len = 0;

    fx_start(&w, 67);
    sim_periph_set_mtu_request(w.g.p, false, 0);
    fx_connect(&w);
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        sim_periph_clear_host_answers(w.g.p);
        CHECK_EQ(sim_periph_send_att(w.g.p, c[i].pdu, c[i].len), 0);
        CHECK_EQ(bt_wait(w.h, 50), BT_OK);
        if (c[i].answer_len == 0) {
            CHECK_EQ(sim_periph_host_answers(w.g.p), 0);
            continue;
        }
        CHECK_EQ(sim_periph_host_answers(w.g.p), 1);
        CHECK_EQ(sim_periph_host_answer(w.g.p, 0, pdu, sizeof pdu), c[i].answer_len);
        CHECK_MEM(pdu, c[i].answer, c[i].answer_len);
    }
    /* the MTU request above was adopted: the smaller of 131 and 185 */
    CHECK_EQ(bt_att_mtu(w.h), 131);
    /* and none of it disturbed the client side */
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);

    /* a request from the device in the middle of one of ours */
    sim_periph_clear_host_answers(w.g.p);
    sim_periph_send_att(w.g.p, c[4].pdu, c[4].len);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(sim_periph_host_answers(w.g.p), 1);
    fx_end(&w);
}

int main(void)
{
    RUN(test_bring_up);
    RUN(test_bring_up_shared_buffers);
    RUN(test_bring_up_all_answers_lost);
    RUN(test_bring_up_first_answers_lost);
    RUN(test_scan_merges_what_it_hears);
    RUN(test_scan_with_reports_lost);
    RUN(test_scan_discards_stale_reports);
    RUN(test_scan_tolerates_lost_answers);
    RUN(test_scan_enable_refused);
    RUN(test_scan_hears_nothing);
    RUN(test_scan_malformed_reports);
    RUN(test_scan_table_full);
    RUN(test_connect);
    RUN(test_device_request_before_the_link_is_known);
    RUN(test_connect_event_lost);
    RUN(test_connect_command_status_lost);
    RUN(test_connect_own_copy_cannot_be_told_from_a_stale_link);
    RUN(test_connect_search_asks_again);
    RUN(test_connect_no_answer);
    RUN(test_connect_with_a_creation_left_pending);
    RUN(test_connect_stale_link);
    RUN(test_connect_refused);
    RUN(test_connect_enhanced_event);
    RUN(test_disconnect);
    RUN(test_peer_disconnects);
    RUN(test_link_vanishes);
    RUN(test_encrypt_with_stored_key);
    RUN(test_encrypt_event_lost);
    RUN(test_encrypt_key_missing);
    RUN(test_encrypt_refused);
    RUN(test_encrypt_command_status_lost);
    RUN(test_pair_starts_encryption_once);
    RUN(test_encrypt_on_a_vanished_link);
    RUN(test_pair_first_time);
    RUN(test_the_device_asks_for_its_timing);
    RUN(test_a_lost_timing_request);
    RUN(test_security_request_is_ignored);
    RUN(test_pair_refused);
    RUN(test_pair_keys);
    RUN(test_pair_key_size);
    RUN(test_pair_confirm_mismatch);
    RUN(test_pair_with_lost_pdus);
    RUN(test_pair_no_answer);
    RUN(test_pair_on_a_vanished_link);
    RUN(test_att_is_served_during_pairing);
    RUN(test_mtu);
    RUN(test_discovery);
    RUN(test_discovery_with_fragments_lost);
    RUN(test_read_and_write);
    RUN(test_notifications);
    RUN(test_att_retries);
    RUN(test_att_stray_responses);
    RUN(test_server_face);
    return tk_finish("test_stack");
}
