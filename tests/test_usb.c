/*
 * The USB transport's rules (spec A.1 to A.4, A.7), run on a PC against a
 * stand-in for the ugen device node: which nodes are opened, the
 * descriptor test, the read slots, stalls, what counts as "taken away",
 * and that function 1 is never touched.
 */
#include <errno.h>

#include "bt.h"
#include "bt_usb.h"
#include "testkit.h"

/* ---- a stand-in for the device node ------------------------------------------- */

#define FAKE_DONE_MAX 512

struct fake {
    /* how it is set up */
    const char *present[3]; /* nodes that can be opened             */
    const uint8_t *desc[3]; /* and the descriptor each one shows    */
    size_t desc_len[3];
    int fs_open_errno;      /* fail USB_FS_OPEN with this ...       */
    int fs_open_fail_slot;  /* ... on this slot                     */
    int control_errno;
    int out_start_errno;
    int out_status;
    bool out_hangs;
    bool reads_fail_at_once; /* every read completes with an error  */

    /* what was done to it */
    char tried[16][24];
    int n_tried;
    int cur; /* index into present of the open node, -1 if none */
    int closes, uninits, fs_inits;
    bool fs_ready;
    int descriptors_read;
    int controls;
    int controls_before_descriptor;
    uint8_t last_control[8];
    uint8_t control_data[300];
    size_t control_len;
    bool slot_open[BT_USB_SLOTS];
    uint8_t slot_ep[BT_USB_SLOTS];
    uint32_t slot_size[BT_USB_SLOTS];
    bool pending[BT_USB_SLOTS];
    uint8_t *buf[BT_USB_SLOTS];
    unsigned flags[BT_USB_SLOTS];
    uint32_t timeout[BT_USB_SLOTS];
    unsigned starts[BT_USB_SLOTS];
    unsigned total_starts;
    uint8_t out_data[1100];
    size_t out_len;
    struct {
        unsigned slot;
        int status;
        uint32_t actual;
    } done[FAKE_DONE_MAX];
    int done_head, done_n;
    uint64_t now;
    uint64_t slept, waited;
    bool forbidden; /* an endpoint of function 1 was asked for */
};

static void fake_done(struct fake *f, unsigned slot, int status, uint32_t actual)
{
    int at = (f->done_head + f->done_n) % FAKE_DONE_MAX;

    if (f->done_n == FAKE_DONE_MAX)
        return;
    f->done[at].slot = slot;
    f->done[at].status = status;
    f->done[at].actual = actual;
    f->done_n++;
    f->pending[slot] = false;
}

static int fake_open(void *ctx, const char *node)
{
    struct fake *f = ctx;

    if (f->n_tried < 16)
        snprintf(f->tried[f->n_tried++], 24, "%s", node);
    for (int i = 0; i < 3; i++) {
        if (f->present[i] && strcmp(f->present[i], node) == 0) {
            f->cur = i;
            return 0;
        }
    }
    return -ENOENT;
}

static void fake_close(void *ctx)
{
    struct fake *f = ctx;

    if (f->cur < 0)
        return;
    if (f->fs_ready)
        f->uninits++;
    f->fs_ready = false;
    f->cur = -1;
    f->closes++;
    memset(f->slot_open, 0, sizeof f->slot_open);
    memset(f->pending, 0, sizeof f->pending);
    f->done_n = 0;
}

static int fake_descriptor(void *ctx, uint8_t *buf, size_t cap)
{
    struct fake *f = ctx;
    size_t n = f->desc_len[f->cur] < cap ? f->desc_len[f->cur] : cap;

    f->descriptors_read++;
    memcpy(buf, f->desc[f->cur], n);
    return (int)n;
}

static int fake_fs_init(void *ctx, unsigned slots)
{
    struct fake *f = ctx;

    f->fs_inits++;
    f->fs_ready = true;
    return slots == BT_USB_SLOTS ? 0 : -EINVAL;
}

