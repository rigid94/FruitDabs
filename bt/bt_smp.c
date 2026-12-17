/*
 * Security Manager on channel 6: LE legacy pairing, Just Works, with
 * bonding, as the central. Secure Connections is neither needed nor here.
 */
#include "bt_crypto.h"
#include "bt_internal.h"

#define SMP_PAIRING_REQUEST 0x01
#define SMP_PAIRING_RESPONSE 0x02
#define SMP_PAIRING_CONFIRM 0x03
#define SMP_PAIRING_RANDOM 0x04
#define SMP_PAIRING_FAILED 0x05
#define SMP_ENCRYPTION_INFORMATION 0x06
#define SMP_MASTER_IDENTIFICATION 0x07

void bt_smp_reset(bt_host *h)
{
    h->smp_active = false;
    h->smp_head = 0;
    h->smp_n = 0;
}

uint8_t bt_pair_own_reason(const bt_host *h)
{
    return h->smp_own_reason;
}

/* Outside a pairing nothing on this channel matters to us. */
void bt_smp_on_pdu(bt_host *h, const uint8_t *d, size_t n)
{
    int at;

    if (!h->smp_active || n < 1 || n > BT_SMP_PDU_MAX) {
        h->ct.pdus_ignored++;
        return;
    }
    if (h->smp_n == BT_SMP_QUEUE) {
        h->smp_head = (h->smp_head + 1) % BT_SMP_QUEUE;
        h->smp_n--;
    }
    at = (h->smp_head + h->smp_n) % BT_SMP_QUEUE;
    h->smp_n++;
    h->smp_in[at].len = (uint8_t)n;
    memcpy(h->smp_in[at].data, d, n);
}

bool bt_smp_keys_arriving(const bt_host *h)
{
    if (!h->smp_active)
        return false;
    for (int i = 0; i < h->smp_n; i++) {
        uint8_t code = h->smp_in[(h->smp_head + i) % BT_SMP_QUEUE].data[0];
        if (code == SMP_ENCRYPTION_INFORMATION || code == SMP_MASTER_IDENTIFICATION)
            return true;
    }
    return false;
}

static bool inbox_pop(bt_host *h, uint8_t *pdu, size_t *len)
{
    if (h->smp_n == 0)
        return false;
    *len = h->smp_in[h->smp_head].len;
    memcpy(pdu, h->smp_in[h->smp_head].data, *len);
    h->smp_head = (h->smp_head + 1) % BT_SMP_QUEUE;
    h->smp_n--;
    return true;
}

static void fail_pairing(bt_host *h, uint8_t reason)
{
    uint8_t pdu[2] = {SMP_PAIRING_FAILED, reason};

    h->smp_own_reason = reason;
    bt_logf(h, "pair: stopping, reason %02X", reason);
    bt_l2cap_send(h, BT_CID_SMP, pdu, sizeof pdu);
}

#define SMP_NOTHING (-100)

/* Look through what has arrived for the PDU wanted. 0: got it (in out,
 * code byte included). Positive: the device's Pairing Failed reason.
 * Anything else that arrived (a Security Request, the repeat of an earlier
 * answer) is passed over. */
static int inbox_find(bt_host *h, uint8_t want, size_t want_len, uint8_t *out)
{
    uint8_t pdu[BT_SMP_PDU_MAX];
    size_t len;

    while (inbox_pop(h, pdu, &len)) {
        if (pdu[0] == SMP_PAIRING_FAILED) {
            uint8_t reason = len >= 2 && pdu[1] ? pdu[1] : BT_SMP_UNSPECIFIED;
            bt_logf(h, "pair: the device refused, reason %02X", reason);
            return reason;
        }
        if (pdu[0] == want && len == want_len) {
            memcpy(out, pdu, len);
            return 0;
        }
    }
    return SMP_NOTHING;
}

/* Send, wait for the wanted PDU, send the same PDU again if nothing came. */
static int exchange(bt_host *h, const uint8_t *pdu, size_t len, uint8_t want, size_t want_len,
                    uint8_t *out)
{
    int rc;

    for (int n = 1; n <= BT_SMP_SENDS; n++) {
        uint64_t deadline;

        if (n > 1)
            h->ct.smp_resends++;
        rc = bt_l2cap_send(h, BT_CID_SMP, pdu, len);
        if (rc != BT_OK && rc != BT_ERR_IO)
            return rc;
        deadline = bt_now(h) + BT_SMP_WAIT_MS;
        for (;;) {
            uint64_t now;

            rc = inbox_find(h, want, want_len, out);
            if (rc != SMP_NOTHING)
                return rc;
            if (h->gone)
                return BT_ERR_GONE;
            if (!h->link.up)
                return BT_ERR_LINK_DOWN;
            now = bt_now(h);
            if (now >= deadline)
                break;
            bt_pump(h, (uint32_t)(deadline - now));
        }
    }
    /* Silence. A dead link whose Disconnection Complete was lost looks
     * exactly like this, so ask before calling it a timeout. */
    rc = bt_link_check(h);
    if (rc == BT_ERR_LINK_DOWN || rc == BT_ERR_GONE)
        return rc;
    bt_logf(h, "pair: no answer to SMP PDU %02X in %d sends", pdu[0], BT_SMP_SENDS);
    return BT_ERR_TIMEOUT;
}

