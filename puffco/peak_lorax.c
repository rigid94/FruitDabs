/*
 * The Lorax client: commands out on one characteristic, replies back as
 * notifications on another, matched by a sequence number.
 *
 * A reply can be lost on its way in, so a command that brings none is sent
 * again, under a new number. Commands that must not happen twice are sent
 * once, whatever happens.
 */
#include <string.h>

#include "peak_internal.h"
#include "sha256.h"

enum {
    OP_GET_SEED = 0x00,
    OP_UNLOCK = 0x01,
    OP_GET_LIMITS = 0x02,
    OP_READ = 0x10,
    OP_WRITE = 0x11,
    OP_OPEN = 0x20,
    OP_WRITE_PART = 0x22,
    OP_CLOSE = 0x26
};

#define ATT_HEAD 3u   /* ahead of the command in its PDU, or of the reply  */
#define REPLY_HEAD 3u /* sequence number and status                        */
#define PART_MIN 16u  /* a reply this long is one packet, whatever the radio */

void peak_lorax_begin(peak_lorax *lx, bt_host *bt, const peak_log *log, uint16_t command,
                      uint16_t reply)
{
    memset(lx, 0, sizeof *lx);
    lx->bt = bt;
    lx->log = log;
    lx->command = command;
    lx->reply = reply;
    lx->payload = PEAK_LORAX_PAYLOAD;
}

size_t peak_lorax_room(const peak_lorax *lx)
{
    size_t room = bt_att_mtu(lx->bt) - ATT_HEAD - 2u; /* 2: the sequence number */

    return room < lx->payload ? room : lx->payload;
}

/* The most data one reply can bring. */
static size_t reply_room(const peak_lorax *lx)
{
    size_t room = bt_att_mtu(lx->bt) - ATT_HEAD - REPLY_HEAD;

    return room < lx->payload ? room : lx->payload;
}

/* Wait for the reply with this number. Others are late answers to earlier
 * copies, or whatever else the device notifies: dropped. */
static int await_reply(peak_lorax *lx, uint16_t seq, uint8_t *out, size_t cap, size_t *len)
{
    uint64_t end = bt_now(lx->bt) + PEAK_LORAX_WAIT_MS;

    for (;;) {
        uint64_t now = bt_now(lx->bt);
        bt_notification n;
        size_t got;
        int rc;

        if (now >= end)
            return BT_ERR_TIMEOUT;
        rc = bt_gatt_next_notification(lx->bt, &n, (uint32_t)(end - now));
        if (rc != BT_OK)
            return rc;
        if (n.value_handle != lx->reply)
            continue;
        if (n.len < REPLY_HEAD || peak_rd16(n.data) != seq) {
            lx->count.late++;
            continue;
        }
        if (n.data[2] != 0) {
            lx->count.refused++;
            return n.data[2];
        }
        got = n.len - REPLY_HEAD;
        if (got > cap)
            got = cap;
        if (got)
            memcpy(out, n.data + REPLY_HEAD, got);
        if (len)
            *len = got;
        return 0;
    }
}

/* One command and its reply. sends: how many copies may go out. used, if
 * not NULL, gets how many did. */
static int call(peak_lorax *lx, uint8_t opcode, const uint8_t *body, size_t body_len, int sends,
                uint8_t *out, size_t cap, size_t *len, int *used)
{
    uint8_t frame[BT_ATT_MTU_WANTED];

    if (len)
        *len = 0;
    if (used)
        *used = 0;
    if (!bt_link_up(lx->bt))
        return bt_is_gone(lx->bt) ? BT_ERR_GONE : BT_ERR_LINK_DOWN;
    if (1 + body_len > peak_lorax_room(lx) || 3 + body_len > sizeof frame)
        return BT_ERR_PARAM;
    bt_gatt_drop_notifications(lx->bt);
    for (int n = 1; n <= sends; n++) {
        uint16_t seq = lx->seq++;
        int rc;

        peak_wr16(frame, seq);
        frame[2] = opcode;
        if (body_len)
            memcpy(frame + 3, body, body_len);
        lx->count.commands++;
        if (n > 1)
            lx->count.resends++;
        if (used)
            *used = n;
        rc = bt_gatt_write_cmd(lx->bt, lx->command, frame, 3 + body_len);
        /* BT_ERR_IO: this copy did not leave whole. Wait all the same, then
         * let the next one cover it. */
        if (rc != BT_OK && rc != BT_ERR_IO)
            return rc;
        rc = await_reply(lx, seq, out, cap, len);
        if (rc != BT_ERR_TIMEOUT)
            return rc;
        /* Silence. A reply was lost, or the link is gone and nobody said so. */
        rc = bt_link_check(lx->bt);
        if (peak_link_lost(rc))
            return rc;
    }
    lx->count.unanswered++;
    return BT_ERR_TIMEOUT;
}

