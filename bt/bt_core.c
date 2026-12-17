/*
 * The bottom of the stack: opening and bring-up, HCI commands and events,
 * ACL flow control, L2CAP fragmentation and reassembly, and the pump that
 * everything waits through.
 *
 * The guiding fact: the console's own driver reads the same USB endpoints,
 * so any single event or packet may never reach us. Nothing here depends on
 * one particular event arriving.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "bt_internal.h"

/* ---- log ---------------------------------------------------------------- */

void bt_logf(bt_host *h, const char *fmt, ...)
{
    char line[256];
    va_list ap;

    if (!h->log)
        return;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    h->log(h->log_arg, line);
}

void bt_log_hex(bt_host *h, const char *what, const uint8_t *data, size_t len)
{
    char line[256];
    int at;

    if (!h->log)
        return;
    at = snprintf(line, sizeof line, "%s:", what);
    for (size_t i = 0; i < len && at > 0 && at < (int)sizeof line - 4; i++)
        at += snprintf(line + at, sizeof line - (size_t)at, " %02X", data[i]);
    h->log(h->log_arg, line);
}

void bt_addr_text(const uint8_t addr[6], char out[18])
{
    snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", addr[5], addr[4], addr[3], addr[2], addr[1],
             addr[0]);
}

const char *bt_err_name(int rc)
{
    switch (rc) {
    case BT_OK: return "ok";
    case BT_ERR_TIMEOUT: return "timeout";
    case BT_ERR_LINK_DOWN: return "link down";
    case BT_ERR_GONE: return "controller gone";
    case BT_ERR_CLOSED: return "not open";
    case BT_ERR_UNAVAILABLE: return "controller unavailable";
    case BT_ERR_PARAM: return "bad argument";
    case BT_ERR_PROTOCOL: return "protocol error";
    case BT_ERR_REFUSED: return "refused by the controller";
    case BT_ERR_NO_ANSWER: return "no answer from the device";
    case BT_ERR_BUSY: return "busy";
    case BT_ERR_IO: return "transfer failed";
    case BT_ERR_NOT_FOUND: return "not found";
    case BT_ERR_PAIRING: return "pairing failed";
    default: return rc > 0 ? "remote error code" : "unknown error";
    }
}

/* ---- random ------------------------------------------------------------- */

#if defined(__PROSPERO__) || defined(__FreeBSD__)
static void default_random(void *arg, uint8_t *out, size_t n)
{
    (void)arg;
    arc4random_buf(out, n);
}
#else
/* PC builds only: repeatable, so that test runs repeat. Not a secret. */
static void default_random(void *arg, uint8_t *out, size_t n)
{
    bt_host *h = arg;

    for (size_t i = 0; i < n; i++) {
        h->prng ^= h->prng << 13;
        h->prng ^= h->prng >> 7;
        h->prng ^= h->prng << 17;
        out[i] = (uint8_t)(h->prng >> 24);
    }
}
#endif

void bt_set_random(bt_host *h, void (*fn)(void *arg, uint8_t *out, size_t n), void *arg)
{
    h->random = fn ? fn : default_random;
    h->random_arg = fn ? arg : h;
}

/* ---- small state -------------------------------------------------------- */

uint64_t bt_now(const bt_host *h)
{
    return h->tp.now_ms(h->tp.ctx);
}

bool bt_is_open(const bt_host *h) { return h->open; }
bool bt_is_gone(const bt_host *h) { return h->gone; }
uint8_t bt_last_hci_status(const bt_host *h) { return h->last_status; }
uint16_t bt_acl_length(const bt_host *h) { return h->acl_len; }
bool bt_link_up(const bt_host *h) { return h->link.up; }
bool bt_link_encrypted(const bt_host *h) { return h->link.up && h->link.encrypted; }
uint16_t bt_link_handle(const bt_host *h) { return h->link.handle; }
int bt_link_down_reason(const bt_host *h) { return h->down_reason; }
const bt_counters *bt_get_counters(const bt_host *h) { return &h->ct; }

bool bt_own_address(const bt_host *h, uint8_t out[6])
{
    if (h->addr_known)
        memcpy(out, h->addr, 6);
    return h->addr_known;
}

