/*
 * The stack against the simulator, part two: what the transport and the
 * shared controller do to it. L2CAP reassembly, flow control, damaged and
 * surplus events, the controller taken away, opening that fails, stalled
 * endpoints, what must never be sent twice, and the runs under loss.
 */
#include <pthread.h>
#include <time.h>

#include "fixture.h"

/* ---- L2CAP ------------------------------------------------------------------ */

static int take(struct world *w, bt_notification *n)
{
    return bt_gatt_next_notification(w->h, n, 20);
}

static void test_l2cap_inbound(void)
{
    struct world w;
    const bt_counters *c;
    bt_notification n;
    uint8_t frame[64], whole[12], raw[64], buf[8];
    uint32_t discarded, ignored, truncated;
    size_t len;

    fx_start(&w, 100);
    sim_periph_set_mtu_request(w.g.p, false, 0);
    sim_periph_set_security_request(w.g.p, false);
    fx_connect(&w);
    c = bt_get_counters(w.h);
    CHECK_EQ(bt_link_handle(w.h), 0x0040);
    fx_notification_frame(whole, 4, H_STATUS, (const uint8_t *)"12345", 5); /* 12 bytes */

    /* a start is whatever is not a continuation: 0b10 from controllers, 0b00 too */
    for (unsigned flag = 0; flag < 4; flag++) {
        uint8_t tag = (uint8_t)('A' + flag);

        if (flag == 1)
            continue;
        len = fx_notification_frame(frame, 4, H_STATUS, &tag, 1);
        fx_inject_acl(&w, 0x0040, flag, frame, len);
        CHECK_EQ(take(&w, &n), BT_OK);
        CHECK_EQ(n.value_handle, H_STATUS);
        CHECK_EQ(n.len, 1);
        CHECK_EQ(n.data[0], tag);
    }
    CHECK_EQ(c->pdus_discarded, 0);

    /* in two fragments */
    fx_inject_acl(&w, 0x0040, 2, whole, 6);
    fx_inject_acl(&w, 0x0040, 1, whole + 6, 6);
    CHECK_EQ(take(&w, &n), BT_OK);
    CHECK_EQ(n.len, 5);
    CHECK_MEM(n.data, "12345", 5);
    /* in twelve */
    fx_inject_acl(&w, 0x0040, 2, whole, 4);
    for (int i = 4; i < 12; i++)
        fx_inject_acl(&w, 0x0040, 1, whole + i, 1);
    CHECK_EQ(take(&w, &n), BT_OK);
    CHECK_MEM(n.data, "12345", 5);
    /* both fragments in one transfer */
    memcpy(raw, "\x40\x20\x06\x00", 4);
    memcpy(raw + 4, whole, 6);
    memcpy(raw + 10, "\x40\x10\x06\x00", 4);
    memcpy(raw + 14, whole + 6, 6);
    sim_inject_acl(w.s, raw, 20);
    CHECK_EQ(take(&w, &n), BT_OK);
    CHECK_MEM(n.data, "12345", 5);

    /* a new start arrives before the PDU is complete: the partial one goes */
    discarded = c->pdus_discarded;
    fx_inject_acl(&w, 0x0040, 2, whole, 6);
    len = fx_notification_frame(frame, 4, H_STATUS, (const uint8_t *)"N", 1);
    fx_inject_acl(&w, 0x0040, 2, frame, len);
    CHECK_EQ(take(&w, &n), BT_OK);
    CHECK_EQ(n.data[0], 'N');
    CHECK_EQ(take(&w, &n), BT_ERR_TIMEOUT);
    CHECK_EQ(c->pdus_discarded, discarded + 1);

    /* a continuation with no start before it */
    ignored = c->pdus_ignored;
    fx_inject_acl(&w, 0x0040, 1, whole + 6, 6);
    CHECK_EQ(take(&w, &n), BT_ERR_TIMEOUT);
    CHECK_EQ(c->pdus_ignored, ignored + 1);
    CHECK_EQ(c->pdus_discarded, discarded + 1);

    /* a continuation for another handle; the right one then has nothing to continue */
    fx_inject_acl(&w, 0x0040, 2, whole, 6);
    fx_inject_acl(&w, 0x0041, 1, whole + 6, 6);
    fx_inject_acl(&w, 0x0040, 1, whole + 6, 6);
    CHECK_EQ(take(&w, &n), BT_ERR_TIMEOUT);
    CHECK_EQ(c->pdus_discarded, discarded + 2);

    /* a continuation that would overrun the announced length */
    fx_inject_acl(&w, 0x0040, 2, whole, 6);
    fx_inject_acl(&w, 0x0040, 1, frame, 10);
    CHECK_EQ(take(&w, &n), BT_ERR_TIMEOUT);
    CHECK_EQ(c->pdus_discarded, discarded + 3);

    /* a start shorter than the L2CAP header */
    fx_inject_acl(&w, 0x0040, 2, whole, 3);
    CHECK_EQ(take(&w, &n), BT_ERR_TIMEOUT);
    CHECK_EQ(c->pdus_discarded, discarded + 4);
    /* a start longer than the PDU it announces */
    memcpy(frame, whole, 12);
    frame[0] = 2;
    fx_inject_acl(&w, 0x0040, 2, frame, 12);
    CHECK_EQ(take(&w, &n), BT_ERR_TIMEOUT);
    CHECK_EQ(c->pdus_discarded, discarded + 5);
    /* a PDU larger than the stack supports */
    memcpy(frame, whole, 12);
    frame[0] = 0xBC;
    frame[1] = 0x02; /* 700 bytes announced */
    fx_inject_acl(&w, 0x0040, 2, frame, 12);
    fx_inject_acl(&w, 0x0040, 1, whole, 12);
    CHECK_EQ(take(&w, &n), BT_ERR_TIMEOUT);
    CHECK_EQ(c->pdus_discarded, discarded + 6);

    /* the tail of a transfer went to the other reader */
    truncated = c->acl_truncated;
    sim_fault_truncate_acl(w.s, 0);
    fx_inject_acl(&w, 0x0040, 2, whole, 12);
    CHECK_EQ(take(&w, &n), BT_ERR_TIMEOUT);
    CHECK_EQ(c->acl_truncated, truncated + 1);
    /* ... in the middle of a PDU, which is then given up */
    fx_inject_acl(&w, 0x0040, 2, whole, 6);
    bt_wait(w.h, 5);
    sim_fault_truncate_acl(w.s, 0);
    fx_inject_acl(&w, 0x0040, 1, whole + 6, 6);
    CHECK_EQ(take(&w, &n), BT_ERR_TIMEOUT);
    CHECK_EQ(c->acl_truncated, truncated + 2);
    CHECK_EQ(c->pdus_discarded, discarded + 7);
    /* a length field that promises more than the transfer holds, and a
     * transfer too short to hold a header */
    memcpy(raw, "\x40\x20\x32\x00", 4);
    memcpy(raw + 4, whole, 6);
    sim_inject_acl(w.s, raw, 10);
    sim_inject_acl(w.s, raw, 3);
    CHECK_EQ(take(&w, &n), BT_ERR_TIMEOUT);
    CHECK_EQ(c->acl_truncated, truncated + 4);

    /* a half-built PDU that has waited too long has lost its tail: what
     * comes now continues something else */
    discarded = c->pdus_discarded;
    ignored = c->pdus_ignored;
    fx_inject_acl(&w, 0x0040, 2, whole, 6);
    bt_wait(w.h, 500);
    fx_inject_acl(&w, 0x0040, 1, whole + 6, 6); /* in time */
    CHECK_EQ(take(&w, &n), BT_OK);
    CHECK_MEM(n.data, "12345", 5);
    fx_inject_acl(&w, 0x0040, 2, whole, 6);
    bt_wait(w.h, 1500);
    fx_inject_acl(&w, 0x0040, 1, whole + 6, 6); /* fits, and is not its tail */
    CHECK_EQ(take(&w, &n), BT_ERR_TIMEOUT);
    CHECK_EQ(c->pdus_discarded, discarded + 1);
    CHECK_EQ(c->pdus_ignored, ignored + 1);

    /* other channels and other handles are not ours */
    ignored = c->pdus_ignored;
    len = fx_notification_frame(frame, 5, H_STATUS, (const uint8_t *)"S", 1); /* signalling */
    fx_inject_acl(&w, 0x0040, 2, frame, len);
    len = fx_notification_frame(frame, 0x0040, H_STATUS, (const uint8_t *)"D", 1);
    fx_inject_acl(&w, 0x0040, 2, frame, len);
    len = fx_notification_frame(frame, 4, H_STATUS, (const uint8_t *)"O", 1);
    fx_inject_acl(&w, 0x0041, 2, frame, len);
    CHECK_EQ(take(&w, &n), BT_ERR_TIMEOUT);
    CHECK_EQ(c->pdus_ignored, ignored + 3);
    /* an empty PDU, and a notification too short to name a handle */
    fx_inject_acl(&w, 0x0040, 2, (const uint8_t *)"\x00\x00\x04\x00", 4);
    fx_inject_acl(&w, 0x0040, 2, (const uint8_t *)"\x02\x00\x04\x00\x1B\x19", 6);
    CHECK_EQ(take(&w, &n), BT_ERR_TIMEOUT);

    /* after all that the link works as before */
    CHECK(bt_link_up(w.h));
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(len, 4);
    fx_end(&w);
}

