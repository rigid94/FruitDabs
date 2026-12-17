/*
 * The FreeBSD ugen "FS" ioctls behind struct bt_ugen. PS5 build only; the
 * decisions live in bt_usb.c.
 *
 * Deliberately absent, and never to be added: USB_SET_CONFIG,
 * USB_SET_ALTINTERFACE, USB_IFACE_DRIVER_DETACH, any reset. The console's
 * own driver stays attached to this device and must stay so.
 */
#include <sys/types.h>
#include <sys/ioctl.h>

#include <dev/usb/usb.h>
#include <dev/usb/usb_ioctl.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "bt_usb.h"

struct ps5_node {
    int fd;
    bool fs_ready;
    struct usb_fs_endpoint slot[BT_USB_SLOTS];
    void *buffer[BT_USB_SLOTS];
    uint32_t length[BT_USB_SLOTS];
};

static struct ps5_node node = {.fd = -1};
static bt_usb usb;

static int ps5_open(void *ctx, const char *path)
{
    struct ps5_node *n = ctx;

    n->fd = open(path, O_RDWR);
    n->fs_ready = false;
    return n->fd < 0 ? -errno : 0;
}

static void ps5_close(void *ctx)
{
    struct ps5_node *n = ctx;

    if (n->fd < 0)
        return;
    if (n->fs_ready) {
        struct usb_fs_uninit u;

        memset(&u, 0, sizeof u);
        ioctl(n->fd, USB_FS_UNINIT, &u);
        n->fs_ready = false;
    }
    close(n->fd);
    n->fd = -1;
}

static int ps5_config_descriptor(void *ctx, uint8_t *buf, size_t cap)
{
    struct ps5_node *n = ctx;
    struct usb_gen_descriptor g;

    memset(&g, 0, sizeof g);
    g.ugd_data = buf;
    g.ugd_maxlen = (uint16_t)(cap > 0xFFFF ? 0xFFFF : cap);
    g.ugd_config_index = USB_UNCONFIG_INDEX; /* "the current one" */
    if (ioctl(n->fd, USB_GET_FULL_DESC, &g) < 0)
        return -errno;
    return g.ugd_actlen;
}

static int ps5_fs_init(void *ctx, unsigned slots)
{
    struct ps5_node *n = ctx;
    struct usb_fs_init init;

    memset(n->slot, 0, sizeof n->slot);
    memset(&init, 0, sizeof init);
    init.pEndpoints = n->slot;
    init.ep_index_max = (uint8_t)slots;
    if (ioctl(n->fd, USB_FS_INIT, &init) < 0)
        return -errno;
    n->fs_ready = true;
    return 0;
}

static int ps5_fs_open(void *ctx, unsigned slot, uint8_t endpoint, uint32_t buffer_size)
{
    struct ps5_node *n = ctx;
    struct usb_fs_open o;

    memset(&o, 0, sizeof o);
    o.max_bufsize = buffer_size;
    o.max_frames = 1;
    o.ep_index = (uint8_t)slot;
    o.ep_no = endpoint;
    return ioctl(n->fd, USB_FS_OPEN, &o) < 0 ? -errno : 0;
}

static int ps5_fs_start(void *ctx, unsigned slot, uint8_t *buf, uint32_t len, unsigned flags,
                        uint32_t timeout_ms)
{
    struct ps5_node *n = ctx;
    struct usb_fs_endpoint *e = &n->slot[slot];
    struct usb_fs_start s;

    n->buffer[slot] = buf;
    n->length[slot] = len;
    e->ppBuffer = &n->buffer[slot];
    e->pLength = &n->length[slot];
    e->nFrames = 1;
    e->aFrames = 0;
    e->flags = 0;
    if (flags & BT_UGEN_SHORT_OK)
        e->flags |= USB_FS_FLAG_SINGLE_SHORT_OK | USB_FS_FLAG_MULTI_SHORT_OK;
    if (flags & BT_UGEN_CLEAR_STALL)
        e->flags |= USB_FS_FLAG_CLEAR_STALL;
    e->timeout = timeout_ms ? (uint16_t)timeout_ms : USB_FS_TIMEOUT_NONE;
    e->status = 0;
    memset(&s, 0, sizeof s);
    s.ep_index = (uint8_t)slot;
    return ioctl(n->fd, USB_FS_START, &s) < 0 ? -errno : 0;
}

static int ps5_fs_complete(void *ctx, unsigned *slot, int *status, uint32_t *actual)
{
    struct ps5_node *n = ctx;
    struct usb_fs_complete c;

    memset(&c, 0, sizeof c);
    if (ioctl(n->fd, USB_FS_COMPLETE, &c) < 0)
        return -errno;
    if (c.ep_index >= BT_USB_SLOTS)
        return -EINVAL;
    *slot = c.ep_index;
    *status = n->slot[c.ep_index].status;
    *actual = n->length[c.ep_index];
    return 0;
}

static int ps5_control_out(void *ctx, uint8_t request_type, uint8_t request, uint16_t value,
                           uint16_t index, const uint8_t *data, uint16_t len)
{
    struct ps5_node *n = ctx;
    struct usb_ctl_request r;
    uint8_t copy[260];

    if (len > sizeof copy)
        return -EINVAL;
    memcpy(copy, data, len);
    memset(&r, 0, sizeof r);
    r.ucr_data = copy;
    r.ucr_request.bmRequestType = request_type;
    r.ucr_request.bRequest = request;
    USETW(r.ucr_request.wValue, value);
    USETW(r.ucr_request.wIndex, index);
    USETW(r.ucr_request.wLength, len);
    return ioctl(n->fd, USB_DO_REQUEST, &r) < 0 ? -errno : 0;
}

static void ps5_sleep(void *ctx, uint32_t ms)
{
    (void)ctx;
    if (ms > 0)
        poll(NULL, 0, (int)ms);
}

static uint64_t ps5_now(void *ctx)
{
    struct timespec ts;

    (void)ctx;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/* The descriptor turns readable or writable when a transfer has finished.
 * On a descriptor that has gone bad poll returns at once, every time; then
 * just let the time pass. */
static void ps5_wait(void *ctx, uint32_t ms)
{
    struct ps5_node *n = ctx;
    struct pollfd p;
    uint64_t start = ps5_now(ctx);
    int got;

    if (n->fd < 0 || ms == 0) {
        ps5_sleep(ctx, ms);
        return;
    }
    p.fd = n->fd;
    p.events = POLLIN | POLLOUT | POLLRDNORM | POLLWRNORM;
    p.revents = 0;
    got = poll(&p, 1, (int)ms);
    if (got < 0 || (got > 0 && (p.revents & (POLLERR | POLLHUP | POLLNVAL)))) {
        uint64_t spent = ps5_now(ctx) - start;

        if (spent < ms)
            ps5_sleep(ctx, (uint32_t)(ms - spent));
    }
}

bt_transport bt_ps5_transport(bt_log_fn log, void *log_arg)
{
    static const bt_ugen k = {
        .ctx = &node,
        .open = ps5_open,
        .close = ps5_close,
        .config_descriptor = ps5_config_descriptor,
        .fs_init = ps5_fs_init,
        .fs_open = ps5_fs_open,
        .fs_start = ps5_fs_start,
        .fs_complete = ps5_fs_complete,
        .control_out = ps5_control_out,
        .wait = ps5_wait,
        .sleep = ps5_sleep,
        .now_ms = ps5_now,
    };

    bt_usb_init(&usb, &k, log, log_arg);
    return bt_usb_transport(&usb);
}
