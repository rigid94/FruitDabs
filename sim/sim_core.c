/*
 * The simulated world: virtual clock and scheduler, the transport the
 * stack talks to, the controller, and the faults.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "sim_internal.h"

#define LOCK(s) pthread_mutex_lock(&(s)->mutex)
#define UNLOCK(s) pthread_mutex_unlock(&(s)->mutex)

/* ---- random numbers: one stream for faults, one for the devices ------------- */

static uint32_t xorshift(uint32_t *x)
{
    *x ^= *x << 13;
    *x ^= *x >> 17;
    *x ^= *x << 5;
    return *x;
}

uint32_t sim_device_random(sim *s)
{
    return xorshift(&s->rng_device);
}

/* ---- trace ------------------------------------------------------------------------ */

static void trace(sim *s, const char *what, const uint8_t *bytes, size_t len, const char *fate)
{
    char line[40 + 3 * 80 + 40];
    size_t shown = len > 80 ? 80 : len;
    int at;

    if (!s->trace)
        return;
    at = snprintf(line, sizeof line, "%8llu %-4s", (unsigned long long)s->now, what);
    for (size_t i = 0; i < shown; i++)
        at += snprintf(line + at, sizeof line - (size_t)at, " %02X", bytes[i]);
    snprintf(line + at, sizeof line - (size_t)at, "%s%s%s", shown < len ? " ..." : "",
             fate ? "  " : "", fate ? fate : "");
    s->trace(s->trace_arg, line);
}

void sim_set_trace(sim *s, sim_trace_fn fn, void *arg)
{
    LOCK(s);
    s->trace = fn;
    s->trace_arg = arg;
    UNLOCK(s);
}

/* ---- scheduler ---------------------------------------------------------------- */

static struct sim_item *item_add(sim *s, uint32_t delay, int kind, const uint8_t *data, size_t len)
{
    struct sim_item *it = calloc(1, sizeof *it + len);
    struct sim_item **at = &s->queue;

    if (!it)
        abort();
    it->at = s->now + delay;
    it->seq = s->seq++;
    it->kind = kind;
    it->len = (uint16_t)len;
    if (len)
        memcpy(it->data, data, len);
    while (*at && (*at)->at <= it->at)
        at = &(*at)->next;
    it->next = *at;
    *at = it;
    return it;
}

void sim_schedule(sim *s, uint32_t delay, sim_call_fn fn, void *a, uint32_t b, const uint8_t *data,
                  size_t len)
{
    struct sim_item *it = item_add(s, delay, ITEM_CALL, data, len);

    it->fn = fn;
    it->a = a;
    it->b = b;
}

static bool listening(const sim *s)
{
    return s->tp_open && !s->taken_away && s->now >= s->rx_stall_until;
}

/* Give one transfer to the stack, cutting its tail off if told to. */
static void hand_over(sim *s, int kind, const uint8_t *data, size_t len)
{
    int *cut = kind == ITEM_EVENT ? &s->truncate_event : &s->truncate_acl;

    if (*cut == 0 && len > 1)
        len -= len > 3 ? 2 : 1;
    if (*cut >= 0)
        (*cut)--;
    s->rx(s->rx_arg, kind == ITEM_EVENT ? BT_RX_EVENTS : BT_RX_ACL, data, len);
}

static void ready_clear(sim *s)
{
    while (s->ready_head) {
        struct sim_item *it = s->ready_head;
        s->ready_head = it->next;
        free(it);
    }
    s->ready_tail = NULL;
    s->ready_events = s->ready_acl = 0;
}

static int ready_flush(sim *s)
{
    int delivered = 0;

    while (s->ready_head) {
        struct sim_item *it = s->ready_head;

        s->ready_head = it->next;
        if (listening(s)) {
            hand_over(s, it->kind, it->data, it->len);
            delivered++;
        }
        free(it);
    }
    s->ready_tail = NULL;
    s->ready_events = s->ready_acl = 0;
    return delivered;
}

static void check_limit(sim *s)
{
    if (s->time_limit && s->now > s->time_limit) {
        fprintf(stderr, "sim: virtual time limit of %llu ms exceeded: the test hangs\n",
                (unsigned long long)s->time_limit);
        fflush(NULL);
        _Exit(3);
    }
}

/* Run the world up to `until`. With to_host, stop at the first instant at
 * which something was handed to the stack; otherwise park what is due in
 * the receive slots. Returns the number of transfers handed over. */
static int run(sim *s, uint64_t until, bool to_host)
{
    int delivered = 0;
    struct sim_item *it;

    while ((it = s->queue) != NULL && it->at <= until) {
        s->queue = it->next;
        if (it->at > s->now) {
            s->now = it->at;
            check_limit(s);
        }
        if (it->kind == ITEM_CALL) {
            it->fn(s, it);
            free(it);
            continue;
        }
        if (!listening(s)) {
            s->st.transfers_unheard++;
            free(it);
            continue;
        }
        if (!to_host) {
            unsigned *n = it->kind == ITEM_EVENT ? &s->ready_events : &s->ready_acl;
            unsigned room = it->kind == ITEM_EVENT ? SIM_SLOTS_EVENTS : SIM_SLOTS_ACL;

            if (*n >= room) {
                s->st.transfers_overrun++;
                free(it);
                continue;
            }
            (*n)++;
            it->next = NULL;
            if (s->ready_tail)
                s->ready_tail->next = it;
            else
                s->ready_head = it;
            s->ready_tail = it;
            continue;
        }
        if (it->kind == ITEM_EVENT && s->coalesce) {
            /* an event that ends on a packet boundary is followed in the
             * same transfer by the next one */
            uint8_t buf[1024];
            size_t n = it->len;

            memcpy(buf, it->data, n);
            while (s->queue && s->queue->kind == ITEM_EVENT && s->queue->at == it->at &&
                   n + s->queue->len <= sizeof buf) {
                struct sim_item *more = s->queue;
                s->queue = more->next;
                memcpy(buf + n, more->data, more->len);
                n += more->len;
                free(more);
            }
            hand_over(s, ITEM_EVENT, buf, n);
        } else {
            hand_over(s, it->kind, it->data, it->len);
        }
        free(it);
        delivered++;
        until = s->now; /* finish this instant, then return to the stack */
    }
    if (!delivered && s->now < until) {
        s->now = until;
        check_limit(s);
    }
    return delivered;
}

