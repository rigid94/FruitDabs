/*
 * Scanning, making and closing the link, finding out whether it is alive,
 * and turning encryption on with a key we already hold.
 */
#include "bt_internal.h"

/* ---- scan ---------------------------------------------------------------- */

static bt_scan_device *scan_slot(bt_host *h, const uint8_t addr[6], uint8_t addr_type)
{
    bt_scan_device *d;

    for (int i = 0; i < h->scan_n; i++) {
        d = &h->scan_dev[i];
        if (d->addr_type == addr_type && memcmp(d->addr, addr, 6) == 0)
            return d;
    }
    if (h->scan_n == BT_SCAN_MAX_DEVICES) {
        h->scan_overflow++;
        return NULL;
    }
    d = &h->scan_dev[h->scan_n++];
    memset(d, 0, sizeof *d);
    memcpy(d->addr, addr, 6);
    d->addr_type = addr_type;
    d->rssi = -127;
    return d;
}

/* Advertising data: length (counting the type byte), type, value, repeated. */
static void scan_merge_data(bt_host *h, bt_scan_device *d, const uint8_t *ad, size_t n)
{
    size_t at = 0;

    while (at < n) {
        size_t len = ad[at];
        const uint8_t *value;
        size_t vlen;
        uint8_t type;

        if (len == 0 || at + 1 + len > n)
            break;
        type = ad[at + 1];
        value = ad + at + 2;
        vlen = len - 1;
        if (type == 0x09 || type == 0x08) {
            /* complete or shortened name: the latest one heard wins */
            size_t keep = vlen > BT_NAME_MAX ? BT_NAME_MAX : vlen;
            memcpy(d->name, value, keep);
            d->name[keep] = 0;
        } else if (type == 0xFF && vlen >= 2) {
            d->has_company = true;
            d->company = bt_rd16(value);
        } else if ((type == 0x06 || type == 0x07) && h->scan_watch) {
            for (size_t u = 0; u + 16 <= vlen; u += 16)
                if (memcmp(value + u, h->scan_uuid, 16) == 0)
                    d->has_uuid = true;
        }
        at += 1 + len;
    }
}

/* The body of an LE Advertising Report event, after the subevent code. A
 * device's facts come spread over several reports; merge by address. */
void bt_scan_on_report(bt_host *h, const uint8_t *p, size_t n)
{
    size_t at = 1;
    unsigned count;

    if (n < 1)
        return;
    count = p[0];
    for (unsigned i = 0; i < count; i++) {
        uint8_t type, addr_type, dlen;
        const uint8_t *addr, *data;
        bt_scan_device *d;
        int8_t rssi;

        if (at + 9 > n) {
            h->ct.adv_reports_bad++;
            return;
        }
        type = p[at];
        addr_type = p[at + 1];
        addr = p + at + 2;
        dlen = p[at + 8];
        if (at + 9 + dlen + 1 > n) {
            h->ct.adv_reports_bad++;
            return;
        }
        data = p + at + 9;
        rssi = (int8_t)p[at + 9 + dlen];
        at += 9 + (size_t)dlen + 1;

        h->ct.adv_reports++;
        d = scan_slot(h, addr, addr_type);
        if (!d)
            continue;
        if (d->reports < 0xFFFF)
            d->reports++;
        if (rssi != 127 && rssi > d->rssi)
            d->rssi = rssi;
        if (type == 0x00 || type == 0x01)
            d->connectable = true;
        scan_merge_data(h, d, data, dlen);
    }
}

