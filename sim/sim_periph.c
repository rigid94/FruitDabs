/*
 * A generic simulated LE peripheral: advertising, a GATT server built from
 * a table the test fills in, the requests a peripheral makes on its own,
 * and a Security Manager responder for legacy Just Works with bonding.
 */
#include <stdlib.h>

#include "bt_crypto.h"
#include "sim_internal.h"

#define LOCK(p) pthread_mutex_lock(&(p)->s->mutex)
#define UNLOCK(p) pthread_mutex_unlock(&(p)->s->mutex)

#define CID_ATT 4
#define CID_SMP 6

/* ---- making one, and its switches ----------------------------------------------- */

sim_periph *sim_periph_new(sim *s, const uint8_t addr[6], uint8_t addr_type)
{
    sim_periph *p = calloc(1, sizeof *p);

    if (!p)
        abort();
    pthread_mutex_lock(&s->mutex);
    if (s->n_periph == SIM_MAX_PERIPHS)
        abort();
    p->s = s;
    p->index = s->n_periph;
    s->periph[s->n_periph++] = p;
    memcpy(p->addr, addr, 6);
    p->addr_type = addr_type;
    p->rssi = -60;
    p->adv_interval = 100;
    p->connectable = p->in_range = p->powered = p->answers = true;
    p->mtu = 23;
    p->send_mtu_request = p->send_security_request = true;
    p->mtu_request = 185;
    p->server_mtu = 185;
    p->att_timeout = 30000;
    p->insufficient_code = 0x0F;
    p->next_handle = 1;
    p->max_key_size = 16;
    p->auth_req = 0x09;
    sim_radio_changed(s);
    pthread_mutex_unlock(&s->mutex);
    return p;
}

sim *sim_periph_world(sim_periph *p) { return p->s; }
void sim_periph_set_user(sim_periph *p, void *user) { p->user = user; }
void *sim_periph_user(sim_periph *p) { return p->user; }

void sim_periph_set_adv(sim_periph *p, const uint8_t *adv, size_t adv_len, const uint8_t *scan_rsp,
                        size_t rsp_len)
{
    LOCK(p);
    p->adv_len = (uint8_t)(adv_len > 31 ? 31 : adv_len);
    if (p->adv_len)
        memcpy(p->adv, adv, p->adv_len);
    p->rsp_len = (uint8_t)(rsp_len > 31 ? 31 : rsp_len);
    if (p->rsp_len)
        memcpy(p->rsp, scan_rsp, p->rsp_len);
    UNLOCK(p);
}

size_t sim_ad_flags(uint8_t *buf, size_t at, uint8_t flags)
{
    buf[at++] = 2;
    buf[at++] = 0x01;
    buf[at++] = flags;
    return at;
}

size_t sim_ad_name(uint8_t *buf, size_t at, const char *name, bool complete)
{
    size_t n = strlen(name);

    buf[at++] = (uint8_t)(n + 1);
    buf[at++] = complete ? 0x09 : 0x08;
    memcpy(buf + at, name, n);
    return at + n;
}

size_t sim_ad_company(uint8_t *buf, size_t at, uint16_t company, const uint8_t *more, size_t n)
{
    buf[at++] = (uint8_t)(n + 3);
    buf[at++] = 0xFF;
    sim_wr16(buf + at, company);
    at += 2;
    if (n)
        memcpy(buf + at, more, n);
    return at + n;
}

size_t sim_ad_uuid128(uint8_t *buf, size_t at, const uint8_t uuid[16])
{
    buf[at++] = 17;
    buf[at++] = 0x07;
    memcpy(buf + at, uuid, 16);
    return at + 16;
}

static void supervision(sim *s, struct sim_item *it)
{
    sim_periph *p = it->a;

    if (p->connected && p->gen == it->b && (!p->in_range || !p->powered))
        sim_link_drop(s, p, 0x08); /* Connection Timeout */
}

static void reachability_changed(sim_periph *p)
{
    if (p->connected && (!p->in_range || !p->powered))
        sim_schedule(p->s, SIM_T_SUPERVISION, supervision, p, p->gen, NULL, 0);
    sim_radio_changed(p->s);
}

void sim_periph_set_rssi(sim_periph *p, int8_t dbm) { LOCK(p); p->rssi = dbm; UNLOCK(p); }

void sim_periph_set_adv_interval(sim_periph *p, uint32_t ms)
{
    LOCK(p);
    p->adv_interval = ms ? ms : 1;
    UNLOCK(p);
}

void sim_periph_set_reports_combined(sim_periph *p, bool on) { LOCK(p); p->combined = on; UNLOCK(p); }
void sim_periph_set_connectable(sim_periph *p, bool on) { LOCK(p); p->connectable = on; UNLOCK(p); }

void sim_periph_set_in_range(sim_periph *p, bool on)
{
    LOCK(p);
    p->in_range = on;
    reachability_changed(p);
    UNLOCK(p);
}

void sim_periph_set_powered(sim_periph *p, bool on)
{
    LOCK(p);
    p->powered = on;
    reachability_changed(p);
    UNLOCK(p);
}

