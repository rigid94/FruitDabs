/* Shared between the stack's own source files. Nothing above bt/ includes this. */
#ifndef BT_INTERNAL_H
#define BT_INTERNAL_H

#include <string.h>

#include "bt.h"

/* ---- sizes and timing (the numbers that work on the hardware) ---------- */

#define BT_EVENT_QUEUE 48
#define BT_PDU_QUEUE 24
#define BT_PDU_MAX 600          /* largest L2CAP payload taken or sent        */
#define BT_NOTIFY_QUEUE 16
#define BT_SMP_QUEUE 8
#define BT_SMP_PDU_MAX 65
#define BT_DISC_MEMORY 8

#define BT_ACL_DEFAULT_LEN 27
#define BT_ACL_MAX_LEN 251
#define BT_ACL_WINDOW 3
#define BT_CREDIT_AGE_MS 100
#define BT_TIMING_ASK_MS 2000 /* a Peak Pro asks for its timing 50 ms after it connects */
/* A PDU's fragments follow each other within a few connection events. A
 * half-built one older than this lost its tail; a continuation arriving
 * now belongs to something else. */
#define BT_REASSEMBLY_AGE_MS 1000

#define BT_CMD_WAIT_MS 300
#define BT_CMD_WAIT_LINK_MS 500  /* connection, disconnection, encryption     */
#define BT_CMD_WAIT_SWEEP_MS 150
#define BT_CMD_SENDS 3
#define BT_CONNECT_WAIT_MS 8000
#define BT_CANCEL_WAIT_MS 500
#define BT_DISCONNECT_WAIT_MS 2000
#define BT_ATT_WAIT_MS 1500
#define BT_ATT_SENDS 5
#define BT_SMP_WAIT_MS 3000
#define BT_SMP_SENDS 3
#define BT_SMP_KEYS_WAIT_MS 6000

#define BT_CID_ATT 4
#define BT_CID_SIGNAL 5
#define BT_CID_SMP 6

/* HCI opcodes: the only ones this stack ever sends. */
#define BT_OP_DISCONNECT 0x0406
#define BT_OP_SET_EVENT_MASK 0x0C01
#define BT_OP_READ_BUFFER_SIZE 0x1005
#define BT_OP_READ_BD_ADDR 0x1009
#define BT_OP_READ_RSSI 0x1405
#define BT_OP_LE_SET_EVENT_MASK 0x2001
#define BT_OP_LE_READ_BUFFER_SIZE 0x2002
#define BT_OP_LE_SET_SCAN_PARAMS 0x200B
#define BT_OP_LE_SET_SCAN_ENABLE 0x200C
#define BT_OP_LE_CREATE_CONNECTION 0x200D
#define BT_OP_LE_CREATE_CONNECTION_CANCEL 0x200E
#define BT_OP_LE_CONNECTION_UPDATE 0x2013
#define BT_OP_LE_START_ENCRYPTION 0x2019

#define BT_EV_DISCONNECTION_COMPLETE 0x05
#define BT_EV_ENCRYPTION_CHANGE 0x08
#define BT_EV_COMMAND_COMPLETE 0x0E
#define BT_EV_COMMAND_STATUS 0x0F
#define BT_EV_HARDWARE_ERROR 0x10
#define BT_EV_COMPLETED_PACKETS 0x13
#define BT_EV_KEY_REFRESH_COMPLETE 0x30
#define BT_EV_LE_META 0x3E
#define BT_LE_CONNECTION_COMPLETE 0x01
#define BT_LE_ADVERTISING_REPORT 0x02
#define BT_LE_CONNECTION_UPDATE_COMPLETE 0x03
#define BT_LE_ENHANCED_CONNECTION_COMPLETE 0x0A

struct bt_event {
    uint8_t code;
    uint8_t len;
    uint8_t data[255];
};

struct bt_pdu {
    uint16_t handle;
    uint16_t cid;
    uint16_t len;
    uint8_t data[BT_PDU_MAX];
};

struct bt_cmd_reply {
    bool complete;   /* Command Complete (else Command Status)             */
    uint8_t len;     /* return parameters after the status byte            */
    uint8_t data[64];
    int sends;       /* how many copies went out before the answer         */
};

struct bt_host {
    bt_transport tp;
    bt_log_fn log;
    void *log_arg;
    void (*random)(void *arg, uint8_t *out, size_t n);
    void *random_arg;
    uint64_t prng;

    bool open;
    bool gone;
    bool addr_known;
    uint8_t addr[6];
    uint16_t acl_len;
    uint8_t acl_window;
    uint8_t last_status;

    /* ACL packets handed over and not yet reported completed, oldest first */
    uint64_t credit_at[BT_ACL_WINDOW];
    uint8_t credits_out;
    uint32_t credit_age;     /* a packet's longest way out, at the link's interval */