/* A lost fragment makes the PDU incomplete; the layer above asks again. */
static void test_l2cap_lost_fragment(void)
{
    struct world w;
    uint8_t buf[200];
    size_t len = 0;

    fx_start(&w, 101);
    fx_connect(&w);
    w.g.big_len = 150; /* a response of 151 bytes: six fragments */
    for (unsigned lost = 0; lost < 6; lost++) {
        uint32_t resends = bt_get_counters(w.h)->att_resends;

        sim_fault_drop_acl_to_host(w.s, lost, 1);
        memset(buf, 0, sizeof buf);
        CHECK_EQ(bt_gatt_read(w.h, H_BIG, buf, sizeof buf, &len), BT_OK);
        CHECK_EQ(len, 150);
        CHECK_MEM(buf, w.g.big, 150);
        CHECK_EQ(bt_get_counters(w.h)->att_resends, resends + 1);
    }
    /* the same in the other direction: a write in seven fragments */
    for (unsigned lost = 0; lost < 7; lost++) {
        for (size_t i = 0; i < 182; i++)
            buf[i] = (uint8_t)(i + lost);
        sim_fault_drop_acl_to_device(w.s, lost, 1);
        CHECK_EQ(bt_gatt_write(w.h, H_BIG, buf, 182), BT_OK);
        CHECK_EQ(w.g.big_len, 182);
        CHECK_MEM(w.g.big, buf, 182);
    }
    fx_end(&w);
}

/* ---- flow control ---------------------------------------------------------------- */

static void test_flow_control(void)
{
    static const struct {
        uint8_t count;
        uint32_t window;
    } c[] = {{1, 1}, {2, 2}, {3, 3}, {4, 3}, {12, 3}};
    struct world w;
    uint8_t value[182];
    uint64_t t0;

    for (size_t i = 0; i < sizeof value; i++)
        value[i] = (uint8_t)(i * 5);

    /* never more in flight than three, or than the controller has room for */
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        fx_world(&w, 110);
        sim_ctrl_set_le_buffers(w.s, 27, c[i].count);
        CHECK_EQ(bt_open(w.h), BT_OK);
        fx_connect(&w);
        CHECK_EQ(bt_gatt_write(w.h, H_BIG, value, sizeof value), BT_OK);
        CHECK_EQ(w.g.big_len, sizeof value);
        CHECK_MEM(w.g.big, value, sizeof value);
        CHECK_EQ(sim_get_stats(w.s)->acl_in_flight_max, c[i].window);
        /* with every completion reported, none had to be assumed */
        CHECK_EQ(bt_get_counters(w.h)->credits_assumed, 0);
        fx_end(&w);
    }

    /* Number Of Completed Packets never arrives: a credit is taken back
     * after 100 ms, and sending goes on */
    fx_start(&w, 110);
    fx_connect(&w);
    sim_fault_drop_event(w.s, 0x13, SIM_ANY, 0, SIM_FOREVER);
    t0 = fx_now(&w);
    CHECK_EQ(bt_gatt_write(w.h, H_BIG, value, sizeof value), BT_OK);
    CHECK_MEM(w.g.big, value, sizeof value);
    CHECK(fx_now(&w) - t0 >= 200 && fx_now(&w) - t0 < 500);
    CHECK(bt_get_counters(w.h)->credits_assumed >= 6);
    CHECK_EQ(sim_get_stats(w.s)->acl_in_flight_max, 3);
    for (int i = 0; i < 10; i++)
        CHECK_EQ(bt_gatt_write(w.h, H_BIG, value, 100), BT_OK);
    fx_end(&w);

    /* a new link starts with a full window, whatever the old one owed */
    fx_start(&w, 110);
    fx_connect(&w);
    sim_fault_drop_event(w.s, 0x13, SIM_ANY, 0, SIM_FOREVER);
    CHECK_EQ(bt_gatt_write_cmd(w.h, H_BIG, value, 40), BT_OK); /* two packets owed */
    bt_disconnect(w.h);
    sim_fault_clear(w.s);
    fx_connect(&w);
    t0 = fx_now(&w);
    CHECK_EQ(bt_gatt_write(w.h, H_BIG, value, 60), BT_OK); /* three packets at once */
    CHECK(fx_now(&w) - t0 < 50);
    fx_end(&w);
}

/* ---- events -------------------------------------------------------------------- */