static int pair_steps(bt_host *h, bt_bond *out)
{
    /* NoInputNoOutput, no OOB, bonding only, key size 16, we distribute
     * nothing, the device distributes its encryption key. */
    static const uint8_t request[7] = {SMP_PAIRING_REQUEST, 0x03, 0x00, 0x01, 0x10, 0x00, 0x01};
    static const uint8_t tk[16] = {0}; /* Just Works */
    static const uint8_t zero8[8] = {0};
    uint8_t response[7], mrand[16], check[16], stk[16];
    uint8_t pdu[17], sconfirm[17], srand[17];
    uint8_t rat = h->link.peer_type & 1;
    unsigned key_size;
    int rc;

    rc = exchange(h, request, sizeof request, SMP_PAIRING_RESPONSE, 7, response);
    if (rc != 0)
        return rc;
    memcpy(out->response, response, 7);
    bt_logf(h, "pair: response io %02X oob %02X auth %02X key size %u init keys %02X resp keys %02X",
            response[1], response[2], response[3], response[4], response[5], response[6]);
    key_size = response[4] < 16 ? response[4] : 16;
    if (key_size < 7) {
        fail_pairing(h, BT_SMP_KEY_SIZE);
        return BT_ERR_PAIRING;
    }

    h->random(h->random_arg, mrand, 16);
    pdu[0] = SMP_PAIRING_CONFIRM;
    bt_smp_c1(tk, mrand, request, response, 0, h->addr, rat, h->link.peer, pdu + 1);
    rc = exchange(h, pdu, 17, SMP_PAIRING_CONFIRM, 17, sconfirm);
    if (rc != 0)
        return rc;

    pdu[0] = SMP_PAIRING_RANDOM;
    memcpy(pdu + 1, mrand, 16);
    rc = exchange(h, pdu, 17, SMP_PAIRING_RANDOM, 17, srand);
    if (rc != 0)
        return rc;

    bt_smp_c1(tk, srand + 1, request, response, 0, h->addr, rat, h->link.peer, check);
    if (memcmp(check, sconfirm + 1, 16) != 0) {
        fail_pairing(h, BT_SMP_CONFIRM_FAILED);
        return BT_ERR_PAIRING;
    }

    bt_smp_s1(tk, srand + 1, mrand, stk);
    for (unsigned i = key_size; i < 16; i++)
        stk[i] = 0;

    /* Sent once only: the device gives its short-term key out a single
     * time. "Probably on" will do: the keys that follow prove it. */
    rc = bt_encrypt_sends(h, stk, 0, zero8, BT_ENC_WAIT_SHORT_TERM_KEY, 1);
    if (rc < 0)
        return rc;
    if (rc != BT_ENC_ON && rc != BT_ENC_PROBABLY_ON) {
        h->smp_own_reason = BT_SMP_UNSPECIFIED;
        bt_logf(h, "pair: the short-term key was not accepted");
        return BT_ERR_PAIRING;
    }
    out->key_size = (uint8_t)key_size;

    if (response[6] & 0x01) {
        uint64_t deadline = bt_now(h) + BT_SMP_KEYS_WAIT_MS;
        bool have_key = false, have_id = false;
        uint8_t in[BT_SMP_PDU_MAX];
        size_t len;

        while (!(have_key && have_id)) {
            uint64_t now;

            while (inbox_pop(h, in, &len)) {
                if (in[0] == SMP_PAIRING_FAILED)
                    return len >= 2 && in[1] ? in[1] : BT_SMP_UNSPECIFIED;
                if (in[0] == SMP_ENCRYPTION_INFORMATION && len == 17) {
                    memcpy(out->key, in + 1, 16);
                    have_key = true;
                } else if (in[0] == SMP_MASTER_IDENTIFICATION && len == 11) {
                    out->ediv = bt_rd16(in + 1);
                    memcpy(out->rand, in + 3, 8);
                    have_id = true;
                }
                /* identity and signing information: not asked for, ignored */
            }
            if (have_key && have_id)
                break;
            if (h->gone)
                return BT_ERR_GONE;
            if (!h->link.up)
                return BT_ERR_LINK_DOWN;
            now = bt_now(h);
            if (now >= deadline)
                break;
            bt_pump(h, (uint32_t)(deadline - now));
        }
        out->bonded = have_key && have_id;
    }
    if (out->bonded)
        bt_logf(h, "pair: bonded, key size %u, EDIV %04X", key_size, out->ediv);
    else
        bt_logf(h, "pair: paired but not bonded: no key came; the next connection pairs again");
    return BT_OK;
}

int bt_pair(bt_host *h, bt_bond *out)
{
    int rc;

    memset(out, 0, sizeof *out);
    if (!h->open)
        return BT_ERR_CLOSED;
    if (h->gone)
        return BT_ERR_GONE;
    if (!h->link.up)
        return BT_ERR_LINK_DOWN;
    if (!h->addr_known) {
        /* The confirm value is computed over our own address. */
        struct bt_cmd_reply r;
        int st = bt_hci_cmd(h, BT_OP_READ_BD_ADDR, NULL, 0, BT_CMD_WAIT_MS, BT_CMD_SENDS, &r);

        if (st == BT_ERR_GONE)
            return st;
        if (st != 0 || !r.complete || r.len < 6) {
            bt_logf(h, "pair: our own address is still unknown; cannot pair");
            return BT_ERR_TIMEOUT;
        }
        memcpy(h->addr, r.data, 6);
        h->addr_known = true;
    }
    h->smp_own_reason = 0;
    h->smp_head = 0;
    h->smp_n = 0;
    h->smp_active = true;
    rc = pair_steps(h, out);
    h->smp_active = false;
    return rc;
}