static int fake_fs_open(void *ctx, unsigned slot, uint8_t endpoint, uint32_t size)
{
    struct fake *f = ctx;

    if (endpoint == 0x85 || endpoint == 0x84 || endpoint == 0x04)
        f->forbidden = true;
    if (f->fs_open_errno && (int)slot == f->fs_open_fail_slot)
        return -f->fs_open_errno;
    f->slot_open[slot] = true;
    f->slot_ep[slot] = endpoint;
    f->slot_size[slot] = size;
    return 0;
}

static int fake_fs_start(void *ctx, unsigned slot, uint8_t *buf, uint32_t len, unsigned flags,
                         uint32_t timeout_ms)
{
    struct fake *f = ctx;

    if (!f->slot_open[slot] || f->pending[slot])
        return -EBUSY;
    f->starts[slot]++;
    f->total_starts++;
    f->flags[slot] = flags;
    f->timeout[slot] = timeout_ms;
    f->buf[slot] = buf;
    if (slot == BT_USB_SLOT_OUT) {
        if (f->out_start_errno)
            return -f->out_start_errno;
        memcpy(f->out_data, buf, len);
        f->out_len = len;
        f->pending[slot] = true;
        if (!f->out_hangs)
            fake_done(f, slot, f->out_status, len);
        return 0;
    }
    f->pending[slot] = true;
    if (f->reads_fail_at_once)
        fake_done(f, slot, 5 /* some error that is not a stall */, 0);
    return 0;
}

static int fake_fs_complete(void *ctx, unsigned *slot, int *status, uint32_t *actual)
{
    struct fake *f = ctx;

    if (f->done_n == 0)
        return -EBUSY;
    *slot = f->done[f->done_head].slot;
    *status = f->done[f->done_head].status;
    *actual = f->done[f->done_head].actual;
    f->done_head = (f->done_head + 1) % FAKE_DONE_MAX;
    f->done_n--;
    return 0;
}

static int fake_control(void *ctx, uint8_t type, uint8_t request, uint16_t value, uint16_t index,
                        const uint8_t *data, uint16_t len)
{
    struct fake *f = ctx;

    f->controls++;
    if (f->descriptors_read == 0)
        f->controls_before_descriptor++;
    f->last_control[0] = type;
    f->last_control[1] = request;
    f->last_control[2] = (uint8_t)value;
    f->last_control[3] = (uint8_t)(value >> 8);
    f->last_control[4] = (uint8_t)index;
    f->last_control[5] = (uint8_t)(index >> 8);
    f->last_control[6] = (uint8_t)len;
    f->last_control[7] = (uint8_t)(len >> 8);
    memcpy(f->control_data, data, len);
    f->control_len = len;
    return f->control_errno ? -f->control_errno : 0;
}

static void fake_wait(void *ctx, uint32_t ms)
{
    struct fake *f = ctx;

    if (f->done_n == 0) {
        f->now += ms;
        f->waited += ms;
    }
}

static void fake_sleep(void *ctx, uint32_t ms)
{
    struct fake *f = ctx;

    f->now += ms;
    f->slept += ms;
}

static uint64_t fake_now(void *ctx)
{
    return ((struct fake *)ctx)->now;
}

/* a finished read on an endpoint: into the first slot pending there */
static bool fake_read_done(struct fake *f, uint8_t endpoint, const uint8_t *data, size_t len,
                           int status)
{
    for (unsigned s = 0; s < BT_USB_SLOT_OUT; s++) {
        if (f->slot_open[s] && f->slot_ep[s] == endpoint && f->pending[s]) {
            if (len)
                memcpy(f->buf[s], data, len);
            fake_done(f, s, status, (uint32_t)len);
            return true;
        }
    }
    return false;
}

/* ---- descriptors ------------------------------------------------------------------ */

static size_t put_config(uint8_t *d, size_t at)
{
    static const uint8_t c[9] = {9, 2, 0, 0, 2, 1, 0, 0xC0, 50};
    memcpy(d + at, c, 9);
    return at + 9;
}

static size_t put_interface(uint8_t *d, size_t at, uint8_t number, uint8_t alt)
{
    const uint8_t i[9] = {9, 4, number, alt, 3, 0xE0, 0x01, 0x01, 0};
    memcpy(d + at, i, 9);
    return at + 9;
}