/* ---- events and ACL toward the host, with the faults ---------------------------- */

static bool lost(sim *s, unsigned pct, unsigned every, unsigned *counter)
{
    (*counter)++;
    if (every && *counter % every == 0)
        return true;
    return pct && xorshift(&s->rng_fault) % 100 < pct;
}

static bool rule_hit(sim *s, int code, int sub)
{
    for (int i = 0; i < SIM_MAX_RULES; i++) {
        struct sim_rule *r = &s->rules[i];

        if (!r->used || (r->code != SIM_ANY && r->code != code) ||
            (r->sub != SIM_ANY && r->sub != sub))
            continue;
        if (r->skip) {
            r->skip--;
            continue;
        }
        if (r->count != SIM_FOREVER && --r->count == 0)
            r->used = false;
        return true;
    }
    return false;
}

static bool window_hit(unsigned *skip, unsigned *count)
{
    if (*count == 0)
        return false;
    if (*skip) {
        (*skip)--;
        return false;
    }
    if (*count != SIM_FOREVER)
        (*count)--;
    return true;
}

static void emit_event(sim *s, uint32_t delay, uint8_t code, const uint8_t *params, size_t plen)
{
    uint8_t ev[2 + 255];
    int sub = SIM_ANY;

    ev[0] = code;
    ev[1] = (uint8_t)plen;
    memcpy(ev + 2, params, plen);
    if (code == 0x3E && plen >= 1)
        sub = params[0];
    else if (code == 0x0E && plen >= 3)
        sub = sim_rd16(params + 1);
    else if (code == 0x0F && plen >= 4)
        sub = sim_rd16(params + 2);
    s->st.events_sent++;
    if (rule_hit(s, code, sub) || lost(s, s->loss_event, s->every_event, &s->n_event)) {
        s->st.events_lost++;
        trace(s, "evt", ev, 2 + plen, "(lost)");
        return;
    }
    trace(s, "evt", ev, 2 + plen, NULL);
    item_add(s, delay, ITEM_EVENT, ev, 2 + plen);
}

static void command_complete(sim *s, uint16_t opcode, const uint8_t *ret, size_t n)
{
    uint8_t p[3 + 64];

    p[0] = 1;
    sim_wr16(p + 1, opcode);
    memcpy(p + 3, ret, n);
    emit_event(s, SIM_T_COMMAND, 0x0E, p, 3 + n);
}

static void command_status(sim *s, uint16_t opcode, uint8_t status)
{
    uint8_t p[4] = {status, 1, 0, 0};

    sim_wr16(p + 2, opcode);
    emit_event(s, SIM_T_COMMAND, 0x0F, p, 4);
}

static void emit_acl(sim *s, uint32_t delay, const uint8_t *pkt, size_t len)
{
    s->st.acl_to_host++;
    if (window_hit(&s->drop_in_skip, &s->drop_in_count) ||
        lost(s, s->loss_acl_in, s->every_acl_in, &s->n_acl_in)) {
        s->st.acl_lost_to_host++;
        trace(s, "acl<", pkt, len, "(lost)");
        return;
    }
    trace(s, "acl<", pkt, len, NULL);
    item_add(s, delay, ITEM_ACL, pkt, len);
}

/* ---- links ---------------------------------------------------------------------- */

static struct sim_link *link_by_handle(sim *s, uint16_t handle)
{
    for (int i = 0; i < SIM_MAX_LINKS; i++)
        if (s->links[i].used && s->links[i].handle == handle)
            return &s->links[i];
    return NULL;
}

static struct sim_link *link_of(sim *s, const sim_periph *p)
{
    for (int i = 0; i < SIM_MAX_LINKS; i++)
        if (s->links[i].used && s->links[i].p == p)
            return &s->links[i];
    return NULL;
}

static void adv_tick(sim *s, struct sim_item *it);

/* Advertising is only simulated while somebody listens: a scan or a
 * pending connection. */
void sim_radio_changed(sim *s)
{
    if (!s->scanning && !s->creating)
        return;
    for (int i = 0; i < s->n_periph; i++) {
        sim_periph *p = s->periph[i];

        if (!p->adv_armed) {
            p->adv_armed = true;
            sim_schedule(s, 1 + (uint32_t)(i * 13) % p->adv_interval, adv_tick, p, 0, NULL, 0);
        }
    }
}

static void link_remove(sim *s, struct sim_link *l, bool tell_host, uint8_t reason)
{
    uint8_t ev[4] = {0x00, 0, 0, reason};

    sim_wr16(ev + 1, l->handle);
    l->used = false;
    simp_on_disconnect(l->p);
    if (tell_host)
        emit_event(s, SIM_T_COMMAND, 0x05, ev, 4);
    sim_radio_changed(s); /* the device advertises again */
}