/* ---- the handshake --------------------------------------------------------- */

void peak_lorax_answer(const uint8_t seed[16], uint8_t answer[16])
{
    static const uint8_t key[16] = {0x64, 0xC6, 0x45, 0x62, 0x56, 0xF2, 0x6F, 0x5B,
                                    0x1C, 0xA1, 0x27, 0x37, 0xA5, 0xDD, 0x71, 0xFB};
    uint8_t both[32], digest[32];

    memcpy(both, key, 16);
    memcpy(both + 16, seed, 16);
    peak_sha256(both, sizeof both, digest);
    memcpy(answer, digest, 16);
}

int peak_lorax_unlock(peak_lorax *lx)
{
    uint8_t seed[16], answer[16], limits[8];
    char text[40];
    size_t n;
    int rc;

    rc = call(lx, OP_GET_SEED, NULL, 0, PEAK_LORAX_SENDS, seed, sizeof seed, &n, NULL);
    if (rc == 0 && n < 16)
        rc = PEAK_ERR_VALUE;
    if (rc != 0) {
        peak_note(lx->log, "lorax: no seed: %s", peak_err_text(rc, text));
        return rc;
    }
    peak_lorax_answer(seed, answer);
    rc = call(lx, OP_UNLOCK, answer, 16, PEAK_LORAX_SENDS, NULL, 0, NULL, NULL);
    if (rc != 0) {
        peak_note(lx->log, "lorax: unlock failed: %s", peak_err_text(rc, text));
        return rc;
    }
    rc = call(lx, OP_GET_LIMITS, NULL, 0, 2, limits, sizeof limits, &n, NULL);
    if (peak_link_lost(rc))
        return rc;
    if (rc == 0 && n >= 2) {
        unsigned most = peak_rd16(limits);

        peak_note_bytes(lx->log, "lorax: limits", limits, n);
        if (most >= 16 && most < 250)
            lx->payload = (uint16_t)most;
    }
    peak_note(lx->log, "lorax: unlocked, maximum payload %u, MTU %u", lx->payload,
              bt_att_mtu(lx->bt));
    return 0;
}

/* ---- reading ------------------------------------------------------------------ */

static bool path_ok(const char *path, size_t *n)
{
    *n = strlen(path);
    return *n > 0 && *n <= PEAK_LORAX_PATH_MAX;
}

static int read_part(peak_lorax *lx, const char *path, size_t offset, uint8_t *buf, size_t ask,
                     size_t *len)
{
    uint8_t body[4 + PEAK_LORAX_PATH_MAX];
    size_t n;

    if (!path_ok(path, &n) || offset > 0xFFFF)
        return BT_ERR_PARAM;
    peak_wr16(body, (uint16_t)offset);
    peak_wr16(body + 2, (uint16_t)ask);
    memcpy(body + 4, path, n);
    return call(lx, OP_READ, body, 4 + n, PEAK_LORAX_SENDS, buf, ask, len, NULL);
}

int peak_lorax_read_short(peak_lorax *lx, const char *path, uint8_t *buf, size_t cap, size_t *len)
{
    size_t most = reply_room(lx);

    return read_part(lx, path, 0, buf, cap < most ? cap : most, len);
}

int peak_lorax_read(peak_lorax *lx, const char *path, uint8_t *buf, size_t cap, size_t *len)
{
    size_t have = 0, part = reply_room(lx);

    *len = 0;
    while (have < cap) {
        size_t ask = cap - have < part ? cap - have : part;
        size_t got = 0;
        int rc = read_part(lx, path, have, buf + have, ask, &got);

        if (rc == BT_ERR_TIMEOUT && ask > PART_MIN) {
            /* A long reply is many packets, and one lost is all lost. Ask
             * for less at a time before giving up. */
            part = PART_MIN;
            continue;
        }
        if (rc != 0)
            return rc;
        have += got;
        if (got < ask)
            break;
    }
    *len = have;
    return 0;
}