static void test_events_share_a_transfer(void)
{
    /* Hardware Error, an answer nobody waits for, and the end of our link,
     * back to back in one transfer */
    static const uint8_t three[] = {0x10, 0x01, 0x42, 0x0E, 0x04, 0x01, 0x09, 0x10, 0x00,
                                    0x05, 0x04, 0x00, 0x40, 0x00, 0x13};
    struct world w;
    bt_bond bond;
    uint8_t value[182] = {1, 2, 3};

    fx_start(&w, 120);
    fx_connect(&w);
    sim_inject_event(w.s, three, sizeof three);
    CHECK_EQ(bt_wait(w.h, 100), BT_ERR_LINK_DOWN);
    CHECK_EQ(bt_get_counters(w.h)->hardware_errors, 1);
    CHECK_EQ(bt_link_down_reason(w.h), 0x13);
    CHECK_EQ(bt_get_counters(w.h)->events_truncated, 0);
    fx_end(&w);

    /* a whole session against a controller that packs its events together */
    fx_world(&w, 120);
    sim_ctrl_set_coalesce_events(w.s, true);
    CHECK_EQ(bt_open(w.h), BT_OK);
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_OK);
    CHECK_EQ(bt_scan_listen(w.h, 500), 1);
    fx_connect(&w);
    fx_pair(&w, &bond);
    CHECK_EQ(bt_gatt_write(w.h, H_BIG, value, sizeof value), BT_OK);
    CHECK_EQ(w.g.big_len, sizeof value);
    CHECK_EQ(bt_disconnect(w.h), BT_OK);
    fx_connect(&w);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY), BT_ENC_ON);
    CHECK_EQ(bt_get_counters(w.h)->events_truncated, 0);
    CHECK_EQ(bt_get_counters(w.h)->credits_assumed, 0);
    fx_end(&w);
}

static void test_event_cut_short(void)
{
    static const uint8_t whole_then_half[] = {0x10, 0x01, 0x42, 0x0E, 0x04, 0x01};
    struct world w;
    uint32_t resent;

    fx_start(&w, 121);
    fx_connect(&w);
    /* a command's answer loses its tail: it is dropped and the command resent */
    resent = bt_get_counters(w.h)->commands_resent;
    sim_fault_truncate_event(w.s, 0);
    CHECK_EQ(bt_link_check(w.h), BT_OK);
    CHECK_EQ(bt_get_counters(w.h)->events_truncated, 1);
    CHECK_EQ(bt_get_counters(w.h)->commands_resent, resent + 1);
    /* the whole event before a cut one still counts */
    sim_inject_event(w.s, whole_then_half, sizeof whole_then_half);
    bt_wait(w.h, 10);
    CHECK_EQ(bt_get_counters(w.h)->hardware_errors, 1);
    CHECK_EQ(bt_get_counters(w.h)->events_truncated, 2);
    /* a single byte */
    sim_inject_event(w.s, whole_then_half, 1);
    bt_wait(w.h, 10);
    CHECK_EQ(bt_get_counters(w.h)->events_truncated, 3);
    CHECK(bt_link_up(w.h));
    fx_end(&w);
}

static void test_events_nobody_waits_for(void)
{
    static const uint8_t stray_answer[4] = {0x01, 0x09, 0x10, 0x00};
    static const uint8_t vendor[3] = {0x01, 0x02, 0x03};
    static const uint8_t update[10] = {0x03, 0x00, 0x41, 0x00, 0x18, 0x00, 0x00, 0x00, 0xC8, 0x00};
    static const uint8_t failed_disc[4] = {0x0C, 0x40, 0x00, 0x13};
    static const uint8_t other_disc[4] = {0x00, 0x41, 0x00, 0x13};
    static const uint8_t other_enc[4] = {0x00, 0x41, 0x00, 0x01};
    static const uint8_t short_nocp[3] = {0x05, 0x40, 0x00};
    static const uint8_t short_answer[2] = {0x01, 0x09};
    struct world w;
    uint8_t buf[8];
    size_t len = 0;
    uint32_t ignored;

    fx_start(&w, 122);
    fx_connect(&w);

    /* more than the queue holds: the oldest go, and are counted */
    for (int i = 0; i < 60; i++)
        fx_inject_event(&w, 0x0E, stray_answer, sizeof stray_answer);
    CHECK_EQ(bt_wait(w.h, 50), BT_OK);
    CHECK_EQ(bt_get_counters(w.h)->events_dropped, 12);
    CHECK_EQ(bt_link_check(w.h), BT_OK);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);

    /* kinds the stack has no use for */
    ignored = bt_get_counters(w.h)->events_ignored;
    fx_inject_event(&w, 0xFF, vendor, sizeof vendor);
    fx_inject_event(&w, 0x3E, update, sizeof update); /* LE Connection Update Complete, another link's */
    fx_inject_event(&w, 0x3E, NULL, 0);
    fx_inject_event(&w, 0x13, short_nocp, sizeof short_nocp);
    fx_inject_event(&w, 0x13, NULL, 0);
    fx_inject_event(&w, 0x0E, short_answer, sizeof short_answer);
    fx_inject_event(&w, 0x05, NULL, 0);
    fx_inject_event(&w, 0x08, NULL, 0);
    CHECK_EQ(bt_wait(w.h, 50), BT_OK);
    CHECK_EQ(bt_get_counters(w.h)->events_ignored, ignored + 2);

    /* news that is not about our link */
    fx_inject_event(&w, 0x05, failed_disc, 4); /* a disconnection that failed */
    fx_inject_event(&w, 0x05, other_disc, 4);
    fx_inject_event(&w, 0x08, other_enc, 4);
    CHECK_EQ(bt_wait(w.h, 50), BT_OK);
    CHECK(bt_link_up(w.h));
    CHECK(!bt_link_encrypted(w.h));
    CHECK_EQ(bt_link_check(w.h), BT_OK);

    /* a Hardware Error is logged and survived */
    fx_inject_event(&w, 0x10, (const uint8_t *)"\x07", 1);
    CHECK_EQ(bt_wait(w.h, 50), BT_OK);
    CHECK_EQ(bt_get_counters(w.h)->hardware_errors, 1);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    fx_end(&w);
}

/* The host was away for a while: what did not fit the receive slots is
 * gone, and the rest is in order. */
static void test_receive_slots_overrun(void)
{
    struct world w;
    bt_notification n;
    uint8_t buf[8];
    size_t len = 0;
    int got = 0;

    fx_start(&w, 123);
    fx_connect(&w);
    CHECK_EQ(bt_gatt_subscribe(w.h, H_STATUS_CCCD, false), BT_OK);
    for (uint8_t i = 0; i < 30; i++)
        sim_gatt_notify(w.g.p, H_STATUS, &i, 1);
    sim_advance(w.s, 3000);
    CHECK_EQ(sim_get_stats(w.s)->transfers_overrun, 14);
    while (bt_gatt_next_notification(w.h, &n, 0) == BT_OK) {
        CHECK_EQ(n.data[0], got);
        got++;
    }
    CHECK_EQ(got, 16);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    fx_end(&w);
}

/* ---- the controller taken away --------------------------------------- */