void sim_periph_set_answers_connections(sim_periph *p, bool on) { LOCK(p); p->answers = on; UNLOCK(p); }

bool sim_periph_connected(sim_periph *p) { bool v; LOCK(p); v = p->connected; UNLOCK(p); return v; }
bool sim_periph_encrypted(sim_periph *p) { bool v; LOCK(p); v = p->encrypted; UNLOCK(p); return v; }
uint16_t sim_periph_mtu(sim_periph *p) { uint16_t v; LOCK(p); v = p->mtu; UNLOCK(p); return v; }
uint16_t sim_periph_handle(sim_periph *p) { uint16_t v; LOCK(p); v = p->handle; UNLOCK(p); return v; }

void sim_periph_disconnect(sim_periph *p, uint8_t reason)
{
    LOCK(p);
    sim_link_drop(p->s, p, reason);
    UNLOCK(p);
}

void sim_periph_set_link_hook(sim_periph *p, sim_link_hook fn, void *ctx)
{
    LOCK(p);
    p->hook = fn;
    p->hook_ctx = ctx;
    UNLOCK(p);
}

void sim_periph_set_mtu_request(sim_periph *p, bool send, uint16_t mtu)
{
    LOCK(p);
    p->send_mtu_request = send;
    p->mtu_request = mtu;
    UNLOCK(p);
}

void sim_periph_set_security_request(sim_periph *p, bool send) { LOCK(p); p->send_security_request = send; UNLOCK(p); }
void sim_periph_set_att_timeout(sim_periph *p, uint32_t ms) { LOCK(p); p->att_timeout = ms; UNLOCK(p); }
void sim_periph_set_server_mtu(sim_periph *p, uint16_t mtu) { LOCK(p); p->server_mtu = mtu; UNLOCK(p); }
void sim_periph_set_mute(sim_periph *p, bool on) { LOCK(p); p->mute = on; UNLOCK(p); }
void sim_periph_set_insufficient_code(sim_periph *p, uint8_t code) { LOCK(p); p->insufficient_code = code; UNLOCK(p); }
void sim_periph_set_entries_per_response(sim_periph *p, unsigned n) { LOCK(p); p->per_response = n; UNLOCK(p); }

int sim_periph_send_l2cap(sim_periph *p, uint16_t cid, const uint8_t *pdu, size_t len)
{
    int rc;

    LOCK(p);
    rc = p->connected ? sim_link_send(p->s, p, cid, pdu, len) : -1;
    UNLOCK(p);
    return rc;
}

int sim_periph_send_att(sim_periph *p, const uint8_t *pdu, size_t len)
{
    return sim_periph_send_l2cap(p, CID_ATT, pdu, len);
}

/* ---- the attribute table ------------------------------------------------------------ */

static struct sim_attr *attr_new(sim_periph *p, uint8_t kind, const uint8_t *type, size_t type_len)
{
    struct sim_attr *a;

    if (p->n_attr == SIM_MAX_ATTRS || (type_len != 2 && type_len != 16))
        abort();
    a = &p->attr[p->n_attr++];
    memset(a, 0, sizeof *a);
    a->handle = p->next_handle++;
    a->kind = kind;
    a->type_len = (uint8_t)type_len;
    memcpy(a->type, type, type_len);
    return a;
}

static struct sim_attr *attr_at(sim_periph *p, uint16_t handle)
{
    for (int i = 0; i < p->n_attr; i++)
        if (p->attr[i].handle == handle)
            return &p->attr[i];
    return NULL;
}

static const uint8_t type_service[2] = {0x00, 0x28};
static const uint8_t type_decl[2] = {0x03, 0x28};
static const uint8_t type_cccd[2] = {0x02, 0x29};

uint16_t sim_gatt_service(sim_periph *p, const uint8_t *uuid, size_t uuid_len)
{
    struct sim_attr *a;
    uint16_t handle;

    LOCK(p);
    a = attr_new(p, ATTR_SERVICE, type_service, 2);
    a->len = (uint8_t)uuid_len;
    memcpy(a->value, uuid, uuid_len);
    a->group_end = a->handle;
    handle = a->handle;
    UNLOCK(p);
    return handle;
}

/* Every attribute added belongs to the last service declared. */
static void grow_service(sim_periph *p, uint16_t handle)
{
    for (int i = p->n_attr - 1; i >= 0; i--) {
        if (p->attr[i].kind == ATTR_SERVICE) {
            p->attr[i].group_end = handle;
            return;
        }
    }
}

uint16_t sim_gatt_char(sim_periph *p, const uint8_t *uuid, size_t uuid_len, uint8_t props,
                       unsigned security, sim_read_fn read, sim_write_fn write, void *ctx)
{
    struct sim_attr *d, *v;
    uint16_t handle;

    LOCK(p);
    d = attr_new(p, ATTR_DECL, type_decl, 2);
    d->value[0] = props;
    sim_wr16(d->value + 1, (uint16_t)(d->handle + 1));
    memcpy(d->value + 3, uuid, uuid_len);
    d->len = (uint8_t)(3 + uuid_len);
    v = attr_new(p, ATTR_VALUE, uuid, uuid_len);
    v->props = props;
    v->security = security;
    v->read = read;
    v->write = write;
    v->ctx = ctx;
    grow_service(p, v->handle);
    handle = v->handle;
    UNLOCK(p);
    return handle;
}