int bt_scan_start(bt_host *h, const uint8_t *watch_uuid)
{
    static const uint8_t off[2] = {0x00, 0x00};
    static const uint8_t on[2] = {0x01, 0x00}; /* duplicate filtering off */
    /* active, interval 60 ms, window 30 ms, own address public, accept all */
    static const uint8_t params[7] = {0x01, 0x60, 0x00, 0x30, 0x00, 0x00, 0x00};
    int st;

    if (!h->open)
        return BT_ERR_CLOSED;
    if (h->gone)
        return BT_ERR_GONE;

    /* Parameters cannot change while scanning, and a scan may be left over
     * from an earlier run. The outcome does not matter. */
    h->scanning = false;
    st = bt_hci_cmd(h, BT_OP_LE_SET_SCAN_ENABLE, off, 2, BT_CMD_WAIT_MS, BT_CMD_SENDS, NULL);
    if (st == BT_ERR_GONE)
        return st;
    /* Whatever reports still sit in the receive path are yesterday's news. */
    bt_pump(h, 0);

    h->scan_n = 0;
    h->scan_overflow = 0;
    h->scan_watch = watch_uuid != NULL;
    if (watch_uuid)
        memcpy(h->scan_uuid, watch_uuid, 16);

    st = bt_hci_cmd(h, BT_OP_LE_SET_SCAN_PARAMS, params, 7, BT_CMD_WAIT_MS, BT_CMD_SENDS, NULL);
    if (st == BT_ERR_GONE)
        return st;
    if (st != 0)
        bt_logf(h, "scan: Set Scan Parameters: %d (going on)", st);

    h->scanning = true;
    st = bt_hci_cmd(h, BT_OP_LE_SET_SCAN_ENABLE, on, 2, BT_CMD_WAIT_MS, BT_CMD_SENDS, NULL);
    if (st == BT_ERR_GONE)
        return st;
    /* Disallowed: already scanning. No answer: the reports will tell. */
    if (st > 0 && st != BT_HCI_COMMAND_DISALLOWED) {
        h->scanning = false;
        h->scan_n = 0;
        h->last_status = (uint8_t)st;
        bt_logf(h, "scan: could not be started, status %02X", (unsigned)st);
        return BT_ERR_REFUSED;
    }
    return BT_OK;
}

int bt_scan_listen(bt_host *h, uint32_t ms)
{
    uint64_t end;

    if (!h->open)
        return BT_ERR_CLOSED;
    end = bt_now(h) + ms;
    for (;;) {
        uint64_t now = bt_now(h);

        if (h->gone)
            return BT_ERR_GONE;
        if (now >= end)
            break;
        bt_pump(h, (uint32_t)(end - now));
    }
    return h->scan_n;
}

void bt_scan_stop(bt_host *h)
{
    static const uint8_t off[2] = {0x00, 0x00};

    if (!h->scanning)
        return;
    h->scanning = false;
    bt_hci_cmd(h, BT_OP_LE_SET_SCAN_ENABLE, off, 2, BT_CMD_WAIT_MS, BT_CMD_SENDS, NULL);
}

int bt_scan_count(const bt_host *h)
{
    return h->scan_n;
}

const bt_scan_device *bt_scan_get(const bt_host *h, int index)
{
    return index >= 0 && index < h->scan_n ? &h->scan_dev[index] : NULL;
}

uint32_t bt_scan_overflow(const bt_host *h)
{
    return h->scan_overflow;
}

/* ---- asking about handles ------------------------------------------------- */

/* Read RSSI answers success for a handle in use and Unknown Connection
 * Identifier for any other: the one way to ask whether a link exists. */
static int handle_alive(bt_host *h, uint16_t handle, uint32_t wait_ms, int sends)
{
    uint8_t p[2];

    bt_wr16(p, handle);
    return bt_hci_cmd(h, BT_OP_READ_RSSI, p, 2, wait_ms, sends, NULL);
}

/* A link exists but its handle is unknown: its Connection Complete was
 * lost, or an earlier run left it behind. Try the handles that inbound
 * data came on first, then the ranges controllers hand out. A handle whose
 * answer was lost is asked about again at the end, up to three more times:
 * "no answer" is not "no link". */
#define SWEEP_SPAN 16
#define SWEEP_HINTS 4
#define SWEEP_PASSES 4

