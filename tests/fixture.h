/*
 * What the stack tests share: a simulated world with the stack on it, and
 * a generic peripheral ("the gadget") with a small attribute table.
 */
#ifndef FIXTURE_H
#define FIXTURE_H

#include <stdlib.h>

#include "bt.h"
#include "sim.h"
#include "testkit.h"

/* The gadget's handles. They follow from the order fx_gadget() builds the
 * table in, and fx_gadget() checks each one. */
enum {
    H_NAME = 3,
    H_CHANGED = 6,
    H_CHANGED_CCCD = 7,
    H_MAIN_FIRST = 16,
    H_VERSION = 18,     /* read; needs encryption                       */
    H_COMMAND = 20,     /* write without response; needs encryption     */
    H_REPLY = 22,       /* notify                                        */
    H_REPLY_CCCD = 23,  /* needs encryption                              */
    H_STATUS = 25,      /* read, notify; open to all                     */
    H_STATUS_DESC = 26,
    H_STATUS_CCCD = 27,
    H_ALERT = 29,       /* indicate                                      */
    H_ALERT_CCCD = 30,
    H_BIG = 32,         /* read, write; a long value                     */
    H_BATTERY = 34,     /* read; 16-bit UUID                             */
    H_MAIN_LAST = 34,
    H_MAKER = 37
};

struct gadget {
    sim_periph *p;
    uint8_t addr[6];
    uint8_t addr_type;
    int commands; /* writes that reached the command characteristic */
    uint8_t last_command[300];
    size_t last_command_len;
    bool echo; /* each command comes back as a notification on H_REPLY */
    uint8_t big[300];
    size_t big_len;
    bool big_notifies; /* a write to H_BIG first sends a notification on H_STATUS */
};

struct world {
    sim *s;
    bt_transport tp;
    bt_host *h;
    struct gadget g;
};

static const uint8_t FX_ADDR_GADGET[6] = {0x01, 0xA0, 0x33, 0x22, 0x11, 0xC0};
static const uint8_t FX_ADDR_OTHER[6] = {0x02, 0xB0, 0x44, 0x55, 0x66, 0xD0};
static const uint8_t FX_ADDR_ABSENT[6] = {0x0F, 0x0E, 0x0D, 0x0C, 0x0B, 0x0A};

/* The n-th UUID of the gadget's own family, in wire order. 0: the service. */
static inline void fx_uuid(uint8_t out[16], uint8_t n)
{
    static const uint8_t base[16] = {0x10, 0x32, 0x54, 0x76, 0x98, 0xBA, 0xDC, 0xFE,
                                     0x0F, 0x1E, 0x2D, 0x3C, 0x00, 0x00, 0x5A, 0x7E};
    memcpy(out, base, 16);
    out[12] = n;
}

static inline void fx_log(void *arg, const char *line)
{
    static int on = -1;

    (void)arg;
    if (on < 0)
        on = getenv("TEST_LOG") != NULL;
    if (on)
        printf("      | %s\n", line);
}

/* TEST_TRACE in the environment prints every packet through the transport. */
static inline void fx_trace(void *arg, const char *line)
{
    (void)arg;
    printf("      : %s\n", line);
}

static inline int fx_command_write(void *ctx, sim_periph *p, uint16_t handle, const uint8_t *data,
                                   size_t len, bool with_response)
{
    struct gadget *g = ctx;

    (void)handle;
    (void)with_response;
    if (len > sizeof g->last_command)
        return 0x0D;
    g->commands++;
    memcpy(g->last_command, data, len);
    g->last_command_len = len;
    if (g->echo)
        sim_gatt_notify(p, H_REPLY, data, len);
    return 0;
}

static inline int fx_big_read(void *ctx, sim_periph *p, uint16_t handle, uint8_t *out, size_t cap)
{
    struct gadget *g = ctx;
    size_t n = g->big_len < cap ? g->big_len : cap;

    (void)p;
    (void)handle;
    memcpy(out, g->big, n);
    return (int)n;
}

static inline int fx_big_write(void *ctx, sim_periph *p, uint16_t handle, const uint8_t *data,
                               size_t len, bool with_response)
{
    struct gadget *g = ctx;

    (void)handle;
    (void)with_response;
    if (len > sizeof g->big)
        return 0x0D;
    memcpy(g->big, data, len);
    g->big_len = len;
    if (g->big_notifies)
        sim_gatt_notify(p, H_STATUS, (const uint8_t *)"w", 1);
    return 0;
}

/* A peripheral as real ones show themselves: the company id in the
 * advertising data, the name in the scan response, a service of its own
 * between two standard ones. */