void sim_link_drop(sim *s, sim_periph *p, uint8_t reason)
{
    struct sim_link *l = link_of(s, p);

    if (l)
        link_remove(s, l, true, reason);
}

static void link_make(sim *s, sim_periph *p)
{
    struct sim_link *l = NULL;
    uint16_t handle = s->first_handle;
    uint8_t ev[19];

    for (int i = 0; i < SIM_MAX_LINKS && !l; i++)
        if (!s->links[i].used)
            l = &s->links[i];
    if (!l)
        return;
    while (link_by_handle(s, handle))
        handle++;
    memset(l, 0, sizeof *l);
    l->used = true;
    l->handle = handle;
    l->p = p;
    l->gen = ++s->link_gen;
    s->creating = false;

    memset(ev, 0, sizeof ev);
    ev[0] = 0x01; /* LE Connection Complete */
    ev[1] = 0x00;
    sim_wr16(ev + 2, handle);
    ev[4] = 0x00; /* we are the central */
    ev[5] = p->addr_type;
    memcpy(ev + 6, p->addr, 6);
    sim_wr16(ev + 12, 0x0018);
    sim_wr16(ev + 16, s->create_timeout);
    emit_event(s, SIM_T_CONNECTED, 0x3E, ev, sizeof ev);
    simp_on_connect(p, handle, l->gen);

    if (s->vanish_next) {
        s->vanish_next = false;
        link_remove(s, l, false, 0);
    }
}

static void send_report(sim *s, sim_periph *p)
{
    uint8_t ev[2 + 2 * (9 + 31 + 1)];
    int8_t rssi = (int8_t)(p->rssi - (int8_t)((p->adv_count % 4) * 2));
    size_t at = 2;
    bool second = s->scan_active && p->rsp_len > 0;

    ev[0] = 0x02; /* LE Advertising Report */
    ev[1] = 1;
    ev[at++] = p->connectable ? 0x00 : 0x03;
    ev[at++] = p->addr_type;
    memcpy(ev + at, p->addr, 6);
    at += 6;
    ev[at++] = p->adv_len;
    memcpy(ev + at, p->adv, p->adv_len);
    at += p->adv_len;
    ev[at++] = (uint8_t)rssi;
    if (second && !p->combined) {
        emit_event(s, 0, 0x3E, ev, at);
        at = 2;
    } else if (second) {
        ev[1] = 2;
    }
    if (second) {
        ev[at++] = 0x04; /* scan response */
        ev[at++] = p->addr_type;
        memcpy(ev + at, p->addr, 6);
        at += 6;
        ev[at++] = p->rsp_len;
        memcpy(ev + at, p->rsp, p->rsp_len);
        at += p->rsp_len;
        ev[at++] = (uint8_t)rssi;
    }
    emit_event(s, second && !p->combined ? 2 : 0, 0x3E, ev, at);
}

static void adv_tick(sim *s, struct sim_item *it)
{
    sim_periph *p = it->a;

    p->adv_armed = false;
    if (!s->scanning && !s->creating)
        return;
    if (p->powered && !p->connected) {
        p->adv_count++;
        if (p->in_range) {
            if (s->scanning)
                send_report(s, p);
            if (s->creating && p->connectable && p->answers && s->create_type == p->addr_type &&
                memcmp(s->create_addr, p->addr, 6) == 0)
                link_make(s, p);
        }
    }
    p->adv_armed = true;
    sim_schedule(s, p->adv_interval, adv_tick, p, 0, NULL, 0);
}

/* A PDU from a device: cut to the controller's ACL length, first fragment
 * flagged 0b10, the rest 0b01, as controllers do. */
int sim_link_send(sim *s, sim_periph *p, uint16_t cid, const uint8_t *payload, size_t len)
{
    struct sim_link *l = link_of(s, p);
    uint8_t frame[4 + SIM_PDU_MAX];
    uint8_t pkt[4 + 255];
    size_t total = 4 + len, at = 0;
    uint16_t room = s->le_len ? s->le_len : 27;
    uint32_t delay = SIM_T_DEVICE;

    if (!l || len > SIM_PDU_MAX)
        return -1;
    if (room > 251)
        room = 251;
    /* packets leave in the order the device sent them, PDU after PDU */
    if (l->air_free > s->now + delay)
        delay = (uint32_t)(l->air_free - s->now);
    sim_wr16(frame, (uint16_t)len);
    sim_wr16(frame + 2, cid);
    memcpy(frame + 4, payload, len);
    while (at < total) {
        size_t chunk = total - at < room ? total - at : room;

        sim_wr16(pkt, (uint16_t)(l->handle | (at ? 0x1000 : 0x2000)));
        sim_wr16(pkt + 2, (uint16_t)chunk);
        memcpy(pkt + 4, frame + at, chunk);
        emit_acl(s, delay++, pkt, 4 + chunk);
        at += chunk;
    }
    l->air_free = s->now + delay;
    return 0;
}

/* ---- the controller's commands -------------------------------------------------- */

static void note_command(sim *s, uint16_t opcode, const uint8_t *params, size_t n)
{
    int i;

    for (i = 0; i < s->n_seen && s->seen[i].opcode != opcode; i++)
        ;
    if (i == SIM_MAX_OPCODES)
        return;
    if (i == s->n_seen) {
        s->n_seen++;
        s->seen[i].opcode = opcode;
        s->seen[i].count = 0;
    }
    s->seen[i].count++;
    if (n > sizeof s->seen[i].params)
        n = sizeof s->seen[i].params;
    s->seen[i].len = (uint8_t)n;
    memcpy(s->seen[i].params, params, n);
}

