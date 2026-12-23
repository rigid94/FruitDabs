/*
 * PC simulator: a Bluetooth controller and any number of LE peripherals
 * behind the same transport interface the console's USB device sits
 * behind, on a virtual clock, with the faults the hardware has shown.
 *
 * Everything is deterministic: the same seed and the same calls give the
 * same run. See bt/NOTES.md for how to build a test on it.
 *
 * Every function here takes the world's lock, so a test thread may flip
 * switches while another thread drives the stack. Callbacks (GATT read and
 * write, link hooks, timers) run with the lock held, on the thread that is
 * inside the transport.
 */
#ifndef SIM_H
#define SIM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bt_transport.h"

typedef struct sim sim;
typedef struct sim_periph sim_periph;

/* ---- the world and its clock --------------------------------------------- */

sim *sim_new(uint32_t seed);
void sim_free(sim *s);
bt_transport sim_transport(sim *s);

/* The clock moves only inside the transport's wait (to the next delivery
 * or to the end of the wait) and in sim_advance. */
uint64_t sim_now(sim *s);
/* Let virtual time pass without the stack listening. What the controller
 * sends meanwhile waits in the receive slots (48 event transfers, 16 ACL
 * transfers, as on the console); the surplus is lost. */
void sim_advance(sim *s, uint32_t ms);
typedef void (*sim_timer_fn)(void *arg);
void sim_after(sim *s, uint32_t delay_ms, sim_timer_fn fn, void *arg);

/* For a stack that runs on a thread of its own. With the clock held, the
 * transport's wait may move it only as far as the test has granted; at
 * that point the waiting thread blocks, for real, until more is granted.
 * sim_run grants ms and returns once all of it is used up and the stack's
 * thread is back in the transport's wait: everything the stack does in
 * that time has been done, and nothing moves until the next grant, so the
 * test may look at shared state and flip switches. sim_grant only grants.
 * A sim_run that sees no progress for 30 real seconds (the other thread is
 * not waiting on the transport, or has ended) prints why and exits with
 * status 3. Releasing the hold lets every waiter run free again. */
void sim_hold_clock(sim *s, bool on);
void sim_grant(sim *s, uint32_t ms);
void sim_run(sim *s, uint32_t ms);
/* Every packet through the transport as a line of text: the virtual time,
 * "cmd", "evt", "acl>" (to the device) or "acl<", the bytes in hex, and
 * what became of it when it did not arrive. */
typedef void (*sim_trace_fn)(void *arg, const char *line);
void sim_set_trace(sim *s, sim_trace_fn fn, void *arg);
/* A test that hangs must end: when the clock passes this many virtual ms
 * the process prints why and exits with status 3. Default: two hours. */
void sim_set_time_limit(sim *s, uint64_t virtual_ms);

/* ---- the controller -------------------------------------------------------- */

void sim_ctrl_set_address(sim *s, const uint8_t addr[6]);
/* LE buffers; default 27 bytes and 4 packets. A length of 0 makes the
 * controller report shared buffers, as some do. */
void sim_ctrl_set_le_buffers(sim *s, uint16_t len, uint8_t count);
void sim_ctrl_set_classic_buffers(sim *s, uint16_t len, uint16_t count);
/* Connection handles are handed out from here upward; default 0x0040. */
void sim_ctrl_set_first_handle(sim *s, uint16_t handle);
/* Report Connection Already Exists in a Connection Complete event rather
 * than in the Command Status. */
void sim_ctrl_set_exists_in_event(sim *s, bool on);
/* Do not report it at all: the creation stays pending until it is
 * cancelled. The console's controller does this. */
void sim_ctrl_set_exists_silently(sim *s, bool on);
/* Put events that fall on the same instant into one transfer. */
void sim_ctrl_set_coalesce_events(sim *s, bool on);
/* How long the link layer takes to start encryption; default 30 ms. */
void sim_ctrl_set_encryption_delay(sim *s, uint32_t ms);
/* State left behind by an earlier run of the app. */
void sim_ctrl_leave_scan_running(sim *s);
void sim_ctrl_leave_creation_pending(sim *s, const uint8_t addr[6], uint8_t addr_type);

bool sim_ctrl_scanning(sim *s);
bool sim_ctrl_creating(sim *s);
int sim_ctrl_link_count(sim *s);
bool sim_is_open(sim *s); /* the host has the transport open */
/* How often the host sent this opcode, and the parameters of the last one. */
uint32_t sim_ctrl_command_count(sim *s, uint16_t opcode);
size_t sim_ctrl_last_command(sim *s, uint16_t opcode, uint8_t *params, size_t cap);
/* Number of distinct opcodes seen, and the i-th of them. */
int sim_ctrl_opcodes_seen(sim *s);
uint16_t sim_ctrl_opcode_at(sim *s, int i);

