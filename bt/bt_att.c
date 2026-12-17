/*
 * ATT on channel 4: the GATT client the upper layers use, and the small
 * server face a central must still show (the peripheral asks things too,
 * and drops the link if it gets no answer within its 30 s timer).
 */
#include "bt_internal.h"

#define ATT_ERROR_RSP 0x01
#define ATT_MTU_REQ 0x02
#define ATT_MTU_RSP 0x03
#define ATT_FIND_INFO_REQ 0x04
#define ATT_FIND_INFO_RSP 0x05
#define ATT_FIND_BY_TYPE_VALUE_REQ 0x06
#define ATT_FIND_BY_TYPE_VALUE_RSP 0x07
#define ATT_READ_BY_TYPE_REQ 0x08
#define ATT_READ_BY_TYPE_RSP 0x09
#define ATT_READ_REQ 0x0A
#define ATT_WRITE_REQ 0x12
#define ATT_WRITE_CMD 0x52
#define ATT_NOTIFICATION 0x1B
#define ATT_INDICATION 0x1D
#define ATT_CONFIRMATION 0x1E

void bt_att_reset(bt_host *h)
{
    h->mtu = BT_ATT_MTU_DEFAULT;
    h->att_pending = 0;
    h->att_have_rsp = false;
    h->att_lo = h->att_hi = 0;
    h->att_peer_asked = false;
    h->att_covered = false;
    h->notif_head = 0;
    h->notif_n = 0;
}

bool bt_att_peer_asked_mtu(const bt_host *h)
{
    return h->att_peer_asked;
}

void bt_att_answer_unseen_mtu_request(bt_host *h, bool on)
{
    h->att_cover = on;
}

uint16_t bt_att_mtu(const bt_host *h)
{
    return h->mtu;
}

static void mtu_adopt(bt_host *h, unsigned theirs)
{
    unsigned m = theirs < BT_ATT_MTU_WANTED ? theirs : BT_ATT_MTU_WANTED;

    if (m < BT_ATT_MTU_DEFAULT)
        m = BT_ATT_MTU_DEFAULT;
    if (m != h->mtu) {
        h->mtu = (uint16_t)m;
        bt_logf(h, "att: MTU %u (the device offered %u)", m, theirs);
    }
}

/* ---- what the device sends on its own --------------------------------------- */

static void serve(bt_host *h, const uint8_t *pdu, size_t len)
{
    h->ct.att_served++;
    bt_l2cap_send(h, BT_CID_ATT, pdu, len);
}

static void serve_error(bt_host *h, uint8_t opcode, uint16_t handle, uint8_t code)
{
    uint8_t e[5] = {ATT_ERROR_RSP, opcode, 0, 0, code};

    bt_wr16(e + 2, handle);
    serve(h, e, sizeof e);
}

static void notification_push(bt_host *h, const uint8_t *d, size_t n, bool indication)
{
    bt_notification *q;
    size_t len = n - 3;

    if (len > BT_ATT_VALUE_MAX)
        len = BT_ATT_VALUE_MAX;
    if (h->notif_n == BT_NOTIFY_QUEUE) {
        h->notif_head = (h->notif_head + 1) % BT_NOTIFY_QUEUE;
        h->notif_n--;
        h->ct.notifications_dropped++;
    }
    q = &h->notif[(h->notif_head + h->notif_n) % BT_NOTIFY_QUEUE];
    h->notif_n++;
    q->value_handle = bt_rd16(d + 1);
    q->indication = indication;
    q->len = (uint16_t)len;
    memcpy(q->data, d + 3, len);
    h->ct.notifications++;
}

/* A response, or an Error Response: ours only if it answers the request in
 * flight. Discovery answers must also lie in the range asked about, so
 * that the late answer to an earlier round is not taken for this one. */