int peak_lorax_read_byte(peak_lorax *lx, const char *path, uint8_t *v)
{
    uint8_t b;
    size_t n;
    int rc = peak_lorax_read_short(lx, path, &b, 1, &n);

    if (rc == 0 && n < 1)
        rc = PEAK_ERR_VALUE;
    if (rc == 0)
        *v = b;
    return rc;
}

int peak_lorax_read_float(peak_lorax *lx, const char *path, float *v)
{
    uint8_t b[4];
    size_t n;
    int rc = peak_lorax_read_short(lx, path, b, 4, &n);

    if (rc == 0 && n < 4)
        rc = PEAK_ERR_VALUE;
    if (rc == 0)
        *v = peak_rd_float(b);
    return rc;
}

/* ---- writing --------------------------------------------------------------------- */

static int write_short(peak_lorax *lx, const char *path, uint8_t flags, const uint8_t *data,
                       size_t len, int sends)
{
    uint8_t body[BT_ATT_MTU_WANTED];
    size_t n;

    if (!path_ok(path, &n) || 4 + n + len > sizeof body)
        return BT_ERR_PARAM;
    peak_wr16(body, 0);
    body[2] = flags;
    memcpy(body + 3, path, n);
    body[3 + n] = 0;
    if (len)
        memcpy(body + 4 + n, data, len);
    return call(lx, OP_WRITE, body, 4 + n + len, sends, NULL, 0, NULL, NULL);
}

static int write_open(peak_lorax *lx, const char *path, size_t n, uint8_t flags, uint16_t *handle)
{
    uint8_t body[1 + PEAK_LORAX_PATH_MAX], h[2];
    size_t got;
    int rc;

    body[0] = flags;
    memcpy(body + 1, path, n);
    rc = call(lx, OP_OPEN, body, 1 + n, 3, h, 2, &got, NULL);
    if (rc == 0 && got < 2)
        rc = PEAK_ERR_VALUE;
    if (rc == 0)
        *handle = peak_rd16(h);
    return rc;
}

int peak_lorax_write(peak_lorax *lx, const char *path, uint8_t flags, const uint8_t *data,
                     size_t len)
{
    uint8_t body[BT_ATT_MTU_WANTED];
    size_t room = peak_lorax_room(lx), n, part;
    uint16_t handle = 0;
    int rc, closed, sends;

    if (!path_ok(path, &n) || len > 0xFFFF)
        return BT_ERR_PARAM;
    if (1 + 4 + n + len <= room)
        return write_short(lx, path, flags, data, len, PEAK_LORAX_SENDS);

    rc = write_open(lx, path, n, flags, &handle);
    if (rc != 0)
        return rc;
    part = room - 5; /* opcode, handle, offset */
    for (size_t at = 0; at < len && rc == 0; at += part) {
        size_t now = len - at < part ? len - at : part;

        peak_wr16(body, handle);
        peak_wr16(body + 2, (uint16_t)at);
        memcpy(body + 4, data + at, now);
        rc = call(lx, OP_WRITE_PART, body, 4 + now, PEAK_LORAX_SENDS, NULL, 0, NULL, NULL);
    }
    if (peak_link_lost(rc))
        return rc;
    peak_wr16(body, handle);
    closed = call(lx, OP_CLOSE, body, 2, PEAK_LORAX_SENDS, NULL, 0, NULL, &sends);
    /* A second copy finds nothing open any more: the first one did it. */
    if (closed > 0 && sends > 1)
        closed = 0;
    return rc != 0 ? rc : closed;
}

int peak_lorax_write_byte(peak_lorax *lx, const char *path, uint8_t v)
{
    return write_short(lx, path, 0, &v, 1, PEAK_LORAX_SENDS);
}

int peak_lorax_write_once(peak_lorax *lx, const char *path, const uint8_t *data, size_t len)
{
    return write_short(lx, path, 0, data, len, 1);
}