static size_t put_endpoint(uint8_t *d, size_t at, uint8_t address, uint8_t type)
{
    const uint8_t e[7] = {7, 5, address, type, 64, 0, 1};
    memcpy(d + at, e, 7);
    return at + 7;
}

/* the chip as the console shows it, with function 0 on a given interface */
static size_t chip_descriptor(uint8_t *d, uint8_t function0)
{
    size_t at = put_config(d, 0);

    at = put_interface(d, at, function0, 0);
    at = put_endpoint(d, at, 0x82, 3);
    at = put_endpoint(d, at, 0x81, 2);
    at = put_endpoint(d, at, 0x01, 2);
    at = put_interface(d, at, (uint8_t)(function0 + 1), 0);
    at = put_endpoint(d, at, 0x85, 3);
    at = put_endpoint(d, at, 0x84, 2);
    at = put_endpoint(d, at, 0x04, 2);
    return at;
}

static uint8_t chip[128];
static size_t chip_len;
static uint8_t dongle[128]; /* an ordinary one-controller Bluetooth dongle */
static size_t dongle_len;

static void make_descriptors(void)
{
    chip_len = chip_descriptor(chip, 3);
    dongle_len = put_config(dongle, 0);
    dongle_len = put_interface(dongle, dongle_len, 0, 0);
    dongle_len = put_endpoint(dongle, dongle_len, 0x82, 3);
    dongle_len = put_endpoint(dongle, dongle_len, 0x81, 2);
    dongle_len = put_endpoint(dongle, dongle_len, 0x01, 2);
}

/* ---- fixture ----------------------------------------------------------------------- */

static struct fake fk;
static bt_usb usb;
static bt_transport tp;
static struct {
    int events, acl;
    uint8_t last[1100];
    size_t last_len;
} got;

static void on_rx(void *arg, bt_rx_kind kind, const uint8_t *data, size_t len)
{
    (void)arg;
    if (kind == BT_RX_EVENTS)
        got.events++;
    else
        got.acl++;
    memcpy(got.last, data, len);
    got.last_len = len;
}

static void setup(void)
{
    static const bt_ugen k = {
        .ctx = &fk,
        .open = fake_open,
        .close = fake_close,
        .config_descriptor = fake_descriptor,
        .fs_init = fake_fs_init,
        .fs_open = fake_fs_open,
        .fs_start = fake_fs_start,
        .fs_complete = fake_fs_complete,
        .control_out = fake_control,
        .wait = fake_wait,
        .sleep = fake_sleep,
        .now_ms = fake_now,
    };

    make_descriptors();
    memset(&fk, 0, sizeof fk);
    memset(&got, 0, sizeof got);
    fk.cur = -1;
    fk.now = 5000;
    fk.present[0] = "/dev/ugen0.2";
    fk.desc[0] = chip;
    fk.desc_len[0] = chip_len;
    bt_usb_init(&usb, &k, NULL, NULL);
    tp = bt_usb_transport(&usb);
}

/* ---- tests ------------------------------------------------------------------------- */

