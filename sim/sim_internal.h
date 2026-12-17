/* Shared by the simulator's two halves: the controller and the peripherals. */
#ifndef SIM_INTERNAL_H
#define SIM_INTERNAL_H

#include <pthread.h>
#include <string.h>

#include "sim.h"

#define SIM_MAX_PERIPHS 8
#define SIM_MAX_LINKS 4
#define SIM_MAX_ATTRS 96
#define SIM_ATTR_VALUE 64
#define SIM_MAX_BONDS 4
#define SIM_MAX_RULES 8
#define SIM_MAX_OPCODES 32
#define SIM_PDU_MAX 700
#define SIM_SLOTS_EVENTS 48
#define SIM_SLOTS_ACL 16

/* delays, in virtual ms */
#define SIM_T_COMMAND 1      /* command to its Command Complete or Status   */
#define SIM_T_COMPLETED 2    /* ACL packet to Number Of Completed Packets   */
#define SIM_T_AIR 3          /* host's packet to the device                 */
#define SIM_T_DEVICE 2       /* device's answer to the controller           */
#define SIM_T_CONNECTED 30   /* link made to its Connection Complete        */
#define SIM_T_FIRST_REQUEST 10 /* link made to the device's own MTU request */
#define SIM_T_ENCRYPT 30
#define SIM_T_SUPERVISION 2000

enum { ITEM_EVENT, ITEM_ACL, ITEM_CALL };

struct sim_item;
typedef void (*sim_call_fn)(sim *s, struct sim_item *it);

struct sim_item {
    struct sim_item *next;
    uint64_t at;
    uint64_t seq;
    int kind;
    sim_call_fn fn;
    void *a;
    uint32_t b;
    uint16_t len;
    uint8_t data[];
};

struct sim_link {
    bool used;
    uint16_t handle;
    sim_periph *p;
    bool encrypted;
    bool enc_busy;
    uint8_t enc_key[16];
    uint8_t enc_rand[8];
    uint16_t enc_ediv;
    uint32_t gen; /* tells this link from an earlier one in the same slot */
    uint64_t air_free; /* when the device's next packet may follow the last */
    bool re_active;
    uint16_t re_want, re_have;
    uint8_t re_buf[4 + SIM_PDU_MAX];
};

struct sim_rule {
    bool used;
    int code, sub;
    unsigned skip, count;
};

struct sim {
    pthread_mutex_t mutex;
    pthread_cond_t cond;  /* the grant grew, or a waiter reached its end */
    bool held;
    uint64_t granted;     /* the clock may go this far while held         */
    unsigned parked;      /* threads blocked in wait at the grant's end   */
    uint64_t now;
    uint64_t seq;
    uint64_t time_limit;
    struct sim_item *queue; /* by time, then by order of scheduling */
    struct sim_item *ready_head, *ready_tail;
    unsigned ready_events, ready_acl;
    uint32_t rng_fault, rng_device;
    unsigned spins;

    /* the transport's side */
    bool tp_open;
    bool taken_away;
    int open_failures;
    bt_rx_fn rx;
    void *rx_arg;
    unsigned acl_write_skip, acl_write_failures;
    uint64_t rx_stall_until;

    /* the controller */
    uint8_t addr[6];
    uint16_t le_len;
    uint8_t le_count;
    uint16_t classic_len, classic_count;
    uint16_t first_handle;
    bool exists_in_event;
    bool exists_silently;
    bool coalesce;
    uint32_t enc_delay;
    sim_trace_fn trace;
    void *trace_arg;
    bool scanning;
    bool scan_active;
    bool creating;
    uint8_t create_addr[6];
    uint8_t create_type;
    uint16_t create_timeout;
    struct sim_link links[SIM_MAX_LINKS];
    uint32_t link_gen;
    unsigned in_flight;
    bool vanish_next;

    /* faults */
    unsigned loss_event, loss_acl_in, loss_acl_out;
    unsigned every_event, every_acl_in, every_acl_out;
    unsigned n_event, n_acl_in, n_acl_out;
    struct sim_rule rules[SIM_MAX_RULES];
    unsigned drop_in_skip, drop_in_count, drop_out_skip, drop_out_count;
    int truncate_event, truncate_acl; /* countdown to the transfer to cut; -1 off */