uint16_t sim_gatt_cccd(sim_periph *p, unsigned security)
{
    struct sim_attr *a;
    uint16_t handle;

    LOCK(p);
    a = attr_new(p, ATTR_CCCD, type_cccd, 2);
    a->security = security;
    a->len = 2;
    grow_service(p, a->handle);
    handle = a->handle;
    UNLOCK(p);
    return handle;
}

uint16_t sim_gatt_descriptor(sim_periph *p, uint16_t uuid16, const uint8_t *value, size_t len)
{
    uint8_t type[2];
    struct sim_attr *a;
    uint16_t handle;

    LOCK(p);
    sim_wr16(type, uuid16);
    a = attr_new(p, ATTR_DESC, type, 2);
    a->len = (uint8_t)(len > SIM_ATTR_VALUE ? SIM_ATTR_VALUE : len);
    if (a->len)
        memcpy(a->value, value, a->len);
    grow_service(p, a->handle);
    handle = a->handle;
    UNLOCK(p);
    return handle;
}

void sim_gatt_skip_handles(sim_periph *p, unsigned n)
{
    LOCK(p);
    p->next_handle = (uint16_t)(p->next_handle + n);
    UNLOCK(p);
}

int sim_gatt_set_value(sim_periph *p, uint16_t handle, const uint8_t *data, size_t len)
{
    struct sim_attr *a;
    int rc = -1;

    LOCK(p);
    a = attr_at(p, handle);
    if (a && len <= SIM_ATTR_VALUE) {
        a->len = (uint8_t)len;
        if (len)
            memcpy(a->value, data, len);
        rc = 0;
    }
    UNLOCK(p);
    return rc;
}

int sim_gatt_get_value(sim_periph *p, uint16_t handle, uint8_t *out, size_t cap)
{
    struct sim_attr *a;
    int n = -1;

    LOCK(p);
    a = attr_at(p, handle);
    if (a) {
        n = a->len < cap ? a->len : (int)cap;
        memcpy(out, a->value, (size_t)n);
    }
    UNLOCK(p);
    return n;
}

uint16_t sim_gatt_cccd_state(sim_periph *p, uint16_t cccd_handle)
{
    struct sim_attr *a;
    uint16_t v = 0;

    LOCK(p);
    a = attr_at(p, cccd_handle);
    if (a && a->kind == ATTR_CCCD)
        v = sim_rd16(a->value);
    UNLOCK(p);
    return v;
}

static struct sim_attr *cccd_of(sim_periph *p, uint16_t value_handle)
{
    for (int i = 0; i < p->n_attr; i++) {
        if (p->attr[i].handle != value_handle)
            continue;
        for (int k = i + 1; k < p->n_attr; k++) {
            if (p->attr[k].kind == ATTR_CCCD)
                return &p->attr[k];
            if (p->attr[k].kind == ATTR_DECL || p->attr[k].kind == ATTR_SERVICE)
                break;
        }
    }
    return NULL;
}

static int push_value(sim_periph *p, uint8_t opcode, uint16_t bit, uint16_t value_handle,
                      const uint8_t *data, size_t len)
{
    uint8_t pdu[3 + 600];
    struct sim_attr *c;
    int rc = -1;

    LOCK(p);
    c = cccd_of(p, value_handle);
    if (p->connected && c && (sim_rd16(c->value) & bit)) {
        if (len > (size_t)p->mtu - 3)
            len = (size_t)p->mtu - 3;
        pdu[0] = opcode;
        sim_wr16(pdu + 1, value_handle);
        memcpy(pdu + 3, data, len);
        rc = sim_link_send(p->s, p, CID_ATT, pdu, 3 + len);
        if (rc == 0 && opcode == 0x1B)
            p->st.notifications++;
        else if (rc == 0)
            p->st.indications++;
    }
    UNLOCK(p);
    return rc;
}

int sim_gatt_notify(sim_periph *p, uint16_t value_handle, const uint8_t *data, size_t len)
{
    return push_value(p, 0x1B, 0x0001, value_handle, data, len);
}

int sim_gatt_indicate(sim_periph *p, uint16_t value_handle, const uint8_t *data, size_t len)
{
    return push_value(p, 0x1D, 0x0002, value_handle, data, len);
}

/* ---- the ATT server ----------------------------------------------------------------- */

static void att_send(sim_periph *p, const uint8_t *pdu, size_t len)
{
    sim_link_send(p->s, p, CID_ATT, pdu, len);
}

static void att_error(sim_periph *p, uint8_t opcode, uint16_t handle, uint8_t code)
{
    uint8_t e[5] = {0x01, opcode, 0, 0, code};

    sim_wr16(e + 2, handle);
    att_send(p, e, 5);
}

