#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "bt_usb.h"

/* The chip's node first; the others only under the same descriptor test.
 * No other node is ever opened. */
static const char *const candidates[] = {
    "/dev/ugen0.2", "/dev/ugen0.3", "/dev/ugen0.4", "/dev/ugen1.2", "/dev/ugen1.3",
};

/* Past this many failed reads in a row the slots are left idle until the
 * next wait, so that a dead device cannot keep us busy resubmitting. */
#define FAILED_RUN_LIMIT (2 * BT_USB_SLOTS)

static void usb_logf(bt_usb *u, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void usb_logf(bt_usb *u, const char *fmt, ...)
{
    char line[200];
    va_list ap;

    if (!u->log)
        return;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    u->log(u->log_arg, line);
}

bool bt_usb_find_function(const uint8_t *d, size_t n, uint8_t *interface_number)
{
    bool candidate = false, found = false, second_controller = false;
    uint8_t current = 0, chosen = 0;
    unsigned have = 0;
    size_t at = 0;

    while (at + 2 <= n) {
        size_t len = d[at];
        uint8_t type = d[at + 1];

        if (len < 2 || at + len > n)
            break; /* a zero or overlong entry ends the walk */
        if (type == 4) {
            /* interface: only alternate setting 0 is what is in force */
            candidate = len >= 9 && d[at + 3] == 0;
            if (candidate)
                current = d[at + 2];
            have = 0;
        } else if (type == 5 && len >= 7) {
            uint8_t address = d[at + 2];
            uint8_t transfer = d[at + 3] & 3;

            if (address == BT_USB_EP_OTHER_EVENTS && transfer == 3)
                second_controller = true;
            if (candidate) {
                if (address == BT_USB_EP_EVENTS && transfer == 3)
                    have |= 1;
                if (address == BT_USB_EP_ACL_IN && transfer == 2)
                    have |= 2;
                if (address == BT_USB_EP_ACL_OUT && transfer == 2)
                    have |= 4;
                if (have == 7 && !found) {
                    found = true;
                    chosen = current;
                }
            }
        }
        at += len;
    }
    if (!found || !second_controller)
        return false;
    *interface_number = chosen;
    return true;
}

static uint8_t slot_endpoint(unsigned slot)
{
    if (slot < BT_USB_EVENT_READS)
        return BT_USB_EP_EVENTS;
    if (slot < BT_USB_EVENT_READS + BT_USB_ACL_READS)
        return BT_USB_EP_ACL_IN;
    return BT_USB_EP_ACL_OUT;
}

/* Queue one read. A slot whose last transfer reported a halted endpoint
 * carries the clear-stall flag, once. */
static void start_read(bt_usb *u, unsigned slot)
{
    unsigned flags = BT_UGEN_SHORT_OK | (u->clear_stall[slot] ? BT_UGEN_CLEAR_STALL : 0);
    int rc = u->k.fs_start(u->k.ctx, slot, u->buf[slot], BT_USB_BUFFER, flags, 0);

    u->clear_stall[slot] = false;
    u->started[slot] = rc == 0;
    if (rc != 0)
        u->ct.start_failures++;
}

/* Collect everything that has finished. Finished reads go to the stack and
 * are queued again at once: the more reads we have pending, the larger our
 * share against the console's own driver. Returns how many were delivered. */
static int drain(bt_usb *u)
{
    unsigned slot;
    uint32_t actual;
    int status, delivered = 0;

    while (u->k.fs_complete(u->k.ctx, &slot, &status, &actual) == 0) {
        if (slot >= BT_USB_SLOTS)
            continue;
        if (slot == BT_USB_SLOT_OUT) {
            u->out_done = true;
            u->out_status = status;
            continue;
        }
        u->started[slot] = false;
        if (status == BT_USB_DONE) {
            u->ct.reads_done++;
            u->failed_run = 0;
            if (actual > BT_USB_BUFFER)
                actual = BT_USB_BUFFER;
            if (actual > 0) {
                u->rx(u->rx_arg, slot < BT_USB_EVENT_READS ? BT_RX_EVENTS : BT_RX_ACL,
                      u->buf[slot], actual);
                delivered++;
            }
        } else {
            u->ct.reads_failed++;
            u->failed_run++;
            if (status == BT_USB_STALLED) {
                u->ct.stalls++;
                u->clear_stall[slot] = true;
            }
        }
        if (u->failed_run < FAILED_RUN_LIMIT)
            start_read(u, slot);
    }
    return delivered;
}

static void usb_close(void *ctx)
{
    bt_usb *u = ctx;

    if (!u->open)
        return;
    u->k.close(u->k.ctx);
    u->open = false;
}

static int usb_open(void *ctx, bt_rx_fn rx, void *rx_arg)
{
    bt_usb *u = ctx;
    uint8_t descriptor[2048];
    bool matched = false;
    int rc;

    usb_close(u);
    u->rx = rx;
    u->rx_arg = rx_arg;
    memset(u->started, 0, sizeof u->started);
    memset(u->clear_stall, 0, sizeof u->clear_stall);
    u->failed_run = 0;

    /* Nothing is written to a device that has not passed the test. */
    for (size_t i = 0; i < sizeof candidates / sizeof candidates[0] && !matched; i++) {
        if (u->k.open(u->k.ctx, candidates[i]) != 0)
            continue;
        rc = u->k.config_descriptor(u->k.ctx, descriptor, sizeof descriptor);
        if (rc > 0 && (size_t)rc <= sizeof descriptor &&
            bt_usb_find_function(descriptor, (size_t)rc, &u->interface)) {
            snprintf(u->node, sizeof u->node, "%s", candidates[i]);
            matched = true;
        } else {
            u->k.close(u->k.ctx); /* not ours: leave it alone */
        }
    }
    if (!matched) {
        usb_logf(u, "usb: no device node holds the two-controller Bluetooth chip");
        return BT_TP_UNAVAILABLE;
    }
    usb_logf(u, "usb: %s matched, function 0 is interface %u", u->node, u->interface);

    rc = u->k.fs_init(u->k.ctx, BT_USB_SLOTS);
    for (unsigned slot = 0; rc == 0 && slot < BT_USB_SLOTS; slot++)
        rc = u->k.fs_open(u->k.ctx, slot, slot_endpoint(slot), BT_USB_BUFFER);
    if (rc != 0) {
        /* ENOMEM here: another copy of the app still holds the chip. */
        usb_logf(u, "usb: the endpoints could not be opened (errno %d)", -rc);
        u->k.close(u->k.ctx);
        return BT_TP_UNAVAILABLE;
    }
    u->open = true;
    for (unsigned slot = 0; slot < BT_USB_SLOT_OUT; slot++)
        start_read(u, slot);
    return BT_TP_OK;
}

/* An HCI command is a class request on the default pipe, in the
 * recipient-device form with the interface number in wIndex. That form is
 * what works on the console. */
static int usb_send_command(void *ctx, const uint8_t *pkt, size_t len)
{
    bt_usb *u = ctx;
    int rc;

    if (!u->open || len > 258)
        return BT_TP_FAIL;
    rc = u->k.control_out(u->k.ctx, 0x20, 0, 0, u->interface, pkt, (uint16_t)len);
    if (rc == 0)
        return BT_TP_OK;
    if (rc == -EINTR || rc == -EAGAIN || rc == -EBUSY)
        return BT_TP_FAIL; /* these only mean "try again" */
    usb_logf(u, "usb: the device refused a command (errno %d)", -rc);
    return BT_TP_GONE;
}

static bool await_out(bt_usb *u, uint32_t ms)
{
    uint64_t end = u->k.now_ms(u->k.ctx) + ms;

    for (;;) {
        uint64_t now;

        drain(u);
        if (u->out_done)
            return true;
        now = u->k.now_ms(u->k.ctx);
        if (now >= end)
            return false;
        u->k.wait(u->k.ctx, (uint32_t)(end - now));
    }
}

/* One transfer at a time on the out endpoint, each bounded by its own
 * timeout; the previous one must be finished before the next is queued. */
static int usb_send_acl(void *ctx, const uint8_t *pkt, size_t len)
{
    bt_usb *u = ctx;
    unsigned flags;
    int rc;

    if (!u->open || len > BT_USB_BUFFER)
        return BT_TP_FAIL;
    if (u->started[BT_USB_SLOT_OUT] && !await_out(u, BT_USB_OUT_TIMEOUT_MS)) {
        u->ct.write_failures++;
        return BT_TP_FAIL;
    }
    memcpy(u->buf[BT_USB_SLOT_OUT], pkt, len);
    flags = u->clear_stall[BT_USB_SLOT_OUT] ? BT_UGEN_CLEAR_STALL : 0;
    u->clear_stall[BT_USB_SLOT_OUT] = false;
    u->out_done = false;
    rc = u->k.fs_start(u->k.ctx, BT_USB_SLOT_OUT, u->buf[BT_USB_SLOT_OUT], (uint32_t)len, flags,
                       BT_USB_OUT_TIMEOUT_MS);
    if (rc != 0) {
        u->started[BT_USB_SLOT_OUT] = false;
        u->ct.write_failures++;
        if (rc == -ENOTTY || rc == -ENXIO || rc == -ENODEV) {
            usb_logf(u, "usb: the device refused an ACL write (errno %d)", -rc);
            return BT_TP_GONE;
        }
        return BT_TP_FAIL;
    }
    u->started[BT_USB_SLOT_OUT] = true;
    if (!await_out(u, BT_USB_OUT_TIMEOUT_MS + 500)) {
        u->ct.write_failures++;
        return BT_TP_FAIL; /* still busy; the next write waits for it first */
    }
    u->started[BT_USB_SLOT_OUT] = false;
    if (u->out_status == BT_USB_DONE) {
        u->ct.writes++;
        return BT_TP_OK;
    }
    /* A timeout or a failed transfer alone does not mean the device is gone. */
    u->ct.write_failures++;
    if (u->out_status == BT_USB_STALLED) {
        u->ct.stalls++;
        u->clear_stall[BT_USB_SLOT_OUT] = true;
    }
    return BT_TP_FAIL;
}

static void usb_wait(void *ctx, uint32_t max_ms)
{
    bt_usb *u = ctx;
    uint64_t end;

    if (!u->open) {
        u->k.sleep(u->k.ctx, max_ms);
        return;
    }
    /* slots left idle by a failed start or a run of failures get another go */
    u->failed_run = 0;
    for (unsigned slot = 0; slot < BT_USB_SLOT_OUT; slot++)
        if (!u->started[slot])
            start_read(u, slot);
    if (drain(u) > 0 || max_ms == 0)
        return;
    end = u->k.now_ms(u->k.ctx) + max_ms;
    for (;;) {
        uint64_t now = u->k.now_ms(u->k.ctx);

        if (now >= end)
            return;
        if (u->failed_run >= FAILED_RUN_LIMIT) {
            u->k.sleep(u->k.ctx, (uint32_t)(end - now));
            return;
        }
        u->k.wait(u->k.ctx, (uint32_t)(end - now));
        if (drain(u) > 0)
            return;
    }
}

static uint64_t usb_now(void *ctx)
{
    bt_usb *u = ctx;

    return u->k.now_ms(u->k.ctx);
}

void bt_usb_init(bt_usb *u, const bt_ugen *k, bt_log_fn log, void *log_arg)
{
    memset(u, 0, sizeof *u);
    u->k = *k;
    u->log = log;
    u->log_arg = log_arg;
}

bt_transport bt_usb_transport(bt_usb *u)
{
    bt_transport t = {
        .ctx = u,
        .open = usb_open,
        .close = usb_close,
        .send_command = usb_send_command,
        .send_acl = usb_send_acl,
        .wait = usb_wait,
        .now_ms = usb_now,
    };

    return t;
}