static void finish_disconnect(sim *s, struct sim_item *it)
{
    struct sim_link *l = it->a;

    if (l->used && l->gen == it->b)
        link_remove(s, l, true, 0x16);
}

static void finish_cancel(sim *s, struct sim_item *it)
{
    uint8_t ev[19] = {0x01, 0x02};

    (void)it;
    emit_event(s, 0, 0x3E, ev, sizeof ev);
}

static void finish_exists(sim *s, struct sim_item *it)
{
    uint8_t ev[19] = {0x01, 0x0B};

    (void)it;
    emit_event(s, 0, 0x3E, ev, sizeof ev);
}

static void finish_update(sim *s, struct sim_item *it)
{
    struct sim_link *l = it->a;
    uint8_t ev[10] = {0x03, 0};

    if (!l->used || l->gen != it->b)
        return;
    l->p->interval = sim_rd16(it->data + 4); /* a controller takes the slow end */
    l->p->latency = sim_rd16(it->data + 6);
    sim_wr16(ev + 2, l->handle);
    memcpy(ev + 4, it->data + 4, 6);
    emit_event(s, 0, 0x3E, ev, 10);
}

static void finish_encryption(sim *s, struct sim_item *it)
{
    struct sim_link *l = it->a;
    uint8_t ev[4] = {0, 0, 0, 0};
    uint8_t key[16];
    bool short_term = false;

    if (!l->used || l->gen != it->b)
        return;
    l->enc_busy = false;
    sim_wr16(ev + 1, l->handle);
    if (!simp_find_key(l->p, l->enc_ediv, l->enc_rand, key, &short_term)) {
        ev[0] = 0x06; /* PIN or Key Missing; the link stays */
        if (l->encrypted) {
            /* A refresh the device cannot follow: encryption was paused
             * for it and never comes back. */
            l->encrypted = false;
            l->p->encrypted = false;
            emit_event(s, 0, 0x30, ev, 3);
        } else {
            emit_event(s, 0, 0x08, ev, 4);
        }
        return;
    }
    if (memcmp(key, l->enc_key, 16) != 0) {
        ev[0] = 0x3D; /* the two ends hold different keys */
        emit_event(s, 0, 0x08, ev, 4);
        link_remove(s, l, true, 0x3D);
        return;
    }
    if (l->encrypted) {
        emit_event(s, 0, 0x30, ev, 3); /* Encryption Key Refresh Complete */
    } else {
        l->encrypted = true;
        ev[3] = 0x01;
        emit_event(s, 0, 0x08, ev, 4);
    }
    simp_on_encrypted(l->p, short_term);
}

static void handle_command(sim *s, uint16_t opcode, const uint8_t *p, size_t n)
{
    uint8_t ret[16];
    struct sim_link *l;

    memset(ret, 0, sizeof ret);
    switch (opcode) {
    case 0x0C03: /* Reset: the host must never send it */
        s->st.resets++;
        command_complete(s, opcode, ret, 1);
        return;
    case 0x1009: /* Read BD_ADDR */
        memcpy(ret + 1, s->addr, 6);
        command_complete(s, opcode, ret, 7);
        return;
    case 0x0C01: /* Set Event Mask */
    case 0x2001: /* LE Set Event Mask */
        ret[0] = n == 8 ? 0x00 : 0x12;
        command_complete(s, opcode, ret, 1);
        return;
    case 0x2002: /* LE Read Buffer Size */
        sim_wr16(ret + 1, s->le_len);
        ret[3] = s->le_len ? s->le_count : 0;
        command_complete(s, opcode, ret, 4);
        return;
    case 0x1005: /* Read Buffer Size */
        sim_wr16(ret + 1, s->classic_len);
        ret[3] = 0x40;
        sim_wr16(ret + 4, s->classic_count);
        sim_wr16(ret + 6, 8);
        command_complete(s, opcode, ret, 8);
        return;
    case 0x200B: /* LE Set Scan Parameters */
        if (n != 7)
            ret[0] = 0x12;
        else if (s->scanning)
            ret[0] = 0x0C;
        else
            s->scan_active = p[0] == 0x01;
        command_complete(s, opcode, ret, 1);
        return;
    case 0x200C: /* LE Set Scan Enable */
        if (n != 2) {
            ret[0] = 0x12;
        } else if (p[0]) {
            if (s->scanning)
                ret[0] = 0x0C;
            s->scanning = true;
            sim_radio_changed(s);
        } else {
            s->scanning = false;
        }
        command_complete(s, opcode, ret, 1);
        return;
    case 0x200D: /* LE Create Connection */
        if (n != 25) {
            command_status(s, opcode, 0x12);
            return;
        }
        if (s->creating) {
            command_status(s, opcode, 0x0C);
            return;
        }
        for (int i = 0; i < SIM_MAX_LINKS && !s->exists_silently; i++) {
            l = &s->links[i];
            if (l->used && l->p->addr_type == p[5] && memcmp(l->p->addr, p + 6, 6) == 0) {
                if (s->exists_in_event) {
                    command_status(s, opcode, 0x00);
                    sim_schedule(s, 5, finish_exists, NULL, 0, NULL, 0);
                } else {
                    command_status(s, opcode, 0x0B);
                }
                return;
            }
        }
        s->creating = true;
        s->create_type = p[5];
        memcpy(s->create_addr, p + 6, 6);
        s->create_timeout = sim_rd16(p + 19);
        command_status(s, opcode, 0x00);
        sim_radio_changed(s);
        return;
    case 0x200E: /* LE Create Connection Cancel */
        if (s->creating) {
            s->creating = false;
            command_complete(s, opcode, ret, 1);
            sim_schedule(s, 5, finish_cancel, NULL, 0, NULL, 0);
        } else {
            ret[0] = 0x0C;
            command_complete(s, opcode, ret, 1);
        }
        return;
    case 0x0406: /* Disconnect */
        l = n == 3 ? link_by_handle(s, sim_rd16(p) & 0x0FFF) : NULL;
        if (!l) {
            command_status(s, opcode, 0x02);
            return;
        }
        command_status(s, opcode, 0x00);
        sim_schedule(s, 5, finish_disconnect, l, l->gen, NULL, 0);
        return;
    case 0x1405: /* Read RSSI */
        s->st.rssi_probes++;
        l = n == 2 ? link_by_handle(s, sim_rd16(p) & 0x0FFF) : NULL;
        if (n >= 2)
            memcpy(ret + 1, p, 2);
        if (l)
            ret[3] = (uint8_t)l->p->rssi;
        else
            ret[0] = 0x02;
        command_complete(s, opcode, ret, 4);
        return;
    case 0x2013: /* LE Connection Update */
        l = n == 14 ? link_by_handle(s, sim_rd16(p) & 0x0FFF) : NULL;
        command_status(s, opcode, l ? 0x00 : 0x02);
        if (l)
            sim_schedule(s, 300, finish_update, l, l->gen, p, n);
        return;
    case 0x2019: /* LE Start Encryption */
        l = n == 28 ? link_by_handle(s, sim_rd16(p) & 0x0FFF) : NULL;
        if (!l) {
            command_status(s, opcode, 0x02);
            return;
        }
        if (l->enc_busy) {
            command_status(s, opcode, 0x0C);
            return;
        }
        l->enc_busy = true;
        memcpy(l->enc_rand, p + 2, 8);
        l->enc_ediv = sim_rd16(p + 10);
        memcpy(l->enc_key, p + 12, 16);
        command_status(s, opcode, 0x00);
        sim_schedule(s, s->enc_delay, finish_encryption, l, l->gen, NULL, 0);
        return;
    default:
        s->st.commands_unknown++;
        ret[0] = 0x01; /* Unknown HCI Command */
        command_complete(s, opcode, ret, 1);
        return;
    }
}