/* Length read, or a negative ATT error code. */
static int attr_read(sim_periph *p, struct sim_attr *a, uint8_t *out, size_t cap)
{
    size_t n;

    if (a->kind == ATTR_VALUE && !(a->props & 0x02))
        return -0x02; /* Read Not Permitted */
    if ((a->security & SIM_SEC_READ) && !p->encrypted) {
        p->st.insufficient++;
        return -(int)p->insufficient_code;
    }
    if (a->read)
        return a->read(a->ctx, p, a->handle, out, cap);
    n = a->len < cap ? a->len : cap;
    memcpy(out, a->value, n);
    return (int)n;
}

/* 0, or an ATT error code. */
static int attr_write(sim_periph *p, struct sim_attr *a, const uint8_t *data, size_t len,
                      bool with_response)
{
    if (a->kind == ATTR_SERVICE || a->kind == ATTR_DECL)
        return 0x03; /* Write Not Permitted */
    if (a->kind == ATTR_VALUE && !(a->props & (with_response ? 0x08 : 0x04)))
        return 0x03;
    if ((a->security & SIM_SEC_WRITE) && !p->encrypted) {
        if (with_response)
            p->st.insufficient++;
        return p->insufficient_code;
    }
    if (a->kind == ATTR_CCCD) {
        if (len != 2)
            return 0x0D;
        memcpy(a->value, data, 2);
        return 0;
    }
    if (a->write)
        return a->write(a->ctx, p, a->handle, data, len, with_response);
    if (len > SIM_ATTR_VALUE)
        return 0x0D; /* Invalid Attribute Value Length */
    a->len = (uint8_t)len;
    memcpy(a->value, data, len);
    return 0;
}

static bool type_matches(const struct sim_attr *a, const uint8_t *type, size_t len)
{
    return a->type_len == len && memcmp(a->type, type, len) == 0;
}

static size_t entry_cap(const sim_periph *p, size_t by_size)
{
    if (by_size < 1)
        by_size = 1;
    return p->per_response && p->per_response < by_size ? p->per_response : by_size;
}

static void att_find_information(sim_periph *p, uint16_t first, uint16_t last)
{
    uint8_t rsp[600] = {0x05, 0};
    size_t at = 2, each = 0, n = 0;

    for (int i = 0; i < p->n_attr; i++) {
        const struct sim_attr *a = &p->attr[i];

        if (a->handle < first || a->handle > last)
            continue;
        if (!each) {
            each = 2u + a->type_len;
            rsp[1] = a->type_len == 2 ? 1 : 2;
        } else if (each != 2u + a->type_len) {
            break;
        }
        if (n >= entry_cap(p, (p->mtu - 2u) / each))
            break;
        sim_wr16(rsp + at, a->handle);
        memcpy(rsp + at + 2, a->type, a->type_len);
        at += each;
        n++;
    }
    if (n)
        att_send(p, rsp, at);
    else
        att_error(p, 0x04, first, 0x0A);
}

static void att_find_by_type_value(sim_periph *p, const uint8_t *d, size_t len)
{
    uint16_t first = sim_rd16(d + 1), last = sim_rd16(d + 3);
    uint8_t rsp[600] = {0x07};
    size_t at = 1, n = 0;

    for (int i = 0; i < p->n_attr; i++) {
        const struct sim_attr *a = &p->attr[i];

        if (a->handle < first || a->handle > last || !type_matches(a, d + 5, 2))
            continue;
        if (a->len != len - 7 || memcmp(a->value, d + 7, a->len) != 0)
            continue;
        if (n >= entry_cap(p, (p->mtu - 1u) / 4))
            break;
        sim_wr16(rsp + at, a->handle);
        sim_wr16(rsp + at + 2, a->kind == ATTR_SERVICE ? a->group_end : a->handle);
        at += 4;
        n++;
    }
    if (n)
        att_send(p, rsp, at);
    else
        att_error(p, 0x06, first, 0x0A);
}

static void att_read_by_type(sim_periph *p, const uint8_t *d, size_t len, bool group)
{
    uint16_t first = sim_rd16(d + 1), last = sim_rd16(d + 3);
    uint8_t opcode = group ? 0x10 : 0x08;
    size_t head = group ? 4 : 2;
    uint8_t rsp[600];
    size_t at = 2, each = 0, n = 0;

    rsp[0] = (uint8_t)(opcode + 1);
    for (int i = 0; i < p->n_attr; i++) {
        struct sim_attr *a = &p->attr[i];
        uint8_t value[600];
        size_t room = p->mtu - 2u - head;
        int got;

        if (a->handle < first || a->handle > last || !type_matches(a, d + 5, len - 5))
            continue;
        if (group && a->kind != ATTR_SERVICE)
            continue;
        got = attr_read(p, a, value, sizeof value);
        if (got < 0) {
            if (n == 0) {
                att_error(p, opcode, a->handle, (uint8_t)-got);
                return;
            }
            break;
        }
        if ((size_t)got > room)
            got = (int)room;
        if (!each)
            each = head + (size_t)got;
        else if (each != head + (size_t)got)
            break;
        if (n >= entry_cap(p, (p->mtu - 2u) / each))
            break;
        sim_wr16(rsp + at, a->handle);
        if (group)
            sim_wr16(rsp + at + 2, a->group_end);
        memcpy(rsp + at + head, value, (size_t)got);
        at += each;
        n++;
    }
    if (n) {
        rsp[1] = (uint8_t)each;
        att_send(p, rsp, at);
    } else {
        att_error(p, opcode, first, 0x0A);
    }
}