    struct {
        uint16_t opcode;
        uint32_t count;
        uint8_t len;
        uint8_t params[64];
    } seen[SIM_MAX_OPCODES];
    int n_seen;

    sim_stats st;
    sim_periph *periph[SIM_MAX_PERIPHS];
    int n_periph;
};

enum { ATTR_SERVICE, ATTR_DECL, ATTR_VALUE, ATTR_CCCD, ATTR_DESC };

struct sim_attr {
    uint16_t handle;
    uint8_t kind;
    uint8_t type_len; /* 2 or 16 */
    uint8_t type[16];
    uint8_t props;    /* of the characteristic, on its value attribute */
    unsigned security;
    uint16_t group_end; /* services */
    sim_read_fn read;
    sim_write_fn write;
    void *ctx;
    uint8_t len;
    uint8_t value[SIM_ATTR_VALUE];
};

enum { SMP_IDLE, SMP_WAIT_CONFIRM, SMP_WAIT_RANDOM, SMP_WAIT_ENCRYPTION };

struct sim_periph {
    sim *s;
    int index;
    void *user;
    uint8_t addr[6];
    uint8_t addr_type;

    uint8_t adv[31], rsp[31];
    uint8_t adv_len, rsp_len;
    int8_t rssi;
    uint32_t adv_interval;
    uint32_t adv_count;
    bool adv_armed;
    bool combined;
    bool connectable, in_range, powered, answers;

    bool connected;
    bool encrypted;
    uint16_t handle;
    uint32_t gen;
    uint16_t mtu;

    bool send_mtu_request, send_security_request;
    uint16_t mtu_request;
    bool mtu_request_open;
    uint32_t timing_ms;
    uint16_t timing[4];
    int timing_answer;
    uint16_t interval, latency;
    uint32_t att_timeout;
    uint16_t server_mtu;
    bool mute;
    uint8_t insufficient_code;
    unsigned per_response;
    sim_link_hook hook;
    void *hook_ctx;

    struct sim_attr attr[SIM_MAX_ATTRS];
    int n_attr;
    uint16_t next_handle;

    bool pairable;
    sim_key_mode key_mode;
    uint8_t max_key_size;
    uint8_t auth_req;
    bool strict, wrong_confirm;
    int smp_state;
    uint8_t preq[7], pres[7];
    uint8_t mconfirm[16], mrand[16], srand[16], sconfirm[16], stk[16];
    bool stk_ready;
    uint8_t key_size;
    struct {
        bool used;
        uint8_t key[16];
        uint16_t ediv;
        uint8_t rand[8];
    } bond[SIM_MAX_BONDS];
    int bond_next;

    struct {
        uint8_t len;
        uint8_t data[8];
    } answer[8];
    int n_answer;
    uint32_t att_ops[256];
    sim_periph_stats st;
};

static inline uint16_t sim_rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static inline void sim_wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}

/* sim_core.c, for the peripherals */
void sim_schedule(sim *s, uint32_t delay, sim_call_fn fn, void *a, uint32_t b, const uint8_t *data,
                  size_t len);
uint32_t sim_device_random(sim *s);
/* A PDU from a peripheral to the host, through the controller. */
int sim_link_send(sim *s, sim_periph *p, uint16_t cid, const uint8_t *payload, size_t len);
/* The peripheral ends its link; the host hears this reason. */
void sim_link_drop(sim *s, sim_periph *p, uint8_t reason);
void sim_radio_changed(sim *s);

/* sim_periph.c, for the controller */
void simp_on_connect(sim_periph *p, uint16_t handle, uint32_t gen);
void simp_on_disconnect(sim_periph *p);
void simp_on_pdu(sim_periph *p, uint16_t cid, const uint8_t *data, size_t len);
/* The link layer asks for the key that goes with EDIV and Rand. */
bool simp_find_key(sim_periph *p, uint16_t ediv, const uint8_t rand[8], uint8_t key[16],
                   bool *short_term);
void simp_on_encrypted(sim_periph *p, bool short_term);

#endif