void bt_log_counters(bt_host *h)
{
    const bt_counters *c = &h->ct;

    bt_logf(h,
            "counters: opens %u, commands %u (resent %u, unanswered %u), events %u (truncated %u, "
            "dropped %u), acl out %u (failed %u) in %u (truncated %u), credits assumed %u",
            c->opens, c->commands_sent, c->commands_resent, c->commands_unanswered,
            c->events_received, c->events_truncated, c->events_dropped, c->acl_sent,
            c->acl_send_failures, c->acl_received, c->acl_truncated, c->credits_assumed);
    bt_logf(h,
            "counters: pdus %u (discarded %u, dropped %u, ignored %u), att %u (resent %u, timed out "
            "%u, served %u), notifications %u (dropped %u), smp resent %u, links %u (found by "
            "asking %u, stale %u, found dead %u), encryption unconfirmed %u",
            c->pdus_received, c->pdus_discarded, c->pdus_dropped, c->pdus_ignored, c->att_requests,
            c->att_resends, c->att_timeouts, c->att_served, c->notifications,
            c->notifications_dropped, c->smp_resends, c->links_made, c->links_found_by_asking,
            c->stale_links_dropped, c->links_found_dead, c->encryptions_unconfirmed);
}

void bt_link_mark_down(bt_host *h, int reason)
{
    if (!h->link.up)
        return;
    h->link.up = false;
    h->link.encrypted = false;
    h->down_reason = reason;
    if (reason >= 0)
        bt_logf(h, "link: handle %04X down, reason %02X", h->link.handle, (unsigned)reason);
    else
        bt_logf(h, "link: handle %04X down (%s)", h->link.handle,
                reason == BT_DOWN_BY_US      ? "closed by us"
                : reason == BT_DOWN_VANISHED ? "the controller no longer knows it"
                                             : "controller gone");
}

void bt_mark_gone(bt_host *h)
{
    if (h->gone)
        return;
    h->gone = true;
    h->scanning = false;
    bt_logf(h, "controller: the device refuses our requests; it has been taken away");
    bt_link_mark_down(h, BT_DOWN_GONE);
}

/* ---- remembered disconnections ------------------------------------------ */

static void disc_remember(bt_host *h, uint16_t handle, uint8_t reason)
{
    bt_disc_forget(h, handle);
    h->disc[h->disc_next].used = true;
    h->disc[h->disc_next].handle = handle;
    h->disc[h->disc_next].reason = reason;
    h->disc_next = (h->disc_next + 1) % BT_DISC_MEMORY;
}

bool bt_disc_seen(const bt_host *h, uint16_t handle, uint8_t *reason)
{
    for (int i = 0; i < BT_DISC_MEMORY; i++) {
        if (h->disc[i].used && h->disc[i].handle == handle) {
            if (reason)
                *reason = h->disc[i].reason;
            return true;
        }
    }
    return false;
}

void bt_disc_forget(bt_host *h, uint16_t handle)
{
    for (int i = 0; i < BT_DISC_MEMORY; i++)
        if (h->disc[i].used && h->disc[i].handle == handle)
            h->disc[i].used = false;
}

/* ---- ACL credits -------------------------------------------------------- */

static void credits_return(bt_host *h, unsigned n)
{
    if (n >= h->credits_out) {
        h->credits_out = 0;
        return;
    }
    memmove(h->credit_at, h->credit_at + n, (h->credits_out - n) * sizeof h->credit_at[0]);
    h->credits_out = (uint8_t)(h->credits_out - n);
}

/* A Number Of Completed Packets event can be lost like any other: a packet
 * handed over that long ago has left. */
static void credits_expire(bt_host *h, uint64_t now)
{
    unsigned old = 0;

    while (old < h->credits_out && now - h->credit_at[old] >= h->credit_age)
        old++;
    if (old) {
        h->ct.credits_assumed += old;
        credits_return(h, old);
    }
}

/* ---- event queue -------------------------------------------------------- */

static void event_push(bt_host *h, uint8_t code, const uint8_t *data, uint8_t len)
{
    struct bt_event *e;

    if (h->evq_n == BT_EVENT_QUEUE) {
        memmove(&h->evq[0], &h->evq[1], (BT_EVENT_QUEUE - 1) * sizeof h->evq[0]);
        h->evq_n--;
        h->ct.events_dropped++;
    }
    e = &h->evq[h->evq_n++];
    e->code = code;
    e->len = len;
    if (len)
        memcpy(e->data, data, len);
}

static void event_remove(bt_host *h, int i)
{
    memmove(&h->evq[i], &h->evq[i + 1], (size_t)(h->evq_n - i - 1) * sizeof h->evq[0]);
    h->evq_n--;
}