static bool find_link(bt_host *h, uint16_t *found)
{
    static const uint16_t base[] = {0x0000, 0x0040, 0x0080, 0x0100, 0x0200, 0x0800, 0x0E00};
    enum { BASES = sizeof base / sizeof base[0], MOST = SWEEP_HINTS + BASES * SWEEP_SPAN };
    uint16_t cand[MOST];
    bool silent[MOST];
    int n = 0;

    for (int i = 0; i < h->pduq_n && n < SWEEP_HINTS; i++) {
        uint16_t handle = h->pduq[(h->pduq_head + i) % BT_PDU_QUEUE].handle;
        bool have = false;

        for (int k = 0; k < n; k++)
            have = have || cand[k] == handle;
        if (!have)
            cand[n++] = handle;
    }
    for (int b = 0; b < BASES; b++)
        for (uint16_t i = 0; i < SWEEP_SPAN; i++)
            cand[n++] = (uint16_t)(base[b] + i);

    for (int pass = 0; pass < SWEEP_PASSES; pass++) {
        bool any_silent = false;

        for (int i = 0; i < n; i++) {
            int st;

            if (pass > 0 && !silent[i])
                continue;
            st = handle_alive(h, cand[i], BT_CMD_WAIT_SWEEP_MS, 2);
            if (st == BT_ERR_GONE || st == BT_ERR_CLOSED)
                return false;
            if (st == 0) {
                *found = cand[i];
                return true;
            }
            silent[i] = st == BT_ERR_TIMEOUT;
            any_silent = any_silent || silent[i];
        }
        if (!any_silent)
            break;
    }
    return false;
}

static void disconnect_handle(bt_host *h, uint16_t handle)
{
    uint8_t p[3];
    uint64_t end;
    int st;

    bt_disc_forget(h, handle);
    bt_wr16(p, handle);
    p[2] = BT_HCI_REMOTE_TERMINATED;
    st = bt_hci_cmd(h, BT_OP_DISCONNECT, p, 3, BT_CMD_WAIT_LINK_MS, BT_CMD_SENDS, NULL);
    if (st != 0 && st != BT_ERR_TIMEOUT)
        return; /* refused: most likely already gone */
    end = bt_now(h) + BT_DISCONNECT_WAIT_MS;
    while (!bt_disc_seen(h, handle, NULL) && !h->gone && bt_now(h) < end)
        bt_pump(h, (uint32_t)(end - bt_now(h)));
}

int bt_disconnect(bt_host *h)
{
    uint16_t handle = h->link.handle;
    bool ours = h->link.up && !h->gone;

    if (!h->open)
        return BT_ERR_CLOSED;
    if (ours) {
        bt_logf(h, "link: disconnecting handle %04X", handle);
        disconnect_handle(h, handle);
    }
    /* down from here on, whatever arrived */
    bt_link_mark_down(h, BT_DOWN_BY_US);
    if (ours && !h->gone)
        h->down_reason = BT_DOWN_BY_US; /* not the echo of our own request */
    return h->gone ? BT_ERR_GONE : BT_OK;
}

bool bt_drop_left_link(bt_host *h, uint16_t handle)
{
    int st;

    if (!h->open || h->gone || h->link.up)
        return false;
    st = handle_alive(h, handle, BT_CMD_WAIT_MS, BT_CMD_SENDS);
    if (st == 0)
        disconnect_handle(h, handle);
    /* The console's controller was seen to answer for a handle that had
     * just been closed; only the Disconnection Complete is proof. */
    if (st != 0 || !bt_disc_seen(h, handle, NULL)) {
        bt_logf(h, "link: handle %04X of an earlier run: no longer up", handle);
        return false;
    }
    bt_logf(h, "link: handle %04X of an earlier run was still up; closed", handle);
    h->ct.stale_links_dropped++;
    return true;
}