static void test_descriptor_rules(void)
{
    uint8_t d[160], iface = 0xEE;
    size_t n;

    make_descriptors();
    CHECK(bt_usb_find_function(chip, chip_len, &iface));
    CHECK_EQ(iface, 3);
    n = chip_descriptor(d, 0);
    CHECK(bt_usb_find_function(d, n, &iface));
    CHECK_EQ(iface, 0);

    /* no second controller: not the console's chip */
    CHECK(!bt_usb_find_function(dongle, dongle_len, &iface));

    /* the three endpoints must all be there, with the right types */
    n = put_config(d, 0);
    n = put_interface(d, n, 0, 0);
    n = put_endpoint(d, n, 0x82, 2); /* events endpoint as bulk */
    n = put_endpoint(d, n, 0x81, 2);
    n = put_endpoint(d, n, 0x01, 2);
    n = put_interface(d, n, 1, 0);
    n = put_endpoint(d, n, 0x85, 3);
    CHECK(!bt_usb_find_function(d, n, &iface));

    n = put_config(d, 0);
    n = put_interface(d, n, 0, 0);
    n = put_endpoint(d, n, 0x82, 3);
    n = put_endpoint(d, n, 0x81, 2); /* no 0x01 */
    n = put_interface(d, n, 1, 0);
    n = put_endpoint(d, n, 0x85, 3);
    CHECK(!bt_usb_find_function(d, n, &iface));

    /* only alternate setting 0 counts */
    n = put_config(d, 0);
    n = put_interface(d, n, 0, 1);
    n = put_endpoint(d, n, 0x82, 3);
    n = put_endpoint(d, n, 0x81, 2);
    n = put_endpoint(d, n, 0x01, 2);
    n = put_interface(d, n, 1, 0);
    n = put_endpoint(d, n, 0x85, 3);
    CHECK(!bt_usb_find_function(d, n, &iface));

    /* the three spread over two interfaces do not make one function */
    n = put_config(d, 0);
    n = put_interface(d, n, 0, 0);
    n = put_endpoint(d, n, 0x82, 3);
    n = put_interface(d, n, 1, 0);
    n = put_endpoint(d, n, 0x81, 2);
    n = put_endpoint(d, n, 0x01, 2);
    n = put_endpoint(d, n, 0x85, 3);
    CHECK(!bt_usb_find_function(d, n, &iface));

    /* 0x85 must be an interrupt endpoint */
    n = put_config(d, 0);
    n = put_interface(d, n, 0, 0);
    n = put_endpoint(d, n, 0x82, 3);
    n = put_endpoint(d, n, 0x81, 2);
    n = put_endpoint(d, n, 0x01, 2);
    n = put_interface(d, n, 1, 0);
    n = put_endpoint(d, n, 0x85, 2);
    CHECK(!bt_usb_find_function(d, n, &iface));

    /* a zero length stops the walk; so does an entry that runs past the end */
    memcpy(d, chip, chip_len);
    d[9] = 0;
    CHECK(!bt_usb_find_function(d, chip_len, &iface));
    memcpy(d, chip, chip_len);
    d[9] = 200;
    CHECK(!bt_usb_find_function(d, chip_len, &iface));
    /* cut short anywhere: no crash, and no match once 0x85 is cut away */
    for (size_t cut = 0; cut < chip_len; cut++)
        CHECK(!bt_usb_find_function(chip, cut, &iface) || cut >= chip_len - 14);
    CHECK(!bt_usb_find_function(chip, chip_len - 15, &iface));
}

static void test_open_takes_the_chip(void)
{
    unsigned events = 0, acl_in = 0, out = 0;

    setup();
    CHECK_EQ(tp.open(tp.ctx, on_rx, NULL), BT_TP_OK);
    CHECK_EQ(fk.n_tried, 1);
    CHECK(strcmp(fk.tried[0], "/dev/ugen0.2") == 0);
    CHECK_EQ(usb.interface, 3);
    CHECK_EQ(fk.fs_inits, 1);
    for (unsigned s = 0; s < BT_USB_SLOTS; s++) {
        CHECK(fk.slot_open[s]);
        CHECK_EQ(fk.slot_size[s], 1024);
        events += fk.slot_ep[s] == 0x82;
        acl_in += fk.slot_ep[s] == 0x81;
        out += fk.slot_ep[s] == 0x01;
        if (fk.slot_ep[s] != 0x01) {
            /* every read is queued from the start, short transfers allowed, no timeout */
            CHECK(fk.pending[s]);
            CHECK_EQ(fk.flags[s], BT_UGEN_SHORT_OK);
            CHECK_EQ(fk.timeout[s], 0);
        }
    }
    CHECK_EQ(events, 48);
    CHECK_EQ(acl_in, 16);
    CHECK_EQ(out, 1);
    CHECK(!fk.pending[BT_USB_SLOT_OUT]);
    /* opening sends nothing, and function 1 is left alone */
    CHECK_EQ(fk.controls, 0);
    CHECK(!fk.forbidden);
    tp.close(tp.ctx);
    CHECK_EQ(fk.uninits, 1);
    CHECK_EQ(fk.closes, 1);
}