bool bt_event_take(bt_host *h, bt_event_match match, void *arg, struct bt_event *out)
{
    for (int i = 0; i < h->evq_n; i++) {
        if (match(&h->evq[i], arg)) {
            if (out)
                *out = h->evq[i];
            event_remove(h, i);
            return true;
        }
    }
    return false;
}

unsigned bt_event_purge(bt_host *h, bt_event_match match, void *arg)
{
    unsigned n = 0;

    while (bt_event_take(h, match, arg, NULL))
        n++;
    return n;
}

static bool link_is(const bt_host *h, uint16_t handle)
{
    return h->link.up && h->link.handle == handle;
}

/* A link with long pauses takes longer to carry a packet off. */
static void timing_changed(bt_host *h, uint8_t status, uint16_t interval, uint16_t latency, uint16_t timeout)
{
    uint32_t age = 3u * interval * 5 / 4 * (latency + 1u);

    if (status != 0) {
        bt_logf(h, "link: the timing stays as it was, status %02X", status);
        return;
    }
    h->credit_age = age < BT_CREDIT_AGE_MS ? BT_CREDIT_AGE_MS : age > 2000 ? 2000 : age;
    bt_logf(h, "link: now every %u.%02u ms, latency %u, timeout %u ms", interval * 5u / 4,
            interval * 125u % 100, latency, timeout * 10u);
}

static void on_event(bt_host *h, uint8_t code, const uint8_t *p, uint8_t len)
{
    h->ct.events_received++;
    switch (code) {
    case BT_EV_COMPLETED_PACKETS:
        /* acted on at once, never queued */
        if (len >= 1) {
            unsigned n = p[0];
            for (unsigned i = 0; i < n && 1 + 4 * (i + 1) <= len; i++)
                credits_return(h, bt_rd16(p + 1 + 4 * i + 2));
        }
        return;
    case BT_EV_DISCONNECTION_COMPLETE:
        if (len >= 4 && p[0] == 0) {
            uint16_t handle = bt_rd16(p + 1) & 0x0FFF;
            h->ct.disconnects_seen++;
            disc_remember(h, handle, p[3]);
            if (link_is(h, handle))
                bt_link_mark_down(h, p[3]);
        }
        return;
    case BT_EV_HARDWARE_ERROR:
        h->ct.hardware_errors++;
        bt_logf(h, "controller: hardware error %02X", len >= 1 ? p[0] : 0);
        return;
    case BT_EV_LE_META:
        if (len < 1)
            return;
        if (p[0] == BT_LE_ADVERTISING_REPORT) {
            /* Reports heard while no scan of ours runs say who was there
             * then, not now. */
            if (h->scanning)
                bt_scan_on_report(h, p + 1, (size_t)len - 1);
            else
                h->ct.adv_reports_stale++;
            return;
        }
        if (p[0] == BT_LE_CONNECTION_UPDATE_COMPLETE) {
            if (len >= 10 && link_is(h, bt_rd16(p + 2) & 0x0FFF))
                timing_changed(h, p[1], bt_rd16(p + 4), bt_rd16(p + 6), bt_rd16(p + 8));
            else
                h->ct.events_ignored++; /* another link's: the console's own */
            return;
        }
        if (p[0] != BT_LE_CONNECTION_COMPLETE && p[0] != BT_LE_ENHANCED_CONNECTION_COMPLETE) {
            h->ct.events_ignored++;
            return;
        }
        break;
    case BT_EV_ENCRYPTION_CHANGE:
        if (len >= 4 && p[0] == 0 && link_is(h, bt_rd16(p + 1) & 0x0FFF))
            h->link.encrypted = p[3] != 0;
        break;
    case BT_EV_KEY_REFRESH_COMPLETE:
        if (len >= 3 && p[0] == 0 && link_is(h, bt_rd16(p + 1) & 0x0FFF))
            h->link.encrypted = true;
        break;
    case BT_EV_COMMAND_COMPLETE:
    case BT_EV_COMMAND_STATUS:
        break;
    default:
        h->ct.events_ignored++;
        return;
    }
    event_push(h, code, p, len);
}

/* ---- inbound ACL and reassembly ------------------------------------------ */

static void reassembly_discard(bt_host *h)
{
    if (h->re_active) {
        h->re_active = false;
        h->ct.pdus_discarded++;
    }
}