int bt_link_check(bt_host *h)
{
    int st;

    if (!h->open)
        return BT_ERR_CLOSED;
    if (h->gone)
        return BT_ERR_GONE;
    if (!h->link.up)
        return BT_ERR_LINK_DOWN;
    h->ct.link_checks++;
    st = handle_alive(h, h->link.handle, BT_CMD_WAIT_MS, BT_CMD_SENDS);
    if (st == BT_ERR_GONE)
        return st;
    if (!h->link.up)
        return BT_ERR_LINK_DOWN; /* the Disconnection Complete came meanwhile */
    if (st == BT_HCI_UNKNOWN_CONNECTION) {
        h->ct.links_found_dead++;
        bt_link_mark_down(h, BT_DOWN_VANISHED);
        return BT_ERR_LINK_DOWN;
    }
    return st == BT_ERR_TIMEOUT ? BT_ERR_TIMEOUT : BT_OK;
}

/* ---- connecting ------------------------------------------------------------ */

static bool match_connection(const struct bt_event *e, void *arg)
{
    (void)arg;
    return e->code == BT_EV_LE_META && e->len >= 1 &&
           (e->data[0] == BT_LE_CONNECTION_COMPLETE ||
            e->data[0] == BT_LE_ENHANCED_CONNECTION_COMPLETE);
}

enum { SEEN_NOTHING, SEEN_LINK, SEEN_EXISTS, SEEN_CANCELLED, SEEN_FAILED, SEEN_GONE, SEEN_OTHER };

/* Wait for a Connection Complete that reports a failure or names this
 * peer. after_cancel tells whether a completion with Unknown Connection
 * Identifier is the echo of our own cancel or a leftover to skip.
 * other_ends: a link to some other device ends the wait (the creation
 * that was pending was not ours, and it is over now). */
static int await_connection(bt_host *h, const uint8_t addr[6], uint8_t addr_type, uint32_t ms,
                            bool after_cancel, bool other_ends)
{
    uint64_t end = bt_now(h) + ms;
    struct bt_event e;

    for (;;) {
        uint64_t now;

        while (bt_event_take(h, match_connection, NULL, &e)) {
            size_t need = e.data[0] == BT_LE_CONNECTION_COMPLETE ? 19 : 31;
            uint8_t status;
            uint16_t handle;

            if (e.len < need) {
                h->ct.events_ignored++;
                continue;
            }
            status = e.data[1];
            handle = bt_rd16(e.data + 2) & 0x0FFF;
            if (status == 0) {
                if (e.data[4] == 0x00 && memcmp(e.data + 6, addr, 6) == 0) {
                    bt_link_record(h, handle, addr, addr_type);
                    return SEEN_LINK;
                }
                /* Somebody else's link, made by a creation left pending
                 * before we started. We are the central of it and have no
                 * use for it; holding it would keep that device silent. */
                bt_logf(h, "connect: unexpected link %04X to another device; closing it", handle);
                if (e.data[4] == 0x00) {
                    uint8_t p[3];
                    bt_wr16(p, handle);
                    p[2] = BT_HCI_REMOTE_TERMINATED;
                    bt_hci_cmd(h, BT_OP_DISCONNECT, p, 3, BT_CMD_WAIT_LINK_MS, BT_CMD_SENDS, NULL);
                }
                if (other_ends)
                    return h->gone ? SEEN_GONE : SEEN_OTHER;
                continue;
            }
            if (status == BT_HCI_CONNECTION_EXISTS)
                return SEEN_EXISTS;
            if (status == BT_HCI_UNKNOWN_CONNECTION) {
                if (after_cancel)
                    return SEEN_CANCELLED;
                continue; /* the tail of an earlier cancel */
            }
            h->last_status = status;
            return SEEN_FAILED;
        }
        if (h->gone)
            return SEEN_GONE;
        now = bt_now(h);
        if (now >= end)
            return SEEN_NOTHING;
        bt_pump(h, (uint32_t)(end - now));
    }
}

/* Connection Already Exists: a link from an earlier run is still alive in
 * the controller. Find it, close it, and let the caller start over. */