    struct bt_event evq[BT_EVENT_QUEUE];
    int evq_n;

    struct {
        bool used;
        uint16_t handle;
        uint8_t reason;
    } disc[BT_DISC_MEMORY];
    int disc_next;

    /* inbound reassembly: one PDU at a time, header included */
    bool re_active;
    uint64_t re_at; /* when its latest fragment came */
    uint16_t re_handle;
    uint16_t re_want;
    uint16_t re_have;
    uint8_t re_buf[4 + BT_PDU_MAX];

    struct bt_pdu pduq[BT_PDU_QUEUE];
    int pduq_head;
    int pduq_n;
    bool dispatching;

    struct {
        bool up;
        bool encrypted;
        uint16_t handle;
        uint8_t peer[6];
        uint8_t peer_type;
    } link;
    int commanding;          /* inside bt_hci_cmd */
    /* the timing the device asked for and was promised, not yet applied */
    struct {
        bool wanted;
        uint16_t min, max, latency, timeout;
        uint64_t ask_by; /* no request by then: it was lost. 0: not waiting */
    } timing;
    int down_reason;

    /* ATT client */
    uint16_t mtu;
    uint8_t att_pending;     /* opcode of the request in flight, 0 if none  */
    bool att_have_rsp;
    uint16_t att_lo, att_hi; /* handles a discovery answer must lie within  */
    bool att_peer_asked;     /* its Exchange MTU Request came, on this link */
    bool att_covered;        /* the unasked answer went out, on this link   */
    bool att_cover;          /* the caller's choice; outlives the link      */
    uint16_t att_rsp_len;
    uint8_t att_rsp[BT_PDU_MAX];
    bt_notification notif[BT_NOTIFY_QUEUE];
    int notif_head;
    int notif_n;

    /* SMP */
    bool smp_active;
    uint8_t smp_own_reason;
    struct {
        uint8_t len;
        uint8_t data[BT_SMP_PDU_MAX];
    } smp_in[BT_SMP_QUEUE];
    int smp_head;
    int smp_n;

    /* scan */
    bool scanning;
    bool scan_watch;
    uint8_t scan_uuid[16];
    bt_scan_device scan_dev[BT_SCAN_MAX_DEVICES];
    int scan_n;
    uint32_t scan_overflow;

    bt_counters ct;
};

static inline uint16_t bt_rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static inline void bt_wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}

/* bt_core.c */
void bt_logf(bt_host *h, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void bt_log_hex(bt_host *h, const char *what, const uint8_t *data, size_t len);
void bt_addr_text(const uint8_t addr[6], char out[18]);
void bt_mark_gone(bt_host *h);
/* Receive only: fills the queues, answers nothing. */
void bt_rx_step(bt_host *h, uint32_t ms);
/* Send one HCI command and wait for the answer carrying its opcode.
 * Returns the status byte (0 to 255), BT_ERR_TIMEOUT when no answer came
 * after every resend, BT_ERR_GONE or BT_ERR_CLOSED. reply may be NULL. */
int bt_hci_cmd(bt_host *h, uint16_t opcode, const uint8_t *params, uint8_t plen, uint32_t wait_ms,
               int sends, struct bt_cmd_reply *reply);
typedef bool (*bt_event_match)(const struct bt_event *e, void *arg);
bool bt_event_take(bt_host *h, bt_event_match match, void *arg, struct bt_event *out);
unsigned bt_event_purge(bt_host *h, bt_event_match match, void *arg);
bool bt_disc_seen(const bt_host *h, uint16_t handle, uint8_t *reason);
void bt_disc_forget(bt_host *h, uint16_t handle);
void bt_rx_flush(bt_host *h);
void bt_link_record(bt_host *h, uint16_t handle, const uint8_t peer[6], uint8_t peer_type);
void bt_link_mark_down(bt_host *h, int reason);
int bt_l2cap_send(bt_host *h, uint16_t cid, const uint8_t *payload, size_t len);

/* bt_gap.c */
void bt_scan_on_report(bt_host *h, const uint8_t *data, size_t len);

/* bt_att.c */
void bt_att_reset(bt_host *h);
void bt_att_on_pdu(bt_host *h, const uint8_t *data, size_t len);

/* bt_smp.c */
void bt_smp_reset(bt_host *h);
void bt_smp_on_pdu(bt_host *h, const uint8_t *data, size_t len);
bool bt_smp_keys_arriving(const bt_host *h);
int bt_encrypt_sends(bt_host *h, const uint8_t key[16], uint16_t ediv, const uint8_t rand[8],
                     uint32_t wait_ms, int sends);

#endif