static void test_taken_away_while_connected(void)
{
    struct world w;
    bt_bond bond, other;
    bt_notification n;
    uint8_t buf[8];
    size_t len = 0;
    uint64_t t0;

    fx_start(&w, 130);
    fx_connect(&w);
    fx_pair(&w, &bond);
    CHECK_EQ(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len), BT_OK);

    sim_fault_take_away(w.s);
    /* the next read fails; the link counts as down, the controller as gone */
    t0 = fx_now(&w);
    CHECK_EQ(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len), BT_ERR_GONE);
    CHECK_EQ(fx_now(&w), t0);
    CHECK(bt_is_gone(w.h));
    CHECK(bt_is_open(w.h));
    CHECK(!bt_link_up(w.h));
    CHECK(!bt_link_encrypted(w.h));
    CHECK_EQ(bt_link_down_reason(w.h), BT_DOWN_GONE);
    CHECK_EQ(sim_get_stats(w.s)->acl_refused, 1);
    /* while gone nothing is attempted: every call says so at once */
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_ERR_GONE);
    CHECK_EQ(bt_scan_listen(w.h, 1000), BT_ERR_GONE);
    CHECK_EQ(bt_connect(w.h, w.g.addr, w.g.addr_type), BT_ERR_GONE);
    CHECK_EQ(bt_pair(w.h, &other), BT_ERR_GONE);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, 1000), BT_ERR_GONE);
    CHECK_EQ(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len), BT_ERR_GONE);
    CHECK_EQ(bt_gatt_write_cmd(w.h, H_COMMAND, buf, 1), BT_ERR_GONE);
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 1000), BT_ERR_GONE);
    CHECK_EQ(bt_link_check(w.h), BT_ERR_GONE);
    CHECK_EQ(bt_disconnect(w.h), BT_ERR_GONE);
    CHECK_EQ(bt_wait(w.h, 10), BT_ERR_GONE);
    CHECK_EQ(sim_get_stats(w.s)->commands_refused, 0);
    CHECK_EQ(sim_get_stats(w.s)->acl_refused, 1);
    CHECK_EQ(sim_get_stats(w.s)->opens, 1);

    /* opening again closes the stale device and opens it afresh, exactly once */
    CHECK_EQ(bt_open(w.h), BT_OK);
    CHECK(!bt_is_gone(w.h));
    CHECK_EQ(sim_get_stats(w.s)->opens, 2);
    CHECK_EQ(sim_get_stats(w.s)->closes, 1);
    CHECK_EQ(fx_commands(&w, 0x1009), 2); /* brought up again */
    fx_connect(&w);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY), BT_ENC_ON);
    CHECK_EQ(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(sim_get_stats(w.s)->opens, 2);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->pairing_requests, 1);
    fx_end(&w);

    /* found out by a command instead of a write */
    fx_start(&w, 130);
    fx_connect(&w);
    sim_fault_take_away(w.s);
    CHECK_EQ(bt_link_check(w.h), BT_ERR_GONE);
    CHECK(bt_is_gone(w.h));
    CHECK(!bt_link_up(w.h));
    CHECK_EQ(sim_get_stats(w.s)->commands_refused, 1);
    CHECK_EQ(bt_open(w.h), BT_OK);
    fx_connect(&w);
    fx_end(&w);

    /* in the middle of a pairing */
    fx_start(&w, 130);
    sim_periph_set_pairable(w.g.p, true);
    fx_connect(&w);
    sim_fault_drop_acl_to_device(w.s, 0, 1);
    sim_after(w.s, 1000, fx_later_take_away, &w);
    CHECK_EQ(bt_pair(w.h, &other), BT_ERR_GONE);
    CHECK(bt_is_gone(w.h));
    fx_end(&w);
}

static void test_taken_away_while_idle(void)
{
    struct world w;

    fx_start(&w, 131);
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_OK);
    CHECK_EQ(bt_scan_listen(w.h, 300), 1);
    bt_scan_stop(w.h);

    sim_fault_take_away(w.s);
    /* a scan finds out */
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_ERR_GONE);
    CHECK(bt_is_gone(w.h));
    CHECK_EQ(sim_get_stats(w.s)->commands_refused, 1);
    /* the next one reopens and lists the device */
    CHECK_EQ(bt_open(w.h), BT_OK);
    CHECK_EQ(sim_get_stats(w.s)->opens, 2);
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_OK);
    CHECK_EQ(bt_scan_listen(w.h, 300), 1);
    bt_scan_stop(w.h);
    fx_end(&w);

    /* taken away while a scan is listening: nothing at all is heard, which
     * is the visible sign, and the next command finds out */
    fx_start(&w, 131);
    sim_periph_set_in_range(w.g.p, false);
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_OK);
    sim_fault_take_away(w.s);
    sim_periph_set_in_range(w.g.p, true);
    CHECK_EQ(bt_scan_listen(w.h, 2000), 0);
    bt_scan_stop(w.h);
    CHECK(bt_is_gone(w.h));
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_ERR_GONE);
    CHECK_EQ(bt_open(w.h), BT_OK);
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_OK);
    CHECK_EQ(bt_scan_listen(w.h, 300), 1);
    fx_end(&w);

    /* close and open by hand works as well */
    fx_start(&w, 131);
    sim_fault_take_away(w.s);
    CHECK_EQ(bt_link_check(w.h), BT_ERR_LINK_DOWN); /* no link: nothing was sent */
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_ERR_GONE);
    bt_close(w.h);
    CHECK(!bt_is_open(w.h));
    CHECK(!bt_is_gone(w.h));
    CHECK_EQ(bt_open(w.h), BT_OK);
    fx_connect(&w);
    fx_end(&w);
}

/* ---- opening fails at first ------------------------------------------ */

static void test_open_fails_at_first(void)
{
    struct world w;
    bt_bond bond;
    bt_notification n;
    uint8_t buf[16] = {0};
    size_t len = 0;

    fx_world(&w, 132);
    sim_fault_open_failures(w.s, 2);
    CHECK_EQ(bt_open(w.h), BT_ERR_UNAVAILABLE);
    CHECK(!bt_is_open(w.h));
    CHECK(!bt_is_gone(w.h));
    /* the transport is left closed, and a closed stack sends nothing */
    CHECK_EQ(bt_scan_start(w.h, NULL), BT_ERR_CLOSED);
    CHECK_EQ(bt_scan_listen(w.h, 100), BT_ERR_CLOSED);
    CHECK_EQ(bt_connect(w.h, w.g.addr, w.g.addr_type), BT_ERR_CLOSED);
    CHECK_EQ(bt_pair(w.h, &bond), BT_ERR_CLOSED);
    CHECK_EQ(bt_encrypt(w.h, buf, 0, buf, 100), BT_ERR_CLOSED);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_ERR_CLOSED);
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 100), BT_ERR_CLOSED);
    CHECK_EQ(bt_link_check(w.h), BT_ERR_CLOSED);
    CHECK_EQ(bt_disconnect(w.h), BT_ERR_CLOSED);
    CHECK_EQ(bt_wait(w.h, 5000), BT_ERR_CLOSED); /* and the time passes */
    CHECK_EQ(fx_now(&w), 1000 + 5000);
    CHECK_EQ(bt_open(w.h), BT_ERR_UNAVAILABLE);
    CHECK_EQ(sim_get_stats(w.s)->open_refusals, 2);
    CHECK_EQ(sim_get_stats(w.s)->opens, 0);
    CHECK_EQ(sim_get_stats(w.s)->commands, 0);
    /* the chip is free now */
    CHECK_EQ(bt_open(w.h), BT_OK);
    CHECK_EQ(sim_get_stats(w.s)->opens, 1);
    fx_connect(&w);
    fx_end(&w);

    /* no controller at all, until there is one */
    fx_world(&w, 132);
    sim_fault_open_failures(w.s, -1);
    for (int i = 0; i < 6; i++) {
        CHECK_EQ(bt_open(w.h), BT_ERR_UNAVAILABLE);
        bt_wait(w.h, 5000);
    }
    CHECK_EQ(sim_get_stats(w.s)->open_refusals, 6);
    sim_fault_open_failures(w.s, 0);
    CHECK_EQ(bt_open(w.h), BT_OK);
    fx_end(&w);

    /* closing and opening again is clean */
    fx_start(&w, 132);
    fx_connect(&w);
    bt_close(w.h);
    CHECK(!bt_link_up(w.h));
    CHECK_EQ(bt_link_down_reason(w.h), BT_DOWN_BY_US);
    CHECK_EQ(sim_get_stats(w.s)->closes, 1);
    bt_close(w.h);
    CHECK_EQ(sim_get_stats(w.s)->closes, 1);
    CHECK_EQ(bt_open(w.h), BT_OK);
    /* the link we walked away from is still in the controller: a stale one */
    fx_connect(&w);
    CHECK_EQ(bt_get_counters(w.h)->stale_links_dropped, 1);
    fx_end(&w);
}