static int drop_stale_link(bt_host *h, int *again)
{
    uint16_t handle;

    h->last_status = BT_HCI_CONNECTION_EXISTS;
    *again = 1;
    if (find_link(h, &handle)) {
        bt_logf(h, "connect: closing a link left by an earlier run, handle %04X", handle);
        h->ct.stale_links_dropped++;
        disconnect_handle(h, handle);
    } else {
        bt_logf(h, "connect: the controller says the link exists, but no handle answers");
    }
    return h->gone ? BT_ERR_GONE : BT_ERR_REFUSED;
}

/* again: 0 the outcome stands; 1 start over; 2 start over, and the cause
 * was most likely a second copy of our own command. */
static int connect_once(bt_host *h, const uint8_t addr[6], uint8_t addr_type, int *again)
{
    struct bt_cmd_reply reply;
    uint8_t p[25];
    bool disallowed = false;
    uint16_t handle;
    int st, seen, cancel;

    *again = 0;
    memset(&reply, 0, sizeof reply);
    /* Anything queued now belongs to the past. From here on it is kept. */
    bt_rx_flush(h);
    bt_event_purge(h, match_connection, NULL);

    bt_wr16(p + 0, 0x0060);  /* scan interval, 60 ms          */
    bt_wr16(p + 2, 0x0030);  /* scan window, 30 ms            */
    p[4] = 0x00;             /* use the peer address below    */
    p[5] = addr_type;        /* as the advertising report said */
    memcpy(p + 6, addr, 6);
    p[12] = 0x00;            /* own address public            */
    bt_wr16(p + 13, 0x0018); /* interval 30 ms ...            */
    bt_wr16(p + 15, 0x0028); /* ... to 50 ms                  */
    bt_wr16(p + 17, 0x0000); /* latency                       */
    bt_wr16(p + 19, 0x00C8); /* supervision timeout, 2 s      */
    bt_wr16(p + 21, 0x0000);
    bt_wr16(p + 23, 0x0000);

    st = bt_hci_cmd(h, BT_OP_LE_CREATE_CONNECTION, p, 25, BT_CMD_WAIT_LINK_MS, BT_CMD_SENDS, &reply);
    if (st == BT_ERR_GONE || st == BT_ERR_CLOSED)
        return st;
    if (st == BT_HCI_CONNECTION_EXISTS) {
        /* The link may be our own: made by the first copy of this command,
         * whose answer was lost, and reported while we were resending. */
        if (await_connection(h, addr, addr_type, 0, false, false) == SEEN_LINK)
            return BT_OK;
        /* Or made by it and its report lost as well. That cannot be told
         * from a link left by an earlier run, whose state nobody knows; so
         * it is closed all the same, but the restart is not held against
         * the caller. */
        st = drop_stale_link(h, again);
        if (reply.sends > 1 && *again)
            *again = 2;
        return st;
    }
    if (st == BT_HCI_COMMAND_DISALLOWED) {
        /* A creation is pending already: ours, if the first answer was
         * lost and the command went out twice; or one left by an earlier
         * run, perhaps for another device. Wait and see. */
        disallowed = true;
    } else if (st > 0) {
        h->last_status = (uint8_t)st;
        return BT_ERR_REFUSED;
    }
    /* st is 0, or no answer came at all: the command may have run. */

    seen = await_connection(h, addr, addr_type, BT_CONNECT_WAIT_MS, false, disallowed);
    if (seen == SEEN_LINK)
        return BT_OK;
    if (seen == SEEN_OTHER) {
        /* The pending creation was somebody else's; ours has yet to run. */
        *again = 1;
        return BT_ERR_NO_ANSWER;
    }
    if (seen == SEEN_EXISTS)
        return drop_stale_link(h, again);
    if (seen == SEEN_FAILED)
        return BT_ERR_REFUSED;
    if (seen == SEEN_GONE)
        return BT_ERR_GONE;

    /* Nothing in 8 s. Either the device is out of range or asleep, or the
     * link was made and its event was lost. The cancel tells which. */
    cancel = bt_hci_cmd(h, BT_OP_LE_CREATE_CONNECTION_CANCEL, NULL, 0, BT_CMD_WAIT_LINK_MS,
                        BT_CMD_SENDS, NULL);
    if (cancel == BT_ERR_GONE)
        return cancel;
    seen = await_connection(h, addr, addr_type, BT_CANCEL_WAIT_MS, true, false);
    if (seen == SEEN_LINK)
        return BT_OK; /* made at the last moment */
    if (seen == SEEN_EXISTS)
        return drop_stale_link(h, again);
    if (seen == SEEN_FAILED)
        return BT_ERR_REFUSED;
    if (seen == SEEN_GONE)
        return BT_ERR_GONE;
    if (seen == SEEN_CANCELLED || cancel == 0) {
        /* The creation really was pending. If it may not have been ours,
         * ours has not been tried yet. */
        *again = disallowed ? 1 : 0;
        return BT_ERR_NO_ANSWER;
    }

    /* Command Disallowed: nothing was pending, so the link exists. No
     * answer at all: look for a link as well. */
    if (find_link(h, &handle)) {
        bt_logf(h, "connect: Connection Complete was lost; found the link by asking");
        h->ct.links_found_by_asking++;
        bt_link_record(h, handle, addr, addr_type);
        return BT_OK;
    }
    *again = disallowed ? 1 : 0; /* then our own creation may never have run */
    return h->gone ? BT_ERR_GONE : BT_ERR_NO_ANSWER;
}