static void note_answer(sim_periph *p, const uint8_t *d, size_t len)
{
    if (p->n_answer == 8) {
        memmove(&p->answer[0], &p->answer[1], 7 * sizeof p->answer[0]);
        p->n_answer--;
    }
    p->answer[p->n_answer].len = (uint8_t)(len > 8 ? 8 : len);
    memcpy(p->answer[p->n_answer].data, d, p->answer[p->n_answer].len);
    p->n_answer++;
}

static uint16_t clamp_mtu(unsigned a, unsigned b)
{
    unsigned m = a < b ? a : b;

    return (uint16_t)(m < 23 ? 23 : m > 517 ? 517 : m);
}

static void att_handle(sim_periph *p, const uint8_t *d, size_t len)
{
    uint8_t op = d[0];
    uint16_t handle = len >= 3 ? sim_rd16(d + 1) : 0;
    struct sim_attr *a;
    uint8_t value[600];
    int got;

    p->att_ops[op]++;

    /* what the host says to the peripheral's own PDUs */
    if (op == 0x01 || op == 0x03 || op == 0x1E) {
        note_answer(p, d, len);
        if (op == 0x1E)
            p->st.confirmations++;
        if (op == 0x03 && len >= 3) {
            p->mtu_request_open = false;
            p->mtu = clamp_mtu(handle, p->mtu_request);
        }
        if (op == 0x01 && len >= 2 && d[1] == 0x02)
            p->mtu_request_open = false; /* an answer all the same */
        return;
    }

    p->st.att_requests++;
    if (p->mute)
        return;
    switch (op) {
    case 0x02: { /* Exchange MTU Request */
        uint8_t rsp[3] = {0x03, 0, 0};

        if (len < 3)
            break;
        sim_wr16(rsp + 1, p->server_mtu);
        att_send(p, rsp, 3);
        p->mtu = clamp_mtu(handle, p->server_mtu);
        return;
    }
    case 0x04: /* Find Information */
        if (len != 5 || handle == 0 || handle > sim_rd16(d + 3)) {
            att_error(p, op, handle, 0x01);
            return;
        }
        att_find_information(p, handle, sim_rd16(d + 3));
        return;
    case 0x06: /* Find By Type Value */
        if (len < 7 || handle == 0 || handle > sim_rd16(d + 3)) {
            att_error(p, op, handle, 0x01);
            return;
        }
        att_find_by_type_value(p, d, len);
        return;
    case 0x08: /* Read By Type */
    case 0x10: /* Read By Group Type */
        if ((len != 7 && len != 21) || handle == 0 || handle > sim_rd16(d + 3)) {
            att_error(p, op, handle, 0x01);
            return;
        }
        if (op == 0x10 && !(len == 7 && sim_rd16(d + 5) == 0x2800)) {
            att_error(p, op, handle, 0x10); /* Unsupported Group Type */
            return;
        }
        att_read_by_type(p, d, len, op == 0x10);
        return;
    case 0x0A: /* Read */
    case 0x0C: { /* Read Blob */
        size_t offset = op == 0x0C && len >= 5 ? sim_rd16(d + 3) : 0;
        size_t n;

        a = len >= 3 ? attr_at(p, handle) : NULL;
        if (!a) {
            att_error(p, op, handle, 0x01);
            return;
        }
        got = attr_read(p, a, value + 1, sizeof value - 1);
        if (got < 0) {
            att_error(p, op, handle, (uint8_t)-got);
            return;
        }
        if (offset > (size_t)got) {
            att_error(p, op, handle, 0x07); /* Invalid Offset */
            return;
        }
        n = (size_t)got - offset;
        if (n > p->mtu - 1u)
            n = p->mtu - 1u;
        memmove(value + 1, value + 1 + offset, n);
        value[0] = (uint8_t)(op + 1);
        p->st.reads++;
        att_send(p, value, 1 + n);
        return;
    }
    case 0x12: /* Write Request */
        a = len >= 3 ? attr_at(p, handle) : NULL;
        if (!a) {
            att_error(p, op, handle, 0x01);
            return;
        }
        got = attr_write(p, a, d + 3, len - 3, true);
        if (got) {
            att_error(p, op, handle, (uint8_t)got);
            return;
        }
        p->st.writes++;
        value[0] = 0x13;
        att_send(p, value, 1);
        return;
    case 0x52: /* Write Command: never answered, whatever happens */
        a = len >= 3 ? attr_at(p, handle) : NULL;
        if (a && attr_write(p, a, d + 3, len - 3, false) == 0)
            p->st.write_commands++;
        else
            p->st.commands_dropped++;
        return;
    default:
        break;
    }
    if (!(op & 0x40))
        att_error(p, op, handle, 0x06); /* Request Not Supported */
}