/* ---- stalled endpoints ------------------------------------------------------------------ */

static void test_acl_write_fails(void)
{
    struct world w;
    uint8_t buf[200];
    size_t len = 0;
    uint64_t t0;

    fx_start(&w, 133);
    fx_connect(&w);
    /* one failed write is not "gone"; the request goes out again in its turn */
    sim_fault_acl_write_failures(w.s, 0, 1);
    t0 = fx_now(&w);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    CHECK(fx_now(&w) - t0 >= 1500 && fx_now(&w) - t0 < 1600);
    CHECK(!bt_is_gone(w.h));
    CHECK(bt_link_up(w.h));
    CHECK_EQ(bt_get_counters(w.h)->acl_send_failures, 1);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->reads, 1);

    /* it fails in the middle of a long write: the device never sees a
     * mangled value, and the write still gets through */
    for (size_t i = 0; i < 182; i++)
        buf[i] = (uint8_t)(i ^ 0x33);
    sim_fault_acl_write_failures(w.s, 3, 1); /* three fragments leave, the fourth fails */
    CHECK_EQ(bt_gatt_write(w.h, H_BIG, buf, 182), BT_OK);
    CHECK_EQ(w.g.big_len, 182);
    CHECK_MEM(w.g.big, buf, 182);
    CHECK_EQ(bt_get_counters(w.h)->acl_send_failures, 2);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->writes, 1);

    /* stalled for a long time: requests time out, the controller is not
     * declared gone, and it all works again afterwards */
    sim_fault_acl_write_failures(w.s, 0, SIM_FOREVER);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_ERR_TIMEOUT);
    CHECK(!bt_is_gone(w.h));
    CHECK(bt_link_up(w.h));
    CHECK_EQ(bt_gatt_write_cmd(w.h, H_BIG, buf, 5), BT_ERR_IO);
    sim_fault_acl_write_failures(w.s, 0, 0);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    bt_wait(w.h, 5000);
    CHECK_EQ(w.g.big_len, 182); /* the failed command never arrived, then or later */
    fx_end(&w);
}

static void test_receive_stalls(void)
{
    struct world w;
    uint8_t buf[8];
    size_t len = 0;
    uint64_t t0;

    fx_start(&w, 134);
    fx_connect(&w);
    sim_fault_rx_stall(w.s, 2000);
    t0 = fx_now(&w);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    CHECK(fx_now(&w) - t0 >= 2000 && fx_now(&w) - t0 < 3200);
    CHECK(bt_link_up(w.h));
    CHECK(sim_get_stats(w.s)->transfers_unheard >= 2);
    CHECK_EQ(bt_link_check(w.h), BT_OK);
    fx_end(&w);
}

/* ---- the device's request that never arrived ------------------------------------------------------ */

/* The first inbound packet of a link is the device's Exchange MTU Request.
 * Lost, it can never be answered, and the device hangs up 30 s later. The
 * stack can answer it unseen, if the caller says so. */