static void on_response(bt_host *h, const uint8_t *d, size_t n)
{
    bool ours = false;

    if (h->att_pending && !h->att_have_rsp) {
        if (d[0] == ATT_ERROR_RSP) {
            ours = n >= 5 && d[1] == h->att_pending;
            if (ours && h->att_lo) {
                uint16_t at = bt_rd16(d + 2);
                ours = at == 0 || at == h->att_lo;
            }
        } else if (d[0] == h->att_pending + 1) {
            ours = true;
            if (h->att_lo) {
                uint16_t first = 0;

                if (d[0] == ATT_READ_BY_TYPE_RSP || d[0] == ATT_FIND_INFO_RSP)
                    first = n >= 4 ? bt_rd16(d + 2) : 0;
                else if (d[0] == ATT_FIND_BY_TYPE_VALUE_RSP)
                    first = n >= 3 ? bt_rd16(d + 1) : 0;
                ours = first >= h->att_lo && first <= h->att_hi;
            }
        }
    }
    if (!ours) {
        h->ct.pdus_ignored++;
        return;
    }
    if (n > sizeof h->att_rsp)
        n = sizeof h->att_rsp;
    memcpy(h->att_rsp, d, n);
    h->att_rsp_len = (uint16_t)n;
    h->att_have_rsp = true;
}

void bt_att_on_pdu(bt_host *h, const uint8_t *d, size_t n)
{
    uint16_t handle;
    uint8_t op;

    if (n < 1)
        return;
    op = d[0];
    handle = n >= 3 ? bt_rd16(d + 1) : 0;
    switch (op) {
    case ATT_NOTIFICATION:
        if (n >= 3)
            notification_push(h, d, n, false);
        return;
    case ATT_INDICATION:
        if (n >= 3) {
            uint8_t confirm = ATT_CONFIRMATION;
            notification_push(h, d, n, true);
            serve(h, &confirm, 1);
        }
        return;
    case ATT_MTU_REQ: {
        uint8_t rsp[3] = {ATT_MTU_RSP, BT_ATT_MTU_WANTED & 0xFF, BT_ATT_MTU_WANTED >> 8};
        h->att_peer_asked = true;
        serve(h, rsp, sizeof rsp);
        if (n >= 3 && handle >= BT_ATT_MTU_DEFAULT)
            mtu_adopt(h, handle); /* the field after the opcode is their MTU */
        return;
    }
    case ATT_FIND_INFO_REQ:
    case ATT_FIND_BY_TYPE_VALUE_REQ:
    case ATT_READ_BY_TYPE_REQ:
    case 0x10: /* Read By Group Type */
        serve_error(h, op, handle, BT_ATT_ATTRIBUTE_NOT_FOUND);
        return;
    case ATT_READ_REQ:
    case 0x0C: /* Read Blob */
    case ATT_WRITE_REQ:
    case 0x16: /* Prepare Write */
        serve_error(h, op, handle, BT_ATT_INVALID_HANDLE);
        return;
    case 0x0E: /* Read Multiple */
    case 0x18: /* Execute Write */
    case 0x20: /* Read Multiple Variable */
        serve_error(h, op, 0, BT_ATT_REQUEST_NOT_SUPPORTED);
        return;
    case ATT_CONFIRMATION:
    case 0x23: /* Multiple Handle Value Notification: not used */
        return;
    default:
        break;
    }
    if (op & 0x40)
        return; /* a command: nothing is ever answered */
    if (op & 0x01) {
        on_response(h, d, n);
        return;
    }
    serve_error(h, op, 0, BT_ATT_REQUEST_NOT_SUPPORTED);
}

/* ---- requests ---------------------------------------------------------------- */

/* One request at a time; every request this stack makes is safe to repeat.
 * The response lands in h->att_rsp. lo and hi are 0, or the handle range a
 * discovery answer must start in. */