/* ---- ACL from the host ------------------------------------------------------------- */

static void acl_completed(sim *s, struct sim_item *it)
{
    uint8_t ev[5] = {1, 0, 0, 1, 0};

    if (s->in_flight)
        s->in_flight--;
    sim_wr16(ev + 1, (uint16_t)it->b);
    emit_event(s, 0, 0x13, ev, 5);
}

static void acl_at_device(sim *s, struct sim_item *it)
{
    struct sim_link *l = it->a;
    bool start = it->data[0] != 0;
    const uint8_t *d = it->data + 1;
    size_t n = it->len - 1u;

    (void)s;
    if (!l->used || l->gen != it->b)
        return;
    if (start) {
        l->re_active = false;
        if (n < 4 || n > 4u + sim_rd16(d) || 4u + sim_rd16(d) > sizeof l->re_buf)
            return;
        l->re_want = (uint16_t)(4 + sim_rd16(d));
        l->re_have = 0;
        l->re_active = true;
    } else if (!l->re_active || l->re_have + n > l->re_want) {
        l->re_active = false;
        return;
    }
    memcpy(l->re_buf + l->re_have, d, n);
    l->re_have = (uint16_t)(l->re_have + n);
    if (l->re_have == l->re_want) {
        l->re_active = false;
        simp_on_pdu(l->p, sim_rd16(l->re_buf + 2), l->re_buf + 4, l->re_want - 4u);
    }
}

/* ---- the transport ----------------------------------------------------------------- */

static int tp_open(void *ctx, bt_rx_fn rx, void *rx_arg)
{
    sim *s = ctx;
    int rc = BT_TP_OK;

    LOCK(s);
    if (s->open_failures != 0) {
        if (s->open_failures > 0)
            s->open_failures--;
        s->st.open_refusals++;
        rc = BT_TP_UNAVAILABLE;
    } else {
        s->tp_open = true;
        s->taken_away = false;
        s->rx = rx;
        s->rx_arg = rx_arg;
        s->st.opens++;
        ready_clear(s);
    }
    UNLOCK(s);
    return rc;
}

static void tp_close(void *ctx)
{
    sim *s = ctx;

    LOCK(s);
    if (s->tp_open)
        s->st.closes++;
    s->tp_open = false;
    ready_clear(s);
    UNLOCK(s);
}

static int tp_send_command(void *ctx, const uint8_t *pkt, size_t len)
{
    sim *s = ctx;
    int rc = BT_TP_OK;

    LOCK(s);
    if (!s->tp_open) {
        s->st.calls_while_closed++;
        rc = BT_TP_FAIL;
    } else if (s->taken_away) {
        s->st.commands_refused++;
        rc = BT_TP_GONE;
    } else if (len < 3 || pkt[2] != len - 3) {
        s->st.commands_malformed++;
    } else {
        s->st.commands++;
        trace(s, "cmd", pkt, len, NULL);
        note_command(s, sim_rd16(pkt), pkt + 3, len - 3);
        handle_command(s, sim_rd16(pkt), pkt + 3, len - 3);
    }
    UNLOCK(s);
    return rc;
}