static void pdu_push(bt_host *h, uint16_t handle, const uint8_t *frame, uint16_t payload_len)
{
    struct bt_pdu *p;

    if (h->pduq_n == BT_PDU_QUEUE) {
        h->pduq_head = (h->pduq_head + 1) % BT_PDU_QUEUE;
        h->pduq_n--;
        h->ct.pdus_dropped++;
    }
    p = &h->pduq[(h->pduq_head + h->pduq_n) % BT_PDU_QUEUE];
    h->pduq_n++;
    p->handle = handle;
    p->cid = bt_rd16(frame + 2);
    p->len = payload_len;
    memcpy(p->data, frame + 4, payload_len);
    h->ct.pdus_received++;
}

static void on_acl(bt_host *h, uint16_t handle_flags, const uint8_t *data, uint16_t len)
{
    uint16_t handle = handle_flags & 0x0FFF;
    unsigned boundary = (handle_flags >> 12) & 3;

    h->ct.acl_received++;
    if (boundary == 1) {
        /* a continuation */
        if (h->re_active && bt_now(h) - h->re_at > BT_REASSEMBLY_AGE_MS)
            reassembly_discard(h); /* never finished; this is not its tail */
        if (!h->re_active) {
            h->ct.pdus_ignored++; /* its start was lost or thrown away */
            return;
        }
        if (handle != h->re_handle || (unsigned)h->re_have + len > h->re_want) {
            reassembly_discard(h);
            return;
        }
        memcpy(h->re_buf + h->re_have, data, len);
        h->re_have = (uint16_t)(h->re_have + len);
    } else {
        /* a start: controllers send 0b10, 0b00 is accepted too */
        unsigned want;

        reassembly_discard(h);
        if (len < 4) {
            h->ct.pdus_discarded++;
            return;
        }
        want = 4u + bt_rd16(data);
        if (len > want || want > sizeof h->re_buf) {
            h->ct.pdus_discarded++;
            return;
        }
        memcpy(h->re_buf, data, len);
        h->re_active = true;
        h->re_handle = handle;
        h->re_want = (uint16_t)want;
        h->re_have = len;
    }
    h->re_at = bt_now(h);
    if (h->re_have == h->re_want) {
        h->re_active = false;
        pdu_push(h, h->re_handle, h->re_buf, (uint16_t)(h->re_want - 4));
    }
}

/* One USB transfer: a run of events, or a run of ACL packets, each with its
 * own length. Whatever is cut off at the end went to the other reader. */
static void on_rx(void *arg, bt_rx_kind kind, const uint8_t *d, size_t n)
{
    bt_host *h = arg;
    size_t at = 0;

    if (kind == BT_RX_EVENTS) {
        while (n - at >= 2) {
            size_t len = d[at + 1];
            if (at + 2 + len > n)
                break;
            on_event(h, d[at], d + at + 2, (uint8_t)len);
            at += 2 + len;
        }
        if (at != n)
            h->ct.events_truncated++;
    } else if (kind == BT_RX_ACL) {
        while (n - at >= 4) {
            size_t len = bt_rd16(d + at + 2);
            if (at + 4 + len > n)
                break;
            on_acl(h, bt_rd16(d + at), d + at + 4, (uint16_t)len);
            at += 4 + len;
        }
        if (at != n) {
            h->ct.acl_truncated++;
            reassembly_discard(h);
        }
    }
}

void bt_rx_flush(bt_host *h)
{
    h->re_active = false;
    h->pduq_n = 0;
    h->pduq_head = 0;
}

void bt_rx_step(bt_host *h, uint32_t ms)
{
    h->tp.wait(h->tp.ctx, ms);
}

/* ---- the signaling channel ---- */

/* A device may ask for another timing of the link once it is up. One that gets
 * no answer, or a yes and then no change, can hang up 30 s later (reason 3B):
 * a Peak Pro does. So a request that makes sense is granted, as near to our own
 * 30 to 50 ms as its range lets us, and bt_pump then has the controller do it. */