static int att_request(bt_host *h, const uint8_t *req, size_t len, uint16_t lo, uint16_t hi)
{
    int rc = BT_ERR_TIMEOUT;

    if (!h->open)
        return BT_ERR_CLOSED;
    if (h->gone)
        return BT_ERR_GONE;
    if (!h->link.up)
        return BT_ERR_LINK_DOWN;
    if (len > h->mtu)
        return BT_ERR_PARAM;

    h->att_pending = req[0];
    h->att_have_rsp = false;
    h->att_lo = lo;
    h->att_hi = hi;
    h->ct.att_requests++;
    for (int n = 1; n <= BT_ATT_SENDS && rc == BT_ERR_TIMEOUT; n++) {
        uint64_t deadline;
        int sent;

        if (n > 1)
            h->ct.att_resends++;
        sent = bt_l2cap_send(h, BT_CID_ATT, req, len);
        if (sent != BT_OK && sent != BT_ERR_IO) {
            rc = sent;
            break;
        }
        /* BT_ERR_IO: this copy did not leave; the next one covers it */
        deadline = bt_now(h) + BT_ATT_WAIT_MS;
        for (;;) {
            uint64_t now;

            if (h->att_have_rsp) {
                rc = BT_OK;
                break;
            }
            if (h->gone) {
                rc = BT_ERR_GONE;
                break;
            }
            if (!h->link.up) {
                rc = BT_ERR_LINK_DOWN;
                break;
            }
            now = bt_now(h);
            if (now >= deadline)
                break;
            bt_pump(h, (uint32_t)(deadline - now));
        }
    }
    h->att_pending = 0;
    h->att_lo = h->att_hi = 0;
    if (rc == BT_ERR_TIMEOUT) {
        h->ct.att_timeouts++;
        bt_logf(h, "att: request %02X got no answer in %d sends", req[0], BT_ATT_SENDS);
        /* that much silence: is the link there at all? */
        if (bt_link_check(h) == BT_ERR_LINK_DOWN)
            return BT_ERR_LINK_DOWN;
        return h->gone ? BT_ERR_GONE : BT_ERR_TIMEOUT;
    }
    if (rc != BT_OK)
        return rc;
    if (h->att_rsp[0] == ATT_ERROR_RSP)
        return h->att_rsp[4] ? h->att_rsp[4] : BT_ERR_PROTOCOL;
    return BT_OK;
}

int bt_att_exchange_mtu(bt_host *h)
{
    uint8_t req[3] = {ATT_MTU_REQ, BT_ATT_MTU_WANTED & 0xFF, BT_ATT_MTU_WANTED >> 8};
    int rc = att_request(h, req, sizeof req, 0, 0);

    if (h->att_cover && !h->att_peer_asked && !h->att_covered && h->open && h->link.up && !h->gone) {
        /* Our own exchange took a round trip or more, and the device's
         * request has still not shown: take it for lost and answer it. */
        uint8_t rsp[3] = {ATT_MTU_RSP, BT_ATT_MTU_WANTED & 0xFF, BT_ATT_MTU_WANTED >> 8};

        h->att_covered = true;
        bt_logf(h, "att: no MTU request seen from the device; answering one all the same");
        bt_l2cap_send(h, BT_CID_ATT, rsp, sizeof rsp);
    }
    if (rc != BT_OK)
        return rc;
    if (h->att_rsp_len < 3)
        return BT_ERR_PROTOCOL;
    mtu_adopt(h, bt_rd16(h->att_rsp + 1));
    return BT_OK;
}

int bt_gatt_find_service(bt_host *h, const uint8_t uuid[16], uint16_t *first, uint16_t *last)
{
    uint8_t req[23];
    uint16_t a, b;
    int rc;

    req[0] = ATT_FIND_BY_TYPE_VALUE_REQ;
    bt_wr16(req + 1, 0x0001);
    bt_wr16(req + 3, 0xFFFF);
    bt_wr16(req + 5, 0x2800); /* primary service */
    memcpy(req + 7, uuid, 16);
    rc = att_request(h, req, sizeof req, 0x0001, 0xFFFF);
    if (rc == BT_ATT_ATTRIBUTE_NOT_FOUND)
        return BT_ERR_NOT_FOUND;
    if (rc != BT_OK)
        return rc;
    if (h->att_rsp_len < 5)
        return BT_ERR_PROTOCOL;
    a = bt_rd16(h->att_rsp + 1);
    b = bt_rd16(h->att_rsp + 3);
    if (a == 0 || b < a)
        return BT_ERR_PROTOCOL;
    *first = a;
    *last = b;
    return BT_OK;
}