static int tp_send_acl(void *ctx, const uint8_t *pkt, size_t len)
{
    sim *s = ctx;
    int rc = BT_TP_OK;

    LOCK(s);
    if (!s->tp_open) {
        s->st.calls_while_closed++;
        rc = BT_TP_FAIL;
    } else if (s->taken_away) {
        s->st.acl_refused++;
        rc = BT_TP_GONE;
    } else if (window_hit(&s->acl_write_skip, &s->acl_write_failures)) {
        s->st.acl_write_failures++;
        rc = BT_TP_FAIL;
    } else if (len < 4 || sim_rd16(pkt + 2) != len - 4 || len - 4 > 255) {
        s->st.host_acl_malformed++;
    } else {
        uint16_t hf = sim_rd16(pkt);
        unsigned boundary = (hf >> 12) & 3;
        struct sim_link *l = link_by_handle(s, hf & 0x0FFF);
        uint8_t copy[1 + 255];

        s->st.acl_from_host++;
        if (len - 4 > (s->le_len ? s->le_len : s->classic_len))
            s->st.host_acl_too_long++;
        if (boundary >= 2)
            s->st.host_acl_bad_flag++; /* a host never sends 0b10 on LE */
        if (!l) {
            s->st.host_acl_no_link++;
        } else {
            if (++s->in_flight > (s->le_len ? s->le_count : s->classic_count))
                s->st.host_acl_overflow++;
            if (s->in_flight > s->st.acl_in_flight_max)
                s->st.acl_in_flight_max = s->in_flight;
            sim_schedule(s, SIM_T_COMPLETED, acl_completed, NULL, l->handle, NULL, 0);
            if (window_hit(&s->drop_out_skip, &s->drop_out_count) ||
                lost(s, s->loss_acl_out, s->every_acl_out, &s->n_acl_out)) {
                s->st.acl_lost_to_device++;
                trace(s, "acl>", pkt, len, "(lost)");
            } else {
                trace(s, "acl>", pkt, len, NULL);
                copy[0] = boundary != 1;
                memcpy(copy + 1, pkt + 4, len - 4);
                sim_schedule(s, SIM_T_AIR, acl_at_device, l, l->gen, copy, 1 + len - 4);
            }
        }
    }
    UNLOCK(s);
    return rc;
}

static void tp_wait(void *ctx, uint32_t max_ms)
{
    sim *s = ctx;
    uint64_t before, end;
    int delivered;

    LOCK(s);
    before = s->now;
    end = s->now + max_ms;
    delivered = ready_flush(s);
    while (!delivered) {
        uint64_t until = end;

        if (s->held && until > s->granted)
            until = s->granted > s->now ? s->granted : s->now;
        delivered = run(s, until, true);
        if (delivered || s->now >= end || !s->held)
            break;
        /* the granted time is used up: stand still until there is more */
        s->parked++;
        pthread_cond_broadcast(&s->cond);
        while (s->held && s->granted <= s->now)
            pthread_cond_wait(&s->cond, &s->mutex);
        s->parked--;
    }
    /* A loop that neither receives nor lets time pass would never end. */
    if (delivered || s->now != before) {
        s->spins = 0;
    } else if (++s->spins > 2000000) {
        fprintf(stderr, "sim: the stack keeps waiting 0 ms with nothing to receive: it hangs\n");
        fflush(NULL);
        _Exit(3);
    }
    UNLOCK(s);
}

static uint64_t tp_now(void *ctx)
{
    return sim_now(ctx);
}

bt_transport sim_transport(sim *s)
{
    bt_transport t = {
        .ctx = s,
        .open = tp_open,
        .close = tp_close,
        .send_command = tp_send_command,
        .send_acl = tp_send_acl,
        .wait = tp_wait,
        .now_ms = tp_now,
    };

    return t;
}

/* ---- the world ---------------------------------------------------------------------- */

sim *sim_new(uint32_t seed)
{
    static const uint8_t addr[6] = {0x55, 0x44, 0x33, 0x22, 0x11, 0x00};
    pthread_mutexattr_t attr;
    sim *s = calloc(1, sizeof *s);

    if (!s)
        abort();
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&s->mutex, &attr);
    pthread_mutexattr_destroy(&attr);
    pthread_cond_init(&s->cond, NULL);
    s->now = 1000;
    s->time_limit = 2ull * 60 * 60 * 1000;
    s->rng_fault = seed ? seed : 1;
    s->rng_device = (seed ^ 0x5DEECE66u) | 1;
    memcpy(s->addr, addr, 6);
    s->le_len = 27;
    s->le_count = 4;
    s->classic_len = 1021;
    s->classic_count = 6;
    s->first_handle = 0x0040;
    s->enc_delay = SIM_T_ENCRYPT;
    s->truncate_event = s->truncate_acl = -1;
    return s;
}

void sim_free(sim *s)
{
    if (!s)
        return;
    while (s->queue) {
        struct sim_item *it = s->queue;
        s->queue = it->next;
        free(it);
    }
    ready_clear(s);
    for (int i = 0; i < s->n_periph; i++)
        free(s->periph[i]);
    pthread_cond_destroy(&s->cond);
    pthread_mutex_destroy(&s->mutex);
    free(s);
}

/* ---- a clock held for a stack on another thread ---------------------------------- */