static void timing_asked(bt_host *h, uint8_t id, const uint8_t *p)
{
    uint16_t min = bt_rd16(p), max = bt_rd16(p + 2), latency = bt_rd16(p + 4), timeout = bt_rd16(p + 6);
    bool good = min >= 6 && min <= max && max <= 3200 && latency <= 499 && timeout >= 10 &&
                timeout <= 3200 && 4u * timeout > (latency + 1u) * max;
    uint8_t rsp[6] = {0x13, id, 2, 0, 0, 0};

    h->timing.ask_by = 0;
    bt_logf(h, "link: the device asks for %u to %u x 1.25 ms, latency %u, timeout %u ms: %s", min, max,
            latency, timeout * 10u, good ? "granted" : "makes no sense");
    rsp[4] = good ? 0 : 1;
    if (bt_l2cap_send(h, BT_CID_SIGNAL, rsp, sizeof rsp) != BT_OK || !good)
        return;
    if (min < 0x28 && max > 0x18) { /* the two ranges overlap: what they share */
        min = min < 0x18 ? 0x18 : min;
        max = max > 0x28 ? 0x28 : max;
    } else if (min >= 0x28) {
        max = min; /* slower than ours: no slower than it has to be */
    }
    h->timing.min = min;
    h->timing.max = max;
    h->timing.latency = latency;
    h->timing.timeout = timeout;
    h->timing.wanted = true;
}

static void on_signal(bt_host *h, const uint8_t *p, size_t len)
{
    if (len < 4 || bt_rd16(p + 2) != len - 4) {
        h->ct.pdus_ignored++;
    } else if (p[0] == 0x12 && len == 12) {
        timing_asked(h, p[1], p + 4);
    } else if (p[0] == 0x06 || p[0] == 0x12 || p[0] == 0x14 || p[0] == 0x17 || p[0] == 0x19) {
        /* other requests: not understood */
        uint8_t rsp[6] = {0x01, p[1], 2, 0, 0, 0};

        bt_l2cap_send(h, BT_CID_SIGNAL, rsp, sizeof rsp);
    } else {
        h->ct.pdus_ignored++;
    }
}

/* Between commands and packets: the timing that was granted. */
static void timing_apply(bt_host *h)
{
    uint8_t p[14];
    int st;

    if (!h->link.up || h->commanding || h->dispatching)
        return;
    /* The console's own driver takes some packets, and a device asks once: a
     * request that was lost is never answered. The timing itself settles it
     * too, so it gets what a Peak Pro asks for, 15 ms and 2 s. */
    if (h->timing.ask_by && !h->timing.wanted && bt_now(h) >= h->timing.ask_by) {
        bt_logf(h, "link: no request for another timing was heard; setting 15 ms");
        h->timing.ask_by = 0;
        h->timing.min = h->timing.max = 12;
        h->timing.latency = 0;
        h->timing.timeout = 200;
        h->timing.wanted = true;
    }
    if (!h->timing.wanted)
        return;
    h->timing.wanted = false;
    bt_wr16(p, h->link.handle);
    bt_wr16(p + 2, h->timing.min);
    bt_wr16(p + 4, h->timing.max);
    bt_wr16(p + 6, h->timing.latency);
    bt_wr16(p + 8, h->timing.timeout);
    bt_wr16(p + 10, 0);
    bt_wr16(p + 12, 0);
    st = bt_hci_cmd(h, BT_OP_LE_CONNECTION_UPDATE, p, sizeof p, BT_CMD_WAIT_MS, BT_CMD_SENDS, NULL);
    if (st != 0)
        bt_logf(h, "link: the controller did not take the new timing: %d", st);
}

/* Hand the queued PDUs to ATT and SMP. With no link recorded they stay
 * queued: the device's first packets can arrive before the event that
 * tells us the link exists. */
static void dispatch(bt_host *h)
{
    static const uint8_t none[1] = {0};
    struct bt_pdu cur;

    if (h->dispatching || !h->link.up)
        return;
    h->dispatching = true;
    while (h->pduq_n > 0 && h->link.up) {
        /* copy out: a handler may receive more while it sends its answer */
        cur = h->pduq[h->pduq_head];
        h->pduq_head = (h->pduq_head + 1) % BT_PDU_QUEUE;
        h->pduq_n--;
        if (cur.handle != h->link.handle) {
            h->ct.pdus_ignored++;
        } else if (cur.cid == BT_CID_ATT) {
            bt_att_on_pdu(h, cur.len ? cur.data : none, cur.len);
        } else if (cur.cid == BT_CID_SMP) {
            bt_smp_on_pdu(h, cur.len ? cur.data : none, cur.len);
        } else if (cur.cid == BT_CID_SIGNAL) {
            on_signal(h, cur.len ? cur.data : none, cur.len);
        } else {
            h->ct.pdus_ignored++;
        }
    }
    h->dispatching = false;
}