/* ---- the Security Manager responder --------------------------------------------------- */

static void smp_send(sim_periph *p, const uint8_t *pdu, size_t len)
{
    sim_link_send(p->s, p, CID_SMP, pdu, len);
}

static void smp_fail(sim_periph *p, uint8_t reason)
{
    uint8_t pdu[2] = {0x05, reason};

    p->smp_state = SMP_IDLE;
    p->stk_ready = false;
    smp_send(p, pdu, 2);
}

static void device_random(sim_periph *p, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++)
        out[i] = (uint8_t)(sim_device_random(p->s) >> 11);
}

static void confirm_value(sim_periph *p, const uint8_t r[16], uint8_t out[16])
{
    static const uint8_t tk[16] = {0};

    /* the central (initiator) uses its public address */
    bt_smp_c1(tk, r, p->preq, p->pres, 0, p->s->addr, p->addr_type & 1, p->addr, out);
}

static void smp_handle(sim_periph *p, const uint8_t *d, size_t len)
{
    static const uint8_t tk[16] = {0};
    uint8_t pdu[17], check[16];

    switch (d[0]) {
    case 0x01: /* Pairing Request */
        if (len != 7)
            return;
        p->st.pairing_requests++;
        memcpy(p->st.last_request, d, 7);
        if (!p->pairable) {
            smp_fail(p, 0x05); /* Pairing Not Supported: not in pairing mode */
            return;
        }
        if (p->strict && p->smp_state != SMP_IDLE) {
            smp_fail(p, 0x08);
            return;
        }
        if (p->smp_state != SMP_IDLE)
            p->st.smp_repeats++;
        memcpy(p->preq, d, 7);
        p->pres[0] = 0x02;
        p->pres[1] = 0x03; /* NoInputNoOutput */
        p->pres[2] = 0x00;
        p->pres[3] = p->auth_req;
        p->pres[4] = p->max_key_size;
        p->pres[5] = 0x00;
        p->pres[6] = p->key_mode == SIM_KEYS_NOT_OFFERED ? 0x00 : (uint8_t)(d[6] & 0x01);
        p->key_size = d[4] < p->max_key_size ? d[4] : p->max_key_size;
        p->stk_ready = false;
        p->smp_state = SMP_WAIT_CONFIRM;
        smp_send(p, p->pres, 7);
        return;
    case 0x03: /* Pairing Confirm */
        if (len != 17)
            return;
        if (p->smp_state == SMP_WAIT_RANDOM && memcmp(p->mconfirm, d + 1, 16) == 0) {
            if (p->strict) {
                smp_fail(p, 0x08);
                return;
            }
            p->st.smp_repeats++; /* the same again: answer the same again */
        } else if (p->smp_state == SMP_WAIT_CONFIRM) {
            memcpy(p->mconfirm, d + 1, 16);
            device_random(p, p->srand, 16);
            confirm_value(p, p->srand, p->sconfirm);
            if (p->wrong_confirm)
                p->sconfirm[5] ^= 0x40;
            p->smp_state = SMP_WAIT_RANDOM;
        } else {
            return;
        }
        pdu[0] = 0x03;
        memcpy(pdu + 1, p->sconfirm, 16);
        smp_send(p, pdu, 17);
        return;
    case 0x04: /* Pairing Random */
        if (len != 17)
            return;
        if (p->smp_state == SMP_WAIT_ENCRYPTION && memcmp(p->mrand, d + 1, 16) == 0) {
            if (p->strict) {
                smp_fail(p, 0x08);
                return;
            }
            p->st.smp_repeats++;
        } else if (p->smp_state == SMP_WAIT_RANDOM) {
            confirm_value(p, d + 1, check);
            if (memcmp(check, p->mconfirm, 16) != 0) {
                p->st.confirm_failures++;
                smp_fail(p, 0x04); /* Confirm Value Failed */
                return;
            }
            memcpy(p->mrand, d + 1, 16);
            bt_smp_s1(tk, p->srand, p->mrand, p->stk);
            for (unsigned i = p->key_size; i < 16; i++)
                p->stk[i] = 0;
            p->stk_ready = true;
            p->smp_state = SMP_WAIT_ENCRYPTION;
        } else {
            return;
        }
        pdu[0] = 0x04;
        memcpy(pdu + 1, p->srand, 16);
        smp_send(p, pdu, 17);
        return;
    case 0x05: /* Pairing Failed, from the host */
        p->st.pairing_failed_received++;
        p->st.pairing_failed_reason = len >= 2 ? d[1] : 0;
        p->smp_state = SMP_IDLE;
        p->stk_ready = false;
        return;
    default:
        return;
    }
}