static void test_open_looks_only_where_allowed(void)
{
    static const char *const order[5] = {"/dev/ugen0.2", "/dev/ugen0.3", "/dev/ugen0.4",
                                         "/dev/ugen1.2", "/dev/ugen1.3"};

    /* nothing there at all: the five nodes, in order, and no others */
    setup();
    fk.present[0] = NULL;
    CHECK_EQ(tp.open(tp.ctx, on_rx, NULL), BT_TP_UNAVAILABLE);
    CHECK_EQ(fk.n_tried, 5);
    for (int i = 0; i < 5; i++)
        CHECK(strcmp(fk.tried[i], order[i]) == 0);
    CHECK_EQ(fk.controls, 0);
    CHECK_EQ(fk.fs_inits, 0);

    /* another device sits at ugen0.2: it is closed untouched, the chip is found later */
    setup();
    fk.desc[0] = dongle;
    fk.desc_len[0] = dongle_len;
    fk.present[1] = "/dev/ugen1.2";
    fk.desc[1] = chip;
    fk.desc_len[1] = chip_len;
    CHECK_EQ(tp.open(tp.ctx, on_rx, NULL), BT_TP_OK);
    CHECK_EQ(fk.n_tried, 4);
    CHECK(strcmp(usb.node, "/dev/ugen1.2") == 0);
    CHECK_EQ(fk.closes, 1);   /* the dongle */
    CHECK_EQ(fk.uninits, 0);  /* which never had its slots set up */
    CHECK_EQ(fk.fs_inits, 1); /* only the chip */
    CHECK_EQ(fk.controls, 0);
    tp.close(tp.ctx);

    /* only a wrong device anywhere: nothing is ever sent to it */
    setup();
    fk.desc[0] = dongle;
    fk.desc_len[0] = dongle_len;
    CHECK_EQ(tp.open(tp.ctx, on_rx, NULL), BT_TP_UNAVAILABLE);
    CHECK_EQ(fk.controls, 0);
    CHECK_EQ(fk.fs_inits, 0);
    CHECK_EQ(fk.total_starts, 0);
    CHECK_EQ(tp.send_command(tp.ctx, (const uint8_t *)"\x09\x10\x00", 3), BT_TP_FAIL);
    CHECK_EQ(fk.controls, 0);
}

static void test_open_busy_then_free(void)
{
    /* another copy of the app still holds the chip: USB_FS_OPEN says ENOMEM */
    setup();
    fk.fs_open_errno = ENOMEM;
    fk.fs_open_fail_slot = 5;
    CHECK_EQ(tp.open(tp.ctx, on_rx, NULL), BT_TP_UNAVAILABLE);
    CHECK_EQ(fk.closes, 1);
    CHECK_EQ(fk.uninits, 1); /* the slots that were set up are let go */
    CHECK_EQ(fk.cur, -1);
    CHECK_EQ(fk.total_starts, 0);
    /* a moment later it is free */
    fk.fs_open_errno = 0;
    CHECK_EQ(tp.open(tp.ctx, on_rx, NULL), BT_TP_OK);
    CHECK_EQ(fk.total_starts, 64);
    tp.close(tp.ctx);
}

static void test_command_is_a_class_request(void)
{
    static const uint8_t cmd[] = {0x01, 0x0C, 0x08, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x1F, 0x00, 0x20};

    setup();
    tp.open(tp.ctx, on_rx, NULL);
    CHECK_EQ(tp.send_command(tp.ctx, cmd, sizeof cmd), BT_TP_OK);
    CHECK_EQ(fk.controls, 1);
    CHECK_EQ(fk.controls_before_descriptor, 0);
    CHECK_EQ(fk.last_control[0], 0x20); /* host to device, class, recipient device */
    CHECK_EQ(fk.last_control[1], 0);
    CHECK_EQ(fk.last_control[2] | (fk.last_control[3] << 8), 0);
    CHECK_EQ(fk.last_control[4] | (fk.last_control[5] << 8), 3); /* function 0's interface */
    CHECK_EQ(fk.last_control[6] | (fk.last_control[7] << 8), sizeof cmd);
    CHECK_EQ(fk.control_len, sizeof cmd);
    CHECK_MEM(fk.control_data, cmd, sizeof cmd);
    tp.close(tp.ctx);
}