int bt_pump(bt_host *h, uint32_t ms)
{
    if (h->link.up && h->timing.ask_by && !h->commanding) {
        uint64_t now = bt_now(h);

        if (now + ms > h->timing.ask_by)
            ms = now < h->timing.ask_by ? (uint32_t)(h->timing.ask_by - now) : 0;
    }
    h->tp.wait(h->tp.ctx, ms);
    if (!h->open)
        return BT_ERR_CLOSED;
    dispatch(h);
    timing_apply(h);
    return h->gone ? BT_ERR_GONE : BT_OK;
}

int bt_wait(bt_host *h, uint32_t ms)
{
    bool had_link = h->link.up;
    uint64_t end = bt_now(h) + ms;

    for (;;) {
        uint64_t now = bt_now(h);

        bt_pump(h, now < end ? (uint32_t)(end - now) : 0);
        if (had_link && !h->link.up && !h->gone)
            return BT_ERR_LINK_DOWN;
        if (bt_now(h) >= end)
            break;
    }
    if (!h->open)
        return BT_ERR_CLOSED;
    return h->gone ? BT_ERR_GONE : BT_OK;
}

/* ---- outbound ACL and L2CAP ---------------------------------------------- */

static int acl_send(bt_host *h, const uint8_t *pkt, size_t len)
{
    int rc;

    for (;;) {
        uint64_t now, due;

        if (h->gone)
            return BT_ERR_GONE;
        now = bt_now(h);
        credits_expire(h, now);
        if (h->credits_out < h->acl_window)
            break;
        due = h->credit_at[0] + h->credit_age;
        bt_rx_step(h, due > now ? (uint32_t)(due - now) : 1);
    }
    rc = h->tp.send_acl(h->tp.ctx, pkt, len);
    if (rc == BT_TP_GONE) {
        bt_mark_gone(h);
        return BT_ERR_GONE;
    }
    if (rc != BT_TP_OK) {
        h->ct.acl_send_failures++;
        return BT_ERR_IO;
    }
    h->credit_at[h->credits_out++] = bt_now(h);
    h->ct.acl_sent++;
    return BT_OK;
}

int bt_l2cap_send(bt_host *h, uint16_t cid, const uint8_t *payload, size_t len)
{
    uint8_t frame[4 + BT_PDU_MAX];
    uint8_t pkt[4 + BT_ACL_MAX_LEN];
    uint16_t handle = h->link.handle;
    size_t total = 4 + len;
    size_t at = 0;

    if (!h->open)
        return BT_ERR_CLOSED;
    if (h->gone)
        return BT_ERR_GONE;
    if (!h->link.up)
        return BT_ERR_LINK_DOWN;
    if (len > BT_PDU_MAX)
        return BT_ERR_PARAM;
    bt_wr16(frame, (uint16_t)len);
    bt_wr16(frame + 2, cid);
    if (len)
        memcpy(frame + 4, payload, len);
    while (at < total) {
        size_t chunk = total - at < h->acl_len ? total - at : h->acl_len;
        int rc;

        /* first fragment 0b00, the rest 0b01; never 0b10 from a host on LE */
        bt_wr16(pkt, (uint16_t)(handle | (at ? 0x1000 : 0x0000)));
        bt_wr16(pkt + 2, (uint16_t)chunk);
        memcpy(pkt + 4, frame + at, chunk);
        rc = acl_send(h, pkt, 4 + chunk);
        if (rc != BT_OK)
            return rc;
        /* waiting for a credit may have brought the news that the link died */
        if (!h->link.up || h->link.handle != handle)
            return BT_ERR_LINK_DOWN;
        at += chunk;
    }
    return BT_OK;
}

/* ---- commands ------------------------------------------------------------ */

static bool match_answer(const struct bt_event *e, void *arg)
{
    uint16_t opcode = *(const uint16_t *)arg;

    if (e->code == BT_EV_COMMAND_COMPLETE)
        return e->len >= 3 && bt_rd16(e->data + 1) == opcode;
    if (e->code == BT_EV_COMMAND_STATUS)
        return e->len >= 4 && bt_rd16(e->data + 2) == opcode;
    return false;
}