bool simp_find_key(sim_periph *p, uint16_t ediv, const uint8_t rand[8], uint8_t key[16],
                   bool *short_term)
{
    static const uint8_t zero[8] = {0};

    if (ediv == 0 && memcmp(rand, zero, 8) == 0 && p->stk_ready &&
        p->smp_state == SMP_WAIT_ENCRYPTION) {
        memcpy(key, p->stk, 16);
        *short_term = true;
        return true;
    }
    for (int i = 0; i < SIM_MAX_BONDS; i++) {
        if (p->bond[i].used && p->bond[i].ediv == ediv && memcmp(p->bond[i].rand, rand, 8) == 0) {
            memcpy(key, p->bond[i].key, 16);
            *short_term = false;
            return true;
        }
    }
    return false;
}

static void bond_store(sim_periph *p, const uint8_t key[16], uint16_t ediv, const uint8_t rand[8])
{
    int at = p->bond_next;

    p->bond_next = (p->bond_next + 1) % SIM_MAX_BONDS;
    p->bond[at].used = true;
    memcpy(p->bond[at].key, key, 16);
    p->bond[at].ediv = ediv;
    memcpy(p->bond[at].rand, rand, 8);
}

void simp_on_encrypted(sim_periph *p, bool short_term)
{
    p->encrypted = true;
    if (p->hook)
        p->hook(p->hook_ctx, p, SIM_LINK_ENCRYPTED);
    if (!short_term || p->smp_state != SMP_WAIT_ENCRYPTION)
        return;
    /* the pairing is through; hand over a fresh long-term key */
    p->smp_state = SMP_IDLE;
    p->stk_ready = false;
    p->st.pairings_completed++;
    if (p->key_mode == SIM_KEYS_SENT && (p->pres[6] & 0x01)) {
        uint8_t info[17] = {0x06}, id[11] = {0x07};

        device_random(p, info + 1, 16);
        for (unsigned i = p->key_size; i < 16; i++)
            info[1 + i] = 0;
        device_random(p, id + 1, 10);
        bond_store(p, info + 1, sim_rd16(id + 1), id + 3);
        smp_send(p, info, 17);
        smp_send(p, id, 11);
    }
}

void sim_periph_set_pairable(sim_periph *p, bool on) { LOCK(p); p->pairable = on; UNLOCK(p); }
void sim_periph_set_key_mode(sim_periph *p, sim_key_mode mode) { LOCK(p); p->key_mode = mode; UNLOCK(p); }
void sim_periph_set_max_key_size(sim_periph *p, uint8_t size) { LOCK(p); p->max_key_size = size; UNLOCK(p); }
void sim_periph_set_auth_req(sim_periph *p, uint8_t auth_req) { LOCK(p); p->auth_req = auth_req; UNLOCK(p); }
void sim_periph_set_strict_repeats(sim_periph *p, bool on) { LOCK(p); p->strict = on; UNLOCK(p); }
void sim_periph_set_wrong_confirm(sim_periph *p, bool on) { LOCK(p); p->wrong_confirm = on; UNLOCK(p); }

int sim_periph_bond_count(sim_periph *p)
{
    int n = 0;

    LOCK(p);
    for (int i = 0; i < SIM_MAX_BONDS; i++)
        n += p->bond[i].used;
    UNLOCK(p);
    return n;
}

/* index 0 is the newest bond */
bool sim_periph_bond(sim_periph *p, int index, uint8_t key[16], uint16_t *ediv, uint8_t rand[8])
{
    bool found = false;

    LOCK(p);
    for (int k = 1; k <= SIM_MAX_BONDS && !found; k++) {
        int at = (p->bond_next - k + 2 * SIM_MAX_BONDS) % SIM_MAX_BONDS;

        if (!p->bond[at].used)
            continue;
        if (index-- == 0) {
            memcpy(key, p->bond[at].key, 16);
            *ediv = p->bond[at].ediv;
            memcpy(rand, p->bond[at].rand, 8);
            found = true;
        }
    }
    UNLOCK(p);
    return found;
}

void sim_periph_add_bond(sim_periph *p, const uint8_t key[16], uint16_t ediv, const uint8_t rand[8])
{
    LOCK(p);
    bond_store(p, key, ediv, rand);
    UNLOCK(p);
}

void sim_periph_forget_bonds(sim_periph *p)
{
    LOCK(p);
    memset(p->bond, 0, sizeof p->bond);
    p->bond_next = 0;
    UNLOCK(p);
}

/* ---- the link, seen from the peripheral -------------------------------------------------- */

static void own_request_timeout(sim *s, struct sim_item *it)
{
    sim_periph *p = it->a;

    if (!p->connected || p->gen != it->b || !p->mtu_request_open)
        return;
    /* the ATT transaction timer ran out: a peripheral gives up on the link */
    p->st.att_timeouts++;
    sim_link_drop(s, p, 0x13);
}

static void own_mtu_request(sim *s, struct sim_item *it)
{
    sim_periph *p = it->a;
    uint8_t req[3] = {0x02, 0, 0};

    if (!p->connected || p->gen != it->b)
        return;
    sim_wr16(req + 1, p->mtu_request);
    p->mtu_request_open = true;
    p->st.mtu_requests_sent++;
    att_send(p, req, 3);
    sim_schedule(s, p->att_timeout, own_request_timeout, p, p->gen, NULL, 0);
}