static void test_unseen_mtu_request(void)
{
    struct world w;
    uint8_t pdu[8], buf[8];
    size_t len = 0;

    /* as specified: nothing is done about it, and the link is lost */
    fx_start(&w, 135);
    sim_fault_drop_acl_to_host(w.s, 0, 1);
    fx_connect(&w);
    CHECK_EQ(bt_att_exchange_mtu(w.h), BT_OK);
    CHECK(!bt_att_peer_asked_mtu(w.h));
    CHECK_EQ(sim_periph_host_answers(w.g.p), 0);
    CHECK_EQ(bt_wait(w.h, 31000), BT_ERR_LINK_DOWN);
    CHECK_EQ(bt_link_down_reason(w.h), 0x13);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->att_timeouts, 1);
    fx_end(&w);

    /* answered unseen: the device is content */
    fx_start(&w, 135);
    bt_att_answer_unseen_mtu_request(w.h, true);
    sim_fault_drop_acl_to_host(w.s, 0, 1);
    fx_connect(&w);
    CHECK_EQ(bt_att_exchange_mtu(w.h), BT_OK);
    CHECK_EQ(bt_att_mtu(w.h), 185);
    bt_wait(w.h, 20);
    CHECK_EQ(sim_periph_host_answers(w.g.p), 1);
    CHECK_EQ(sim_periph_host_answer(w.g.p, 0, pdu, sizeof pdu), 3);
    CHECK_MEM(pdu, "\x03\xB9\x00", 3);
    CHECK_EQ(bt_att_exchange_mtu(w.h), BT_OK); /* asked again: not answered again */
    CHECK_EQ(bt_wait(w.h, 31000), BT_OK);
    CHECK(bt_link_up(w.h));
    CHECK_EQ(sim_periph_host_answers(w.g.p), 1);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->att_timeouts, 0);
    /* the setting holds for the next link; a request that was seen gets
     * its one answer and no second */
    CHECK_EQ(bt_disconnect(w.h), BT_OK);
    sim_periph_clear_host_answers(w.g.p);
    fx_connect(&w);
    CHECK_EQ(bt_att_exchange_mtu(w.h), BT_OK);
    CHECK(bt_att_peer_asked_mtu(w.h));
    bt_wait(w.h, 20);
    CHECK_EQ(sim_periph_host_answers(w.g.p), 1);
    fx_end(&w);

    /* a device that never asks gets the answer too, and takes no harm */
    fx_start(&w, 135);
    bt_att_answer_unseen_mtu_request(w.h, true);
    sim_periph_set_mtu_request(w.g.p, false, 0);
    fx_connect(&w);
    CHECK_EQ(bt_att_exchange_mtu(w.h), BT_OK);
    bt_wait(w.h, 20);
    CHECK_EQ(sim_periph_host_answers(w.g.p), 1);
    CHECK_EQ(bt_gatt_read(w.h, H_STATUS, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(bt_wait(w.h, 31000), BT_OK);
    CHECK(bt_link_up(w.h));
    fx_end(&w);
}

/* ---- what is never sent twice ------------------------------------------------------------ */

static void test_write_command_goes_out_once(void)
{
    struct world w;
    bt_bond bond;
    bt_notification n;
    uint8_t value[120];

    fx_start(&w, 140);
    fx_connect(&w);
    fx_pair(&w, &bond);
    CHECK_EQ(bt_gatt_subscribe(w.h, H_REPLY_CCCD, false), BT_OK);
    w.g.echo = true;
    for (size_t i = 0; i < sizeof value; i++)
        value[i] = (uint8_t)i;

    /* delivered: once */
    CHECK_EQ(bt_gatt_write_cmd(w.h, H_COMMAND, (const uint8_t *)"boost", 5), BT_OK);
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 1000), BT_OK);
    bt_wait(w.h, 10000);
    CHECK_EQ(w.g.commands, 1);

    /* its echo is lost: the caller sees silence, and the device still got it once */
    sim_fault_drop_acl_to_host(w.s, 0, 1);
    CHECK_EQ(bt_gatt_write_cmd(w.h, H_COMMAND, (const uint8_t *)"boost", 5), BT_OK);
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 10000), BT_ERR_TIMEOUT);
    CHECK_EQ(w.g.commands, 2);

    /* the command itself is lost: it is not sent again, now or later */
    sim_fault_drop_acl_to_device(w.s, 0, 1);
    CHECK_EQ(bt_gatt_write_cmd(w.h, H_COMMAND, (const uint8_t *)"boost", 5), BT_OK);
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 10000), BT_ERR_TIMEOUT);
    CHECK_EQ(w.g.commands, 2);

    /* its completion event is lost */
    sim_fault_drop_event(w.s, 0x13, SIM_ANY, 0, SIM_FOREVER);
    CHECK_EQ(bt_gatt_write_cmd(w.h, H_COMMAND, (const uint8_t *)"boost", 5), BT_OK);
    CHECK_EQ(bt_gatt_next_notification(w.h, &n, 1000), BT_OK);
    bt_wait(w.h, 10000);
    CHECK_EQ(w.g.commands, 3);
    sim_fault_clear(w.s);

    /* the write fails at the endpoint: the caller is told, nothing is resent */
    sim_fault_acl_write_failures(w.s, 0, 1);
    CHECK_EQ(bt_gatt_write_cmd(w.h, H_COMMAND, (const uint8_t *)"boost", 5), BT_ERR_IO);
    bt_wait(w.h, 10000);
    CHECK_EQ(w.g.commands, 3);

    /* a long one loses a fragment: the device gets nothing, and no second copy */
    sim_fault_drop_acl_to_device(w.s, 2, 1);
    CHECK_EQ(bt_gatt_write_cmd(w.h, H_COMMAND, value, sizeof value), BT_OK);
    bt_wait(w.h, 10000);
    CHECK_EQ(w.g.commands, 3);
    /* whole, it arrives whole, once */
    CHECK_EQ(bt_gatt_write_cmd(w.h, H_COMMAND, value, sizeof value), BT_OK);
    bt_wait(w.h, 10000);
    CHECK_EQ(w.g.commands, 4);
    CHECK_EQ(w.g.last_command_len, sizeof value);
    CHECK_MEM(w.g.last_command, value, sizeof value);

    /* every request the stack repeats is one that is safe to repeat: the
     * device saw exactly the Write Commands counted above */
    CHECK_EQ(sim_periph_get_stats(w.g.p)->write_commands, 4);
    fx_end(&w);
}

/* ---- a whole session, and the host's own conduct ---------------------------------- */

static void test_whole_session_no_host_mistakes(void)
{
    struct world w;
    const sim_stats *st;
    bt_gatt_char c[12];
    bt_notification n;
    bt_bond bond;
    uint8_t uuid[16], buf[200], value[182];
    uint16_t first = 0, last = 0, cccd = 0;
    size_t len = 0;
    int count = 0;

    fx_start(&w, 150);
    st = sim_get_stats(w.s);
    fx_uuid(uuid, 0);
    CHECK_EQ(bt_scan_start(w.h, uuid), BT_OK);
    CHECK_EQ(bt_scan_listen(w.h, 1000), 1);
    fx_connect(&w);
    fx_pair(&w, &bond);
    CHECK_EQ(bt_att_exchange_mtu(w.h), BT_OK);
    CHECK_EQ(bt_gatt_find_service(w.h, uuid, &first, &last), BT_OK);
    CHECK_EQ(bt_gatt_find_chars(w.h, first, last, c, 12, &count), BT_OK);
    CHECK_EQ(count, 7);
    CHECK_EQ(bt_gatt_find_cccd(w.h, &c[2], &cccd), BT_OK);
    CHECK_EQ(bt_gatt_subscribe(w.h, cccd, false), BT_OK);
    CHECK_EQ(bt_gatt_read(w.h, c[0].value_handle, buf, sizeof buf, &len), BT_OK);
    w.g.echo = true;
    for (size_t i = 0; i < sizeof value; i++)
        value[i] = (uint8_t)(i + 1);
    for (int i = 0; i < 20; i++) {
        size_t size = (size_t)(1 + i * 9);

        CHECK_EQ(bt_gatt_write_cmd(w.h, c[1].value_handle, value, size), BT_OK);
        CHECK_EQ(bt_gatt_next_notification(w.h, &n, 1000), BT_OK);
        CHECK_EQ(n.len, size);
        CHECK_MEM(n.data, value, size);
    }
    CHECK_EQ(bt_gatt_write(w.h, H_BIG, value, sizeof value), BT_OK);
    CHECK_EQ(bt_wait(w.h, 31000), BT_OK);
    CHECK_EQ(bt_disconnect(w.h), BT_OK);
    fx_connect(&w);
    CHECK_EQ(bt_encrypt(w.h, bond.key, bond.ediv, bond.rand, BT_ENC_WAIT_STORED_KEY), BT_ENC_ON);
    CHECK_EQ(bt_gatt_read(w.h, H_VERSION, buf, sizeof buf, &len), BT_OK);
    CHECK_EQ(bt_disconnect(w.h), BT_OK);

    /* fx_end checks these too; here they are spelled out for a session
     * that did send long PDUs */
    CHECK(st->acl_from_host > 90);
    CHECK_EQ(st->host_acl_too_long, 0); /* nothing over 27 bytes       */
    CHECK_EQ(st->host_acl_bad_flag, 0); /* no first fragment as 0b10   */
    CHECK_EQ(st->host_acl_overflow, 0);
    CHECK_EQ(st->host_acl_no_link, 0);
    CHECK_EQ(st->resets, 0);
    CHECK_EQ(sim_periph_get_stats(w.g.p)->att_timeouts, 0);
    CHECK_EQ(bt_get_counters(w.h)->commands_resent, 0);
    CHECK_EQ(bt_get_counters(w.h)->att_resends, 0);
    CHECK_EQ(bt_get_counters(w.h)->pdus_discarded, 0);
    bt_log_counters(w.h);
    fx_end(&w);
}