int bt_connect(bt_host *h, const uint8_t addr[6], uint8_t addr_type)
{
    char text[18];
    int rc = BT_ERR_NO_ANSWER;

    if (!h->open)
        return BT_ERR_CLOSED;
    if (h->gone)
        return BT_ERR_GONE;
    if (h->link.up)
        return BT_ERR_BUSY;
    if (h->scanning)
        bt_scan_stop(h);
    bt_addr_text(addr, text);
    for (int attempt = 1, most = 2; attempt <= most; attempt++) {
        int again = 0;

        bt_logf(h, "connect: %s (type %u), attempt %d", text, addr_type, attempt);
        rc = connect_once(h, addr, addr_type, &again);
        if (rc == BT_OK || !again)
            break;
        if (again == 2)
            most = 3; /* at most once more, however often it happens */
    }
    if (rc != BT_OK)
        bt_logf(h, "connect: failed, %s (status %02X)", bt_err_name(rc), h->last_status);
    return rc;
}

/* ---- encryption with a key we hold ------------------------------------------ */

static bool match_encryption(const struct bt_event *e, void *arg)
{
    uint16_t handle = *(const uint16_t *)arg;

    if (e->code == BT_EV_ENCRYPTION_CHANGE)
        return e->len >= 4 && (bt_rd16(e->data + 1) & 0x0FFF) == handle;
    if (e->code == BT_EV_KEY_REFRESH_COMPLETE)
        return e->len >= 3 && (bt_rd16(e->data + 1) & 0x0FFF) == handle;
    return false;
}

/* After a refusal the controller may be closing the link; give its
 * Disconnection Complete a moment so the caller hears "down", not "refused". */
static int refused_or_down(bt_host *h)
{
    uint64_t end = bt_now(h) + 300;

    while (h->link.up && !h->gone && bt_now(h) < end)
        bt_pump(h, (uint32_t)(end - bt_now(h)));
    if (h->gone)
        return BT_ERR_GONE;
    return h->link.up ? BT_ENC_REFUSED : BT_ERR_LINK_DOWN;
}

int bt_encrypt(bt_host *h, const uint8_t key[16], uint16_t ediv, const uint8_t rand[8],
               uint32_t wait_ms)
{
    return bt_encrypt_sends(h, key, ediv, rand, wait_ms, BT_CMD_SENDS);
}

/* sends: how often the command may go out while nothing at all is heard.
 * A command always reaches the controller; only its answer can be lost. A
 * second copy that arrives after the first has finished starts encryption
 * all over again, which is harmless with a key the device keeps and fatal
 * with the short-term key of a pairing, which it holds for one use. */