static inline void fx_gadget(struct world *w, struct gadget *g, const uint8_t addr[6],
                             uint8_t addr_type, const char *name)
{
    static const uint8_t gap[2] = {0x00, 0x18}, gatt[2] = {0x01, 0x18}, info[2] = {0x0A, 0x18};
    static const uint8_t u_name[2] = {0x00, 0x2A}, u_changed[2] = {0x05, 0x2A};
    static const uint8_t u_battery[2] = {0x19, 0x2A}, u_maker[2] = {0x29, 0x2A};
    static const uint8_t extra[2] = {0x01, 0x02};
    uint8_t adv[31], rsp[31], u[16];
    size_t n, r;
    uint16_t hd;

    memset(g, 0, sizeof *g);
    memcpy(g->addr, addr, 6);
    g->addr_type = addr_type;
    g->p = sim_periph_new(w->s, addr, addr_type);
    sim_periph_set_user(g->p, g);
    n = sim_ad_flags(adv, 0, 0x06);
    n = sim_ad_company(adv, n, 0x0C03, extra, sizeof extra);
    r = sim_ad_name(rsp, 0, name, true);
    sim_periph_set_adv(g->p, adv, n, rsp, r);
    sim_periph_set_rssi(g->p, -48);

    sim_gatt_service(g->p, gap, 2);
    hd = sim_gatt_char(g->p, u_name, 2, BT_GATT_PROP_READ, 0, NULL, NULL, NULL);
    CHECK_EQ(hd, H_NAME);
    sim_gatt_set_value(g->p, hd, (const uint8_t *)name, strlen(name));

    sim_gatt_service(g->p, gatt, 2);
    CHECK_EQ(sim_gatt_char(g->p, u_changed, 2, BT_GATT_PROP_INDICATE, 0, NULL, NULL, NULL), H_CHANGED);
    CHECK_EQ(sim_gatt_cccd(g->p, 0), H_CHANGED_CCCD);
    sim_gatt_skip_handles(g->p, 8);

    fx_uuid(u, 0);
    CHECK_EQ(sim_gatt_service(g->p, u, 16), H_MAIN_FIRST);
    fx_uuid(u, 1);
    hd = sim_gatt_char(g->p, u, 16, BT_GATT_PROP_READ, SIM_SEC_READ, NULL, NULL, NULL);
    CHECK_EQ(hd, H_VERSION);
    sim_gatt_set_value(g->p, hd, (const uint8_t *)"v1.2", 4);
    fx_uuid(u, 2);
    CHECK_EQ(sim_gatt_char(g->p, u, 16, BT_GATT_PROP_WRITE_NO_RSP | BT_GATT_PROP_WRITE,
                           SIM_SEC_WRITE, NULL, fx_command_write, g),
             H_COMMAND);
    fx_uuid(u, 3);
    CHECK_EQ(sim_gatt_char(g->p, u, 16, BT_GATT_PROP_NOTIFY, 0, NULL, NULL, NULL), H_REPLY);
    CHECK_EQ(sim_gatt_cccd(g->p, SIM_SEC_WRITE), H_REPLY_CCCD);
    fx_uuid(u, 4);
    hd = sim_gatt_char(g->p, u, 16, BT_GATT_PROP_READ | BT_GATT_PROP_NOTIFY, 0, NULL, NULL, NULL);
    CHECK_EQ(hd, H_STATUS);
    sim_gatt_set_value(g->p, hd, (const uint8_t *)"idle", 4);
    CHECK_EQ(sim_gatt_descriptor(g->p, 0x2901, (const uint8_t *)"status", 6), H_STATUS_DESC);
    CHECK_EQ(sim_gatt_cccd(g->p, 0), H_STATUS_CCCD);
    fx_uuid(u, 5);
    CHECK_EQ(sim_gatt_char(g->p, u, 16, BT_GATT_PROP_INDICATE, 0, NULL, NULL, NULL), H_ALERT);
    CHECK_EQ(sim_gatt_cccd(g->p, 0), H_ALERT_CCCD);
    fx_uuid(u, 6);
    CHECK_EQ(sim_gatt_char(g->p, u, 16, BT_GATT_PROP_READ | BT_GATT_PROP_WRITE, 0, fx_big_read,
                           fx_big_write, g),
             H_BIG);
    hd = sim_gatt_char(g->p, u_battery, 2, BT_GATT_PROP_READ, 0, NULL, NULL, NULL);
    CHECK_EQ(hd, H_BATTERY);
    sim_gatt_set_value(g->p, hd, (const uint8_t *)"\x57", 1);

    sim_gatt_service(g->p, info, 2);
    hd = sim_gatt_char(g->p, u_maker, 2, BT_GATT_PROP_READ, 0, NULL, NULL, NULL);
    CHECK_EQ(hd, H_MAKER);
    sim_gatt_set_value(g->p, hd, (const uint8_t *)"Acme", 4);

    g->big_len = 60;
    for (size_t i = 0; i < sizeof g->big; i++)
        g->big[i] = (uint8_t)(0x30 + i % 77);
}

/* A world with the gadget in it and a stack that is not open yet. */
static inline void fx_world(struct world *w, uint32_t seed)
{
    memset(w, 0, sizeof *w);
    w->s = sim_new(seed);
    sim_set_time_limit(w->s, 30ull * 60 * 1000);
    if (getenv("TEST_TRACE"))
        sim_set_trace(w->s, fx_trace, NULL);
    w->tp = sim_transport(w->s);
    w->h = bt_host_new(&w->tp, fx_log, NULL);
    fx_gadget(w, &w->g, FX_ADDR_GADGET, 1, "Gadget");
}

