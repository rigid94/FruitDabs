/*
 * The seam between the host stack and whatever carries HCI packets.
 *
 * Two implementations exist: the PS5's USB device (bt_usb.c + bt_usb_ps5.c)
 * and the PC simulator (sim/). The stack never sleeps and never reads a
 * clock by itself: time passes only inside wait(), and now_ms() is the only
 * clock. That is what lets the simulator run minutes of timeouts in
 * milliseconds.
 */
#ifndef BT_TRANSPORT_H
#define BT_TRANSPORT_H

#include <stddef.h>
#include <stdint.h>

/* What one received USB transfer holds. A transfer may hold several HCI
 * events (or ACL packets) back to back, and its tail may be cut off; the
 * stack does the parsing. */
typedef enum {
    BT_RX_EVENTS = 1,
    BT_RX_ACL = 2
} bt_rx_kind;

/* Receives every inbound transfer. May be called from inside any transport
 * call (wait, send_command, send_acl), always on the calling thread. */
typedef void (*bt_rx_fn)(void *arg, bt_rx_kind kind, const uint8_t *data, size_t len);

/* Results of open, send_command and send_acl. */
#define BT_TP_OK 0
#define BT_TP_FAIL (-1)        /* this one transfer failed; trying again is fine */
#define BT_TP_GONE (-2)        /* the device refuses us: it was taken away       */
#define BT_TP_UNAVAILABLE (-3) /* open only: no usable controller right now      */

typedef struct bt_transport {
    void *ctx;

    /* Find and open the controller. Sends nothing to it. */
    int (*open)(void *ctx, bt_rx_fn rx, void *rx_arg);

    /* Stop all transfers and let go of the device. Safe when not open. */
    void (*close)(void *ctx);

    /* One whole HCI command packet: opcode (2), length (1), parameters. */
    int (*send_command)(void *ctx, const uint8_t *pkt, size_t len);

    /* One whole HCI ACL packet: handle and flags (2), length (2), data. */
    int (*send_acl)(void *ctx, const uint8_t *pkt, size_t len);

    /* Wait for traffic: return once at least one transfer was handed to rx,
     * or after max_ms. With max_ms 0, hand over what is ready and return. */
    void (*wait)(void *ctx, uint32_t max_ms);

    /* Monotonic milliseconds. */
    uint64_t (*now_ms)(void *ctx);
} bt_transport;

#endif