typedef struct sim_stats {
    uint32_t opens;                 /* successful opens of the transport      */
    uint32_t open_refusals;
    uint32_t closes;
    uint32_t commands;
    uint32_t commands_refused;      /* while taken away                       */
    uint32_t commands_malformed;
    uint32_t commands_unknown;
    uint32_t resets;                /* HCI Reset received: must stay 0        */
    uint32_t rssi_probes;
    uint32_t acl_from_host;
    uint32_t acl_refused;           /* while taken away                       */
    uint32_t acl_write_failures;    /* injected                               */
    uint32_t acl_lost_to_device;    /* injected                               */
    uint32_t host_acl_too_long;     /* host error: over the LE buffer length  */
    uint32_t host_acl_bad_flag;     /* host error: boundary flag 0b10 or 0b11 */
    uint32_t host_acl_overflow;     /* host error: more in flight than buffers */
    uint32_t acl_in_flight_max;     /* the most packets the host had in flight */
    uint32_t host_acl_no_link;      /* ACL for a handle that is not a link    */
    uint32_t host_acl_malformed;
    uint32_t calls_while_closed;    /* host error: send without an open       */
    uint32_t events_sent;
    uint32_t events_lost;           /* injected                               */
    uint32_t acl_to_host;
    uint32_t acl_lost_to_host;      /* injected                               */
    uint32_t transfers_unheard;     /* nobody was listening (closed, stalled) */
    uint32_t transfers_overrun;     /* the receive slots were all full        */
} sim_stats;

const sim_stats *sim_get_stats(sim *s);

/* ---- faults ------------------------------------------------------------------ */

#define SIM_ANY (-1)
#define SIM_FOREVER 0xFFFFFFFFu

/* Random loss in percent: events to the host, ACL packets to the host, ACL
 * packets to the device. Drawn from a generator of its own. */
void sim_fault_loss(sim *s, unsigned event_pct, unsigned acl_to_host_pct,
                    unsigned acl_to_device_pct);
void sim_fault_reseed(sim *s, uint32_t seed);
/* Lose every n-th; 0 switches that one off. */
void sim_fault_drop_every(sim *s, unsigned nth_event, unsigned nth_acl_to_host,
                          unsigned nth_acl_to_device);
/* Lose particular events: let `skip` matching ones through, then lose
 * `count`. code is the event code; sub is the LE subevent for 0x3E, the
 * opcode for Command Complete and Command Status; either may be SIM_ANY. */
void sim_fault_drop_event(sim *s, int code, int sub, unsigned skip, unsigned count);
void sim_fault_drop_acl_to_host(sim *s, unsigned skip, unsigned count);
void sim_fault_drop_acl_to_device(sim *s, unsigned skip, unsigned count);
/* Cut the tail off a transfer: the (skip + 1)-th from now. */
void sim_fault_truncate_event(sim *s, unsigned skip);
void sim_fault_truncate_acl(sim *s, unsigned skip);
/* The next link to be made is gone at once: the host gets its Connection
 * Complete and never a Disconnection Complete. */
void sim_fault_link_vanish_next(sim *s);
/* This device's link is gone now, without a Disconnection Complete. */
void sim_fault_link_vanish(sim_periph *p);
/* The device node goes stale: every command and ACL write is refused until
 * the transport is closed and opened again. Every link is gone. */
void sim_fault_take_away(sim *s);
/* Opening fails this many times; negative: until set to 0. */
void sim_fault_open_failures(sim *s, int count);
/* A stalled out endpoint: after `skip` more ACL writes, `count` of them
 * fail (not "gone"). A count of 0 switches it off. */
void sim_fault_acl_write_failures(sim *s, unsigned skip, unsigned count);
/* Stalled in endpoints: for this long nothing reaches the host. */
void sim_fault_rx_stall(sim *s, uint32_t ms);
void sim_fault_clear(sim *s);

/* Raw transfers straight into the host's receive path, as they are. */
void sim_inject_event(sim *s, const uint8_t *bytes, size_t len);
void sim_inject_acl(sim *s, const uint8_t *bytes, size_t len);

/* ---- peripherals --------------------------------------------------------------- */

/* A new peripheral: powered, in range, connectable, not pairable, with an
 * empty attribute table and no advertising data. */
sim_periph *sim_periph_new(sim *s, const uint8_t addr[6], uint8_t addr_type);
sim *sim_periph_world(sim_periph *p);
void sim_periph_set_user(sim_periph *p, void *user);
void *sim_periph_user(sim_periph *p);