int bt_gatt_find_chars(bt_host *h, uint16_t first, uint16_t last, bt_gatt_char *out, int cap,
                       int *count)
{
    uint16_t start = first;
    uint16_t beyond = 0; /* first declaration that found no room in out */
    bool done = false;
    int n = 0;

    *count = 0;
    if (first == 0 || last < first || cap < 1)
        return BT_ERR_PARAM;
    while (!done) {
        uint8_t req[7];
        size_t each, entries;
        int rc;

        req[0] = ATT_READ_BY_TYPE_REQ;
        bt_wr16(req + 1, start);
        bt_wr16(req + 3, last);
        bt_wr16(req + 5, 0x2803); /* characteristic declaration */
        rc = att_request(h, req, sizeof req, start, last);
        if (rc == BT_ATT_ATTRIBUTE_NOT_FOUND)
            break;
        if (rc != BT_OK)
            return rc;
        if (h->att_rsp_len < 2)
            return BT_ERR_PROTOCOL;
        each = h->att_rsp[1];
        if (each != 7 && each != 21)
            break; /* a form this stack does not know: stop the search */
        entries = (h->att_rsp_len - 2u) / each;
        if (entries == 0)
            return BT_ERR_PROTOCOL;
        for (size_t i = 0; i < entries; i++) {
            const uint8_t *e = h->att_rsp + 2 + i * each;
            uint16_t decl = bt_rd16(e);

            if (decl < start || decl > last)
                return BT_ERR_PROTOCOL;
            if (n < cap) {
                bt_gatt_char *c = &out[n++];
                memset(c, 0, sizeof *c);
                c->decl_handle = decl;
                c->props = e[2];
                c->value_handle = bt_rd16(e + 3);
                c->uuid_len = (uint8_t)(each - 5);
                memcpy(c->uuid, e + 5, each - 5);
            } else if (!beyond) {
                beyond = decl;
            }
            if (decl >= last) {
                done = true;
                break;
            }
            start = (uint16_t)(decl + 1);
        }
    }
    for (int i = 0; i < n; i++) {
        if (i + 1 < n)
            out[i].end_handle = (uint16_t)(out[i + 1].decl_handle - 1);
        else
            out[i].end_handle = beyond ? (uint16_t)(beyond - 1) : last;
    }
    *count = n;
    return BT_OK;
}

int bt_gatt_find_cccd(bt_host *h, const bt_gatt_char *ch, uint16_t *cccd_handle)
{
    uint16_t start = (uint16_t)(ch->value_handle + 1);
    uint16_t end = ch->end_handle;

    if (ch->value_handle == 0xFFFF)
        return BT_ERR_NOT_FOUND;
    while (start <= end) {
        uint8_t req[5];
        size_t each, entries;
        int rc;

        req[0] = ATT_FIND_INFO_REQ;
        bt_wr16(req + 1, start);
        bt_wr16(req + 3, end);
        rc = att_request(h, req, sizeof req, start, end);
        if (rc == BT_ATT_ATTRIBUTE_NOT_FOUND)
            return BT_ERR_NOT_FOUND;
        if (rc != BT_OK)
            return rc;
        if (h->att_rsp_len < 2)
            return BT_ERR_PROTOCOL;
        if (h->att_rsp[1] == 1)
            each = 4; /* handle and 16-bit UUID */
        else if (h->att_rsp[1] == 2)
            each = 18; /* handle and 128-bit UUID */
        else
            return BT_ERR_PROTOCOL;
        entries = (h->att_rsp_len - 2u) / each;
        if (entries == 0)
            return BT_ERR_PROTOCOL;
        for (size_t i = 0; i < entries; i++) {
            const uint8_t *e = h->att_rsp + 2 + i * each;
            uint16_t handle = bt_rd16(e);

            if (handle < start || handle > end)
                return BT_ERR_PROTOCOL;
            if (each == 4 && bt_rd16(e + 2) == 0x2902) {
                *cccd_handle = handle;
                return BT_OK;
            }
            if (handle == 0xFFFF)
                return BT_ERR_NOT_FOUND;
            start = (uint16_t)(handle + 1);
        }
    }
    return BT_ERR_NOT_FOUND;
}