/* ---- the stack on a thread of its own, the clock held by the test ---------------------------------- */

struct roamer {
    struct world *w;
    bool stop, down;
    int opened, connected, subscribed;
    int heard;
    uint8_t last;
};

static void *roamer_main(void *arg)
{
    struct roamer *r = arg;
    struct world *w = r->w;
    bt_notification n;

    r->opened = bt_open(w->h);
    r->connected = bt_connect(w->h, w->g.addr, w->g.addr_type);
    r->subscribed = bt_gatt_subscribe(w->h, H_STATUS_CCCD, false);
    while (!r->stop) {
        int rc = bt_gatt_next_notification(w->h, &n, 100);

        if (rc == BT_OK) {
            r->heard++;
            r->last = n.data[0];
        } else if (rc != BT_ERR_TIMEOUT) {
            /* an answer that comes at once must not become a loop that
             * never waits: time passes only inside the transport */
            r->down = true;
            bt_wait(w->h, 100);
        }
    }
    return NULL;
}

static void test_stack_on_its_own_thread(void)
{
    static const struct timespec moment = {0, 20 * 1000 * 1000};
    struct world w;
    struct roamer r;
    pthread_t thread;
    uint64_t t0;

    fx_world(&w, 160);
    memset(&r, 0, sizeof r);
    r.w = &w;
    r.opened = r.connected = r.subscribed = -100;
    sim_hold_clock(w.s, true);
    t0 = fx_now(&w);
    CHECK_EQ(pthread_create(&thread, NULL, roamer_main, &r), 0);

    /* two seconds, exactly, and then everything stands still */
    sim_run(w.s, 2000);
    CHECK_EQ(fx_now(&w), t0 + 2000);
    CHECK_EQ(r.opened, BT_OK);
    CHECK_EQ(r.connected, BT_OK);
    CHECK_EQ(r.subscribed, BT_OK);
    CHECK(sim_periph_connected(w.g.p));
    CHECK_EQ(sim_gatt_cccd_state(w.g.p, H_STATUS_CCCD), 1);
    nanosleep(&moment, NULL);
    CHECK_EQ(fx_now(&w), t0 + 2000);

    /* what the test does between grants happens at one instant */
    for (uint8_t i = 0; i < 3; i++) {
        uint8_t v = (uint8_t)(0x30 + i);
        CHECK_EQ(sim_gatt_notify(w.g.p, H_STATUS, &v, 1), 0);
    }
    CHECK_EQ(r.heard, 0);
    sim_run(w.s, 500);
    CHECK_EQ(r.heard, 3);
    CHECK_EQ(r.last, 0x32);
    CHECK_EQ(fx_now(&w), t0 + 2500);

    /* a grant in pieces adds up */
    sim_grant(w.s, 300);
    sim_grant(w.s, 300);
    sim_run(w.s, 400);
    CHECK_EQ(fx_now(&w), t0 + 3500);

    sim_periph_disconnect(w.g.p, 0x13);
    CHECK(!r.down);
    sim_run(w.s, 300);
    CHECK(r.down);
    CHECK(!bt_link_up(w.h));
    CHECK_EQ(bt_link_down_reason(w.h), 0x13);
    CHECK_EQ(fx_now(&w), t0 + 3800);

    r.stop = true;
    sim_hold_clock(w.s, false); /* let it run to its end */
    CHECK_EQ(pthread_join(thread, NULL), 0);
    fx_end(&w);
}

/* ---- runs under loss --------------------------------------------------------------- */

struct memory {
    bool have_key;
    bt_bond bond;
    bool have_handles;
    uint16_t version, command, reply_cccd, status_cccd;
};

static bool run_pairing(struct world *w, struct memory *m)
{
    bt_bond fresh;
    int rc = bt_pair(w->h, &fresh);

    /* silence with the link still there: once more from the top */
    if (rc == BT_ERR_TIMEOUT)
        rc = bt_pair(w->h, &fresh);
    if (rc != BT_OK)
        return false;
    m->have_key = fresh.bonded;
    if (fresh.bonded)
        m->bond = fresh;
    return true;
}

static bool run_discovery(struct world *w, struct memory *m)
{
    bt_gatt_char c[12];
    uint8_t uuid[16];
    uint16_t first, last;
    int n = 0;

    fx_uuid(uuid, 0);
    if (bt_gatt_find_service(w->h, uuid, &first, &last) != BT_OK)
        return false;
    if (bt_gatt_find_chars(w->h, first, last, c, 12, &n) != BT_OK || n != 7)
        return false;
    m->version = c[0].value_handle;
    m->command = c[1].value_handle;
    if (bt_gatt_find_cccd(w->h, &c[2], &m->reply_cccd) != BT_OK)
        return false;
    if (bt_gatt_find_cccd(w->h, &c[3], &m->status_cccd) != BT_OK)
        return false;
    m->have_handles = true;
    return true;
}

/* One connect attempt the way a caller makes it: the link, then the stored
 * key or a pairing, the MTU, the handles (remembered or discovered), a
 * protected read, the subscriptions. */
enum { AT_CONNECT, AT_ENCRYPT, AT_PAIR, AT_MTU, AT_DISCOVERY, AT_READ, AT_SUBSCRIBE, AT_COUNT };
static const char *const at_name[AT_COUNT] = {"connect", "encrypt",  "pair",     "mtu",
                                              "discovery", "read", "subscribe"};

static bool connect_attempt(struct world *w, struct memory *m, int failed_at[AT_COUNT])
{
    bool secured = false, paired = false;
    uint8_t buf[16];
    size_t len;
    int rc, at;

    at = AT_CONNECT;
    rc = bt_connect(w->h, w->g.addr, w->g.addr_type);
    if (rc != BT_OK)
        goto fail;
    if (m->have_key) {
        at = AT_ENCRYPT;
        rc = bt_encrypt(w->h, m->bond.key, m->bond.ediv, m->bond.rand, BT_ENC_WAIT_STORED_KEY);
        if (rc < 0)
            goto fail;
        secured = rc == BT_ENC_ON || rc == BT_ENC_PROBABLY_ON;
    }
    at = AT_PAIR;
    if (!secured) {
        if (!run_pairing(w, m))
            goto fail;
        paired = true;
    }
    at = AT_MTU;
    rc = bt_att_exchange_mtu(w->h);
    if (rc == BT_ERR_LINK_DOWN || rc == BT_ERR_GONE)
        goto fail;
    at = AT_DISCOVERY;
    if (!m->have_handles && !run_discovery(w, m))
        goto fail;
    at = AT_READ;
    rc = bt_gatt_read(w->h, m->version, buf, sizeof buf, &len);
    if (bt_att_needs_pairing(rc) && !paired) {
        /* the key's refusal was lost on the way */
        at = AT_PAIR;
        if (!run_pairing(w, m))
            goto fail;
        at = AT_READ;
        rc = bt_gatt_read(w->h, m->version, buf, sizeof buf, &len);
    }
    if (rc != BT_OK || len != 4 || memcmp(buf, "v1.2", 4) != 0)
        goto fail;
    at = AT_SUBSCRIBE;
    if (bt_gatt_subscribe(w->h, m->reply_cccd, false) != BT_OK)
        goto fail;
    if (bt_gatt_subscribe(w->h, m->status_cccd, false) != BT_OK)
        goto fail;
    return true;
fail:
    failed_at[at]++;
    if (getenv("TEST_LOG"))
        printf("      attempt failed at %s: %d, link %s\n", at_name[at], rc,
               bt_link_up(w->h) ? "up" : "down");
    bt_disconnect(w->h);
    return false;
}