int bt_encrypt_sends(bt_host *h, const uint8_t key[16], uint16_t ediv, const uint8_t rand[8],
                     uint32_t wait_ms, int sends)
{
    uint16_t handle = h->link.handle;
    bool have_event = false;
    struct bt_event e;
    uint8_t p[28];
    uint64_t end;
    int st, sent = 0;

    if (!h->open)
        return BT_ERR_CLOSED;
    if (h->gone)
        return BT_ERR_GONE;
    if (!h->link.up)
        return BT_ERR_LINK_DOWN;

    bt_wr16(p, handle);
    memcpy(p + 2, rand, 8);
    bt_wr16(p + 10, ediv);
    memcpy(p + 12, key, 16);
    bt_event_purge(h, match_encryption, &handle);
    do {
        sent++;
        st = bt_hci_cmd(h, BT_OP_LE_START_ENCRYPTION, p, 28, BT_CMD_WAIT_LINK_MS, 1, NULL);
        /* No status, but the outcome is here already: the command ran. */
        if (st == BT_ERR_TIMEOUT)
            have_event = bt_event_take(h, match_encryption, &handle, &e);
    } while (st == BT_ERR_TIMEOUT && !have_event && sent < sends && h->link.up && !h->gone);
    if (st == BT_ERR_GONE)
        return st;
    if (have_event) {
        /* judged below */
    } else if (st == BT_HCI_UNKNOWN_CONNECTION) {
        /* The link died and its Disconnection Complete never came. */
        h->ct.links_found_dead++;
        bt_link_mark_down(h, BT_DOWN_VANISHED);
        return BT_ERR_LINK_DOWN;
    } else if (st == BT_ERR_TIMEOUT) {
        /* Not one answer. A link that died unannounced is one way to get
         * here; ask now instead of after the long wait. */
        if (bt_link_check(h) == BT_ERR_LINK_DOWN)
            return BT_ERR_LINK_DOWN;
        if (h->gone)
            return BT_ERR_GONE;
    } else if (st == BT_HCI_COMMAND_DISALLOWED && sent > 1) {
        /* our own earlier copy is still at work */
    } else if (st > 0) {
        h->last_status = (uint8_t)st;
        bt_logf(h, "encrypt: command refused, status %02X", (unsigned)st);
        return refused_or_down(h);
    }

    end = bt_now(h) + wait_ms;
    for (;;) {
        uint64_t now;

        if (have_event || bt_event_take(h, match_encryption, &handle, &e)) {
            uint8_t status = e.data[0];
            bool change = e.code == BT_EV_ENCRYPTION_CHANGE;

            if (status == 0 && (!change || e.data[3] != 0)) {
                h->link.encrypted = h->link.up;
                return h->link.up ? BT_ENC_ON : BT_ERR_LINK_DOWN;
            }
            h->link.encrypted = false;
            if (status == BT_HCI_KEY_MISSING || status == 0) {
                bt_logf(h, "encrypt: the device no longer has this key");
                return h->link.up ? BT_ENC_KEY_MISSING : BT_ERR_LINK_DOWN;
            }
            h->last_status = status;
            bt_logf(h, "encrypt: failed, status %02X", status);
            return refused_or_down(h);
        }
        if (h->gone)
            return BT_ERR_GONE;
        if (!h->link.up)
            return BT_ERR_LINK_DOWN;
        /* Keys can only be handed over on an encrypted link: if the
         * device has begun, the event we are waiting for was lost. */
        if (bt_smp_keys_arriving(h))
            break;
        now = bt_now(h);
        if (now >= end)
            break;
        bt_pump(h, (uint32_t)(end - now));
    }

    /* No event. Lost, most likely; but ask before believing it. */
    if (bt_link_check(h) == BT_ERR_LINK_DOWN)
        return BT_ERR_LINK_DOWN;
    if (h->gone)
        return BT_ERR_GONE;
    h->ct.encryptions_unconfirmed++;
    bt_logf(h, "encrypt: no event came; going on as if it were on");
    return BT_ENC_PROBABLY_ON;
}
