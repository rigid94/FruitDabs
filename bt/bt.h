/*
 * Bluetooth LE central host: HCI, L2CAP (channels 4 and 6), ATT/GATT client,
 * SMP legacy pairing. One controller, one link, one thread.
 *
 * Return convention used by every call that can fail:
 *      0          done
 *      negative   one of the BT_ERR_ codes below
 *      positive   a code from the other side, in the call's own protocol:
 *                 an ATT error code from bt_gatt_ and bt_att_ calls, the
 *                 Pairing Failed reason from bt_pair, an outcome from
 *                 bt_encrypt (BT_ENC_).
 *
 * See NOTES.md in this folder for the API by task.
 */
#ifndef BT_H
#define BT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bt_transport.h"

/* ---- errors ---------------------------------------------------------- */

#define BT_OK 0
#define BT_ERR_TIMEOUT (-1)     /* nothing came back, after every resend            */
#define BT_ERR_LINK_DOWN (-2)   /* the link is known to be down                     */
#define BT_ERR_GONE (-3)        /* the controller was taken away; close and reopen  */
#define BT_ERR_CLOSED (-4)      /* the stack is not open                            */
#define BT_ERR_UNAVAILABLE (-5) /* the controller could not be opened               */
#define BT_ERR_PARAM (-6)       /* bad argument, or a value too long for the MTU    */
#define BT_ERR_PROTOCOL (-7)    /* the answer made no sense                         */
#define BT_ERR_REFUSED (-8)     /* the controller said no: bt_last_hci_status()     */
#define BT_ERR_NO_ANSWER (-9)   /* connect: the device did not answer               */
#define BT_ERR_BUSY (-10)       /* a link is already up                             */
#define BT_ERR_IO (-11)         /* a transfer failed; the controller is still there */
#define BT_ERR_NOT_FOUND (-12)  /* discovery: no such service or descriptor         */
#define BT_ERR_PAIRING (-13)    /* pairing failed on our side: bt_pair_own_reason() */

const char *bt_err_name(int rc);

/* HCI status codes that steer behaviour. */
#define BT_HCI_UNKNOWN_CONNECTION 0x02
#define BT_HCI_KEY_MISSING 0x06
#define BT_HCI_CONNECTION_TIMEOUT 0x08
#define BT_HCI_CONNECTION_EXISTS 0x0B
#define BT_HCI_COMMAND_DISALLOWED 0x0C
#define BT_HCI_REMOTE_TERMINATED 0x13
#define BT_HCI_LOCAL_TERMINATED 0x16

/* ATT error codes the upper layers look at. */
#define BT_ATT_INVALID_HANDLE 0x01
#define BT_ATT_INSUFFICIENT_AUTHENTICATION 0x05
#define BT_ATT_REQUEST_NOT_SUPPORTED 0x06
#define BT_ATT_ATTRIBUTE_NOT_FOUND 0x0A
#define BT_ATT_INSUFFICIENT_ENCRYPTION 0x0F

/* SMP Pairing Failed reasons. */
#define BT_SMP_AUTH_REQUIREMENTS 0x03
#define BT_SMP_CONFIRM_FAILED 0x04
#define BT_SMP_NOT_SUPPORTED 0x05 /* a Peak Pro outside pairing mode */
#define BT_SMP_KEY_SIZE 0x06
#define BT_SMP_UNSPECIFIED 0x08
#define BT_SMP_REPEATED_ATTEMPTS 0x09

/* ---- the stack object ------------------------------------------------- */

typedef struct bt_host bt_host;
typedef void (*bt_log_fn)(void *arg, const char *line);

/* Make a stack on a transport. Nothing is opened yet. log may be NULL. */
bt_host *bt_host_new(const bt_transport *tp, bt_log_fn log, void *log_arg);
void bt_host_free(bt_host *h); /* closes the transport; sends nothing */

/* Where the pairing random number comes from. The default is
 * arc4random_buf on the console and a fixed-seed generator on a PC. */
void bt_set_random(bt_host *h, void (*fn)(void *arg, uint8_t *out, size_t n), void *arg);

/* Open the transport and bring the controller up (never HCI Reset).
 * Calling it on a stack whose controller is gone closes and reopens.
 * BT_ERR_UNAVAILABLE: could not open (the transport is left closed; trying
 * again later is right). BT_ERR_GONE: the device refused during bring-up
 * (also left closed). */