static void test_command_refusals(void)
{
    static const uint8_t cmd[] = {0x09, 0x10, 0x00};
    static const int retry[] = {EINTR, EAGAIN, EBUSY};
    static const int gone[] = {ENOTTY, EIO, ENXIO, ENODEV, EINVAL};

    setup();
    tp.open(tp.ctx, on_rx, NULL);
    /* these only mean "try again" */
    for (size_t i = 0; i < 3; i++) {
        fk.control_errno = retry[i];
        CHECK_EQ(tp.send_command(tp.ctx, cmd, 3), BT_TP_FAIL);
    }
    /* anything else: the device itself refuses, it has been taken away */
    for (size_t i = 0; i < 5; i++) {
        fk.control_errno = gone[i];
        CHECK_EQ(tp.send_command(tp.ctx, cmd, 3), BT_TP_GONE);
    }
    fk.control_errno = 0;
    CHECK_EQ(tp.send_command(tp.ctx, cmd, 3), BT_TP_OK);
    tp.close(tp.ctx);
}

static void test_acl_write(void)
{
    static const uint8_t pkt[] = {0x40, 0x00, 0x03, 0x00, 0xAA, 0xBB, 0xCC};
    static const int gone[] = {ENOTTY, ENXIO, ENODEV};

    setup();
    tp.open(tp.ctx, on_rx, NULL);
    CHECK_EQ(tp.send_acl(tp.ctx, pkt, sizeof pkt), BT_TP_OK);
    CHECK_EQ(fk.out_len, sizeof pkt);
    CHECK_MEM(fk.out_data, pkt, sizeof pkt);
    CHECK_EQ(fk.timeout[BT_USB_SLOT_OUT], 2000);
    CHECK_EQ(fk.flags[BT_USB_SLOT_OUT], 0);
    CHECK_EQ(fk.slot_ep[BT_USB_SLOT_OUT], 0x01);

    /* the device refusing the write means it is gone */
    for (size_t i = 0; i < 3; i++) {
        fk.out_start_errno = gone[i];
        CHECK_EQ(tp.send_acl(tp.ctx, pkt, sizeof pkt), BT_TP_GONE);
    }
    /* any other failure to queue it does not */
    fk.out_start_errno = EIO;
    CHECK_EQ(tp.send_acl(tp.ctx, pkt, sizeof pkt), BT_TP_FAIL);
    fk.out_start_errno = 0;

    /* a transfer that timed out or failed is not "gone" either */
    fk.out_status = BT_USB_TIMED_OUT;
    CHECK_EQ(tp.send_acl(tp.ctx, pkt, sizeof pkt), BT_TP_FAIL);
    fk.out_status = 13;
    CHECK_EQ(tp.send_acl(tp.ctx, pkt, sizeof pkt), BT_TP_FAIL);
    fk.out_status = 0;
    CHECK_EQ(tp.send_acl(tp.ctx, pkt, sizeof pkt), BT_TP_OK);
    CHECK_EQ(fk.flags[BT_USB_SLOT_OUT], 0);
    tp.close(tp.ctx);
}

static void test_acl_write_stall_is_cleared_once(void)
{
    static const uint8_t pkt[] = {0x40, 0x00, 0x01, 0x00, 0x55};

    setup();
    tp.open(tp.ctx, on_rx, NULL);
    fk.out_status = BT_USB_STALLED;
    CHECK_EQ(tp.send_acl(tp.ctx, pkt, sizeof pkt), BT_TP_FAIL);
    CHECK_EQ(fk.flags[BT_USB_SLOT_OUT], 0);
    fk.out_status = 0;
    CHECK_EQ(tp.send_acl(tp.ctx, pkt, sizeof pkt), BT_TP_OK);
    CHECK_EQ(fk.flags[BT_USB_SLOT_OUT], BT_UGEN_CLEAR_STALL); /* the next one clears the halt */
    CHECK_EQ(tp.send_acl(tp.ctx, pkt, sizeof pkt), BT_TP_OK);
    CHECK_EQ(fk.flags[BT_USB_SLOT_OUT], 0); /* and only that one */
    CHECK_EQ(usb.ct.stalls, 1);
    tp.close(tp.ctx);
}