static void own_security_request(sim *s, struct sim_item *it)
{
    sim_periph *p = it->a;
    uint8_t req[2] = {0x0B, 0};

    (void)s;
    if (!p->connected || p->gen != it->b)
        return;
    req[1] = p->auth_req;
    p->st.security_requests_sent++;
    smp_send(p, req, 2);
}

static void timing_deadline(sim *s, struct sim_item *it)
{
    sim_periph *p = it->a;

    if (!p->connected || p->gen != it->b)
        return;
    if (p->interval < p->timing[0] || p->interval > p->timing[1] || p->latency != p->timing[2])
        sim_link_drop(s, p, 0x3B); /* Unacceptable Connection Parameters */
}

static void own_timing_request(sim *s, struct sim_item *it)
{
    sim_periph *p = it->a;
    uint8_t req[12] = {0x12, 0x07, 8, 0};

    if (!p->connected || p->gen != it->b)
        return;
    for (int i = 0; i < 4; i++)
        sim_wr16(req + 4 + 2 * i, p->timing[i]);
    sim_link_send(s, p, 5, req, sizeof req);
    sim_schedule(s, 30000, timing_deadline, p, p->gen, NULL, 0);
}

void sim_periph_set_timing_request(sim_periph *p, uint32_t ms, uint16_t min, uint16_t max, uint16_t latency, uint16_t timeout)
{
    LOCK(p);
    p->timing_ms = ms;
    p->timing[0] = min;
    p->timing[1] = max;
    p->timing[2] = latency;
    p->timing[3] = timeout;
    UNLOCK(p);
}

int sim_periph_timing_answer(sim_periph *p) { int v; LOCK(p); v = p->timing_answer; UNLOCK(p); return v; }
uint16_t sim_periph_interval(sim_periph *p) { uint16_t v; LOCK(p); v = p->interval; UNLOCK(p); return v; }

void simp_on_connect(sim_periph *p, uint16_t handle, uint32_t gen)
{
    p->timing_answer = -1;
    p->interval = 0;
    p->latency = 0;
    if (p->timing_ms)
        sim_schedule(p->s, p->timing_ms, own_timing_request, p, gen, NULL, 0);
    p->connected = true;
    p->encrypted = false;
    p->handle = handle;
    p->gen = gen;
    p->mtu = 23;
    p->mtu_request_open = false;
    p->smp_state = SMP_IDLE;
    p->stk_ready = false;
    for (int i = 0; i < p->n_attr; i++)
        if (p->attr[i].kind == ATTR_CCCD)
            memset(p->attr[i].value, 0, 2);
    p->st.connections++;
    if (p->hook)
        p->hook(p->hook_ctx, p, SIM_LINK_UP);
    /* Sent before the controller reports the link to the host, so that
     * the host sees data on a link it has not heard of yet. */
    if (p->send_mtu_request)
        sim_schedule(p->s, SIM_T_FIRST_REQUEST, own_mtu_request, p, gen, NULL, 0);
    if (p->send_security_request)
        sim_schedule(p->s, SIM_T_FIRST_REQUEST + 2, own_security_request, p, gen, NULL, 0);
}

void simp_on_disconnect(sim_periph *p)
{
    if (!p->connected)
        return;
    p->connected = false;
    p->encrypted = false;
    p->smp_state = SMP_IDLE;
    p->stk_ready = false;
    p->mtu_request_open = false;
    p->st.disconnections++;
    if (p->hook)
        p->hook(p->hook_ctx, p, SIM_LINK_DOWN);
}

void simp_on_pdu(sim_periph *p, uint16_t cid, const uint8_t *data, size_t len)
{
    if (len < 1 || !p->connected)
        return;
    if (cid == CID_ATT)
        att_handle(p, data, len);
    else if (cid == CID_SMP)
        smp_handle(p, data, len);
    else if (cid == 5 && len == 6 && data[0] == 0x13 && data[1] == 0x07)
        p->timing_answer = sim_rd16(data + 4);
}

/* ---- what happened ------------------------------------------------------------------------- */

const sim_periph_stats *sim_periph_get_stats(sim_periph *p)
{
    return &p->st;
}

uint32_t sim_periph_att_count(sim_periph *p, uint8_t opcode)
{
    uint32_t n;

    LOCK(p);
    n = p->att_ops[opcode];
    UNLOCK(p);
    return n;
}

int sim_periph_host_answers(sim_periph *p)
{
    int n;

    LOCK(p);
    n = p->n_answer;
    UNLOCK(p);
    return n;
}

size_t sim_periph_host_answer(sim_periph *p, int index, uint8_t *pdu, size_t cap)
{
    size_t n = 0;

    LOCK(p);
    if (index >= 0 && index < p->n_answer) {
        n = p->answer[index].len < cap ? p->answer[index].len : cap;
        memcpy(pdu, p->answer[index].data, n);
    }
    UNLOCK(p);
    return n;
}

void sim_periph_clear_host_answers(sim_periph *p)
{
    LOCK(p);
    p->n_answer = 0;
    UNLOCK(p);
}