int bt_open(bt_host *h);
void bt_close(bt_host *h);
bool bt_is_open(const bt_host *h);

/* True once a command or ACL write was refused by the device itself.
 * Every link then counts as down and every call answers BT_ERR_GONE until
 * bt_open (or bt_close and bt_open) is called. */
bool bt_is_gone(const bt_host *h);

uint64_t bt_now(const bt_host *h);      /* the transport's clock, ms          */
uint8_t bt_last_hci_status(const bt_host *h);
bool bt_own_address(const bt_host *h, uint8_t out[6]);
uint16_t bt_acl_length(const bt_host *h); /* bytes per ACL packet in use      */

/* ---- letting time pass ------------------------------------------------ */

/* Serve the controller and the link for up to ms: receive, answer the
 * device's own ATT requests, queue notifications. Returns after the first
 * traffic or after ms, whichever is first. BT_ERR_GONE / BT_ERR_CLOSED / 0. */
int bt_pump(bt_host *h, uint32_t ms);

/* Serve for the whole of ms. Ends early with BT_ERR_LINK_DOWN if a link
 * that was up when called went down, or with BT_ERR_GONE. */
int bt_wait(bt_host *h, uint32_t ms);

/* ---- scanning ---------------------------------------------------------- */

#define BT_SCAN_MAX_DEVICES 40
#define BT_NAME_MAX 31

typedef struct bt_scan_device {
    uint8_t addr[6];
    uint8_t addr_type;    /* as the report gave it: 0 public, 1 random   */
    int8_t rssi;          /* the best heard, dBm                          */
    bool connectable;     /* some report was ADV_IND or ADV_DIRECT_IND    */
    bool has_company;
    uint16_t company;     /* manufacturer data's company identifier       */
    bool has_uuid;        /* the UUID given to bt_scan_start was listed   */
    uint16_t reports;     /* how many reports were merged                 */
    char name[BT_NAME_MAX + 1]; /* latest name heard, raw UTF-8, or ""   */
} bt_scan_device;

/* Start an active scan. watch_uuid: 16 bytes in little-endian (wire) order
 * to look for among the 128-bit service UUIDs, or NULL. Clears the result
 * of the previous scan. */
int bt_scan_start(bt_host *h, const uint8_t *watch_uuid);
/* Listen for ms (the whole of it). Returns the number of distinct devices
 * so far, or a negative error. */
int bt_scan_listen(bt_host *h, uint32_t ms);
void bt_scan_stop(bt_host *h);
/* The result stays readable after bt_scan_stop until the next start. */
int bt_scan_count(const bt_host *h);
const bt_scan_device *bt_scan_get(const bt_host *h, int index);
/* Devices heard beyond the table's room (still counted as heard). */
uint32_t bt_scan_overflow(const bt_host *h);

/* ---- the link ---------------------------------------------------------- */

/* Create the LE connection: 0, BT_ERR_NO_ANSWER (out of range, asleep),
 * BT_ERR_REFUSED (see bt_last_hci_status), BT_ERR_BUSY, BT_ERR_GONE.
 * Stops a scan that is running. Takes up to about 9 s per attempt, two
 * attempts at most (a third only after closing a link that a second copy
 * of its own command may have made). A failure can leave a link in the
 * controller that could not be found; the next bt_connect closes it. */
int bt_connect(bt_host *h, const uint8_t addr[6], uint8_t addr_type);

/* Close the link. It counts as down afterwards whatever happened. */
int bt_disconnect(bt_host *h);
/* Close a link an earlier run of the app made and never closed; the caller
 * knows its handle from that run. The console's controller does not say
 * Connection Already Exists for it: a new connection to that device just
 * never completes. True: there was one, and it is closed. Does nothing
 * while a link of this run is up. */
bool bt_drop_left_link(bt_host *h, uint16_t handle);

/* Cheap: what the stack knows right now. */
bool bt_link_up(const bt_host *h);
bool bt_link_encrypted(const bt_host *h); /* an Encryption Change said so */
uint16_t bt_link_handle(const bt_host *h);

/* Why the last link went down: an HCI reason (0 to 255) from the
 * Disconnection Complete, or one of these. */