static inline void fx_start(struct world *w, uint32_t seed)
{
    fx_world(w, seed);
    CHECK_EQ(bt_open(w->h), BT_OK);
}

static inline bool fx_opcode_allowed(uint16_t op)
{
    static const uint16_t allowed[] = {0x0406, 0x0C01, 0x1005, 0x1009, 0x1405, 0x2001,
                                       0x2002, 0x200B, 0x200C, 0x200D, 0x200E, 0x2013, 0x2019};

    for (size_t i = 0; i < sizeof allowed / sizeof allowed[0]; i++)
        if (allowed[i] == op)
            return true;
    return false;
}

/* What must hold at the end of every test, whatever it did: no HCI Reset,
 * no command outside the stack's own few, and no malformed or oversized
 * packet, wrong boundary flag or flow-control overrun from the host. */
static inline void fx_check_host(sim *s)
{
    const sim_stats *st = sim_get_stats(s);

    CHECK_EQ(st->resets, 0);
    CHECK_EQ(st->commands_unknown, 0);
    CHECK_EQ(st->commands_malformed, 0);
    for (int i = 0; i < sim_ctrl_opcodes_seen(s); i++)
        CHECK(fx_opcode_allowed(sim_ctrl_opcode_at(s, i)));
    CHECK_EQ(st->host_acl_too_long, 0);
    CHECK_EQ(st->host_acl_bad_flag, 0);
    CHECK_EQ(st->host_acl_overflow, 0);
    CHECK_EQ(st->host_acl_malformed, 0);
    CHECK_EQ(st->calls_while_closed, 0);
}

static inline void fx_end(struct world *w)
{
    fx_check_host(w->s);
    bt_host_free(w->h);
    sim_free(w->s);
}

static inline uint64_t fx_now(struct world *w)
{
    return sim_now(w->s);
}

static inline void fx_connect(struct world *w)
{
    CHECK_EQ(bt_connect(w->h, w->g.addr, w->g.addr_type), BT_OK);
    CHECK(bt_link_up(w->h));
}

static inline void fx_pair(struct world *w, bt_bond *bond)
{
    sim_periph_set_pairable(w->g.p, true);
    CHECK_EQ(bt_pair(w->h, bond), BT_OK);
    CHECK(bond->bonded);
}

/* Connected, paired, bonded, and connected again on a plain link. */
static inline void fx_bonded_reconnect(struct world *w, bt_bond *bond)
{
    fx_connect(w);
    fx_pair(w, bond);
    CHECK_EQ(bt_disconnect(w->h), BT_OK);
    fx_connect(w);
}

static inline uint32_t fx_commands(struct world *w, uint16_t opcode)
{
    return sim_ctrl_command_count(w->s, opcode);
}

/* ---- raw traffic, for the cases no well-behaved controller produces ---------- */

static inline void fx_inject_event(struct world *w, uint8_t code, const uint8_t *params, size_t n)
{
    uint8_t ev[2 + 255];

    ev[0] = code;
    ev[1] = (uint8_t)n;
    if (n)
        memcpy(ev + 2, params, n);
    sim_inject_event(w->s, ev, 2 + n);
}

static inline void fx_inject_acl(struct world *w, uint16_t handle, unsigned flag,
                                 const uint8_t *data, size_t len)
{
    uint8_t pkt[4 + 400];

    pkt[0] = (uint8_t)handle;
    pkt[1] = (uint8_t)((handle >> 8) | (flag << 4));
    pkt[2] = (uint8_t)len;
    pkt[3] = (uint8_t)(len >> 8);
    if (len)
        memcpy(pkt + 4, data, len);
    sim_inject_acl(w->s, pkt, 4 + len);
}

/* An L2CAP frame holding a notification of `n` bytes for a value handle. */
static inline size_t fx_notification_frame(uint8_t *frame, uint16_t cid, uint16_t value_handle,
                                           const uint8_t *data, size_t n)
{
    frame[0] = (uint8_t)(3 + n);
    frame[1] = (uint8_t)((3 + n) >> 8);
    frame[2] = (uint8_t)cid;
    frame[3] = (uint8_t)(cid >> 8);
    frame[4] = 0x1B;
    frame[5] = (uint8_t)value_handle;
    frame[6] = (uint8_t)(value_handle >> 8);
    memcpy(frame + 7, data, n);
    return 7 + n;
}

/* Something to happen later, while the stack is busy. */
struct fx_later {
    struct world *w;
    uint8_t bytes[64];
    size_t len;
};

static inline void fx_later_event(void *arg)
{
    struct fx_later *l = arg;
    sim_inject_event(l->w->s, l->bytes, l->len);
}

static inline void fx_later_peer_disconnects(void *arg)
{
    struct world *w = arg;
    sim_periph_disconnect(w->g.p, 0x13);
}

static inline void fx_later_take_away(void *arg)
{
    struct world *w = arg;
    sim_fault_take_away(w->s);
}

static inline void fx_later_in_range(void *arg)
{
    struct world *w = arg;
    sim_periph_set_in_range(w->g.p, true);
}

#endif