static int hci_cmd(bt_host *h, uint16_t opcode, const uint8_t *params, uint8_t plen, uint32_t wait_ms,
                   int sends, struct bt_cmd_reply *reply)
{
    uint8_t pkt[3 + 255];
    struct bt_event ev;

    if (!h->open)
        return BT_ERR_CLOSED;
    if (h->gone)
        return BT_ERR_GONE;
    bt_wr16(pkt, opcode);
    pkt[2] = plen;
    if (plen)
        memcpy(pkt + 3, params, plen);
    /* an answer still queued belongs to an earlier copy of this command */
    bt_event_purge(h, match_answer, &opcode);

    for (int n = 1; n <= sends; n++) {
        uint64_t deadline;
        int rc = h->tp.send_command(h->tp.ctx, pkt, 3u + plen);

        if (rc == BT_TP_GONE) {
            bt_mark_gone(h);
            return BT_ERR_GONE;
        }
        h->ct.commands_sent++;
        if (n > 1)
            h->ct.commands_resent++;
        if (rc != BT_TP_OK)
            h->ct.command_send_failures++;
        deadline = bt_now(h) + wait_ms;
        for (;;) {
            uint64_t now;

            if (bt_event_take(h, match_answer, &opcode, &ev)) {
                int status;

                if (reply) {
                    memset(reply, 0, sizeof *reply);
                    reply->sends = n;
                }
                if (ev.code == BT_EV_COMMAND_STATUS)
                    return ev.data[0];
                status = ev.len >= 4 ? ev.data[3] : 0;
                if (reply) {
                    size_t rl = ev.len > 4 ? (size_t)ev.len - 4 : 0;
                    if (rl > sizeof reply->data)
                        rl = sizeof reply->data;
                    reply->complete = true;
                    reply->len = (uint8_t)rl;
                    memcpy(reply->data, ev.data + 4, rl);
                }
                return status;
            }
            if (h->gone)
                return BT_ERR_GONE;
            now = bt_now(h);
            if (now >= deadline)
                break;
            bt_pump(h, (uint32_t)(deadline - now));
        }
    }
    /* Its own outcome: the command may have run all the same. */
    h->ct.commands_unanswered++;
    bt_logf(h, "hci: command %04X got no answer in %d sends", opcode, sends);
    return BT_ERR_TIMEOUT;
}

int bt_hci_cmd(bt_host *h, uint16_t opcode, const uint8_t *params, uint8_t plen, uint32_t wait_ms,
               int sends, struct bt_cmd_reply *reply)
{
    int rc;

    h->commanding++;
    rc = hci_cmd(h, opcode, params, plen, wait_ms, sends, reply);
    h->commanding--;
    return rc;
}

/* ---- the link record ------------------------------------------------------ */

void bt_link_record(bt_host *h, uint16_t handle, const uint8_t peer[6], uint8_t peer_type)
{
    char text[18];

    h->link.up = true;
    h->link.encrypted = false;
    h->link.handle = handle;
    memcpy(h->link.peer, peer, 6);
    h->link.peer_type = peer_type;
    bt_disc_forget(h, handle);
    h->credits_out = 0;
    h->credit_age = BT_CREDIT_AGE_MS;
    h->timing.wanted = false;
    h->timing.ask_by = bt_now(h) + BT_TIMING_ASK_MS;
    bt_att_reset(h);
    bt_smp_reset(h);
    h->ct.links_made++;
    bt_addr_text(peer, text);
    bt_logf(h, "link: up, handle %04X, peer %s (type %u)", handle, text, peer_type);
    /* Queued L2CAP data is kept on purpose: the device's first requests may
     * have arrived before we learned of the link. Serve them now. */
    dispatch(h);
}

/* ---- open and close -------------------------------------------------------- */

static void reset_state(bt_host *h)
{
    h->gone = false;
    h->evq_n = 0;
    memset(h->disc, 0, sizeof h->disc);
    h->disc_next = 0;
    bt_rx_flush(h);
    h->credits_out = 0;
    h->credit_age = BT_CREDIT_AGE_MS;
    h->timing.wanted = false;
    h->timing.ask_by = 0;
    h->link.up = false;
    h->link.encrypted = false;
    h->scanning = false;
    h->dispatching = false;
    bt_att_reset(h);
    bt_smp_reset(h);
}

/* No HCI Reset, ever: the console's own stack shares this controller. No
 * answer is fatal either; a lost one leaves the default in place. */