#define BT_DOWN_NEVER (-1)    /* no link has gone down yet                  */
#define BT_DOWN_BY_US (-2)    /* bt_disconnect                              */
#define BT_DOWN_VANISHED (-3) /* the controller no longer knows the handle  */
#define BT_DOWN_GONE (-4)     /* the controller itself was taken away       */
int bt_link_down_reason(const bt_host *h);

/* Ask the controller whether the link still exists (one Read RSSI).
 * 0 alive, BT_ERR_LINK_DOWN (now recorded as down), BT_ERR_TIMEOUT (no
 * answer: still unknown), BT_ERR_GONE. */
int bt_link_check(bt_host *h);

/* ---- encryption and pairing ------------------------------------------- */

#define BT_ENC_ON 0          /* the controller reported it                    */
#define BT_ENC_PROBABLY_ON 1 /* accepted, no event, link alive: go on and probe */
#define BT_ENC_KEY_MISSING 2 /* the device no longer has this key; link is up */
#define BT_ENC_REFUSED 3     /* any other refusal with the link still up      */

#define BT_ENC_WAIT_STORED_KEY 4000
#define BT_ENC_WAIT_SHORT_TERM_KEY 2500

/* Start encryption with a stored key. Returns a BT_ENC_ outcome or
 * BT_ERR_LINK_DOWN / BT_ERR_GONE / BT_ERR_CLOSED. After BT_ENC_KEY_MISSING
 * and BT_ENC_REFUSED the link is up and not encrypted, also when it was
 * encrypted before the call. */
int bt_encrypt(bt_host *h, const uint8_t key[16], uint16_t ediv, const uint8_t rand[8],
               uint32_t wait_ms);

typedef struct bt_bond {
    bool bonded;        /* the device handed over a long-term key          */
    uint8_t key[16];
    uint16_t ediv;
    uint8_t rand[8];
    uint8_t key_size;   /* 7 to 16                                         */
    uint8_t response[7]; /* the Pairing Response as received, for the log */
} bt_bond;

/* LE legacy pairing, Just Works, bonding. 0: the link is paired and
 * encrypted; out->bonded tells whether a key came with it. A positive
 * value is the device's Pairing Failed reason (BT_SMP_NOT_SUPPORTED: not in
 * pairing mode). BT_ERR_TIMEOUT: no answer but the link is still there.
 * BT_ERR_LINK_DOWN, BT_ERR_GONE. BT_ERR_PAIRING: we stopped it ourselves. */
int bt_pair(bt_host *h, bt_bond *out);
uint8_t bt_pair_own_reason(const bt_host *h);

/* ---- ATT and GATT ------------------------------------------------------ */

#define BT_ATT_MTU_DEFAULT 23
#define BT_ATT_MTU_WANTED 185
#define BT_ATT_VALUE_MAX 512

/* True for the two ATT errors that mean "encrypt this link first". */
static inline bool bt_att_needs_pairing(int rc)
{
    return rc == BT_ATT_INSUFFICIENT_AUTHENTICATION || rc == BT_ATT_INSUFFICIENT_ENCRYPTION;
}

/* Ask for an MTU of 185. Safe to call once per connection; the result is
 * bt_att_mtu() whether this succeeds or not. */
int bt_att_exchange_mtu(bt_host *h);
uint16_t bt_att_mtu(const bt_host *h);
/* Whether the device's own Exchange MTU Request has been seen on this link. */
bool bt_att_peer_asked_mtu(const bt_host *h);
/* The device's own Exchange MTU Request can be lost on its way in like any
 * other packet, and a request never seen is never answered: the device
 * then drops the link when its 30 s timer runs out. With this on,
 * bt_att_exchange_mtu ends by sending one Exchange MTU Response on a link
 * where no such request has been seen. A device that has no request open
 * gets a response it did not ask for. Off by default: see bt/NOTES.md
 * before turning it on. The setting outlives links and bt_close. */
void bt_att_answer_unseen_mtu_request(bt_host *h, bool on);

#define BT_GATT_PROP_READ 0x02
#define BT_GATT_PROP_WRITE_NO_RSP 0x04
#define BT_GATT_PROP_WRITE 0x08
#define BT_GATT_PROP_NOTIFY 0x10
#define BT_GATT_PROP_INDICATE 0x20