void sim_hold_clock(sim *s, bool on)
{
    LOCK(s);
    s->held = on;
    if (s->granted < s->now)
        s->granted = s->now;
    pthread_cond_broadcast(&s->cond);
    UNLOCK(s);
}

void sim_grant(sim *s, uint32_t ms)
{
    LOCK(s);
    if (s->granted < s->now)
        s->granted = s->now;
    s->granted += ms;
    pthread_cond_broadcast(&s->cond);
    UNLOCK(s);
}

void sim_run(sim *s, uint32_t ms)
{
    uint64_t target, seen;
    int idle = 0;

    LOCK(s);
    if (!s->held) {
        fprintf(stderr, "sim_run: the clock is not held\n");
        fflush(NULL);
        _Exit(3);
    }
    if (s->granted < s->now)
        s->granted = s->now;
    s->granted += ms;
    target = s->granted;
    seen = s->now;
    pthread_cond_broadcast(&s->cond);
    while (s->now < target || s->parked == 0) {
        struct timespec until;

        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_sec += 1;
        if (pthread_cond_timedwait(&s->cond, &s->mutex, &until) == ETIMEDOUT) {
            if (s->now != seen) {
                seen = s->now;
                idle = 0;
            } else if (++idle >= 30) {
                fprintf(stderr,
                        "sim_run: virtual time stands still at %llu ms (granted to %llu): no "
                        "thread is waiting on the transport\n",
                        (unsigned long long)s->now, (unsigned long long)target);
                fflush(NULL);
                _Exit(3);
            }
        }
    }
    UNLOCK(s);
}

uint64_t sim_now(sim *s)
{
    uint64_t now;

    LOCK(s);
    now = s->now;
    UNLOCK(s);
    return now;
}

void sim_advance(sim *s, uint32_t ms)
{
    LOCK(s);
    run(s, s->now + ms, false);
    UNLOCK(s);
}

struct user_timer {
    sim_timer_fn fn;
    void *arg;
};

static void user_timer_fire(sim *s, struct sim_item *it)
{
    struct user_timer t;

    (void)s;
    memcpy(&t, it->data, sizeof t);
    t.fn(t.arg);
}

void sim_after(sim *s, uint32_t delay_ms, sim_timer_fn fn, void *arg)
{
    struct user_timer t = {fn, arg};

    LOCK(s);
    sim_schedule(s, delay_ms, user_timer_fire, NULL, 0, (const uint8_t *)&t, sizeof t);
    UNLOCK(s);
}

void sim_set_time_limit(sim *s, uint64_t virtual_ms)
{
    LOCK(s);
    s->time_limit = virtual_ms;
    UNLOCK(s);
}

void sim_ctrl_set_address(sim *s, const uint8_t addr[6])
{
    LOCK(s);
    memcpy(s->addr, addr, 6);
    UNLOCK(s);
}

void sim_ctrl_set_le_buffers(sim *s, uint16_t len, uint8_t count)
{
    LOCK(s);
    s->le_len = len;
    s->le_count = count;
    UNLOCK(s);
}

void sim_ctrl_set_classic_buffers(sim *s, uint16_t len, uint16_t count)
{
    LOCK(s);
    s->classic_len = len;
    s->classic_count = count;
    UNLOCK(s);
}

void sim_ctrl_set_first_handle(sim *s, uint16_t handle)
{
    LOCK(s);
    s->first_handle = handle;
    UNLOCK(s);
}

void sim_ctrl_set_exists_in_event(sim *s, bool on)
{
    LOCK(s);
    s->exists_in_event = on;
    UNLOCK(s);
}

void sim_ctrl_set_exists_silently(sim *s, bool on)
{
    LOCK(s);
    s->exists_silently = on;
    UNLOCK(s);
}

void sim_ctrl_set_coalesce_events(sim *s, bool on)
{
    LOCK(s);
    s->coalesce = on;
    UNLOCK(s);
}

void sim_ctrl_set_encryption_delay(sim *s, uint32_t ms)
{
    LOCK(s);
    s->enc_delay = ms;
    UNLOCK(s);
}

void sim_ctrl_leave_scan_running(sim *s)
{
    LOCK(s);
    s->scanning = true;
    s->scan_active = true;
    sim_radio_changed(s);
    UNLOCK(s);
}

void sim_ctrl_leave_creation_pending(sim *s, const uint8_t addr[6], uint8_t addr_type)
{
    LOCK(s);
    s->creating = true;
    memcpy(s->create_addr, addr, 6);
    s->create_type = addr_type;
    s->create_timeout = 0x00C8;
    sim_radio_changed(s);
    UNLOCK(s);
}

bool sim_ctrl_scanning(sim *s)
{
    bool on;

    LOCK(s);
    on = s->scanning;
    UNLOCK(s);
    return on;
}

bool sim_ctrl_creating(sim *s)
{
    bool on;

    LOCK(s);
    on = s->creating;
    UNLOCK(s);
    return on;
}

int sim_ctrl_link_count(sim *s)
{
    int n = 0;

    LOCK(s);
    for (int i = 0; i < SIM_MAX_LINKS; i++)
        n += s->links[i].used;
    UNLOCK(s);
    return n;
}

bool sim_is_open(sim *s)
{
    bool v;

    LOCK(s);
    v = s->tp_open;
    UNLOCK(s);
    return v;
}

uint32_t sim_ctrl_command_count(sim *s, uint16_t opcode)
{
    uint32_t n = 0;

    LOCK(s);
    for (int i = 0; i < s->n_seen; i++)
        if (s->seen[i].opcode == opcode)
            n = s->seen[i].count;
    UNLOCK(s);
    return n;
}