/* Advertising data and scan response, each up to 31 bytes of AD
 * structures. The scan response goes out as a report of its own. */
void sim_periph_set_adv(sim_periph *p, const uint8_t *adv, size_t adv_len, const uint8_t *scan_rsp,
                        size_t rsp_len);
/* Builders for AD structures: append at `at`, return the new length. */
size_t sim_ad_flags(uint8_t *buf, size_t at, uint8_t flags);
size_t sim_ad_name(uint8_t *buf, size_t at, const char *name, bool complete);
size_t sim_ad_company(uint8_t *buf, size_t at, uint16_t company, const uint8_t *more, size_t n);
size_t sim_ad_uuid128(uint8_t *buf, size_t at, const uint8_t uuid[16]);

void sim_periph_set_rssi(sim_periph *p, int8_t dbm);         /* its best; reports vary below it */
void sim_periph_set_adv_interval(sim_periph *p, uint32_t ms); /* default 100 */
void sim_periph_set_reports_combined(sim_periph *p, bool on); /* both reports in one event */
void sim_periph_set_connectable(sim_periph *p, bool on);
void sim_periph_set_in_range(sim_periph *p, bool on);  /* a link times out 2 s after leaving */
void sim_periph_set_powered(sim_periph *p, bool on);
void sim_periph_set_answers_connections(sim_periph *p, bool on); /* advertises, never connects */

bool sim_periph_connected(sim_periph *p);
bool sim_periph_encrypted(sim_periph *p);
uint16_t sim_periph_mtu(sim_periph *p);
uint16_t sim_periph_handle(sim_periph *p);
/* The peripheral ends the link; the host gets this reason. */
void sim_periph_disconnect(sim_periph *p, uint8_t reason);

typedef enum { SIM_LINK_UP, SIM_LINK_DOWN, SIM_LINK_ENCRYPTED } sim_link_event;
typedef void (*sim_link_hook)(void *ctx, sim_periph *p, sim_link_event ev);
void sim_periph_set_link_hook(sim_periph *p, sim_link_hook fn, void *ctx);

/* What the peripheral does on its own after a connection. */
void sim_periph_set_mtu_request(sim_periph *p, bool send, uint16_t mtu); /* default on, 185 */
void sim_periph_set_security_request(sim_periph *p, bool send);          /* default on      */
/* It drops the link when its own request goes unanswered this long. */
void sim_periph_set_att_timeout(sim_periph *p, uint32_t ms);             /* default 30000   */
void sim_periph_set_server_mtu(sim_periph *p, uint16_t mtu);             /* default 185     */
void sim_periph_set_mute(sim_periph *p, bool on); /* answers no ATT request at all */
/* Which error a protected attribute answers on a plain link: 0x0F
 * (Insufficient Encryption, the default) or 0x05. */
void sim_periph_set_insufficient_code(sim_periph *p, uint8_t code);
/* Cap on entries per discovery response; 0: as many as fit the MTU. */
void sim_periph_set_entries_per_response(sim_periph *p, unsigned n);
/* Send any PDU as it is. -1 when not connected. */
int sim_periph_send_att(sim_periph *p, const uint8_t *pdu, size_t len);
int sim_periph_send_l2cap(sim_periph *p, uint16_t cid, const uint8_t *pdu, size_t len);
/* After each connection it asks, ms later, for this timing (units as on the air: 1.25 ms, 1.25 ms, events, 10 ms), and
 * drops the link with reason 3B when the link does not have it 30 s on. ms 0: it does not ask (the default). */
void sim_periph_set_timing_request(sim_periph *p, uint32_t ms, uint16_t min, uint16_t max, uint16_t latency, uint16_t timeout);
/* The answer to its latest request (0 granted, 1 refused, -1 none), and the link's interval (0: as it was made). */
int sim_periph_timing_answer(sim_periph *p);
uint16_t sim_periph_interval(sim_periph *p);

/* ---- a peripheral's attribute table ---------------------------------------------- */

/* Read: fill out (up to cap), return the length, or a negative ATT error
 * code. Write: return 0 or an ATT error code. */
typedef int (*sim_read_fn)(void *ctx, sim_periph *p, uint16_t handle, uint8_t *out, size_t cap);
typedef int (*sim_write_fn)(void *ctx, sim_periph *p, uint16_t handle, const uint8_t *data,
                            size_t len, bool with_response);

#define SIM_SEC_READ 1  /* reading needs an encrypted link */
#define SIM_SEC_WRITE 2 /* writing needs an encrypted link */

/* Attributes get consecutive handles in the order of these calls, from
 * 0x0001. UUIDs are 2 or 16 bytes in wire (little-endian) order. */