typedef struct bt_gatt_char {
    uint16_t decl_handle;
    uint16_t value_handle;
    uint16_t end_handle; /* last handle that belongs to this characteristic */
    uint8_t props;
    uint8_t uuid_len;    /* 2 or 16                                         */
    uint8_t uuid[16];    /* little-endian, as on the wire                   */
} bt_gatt_char;

/* Find one primary service by its 128-bit UUID (16 bytes, wire order).
 * BT_ERR_NOT_FOUND when the device has none. */
int bt_gatt_find_service(bt_host *h, const uint8_t uuid[16], uint16_t *first, uint16_t *last);
/* List the characteristics declared in a handle range; *count gets how
 * many were stored (at most cap). */
int bt_gatt_find_chars(bt_host *h, uint16_t first, uint16_t last, bt_gatt_char *out, int cap,
                       int *count);
/* Find a characteristic's CCCD. BT_ERR_NOT_FOUND when it has none. */
int bt_gatt_find_cccd(bt_host *h, const bt_gatt_char *ch, uint16_t *cccd_handle);

int bt_gatt_read(bt_host *h, uint16_t handle, uint8_t *buf, size_t cap, size_t *len);
int bt_gatt_write(bt_host *h, uint16_t handle, const uint8_t *data, size_t len);
/* Write Command: sent exactly once, never resent by the stack. 0 means it
 * was handed to the controller, not that the device got it. */
int bt_gatt_write_cmd(bt_host *h, uint16_t handle, const uint8_t *data, size_t len);
/* Write 1 (notify) or 2 (indicate) to a CCCD. */
int bt_gatt_subscribe(bt_host *h, uint16_t cccd_handle, bool indicate);

typedef struct bt_notification {
    uint16_t value_handle;
    bool indication;
    uint16_t len;
    uint8_t data[BT_ATT_VALUE_MAX];
} bt_notification;

/* Take the next notification or indication, waiting up to timeout_ms.
 * 0 (filled in), BT_ERR_TIMEOUT, BT_ERR_LINK_DOWN at once when the link is
 * known down, BT_ERR_GONE. Up to 16 are kept while nobody asks; older ones
 * are dropped first. */
int bt_gatt_next_notification(bt_host *h, bt_notification *out, uint32_t timeout_ms);
void bt_gatt_drop_notifications(bt_host *h);

/* ---- counters for the log --------------------------------------------- */

typedef struct bt_counters {
    uint32_t opens;
    uint32_t commands_sent;        /* every copy                              */
    uint32_t commands_resent;
    uint32_t commands_unanswered;  /* gave up after every resend              */
    uint32_t command_send_failures;
    uint32_t events_received;
    uint32_t events_truncated;     /* cut off at the end of a transfer        */
    uint32_t events_dropped;       /* pushed out of the full queue            */
    uint32_t events_ignored;       /* kinds the stack has no use for          */
    uint32_t hardware_errors;
    uint32_t adv_reports;
    uint32_t adv_reports_stale;    /* arrived while no scan was running       */
    uint32_t adv_reports_bad;      /* a length did not add up                 */
    uint32_t acl_sent;
    uint32_t acl_send_failures;
    uint32_t acl_received;
    uint32_t acl_truncated;
    uint32_t credits_assumed;      /* returned by age, not by an event        */
    uint32_t pdus_received;
    uint32_t pdus_discarded;       /* reassembly given up                     */
    uint32_t pdus_dropped;         /* pushed out of the full queue            */
    uint32_t pdus_ignored;         /* other channel, other handle, stray      */
    uint32_t att_requests;
    uint32_t att_resends;
    uint32_t att_timeouts;
    uint32_t att_served;           /* the device's own requests answered      */
    uint32_t notifications;
    uint32_t notifications_dropped;
    uint32_t smp_resends;
    uint32_t disconnects_seen;
    uint32_t links_made;
    uint32_t links_found_by_asking; /* connection whose event was lost        */
    uint32_t stale_links_dropped;
    uint32_t link_checks;
    uint32_t links_found_dead;      /* by asking, or by a command's status    */
    uint32_t encryptions_unconfirmed;
} bt_counters;

const bt_counters *bt_get_counters(const bt_host *h);
/* Write the non-zero counters to the log as one or two lines. */
void bt_log_counters(bt_host *h);

#endif