static int bring_up(bt_host *h)
{
    static const uint8_t mask[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x1F, 0x00, 0x20};
    static const uint8_t le_mask[8] = {0x1F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    struct bt_cmd_reply r;
    unsigned len = 0, count = 0;
    char text[18] = "unknown";
    int st;

    h->addr_known = false;
    h->acl_len = BT_ACL_DEFAULT_LEN;
    h->acl_window = BT_ACL_WINDOW;

    st = bt_hci_cmd(h, BT_OP_READ_BD_ADDR, NULL, 0, BT_CMD_WAIT_MS, BT_CMD_SENDS, &r);
    if (st == BT_ERR_GONE)
        return st;
    if (st == 0 && r.complete && r.len >= 6) {
        memcpy(h->addr, r.data, 6);
        h->addr_known = true;
        bt_addr_text(h->addr, text);
    } else {
        bt_logf(h, "bring-up: address not read (%d); pairing will ask again", st);
    }

    st = bt_hci_cmd(h, BT_OP_SET_EVENT_MASK, mask, 8, BT_CMD_WAIT_MS, BT_CMD_SENDS, NULL);
    if (st == BT_ERR_GONE)
        return st;
    if (st != 0)
        bt_logf(h, "bring-up: Set Event Mask: %d", st);

    st = bt_hci_cmd(h, BT_OP_LE_SET_EVENT_MASK, le_mask, 8, BT_CMD_WAIT_MS, BT_CMD_SENDS, NULL);
    if (st == BT_ERR_GONE)
        return st;
    if (st != 0)
        bt_logf(h, "bring-up: LE Set Event Mask: %d", st);

    st = bt_hci_cmd(h, BT_OP_LE_READ_BUFFER_SIZE, NULL, 0, BT_CMD_WAIT_MS, BT_CMD_SENDS, &r);
    if (st == BT_ERR_GONE)
        return st;
    if (st == 0 && r.complete && r.len >= 3) {
        len = bt_rd16(r.data);
        count = r.data[2];
        if (len == 0) {
            /* the controller shares its BR/EDR buffers with LE */
            st = bt_hci_cmd(h, BT_OP_READ_BUFFER_SIZE, NULL, 0, BT_CMD_WAIT_MS, BT_CMD_SENDS, &r);
            if (st == BT_ERR_GONE)
                return st;
            if (st == 0 && r.complete && r.len >= 7) {
                len = bt_rd16(r.data);
                count = bt_rd16(r.data + 3);
            }
        }
    } else {
        bt_logf(h, "bring-up: buffer size not read (%d); using the defaults", st);
    }
    if (len >= BT_ACL_DEFAULT_LEN)
        h->acl_len = (uint16_t)(len > BT_ACL_MAX_LEN ? BT_ACL_MAX_LEN : len);
    if (count == 1 || count == 2)
        h->acl_window = (uint8_t)count;

    bt_logf(h, "bring-up: address %s, ACL length %u, %u packets in flight", text, h->acl_len,
            h->acl_window);
    return BT_OK;
}

int bt_open(bt_host *h)
{
    int rc;

    if (h->open && !h->gone)
        return BT_OK;
    if (h->open) {
        bt_logf(h, "controller: closing the stale device and opening it afresh");
        bt_close(h);
    }
    reset_state(h);
    rc = h->tp.open(h->tp.ctx, on_rx, h);
    if (rc != BT_TP_OK) {
        bt_logf(h, "controller: could not be opened (%d)", rc);
        return BT_ERR_UNAVAILABLE;
    }
    h->open = true;
    h->ct.opens++;
    rc = bring_up(h);
    if (rc != BT_OK) {
        bt_close(h);
        return rc;
    }
    return BT_OK;
}

void bt_close(bt_host *h)
{
    if (h->link.up)
        bt_link_mark_down(h, BT_DOWN_BY_US);
    if (h->open)
        h->tp.close(h->tp.ctx);
    h->open = false;
    reset_state(h);
}

bt_host *bt_host_new(const bt_transport *tp, bt_log_fn log, void *log_arg)
{
    bt_host *h = calloc(1, sizeof *h);

    if (!h)
        return NULL;
    h->tp = *tp;
    h->log = log;
    h->log_arg = log_arg;
    h->prng = 0x9E3779B97F4A7C15ull;
    h->mtu = BT_ATT_MTU_DEFAULT;
    h->acl_len = BT_ACL_DEFAULT_LEN;
    h->acl_window = BT_ACL_WINDOW;
    h->down_reason = BT_DOWN_NEVER;
    bt_set_random(h, NULL, NULL);
    return h;
}

void bt_host_free(bt_host *h)
{
    if (!h)
        return;
    bt_close(h);
    free(h);
}