uint16_t sim_gatt_service(sim_periph *p, const uint8_t *uuid, size_t uuid_len);
/* Declares a characteristic (two attributes); returns the value handle.
 * With no callback the value is a stored one: sim_gatt_set_value. */
uint16_t sim_gatt_char(sim_periph *p, const uint8_t *uuid, size_t uuid_len, uint8_t props,
                       unsigned security, sim_read_fn read, sim_write_fn write, void *ctx);
/* A CCCD for the characteristic just declared; returns its handle. */
uint16_t sim_gatt_cccd(sim_periph *p, unsigned security);
uint16_t sim_gatt_descriptor(sim_periph *p, uint16_t uuid16, const uint8_t *value, size_t len);
void sim_gatt_skip_handles(sim_periph *p, unsigned n);
int sim_gatt_set_value(sim_periph *p, uint16_t handle, const uint8_t *data, size_t len);
int sim_gatt_get_value(sim_periph *p, uint16_t handle, uint8_t *out, size_t cap);
uint16_t sim_gatt_cccd_state(sim_periph *p, uint16_t cccd_handle);
/* Sent only while connected and the characteristic's CCCD asks for it:
 * 0 sent, -1 not sent. Values longer than the MTU allows are cut. */
int sim_gatt_notify(sim_periph *p, uint16_t value_handle, const uint8_t *data, size_t len);
int sim_gatt_indicate(sim_periph *p, uint16_t value_handle, const uint8_t *data, size_t len);

/* ---- a peripheral's Security Manager ------------------------------------------------ */

/* Off (the default): any Pairing Request is answered Pairing Failed 0x05. */
void sim_periph_set_pairable(sim_periph *p, bool on);
typedef enum {
    SIM_KEYS_SENT,            /* offers its key and sends it (default)  */
    SIM_KEYS_NOT_OFFERED,     /* the response offers no key             */
    SIM_KEYS_OFFERED_NOT_SENT /* offers, then never sends               */
} sim_key_mode;
void sim_periph_set_key_mode(sim_periph *p, sim_key_mode mode);
void sim_periph_set_max_key_size(sim_periph *p, uint8_t size); /* default 16 */
void sim_periph_set_auth_req(sim_periph *p, uint8_t auth_req); /* default 0x09 */
/* Fail the pairing when a PDU is repeated, instead of answering again. */
void sim_periph_set_strict_repeats(sim_periph *p, bool on);
/* Send a confirm value that will not check out. */
void sim_periph_set_wrong_confirm(sim_periph *p, bool on);

int sim_periph_bond_count(sim_periph *p);
bool sim_periph_bond(sim_periph *p, int index, uint8_t key[16], uint16_t *ediv, uint8_t rand[8]);
void sim_periph_add_bond(sim_periph *p, const uint8_t key[16], uint16_t ediv,
                         const uint8_t rand[8]);
void sim_periph_forget_bonds(sim_periph *p); /* "it forgot us" */

typedef struct sim_periph_stats {
    uint32_t connections;
    uint32_t disconnections;
    uint32_t att_requests;         /* requests and commands from the host     */
    uint32_t reads;
    uint32_t writes;               /* Write Requests that were accepted       */
    uint32_t write_commands;       /* Write Commands that were accepted       */
    uint32_t commands_dropped;     /* Write Commands ignored: plain link etc. */
    uint32_t insufficient;         /* answers "encrypt first"                 */
    uint32_t notifications;
    uint32_t indications;
    uint32_t confirmations;        /* of indications, from the host           */
    uint32_t mtu_requests_sent;
    uint32_t security_requests_sent;
    uint32_t att_timeouts;         /* its own request went unanswered         */
    uint32_t pairing_requests;
    uint32_t pairings_completed;
    uint32_t confirm_failures;     /* the host's confirm did not check out    */
    uint32_t smp_repeats;          /* repeated PDUs it answered again         */
    uint32_t pairing_failed_received;
    uint8_t pairing_failed_reason; /* of the last one received                */
    uint8_t last_request[7];       /* the last Pairing Request, as received   */
} sim_periph_stats;

const sim_periph_stats *sim_periph_get_stats(sim_periph *p);
/* How many ATT PDUs with this opcode the host has sent it. */
uint32_t sim_periph_att_count(sim_periph *p, uint8_t opcode);
/* What the host answered to the peripheral's own ATT PDUs (responses,
 * Error Responses, confirmations): the last eight, oldest first. */
int sim_periph_host_answers(sim_periph *p);
size_t sim_periph_host_answer(sim_periph *p, int index, uint8_t *pdu, size_t cap);
void sim_periph_clear_host_answers(sim_periph *p);

#endif