static void test_acl_write_waits_for_the_one_before(void)
{
    static const uint8_t pkt[] = {0x40, 0x00, 0x01, 0x00, 0x55};
    uint64_t t0;

    setup();
    tp.open(tp.ctx, on_rx, NULL);
    fk.out_hangs = true;
    t0 = fk.now;
    CHECK_EQ(tp.send_acl(tp.ctx, pkt, sizeof pkt), BT_TP_FAIL);
    CHECK(fk.now - t0 >= 2000 && fk.now - t0 <= 3000); /* bounded */
    /* still stuck: the next write waits for it, bounded again, and queues nothing on top */
    t0 = fk.now;
    CHECK_EQ(fk.starts[BT_USB_SLOT_OUT], 1);
    CHECK_EQ(tp.send_acl(tp.ctx, pkt, sizeof pkt), BT_TP_FAIL);
    CHECK_EQ(fk.starts[BT_USB_SLOT_OUT], 1);
    CHECK(fk.now - t0 >= 2000 && fk.now - t0 <= 3000);
    /* it finally finishes; writing works again */
    fk.out_hangs = false;
    fake_done(&fk, BT_USB_SLOT_OUT, 0, sizeof pkt);
    CHECK_EQ(tp.send_acl(tp.ctx, pkt, sizeof pkt), BT_TP_OK);
    CHECK_EQ(fk.starts[BT_USB_SLOT_OUT], 2);
    tp.close(tp.ctx);
}

static void test_reads_are_delivered_and_requeued(void)
{
    /* two events back to back in one transfer: handed over whole, for the stack to split */
    static const uint8_t two[] = {0x0E, 0x04, 0x01, 0x09, 0x10, 0x00, 0x13, 0x05, 0x01, 0x40, 0x00,
                                  0x01, 0x00};
    static const uint8_t acl[] = {0x40, 0x20, 0x03, 0x00, 0x01, 0x02, 0x03};
    unsigned before;

    setup();
    tp.open(tp.ctx, on_rx, NULL);
    before = fk.total_starts;
    CHECK(fake_read_done(&fk, 0x82, two, sizeof two, 0));
    tp.wait(tp.ctx, 100);
    CHECK_EQ(got.events, 1);
    CHECK_EQ(got.last_len, sizeof two);
    CHECK_MEM(got.last, two, sizeof two);
    CHECK_EQ(fk.total_starts, before + 1); /* queued again at once */
    CHECK(fk.pending[0]);

    CHECK(fake_read_done(&fk, 0x81, acl, sizeof acl, 0));
    tp.wait(tp.ctx, 100);
    CHECK_EQ(got.acl, 1);
    CHECK_EQ(got.last_len, sizeof acl);

    /* with nothing to receive, the wait lasts its time and no longer */
    {
        uint64_t t0 = fk.now;
        tp.wait(tp.ctx, 250);
        CHECK_EQ(fk.now - t0, 250);
        CHECK_EQ(got.events + got.acl, 2);
    }
    /* reads that finish while an ACL write is under way are not lost */
    CHECK(fake_read_done(&fk, 0x82, two, sizeof two, 0));
    CHECK_EQ(tp.send_acl(tp.ctx, acl, sizeof acl), BT_TP_OK);
    CHECK_EQ(got.events, 2);
    for (unsigned s = 0; s < BT_USB_SLOT_OUT; s++)
        CHECK(fk.pending[s]);
    tp.close(tp.ctx);
}

static void test_read_stall_is_cleared_once(void)
{
    static const uint8_t ev[] = {0x10, 0x01, 0x00};

    setup();
    tp.open(tp.ctx, on_rx, NULL);
    CHECK(fake_read_done(&fk, 0x82, NULL, 0, BT_USB_STALLED));
    tp.wait(tp.ctx, 10);
    CHECK_EQ(got.events, 0);
    CHECK_EQ(usb.ct.stalls, 1);
    /* slot 0 was the stalled one: requeued with the clear-stall flag */
    CHECK(fk.pending[0]);
    CHECK_EQ(fk.flags[0], BT_UGEN_SHORT_OK | BT_UGEN_CLEAR_STALL);
    CHECK(fake_read_done(&fk, 0x82, ev, sizeof ev, 0));
    tp.wait(tp.ctx, 10);
    CHECK_EQ(got.events, 1);
    CHECK_EQ(fk.flags[0], BT_UGEN_SHORT_OK); /* once only */
    tp.close(tp.ctx);
}