size_t sim_ctrl_last_command(sim *s, uint16_t opcode, uint8_t *params, size_t cap)
{
    size_t n = 0;

    LOCK(s);
    for (int i = 0; i < s->n_seen; i++) {
        if (s->seen[i].opcode == opcode) {
            n = s->seen[i].len < cap ? s->seen[i].len : cap;
            memcpy(params, s->seen[i].params, n);
        }
    }
    UNLOCK(s);
    return n;
}

int sim_ctrl_opcodes_seen(sim *s)
{
    int n;

    LOCK(s);
    n = s->n_seen;
    UNLOCK(s);
    return n;
}

uint16_t sim_ctrl_opcode_at(sim *s, int i)
{
    uint16_t op = 0;

    LOCK(s);
    if (i >= 0 && i < s->n_seen)
        op = s->seen[i].opcode;
    UNLOCK(s);
    return op;
}

const sim_stats *sim_get_stats(sim *s)
{
    return &s->st;
}

/* ---- faults --------------------------------------------------------------------------- */

void sim_fault_loss(sim *s, unsigned event_pct, unsigned acl_to_host_pct,
                    unsigned acl_to_device_pct)
{
    LOCK(s);
    s->loss_event = event_pct;
    s->loss_acl_in = acl_to_host_pct;
    s->loss_acl_out = acl_to_device_pct;
    UNLOCK(s);
}

void sim_fault_reseed(sim *s, uint32_t seed)
{
    LOCK(s);
    s->rng_fault = seed ? seed : 1;
    UNLOCK(s);
}

void sim_fault_drop_every(sim *s, unsigned nth_event, unsigned nth_acl_to_host,
                          unsigned nth_acl_to_device)
{
    LOCK(s);
    s->every_event = nth_event;
    s->every_acl_in = nth_acl_to_host;
    s->every_acl_out = nth_acl_to_device;
    s->n_event = s->n_acl_in = s->n_acl_out = 0;
    UNLOCK(s);
}

void sim_fault_drop_event(sim *s, int code, int sub, unsigned skip, unsigned count)
{
    LOCK(s);
    for (int i = 0; i < SIM_MAX_RULES && count; i++) {
        if (!s->rules[i].used) {
            s->rules[i] = (struct sim_rule){true, code, sub, skip, count};
            break;
        }
    }
    UNLOCK(s);
}

void sim_fault_drop_acl_to_host(sim *s, unsigned skip, unsigned count)
{
    LOCK(s);
    s->drop_in_skip = skip;
    s->drop_in_count = count;
    UNLOCK(s);
}

void sim_fault_drop_acl_to_device(sim *s, unsigned skip, unsigned count)
{
    LOCK(s);
    s->drop_out_skip = skip;
    s->drop_out_count = count;
    UNLOCK(s);
}

void sim_fault_truncate_event(sim *s, unsigned skip)
{
    LOCK(s);
    s->truncate_event = (int)skip;
    UNLOCK(s);
}

void sim_fault_truncate_acl(sim *s, unsigned skip)
{
    LOCK(s);
    s->truncate_acl = (int)skip;
    UNLOCK(s);
}

void sim_fault_link_vanish_next(sim *s)
{
    LOCK(s);
    s->vanish_next = true;
    UNLOCK(s);
}

void sim_fault_link_vanish(sim_periph *p)
{
    sim *s = p->s;
    struct sim_link *l;

    LOCK(s);
    l = link_of(s, p);
    if (l)
        link_remove(s, l, false, 0);
    UNLOCK(s);
}

void sim_fault_take_away(sim *s)
{
    LOCK(s);
    s->taken_away = true;
    s->scanning = false;
    s->creating = false;
    for (int i = 0; i < SIM_MAX_LINKS; i++)
        if (s->links[i].used)
            link_remove(s, &s->links[i], false, 0);
    s->in_flight = 0;
    ready_clear(s);
    UNLOCK(s);
}

void sim_fault_open_failures(sim *s, int count)
{
    LOCK(s);
    s->open_failures = count;
    UNLOCK(s);
}

void sim_fault_acl_write_failures(sim *s, unsigned skip, unsigned count)
{
    LOCK(s);
    s->acl_write_skip = skip;
    s->acl_write_failures = count;
    UNLOCK(s);
}

void sim_fault_rx_stall(sim *s, uint32_t ms)
{
    LOCK(s);
    s->rx_stall_until = s->now + ms;
    UNLOCK(s);
}

void sim_fault_clear(sim *s)
{
    LOCK(s);
    s->loss_event = s->loss_acl_in = s->loss_acl_out = 0;
    s->every_event = s->every_acl_in = s->every_acl_out = 0;
    memset(s->rules, 0, sizeof s->rules);
    s->drop_in_count = s->drop_out_count = 0;
    s->truncate_event = s->truncate_acl = -1;
    s->vanish_next = false;
    s->acl_write_failures = 0;
    s->rx_stall_until = 0;
    s->open_failures = 0;
    UNLOCK(s);
}

void sim_inject_event(sim *s, const uint8_t *bytes, size_t len)
{
    LOCK(s);
    item_add(s, 0, ITEM_EVENT, bytes, len);
    UNLOCK(s);
}

void sim_inject_acl(sim *s, const uint8_t *bytes, size_t len)
{
    LOCK(s);
    item_add(s, 0, ITEM_ACL, bytes, len);
    UNLOCK(s);
}