/* What follows a connect: reads, commands with their replies, a write. */
static void use_the_link(struct world *w, struct memory *m, int *commands_answered)
{
    bt_notification n;
    uint8_t buf[200], cmd[4] = {'c', 0, 0, 0};
    size_t len;

    bt_gatt_read(w->h, H_STATUS, buf, sizeof buf, &len);
    bt_gatt_read(w->h, H_BATTERY, buf, sizeof buf, &len);
    bt_gatt_read(w->h, H_BIG, buf, sizeof buf, &len);
    for (uint8_t seq = 0; seq < 8; seq++) {
        /* a command that is asked again carries a new number, and only
         * the reply with that number counts */
        for (uint8_t attempt = 0; attempt < 4; attempt++) {
            bool answered = false;
            uint64_t end = fx_now(w) + 1500;

            cmd[1] = seq;
            cmd[2] = attempt;
            if (bt_gatt_write_cmd(w->h, m->command, cmd, sizeof cmd) < 0 && !bt_link_up(w->h))
                return;
            while (!answered && fx_now(w) < end) {
                int rc = bt_gatt_next_notification(w->h, &n, (uint32_t)(end - fx_now(w)));

                if (rc == BT_ERR_LINK_DOWN || rc == BT_ERR_GONE)
                    return;
                answered = rc == BT_OK && n.value_handle == H_REPLY && n.len == 4 &&
                           memcmp(n.data, cmd, 4) == 0;
            }
            if (answered) {
                (*commands_answered)++;
                break;
            }
        }
    }
    bt_gatt_write(w->h, H_BIG, buf, 20);
}

static void run_under_loss(unsigned percent, int pass_mark, uint32_t seed, bool answer_unseen)
{
    struct world w;
    struct memory m;
    int connected = 0, answered = 0, asked = 0, left_behind = 0;
    int failed_at[AT_COUNT] = {0};

    /* TEST_SEED=n in the environment tries another run of the dice */
    if (getenv("TEST_SEED"))
        seed = (uint32_t)strtoul(getenv("TEST_SEED"), NULL, 0);
    fx_world(&w, seed);
    sim_set_time_limit(w.s, 6ull * 60 * 60 * 1000);
    /* what the hardware loses: events and ACL packets on their way in */
    sim_fault_loss(w.s, percent, percent, 0);
    sim_periph_set_pairable(w.g.p, true);
    /* one declaration per response: a response that fits one packet, as
     * on a controller with long packets */
    sim_periph_set_entries_per_response(w.g.p, 1);
    w.g.echo = true;
    CHECK_EQ(bt_open(w.h), BT_OK);
    bt_att_answer_unseen_mtu_request(w.h, answer_unseen);

    memset(&m, 0, sizeof m);
    for (int run = 0; run < 40; run++) {
        if (run % 2 == 0) {
            /* a first pairing: nothing remembered on either side */
            memset(&m, 0, sizeof m);
            sim_periph_forget_bonds(w.g.p);
        }
        if (connect_attempt(&w, &m, failed_at)) {
            connected++;
            asked += 8;
            use_the_link(&w, &m, &answered);
        }
        bt_disconnect(w.h);
        CHECK(!bt_link_up(w.h));
        CHECK(!bt_is_gone(w.h));
        bt_wait(w.h, 500);
        /* A link the stack made and could not find again (its Connection
         * Complete lost, and then the answers of the search as well) stays
         * in the controller until the next attempt finds and closes it. */
        if (sim_periph_connected(w.g.p))
            left_behind++;
    }
    printf("     %u %% lost: %d of 40 connects, %d of %d commands answered, %llu s of virtual time\n",
           percent, connected, answered, asked, (unsigned long long)(fx_now(&w) / 1000));
    for (int i = 0; i < AT_COUNT; i++)
        if (failed_at[i])
            printf("       failed at %s: %d\n", at_name[i], failed_at[i]);
    if (sim_periph_get_stats(w.g.p)->att_timeouts)
        printf("       links the device dropped, its own request unanswered for 30 s: %u\n",
               sim_periph_get_stats(w.g.p)->att_timeouts);
    if (left_behind)
        printf("       links left for the next attempt to close: %d\n", left_behind);
    CHECK(connected >= pass_mark);
    CHECK(left_behind <= 1);
    if (percent == 0) {
        CHECK_EQ(answered, asked);
        CHECK_EQ(bt_get_counters(w.h)->commands_resent, 0);
        CHECK_EQ(bt_get_counters(w.h)->att_resends, 0);
    }
    bt_log_counters(w.h);
    fx_end(&w);
}

static void test_runs_without_loss(void)
{
    run_under_loss(0, 40, 7, false);
}

static void test_runs_with_20_percent_lost(void)
{
    run_under_loss(20, 38, 2020, false); /* 95 % */
}

static void test_runs_with_35_percent_lost(void)
{
    run_under_loss(35, 32, 3535, false); /* 80 % */
}

/* The same with the one remedy that is off by default: most of what fails
 * above is the device hanging up 30 s after a request of its own that
 * never reached the host. */
static void test_runs_with_35_percent_lost_unseen_request_answered(void)
{
    run_under_loss(35, 32, 3535, true);
}

int main(void)
{
    RUN(test_l2cap_inbound);
    RUN(test_l2cap_lost_fragment);
    RUN(test_flow_control);
    RUN(test_events_share_a_transfer);
    RUN(test_event_cut_short);
    RUN(test_events_nobody_waits_for);
    RUN(test_receive_slots_overrun);
    RUN(test_taken_away_while_connected);
    RUN(test_taken_away_while_idle);
    RUN(test_open_fails_at_first);
    RUN(test_acl_write_fails);
    RUN(test_receive_stalls);
    RUN(test_unseen_mtu_request);
    RUN(test_write_command_goes_out_once);
    RUN(test_whole_session_no_host_mistakes);
    RUN(test_stack_on_its_own_thread);
    RUN(test_runs_without_loss);
    RUN(test_runs_with_20_percent_lost);
    RUN(test_runs_with_35_percent_lost);
    RUN(test_runs_with_35_percent_lost_unseen_request_answered);
    return tk_finish("test_faults");
}