int bt_gatt_read(bt_host *h, uint16_t handle, uint8_t *buf, size_t cap, size_t *len)
{
    uint8_t req[3] = {ATT_READ_REQ, 0, 0};
    size_t n;
    int rc;

    bt_wr16(req + 1, handle);
    rc = att_request(h, req, sizeof req, 0, 0);
    if (rc != BT_OK)
        return rc;
    n = h->att_rsp_len - 1u;
    if (n > cap)
        n = cap;
    if (n)
        memcpy(buf, h->att_rsp + 1, n);
    if (len)
        *len = n;
    return BT_OK;
}

static int value_pdu(bt_host *h, uint8_t opcode, uint16_t handle, const uint8_t *data, size_t len,
                     uint8_t *pdu)
{
    if (len + 3 > h->mtu || len + 3 > BT_PDU_MAX)
        return BT_ERR_PARAM;
    pdu[0] = opcode;
    bt_wr16(pdu + 1, handle);
    if (len)
        memcpy(pdu + 3, data, len);
    return BT_OK;
}

int bt_gatt_write(bt_host *h, uint16_t handle, const uint8_t *data, size_t len)
{
    uint8_t pdu[BT_PDU_MAX];
    int rc = value_pdu(h, ATT_WRITE_REQ, handle, data, len, pdu);

    return rc != BT_OK ? rc : att_request(h, pdu, len + 3, 0, 0);
}

int bt_gatt_write_cmd(bt_host *h, uint16_t handle, const uint8_t *data, size_t len)
{
    uint8_t pdu[BT_PDU_MAX];
    int rc = value_pdu(h, ATT_WRITE_CMD, handle, data, len, pdu);

    /* once, and only once: some commands above must never be repeated */
    return rc != BT_OK ? rc : bt_l2cap_send(h, BT_CID_ATT, pdu, len + 3);
}

int bt_gatt_subscribe(bt_host *h, uint16_t cccd_handle, bool indicate)
{
    uint8_t value[2] = {indicate ? 0x02 : 0x01, 0x00};

    return bt_gatt_write(h, cccd_handle, value, 2);
}

int bt_gatt_next_notification(bt_host *h, bt_notification *out, uint32_t timeout_ms)
{
    uint64_t deadline;

    if (!h->open)
        return BT_ERR_CLOSED;
    deadline = bt_now(h) + timeout_ms;
    bt_pump(h, 0);
    for (;;) {
        uint64_t now;

        if (h->notif_n > 0 && h->link.up) {
            *out = h->notif[h->notif_head];
            h->notif_head = (h->notif_head + 1) % BT_NOTIFY_QUEUE;
            h->notif_n--;
            return BT_OK;
        }
        if (h->gone)
            return BT_ERR_GONE;
        if (!h->link.up)
            return BT_ERR_LINK_DOWN;
        now = bt_now(h);
        if (now >= deadline)
            return BT_ERR_TIMEOUT;
        bt_pump(h, (uint32_t)(deadline - now));
    }
}

void bt_gatt_drop_notifications(bt_host *h)
{
    h->notif_head = 0;
    h->notif_n = 0;
}