static void test_dead_device_does_not_spin(void)
{
    uint64_t t0;
    unsigned before;

    setup();
    tp.open(tp.ctx, on_rx, NULL);
    /* every read now fails the moment it is queued, forever */
    fk.reads_fail_at_once = true;
    for (unsigned s = 0; s < BT_USB_SLOT_OUT; s++)
        fake_done(&fk, s, 5, 0);
    t0 = fk.now;
    before = fk.total_starts;
    tp.wait(tp.ctx, 400);
    CHECK_EQ(fk.now - t0, 400);                /* the time passes ...          */
    CHECK(fk.total_starts - before < 500);     /* ... without a storm of reads */
    CHECK_EQ(got.events + got.acl, 0);
    tp.close(tp.ctx);
}

static void test_closed_transport(void)
{
    static const uint8_t cmd[] = {0x09, 0x10, 0x00};
    uint64_t t0;

    setup();
    /* never opened: nothing reaches the device, and a wait is a plain delay */
    CHECK_EQ(tp.send_command(tp.ctx, cmd, 3), BT_TP_FAIL);
    CHECK_EQ(tp.send_acl(tp.ctx, cmd, 3), BT_TP_FAIL);
    t0 = fk.now;
    tp.wait(tp.ctx, 300);
    CHECK_EQ(fk.now - t0, 300);
    CHECK_EQ(fk.controls, 0);
    CHECK_EQ(fk.n_tried, 0);
    tp.close(tp.ctx); /* harmless */
    CHECK_EQ(fk.closes, 0);
}

/* The whole stack on this transport: with every answer lost, bring-up must
 * still succeed on the defaults, and must send exactly its four commands. */
static void test_bring_up_survives_silence(void)
{
    bt_host *h;

    setup();
    h = bt_host_new(&tp, NULL, NULL);
    CHECK_EQ(bt_open(h), BT_OK);
    CHECK(bt_is_open(h));
    CHECK_EQ(bt_acl_length(h), 27);
    CHECK_EQ(fk.controls, 4 * 3); /* four commands, three sends each */
    CHECK_EQ(fk.controls_before_descriptor, 0);
    CHECK_EQ(bt_get_counters(h)->commands_unanswered, 4);
    /* the last one sent was LE Read Buffer Size; none was HCI Reset */
    CHECK_EQ(fk.control_data[0] | (fk.control_data[1] << 8), 0x2002);
    CHECK(!fk.forbidden);
    bt_host_free(h);
    CHECK_EQ(fk.uninits, 1);
}

/* The device refusing bring-up is the one thing that fails it. */
static void test_bring_up_on_a_stale_node(void)
{
    bt_host *h;

    setup();
    fk.control_errno = ENOTTY;
    h = bt_host_new(&tp, NULL, NULL);
    CHECK_EQ(bt_open(h), BT_ERR_GONE);
    CHECK(!bt_is_open(h));
    CHECK_EQ(fk.controls, 1); /* no command is attempted once it is gone */
    CHECK_EQ(fk.closes, 1);
    fk.control_errno = 0;
    CHECK_EQ(bt_open(h), BT_OK);
    bt_host_free(h);
}

int main(void)
{
    RUN(test_descriptor_rules);
    RUN(test_open_takes_the_chip);
    RUN(test_open_looks_only_where_allowed);
    RUN(test_open_busy_then_free);
    RUN(test_command_is_a_class_request);
    RUN(test_command_refusals);
    RUN(test_acl_write);
    RUN(test_acl_write_stall_is_cleared_once);
    RUN(test_acl_write_waits_for_the_one_before);
    RUN(test_reads_are_delivered_and_requeued);
    RUN(test_read_stall_is_cleared_once);
    RUN(test_dead_device_does_not_spin);
    RUN(test_closed_transport);
    RUN(test_bring_up_survives_silence);
    RUN(test_bring_up_on_a_stale_node);
    return tk_finish("test_usb");
}
