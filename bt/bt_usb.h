/*
 * The transport over the console's Bluetooth chip, as a USB device node.
 *
 * Split in two so that the rules can be tested on a PC:
 *   bt_usb.c      everything that decides: which node, the descriptor test,
 *                 the read slots, stalls, what counts as "taken away".
 *   bt_usb_ps5.c  the FreeBSD ioctls themselves, behind struct bt_ugen.
 *                 Only the PS5 build compiles it.
 *
 * What this code can do to the device is limited to struct bt_ugen. There
 * is no call in it to reset, to set a configuration or an alternate
 * setting, or to detach a driver, and there must never be one.
 */
#ifndef BT_USB_H
#define BT_USB_H

#include "bt.h"

/* Function 0 of the chip: the controller a payload may use. */
#define BT_USB_EP_EVENTS 0x82  /* interrupt in */
#define BT_USB_EP_ACL_IN 0x81  /* bulk in      */
#define BT_USB_EP_ACL_OUT 0x01 /* bulk out     */
/* Function 1 carries the DualSense controllers. Its interrupt endpoint is
 * looked for in the descriptor, as the mark of the right chip, and nothing
 * else is ever done with any of its endpoints. */
#define BT_USB_EP_OTHER_EVENTS 0x85

#define BT_USB_EVENT_READS 48 /* reads kept pending: our share of the traffic */
#define BT_USB_ACL_READS 16
#define BT_USB_SLOTS (BT_USB_EVENT_READS + BT_USB_ACL_READS + 1)
#define BT_USB_SLOT_OUT (BT_USB_SLOTS - 1)
#define BT_USB_BUFFER 1024
#define BT_USB_OUT_TIMEOUT_MS 2000

/* transfer results, numbered as FreeBSD's dev/usb/usbdi.h numbers them */
#define BT_USB_DONE 0
#define BT_USB_TIMED_OUT 20
#define BT_USB_STALLED 22

#define BT_UGEN_SHORT_OK 1    /* an IN transfer may end short            */
#define BT_UGEN_CLEAR_STALL 2 /* clear the endpoint's halt before it    */

/* The ugen device node, reduced to the requests this transport makes.
 * Calls return 0 or a negative errno unless said otherwise. */
typedef struct bt_ugen {
    void *ctx;
    int (*open)(void *ctx, const char *node);
    /* USB_FS_UNINIT if the slots were set up, then close. */
    void (*close)(void *ctx);
    /* The full descriptor of the current configuration; returns its length. */
    int (*config_descriptor)(void *ctx, uint8_t *buf, size_t cap);
    int (*fs_init)(void *ctx, unsigned slots);
    int (*fs_open)(void *ctx, unsigned slot, uint8_t endpoint, uint32_t buffer_size);
    int (*fs_start)(void *ctx, unsigned slot, uint8_t *buf, uint32_t len, unsigned flags,
                    uint32_t timeout_ms);
    /* 0 with one finished transfer filled in; negative when none is left. */
    int (*fs_complete)(void *ctx, unsigned *slot, int *status, uint32_t *actual);
    /* A control transfer with a data stage to the device. */
    int (*control_out)(void *ctx, uint8_t request_type, uint8_t request, uint16_t value,
                       uint16_t index, const uint8_t *data, uint16_t len);
    /* Block until a transfer may have finished, or for ms. */
    void (*wait)(void *ctx, uint32_t ms);
    /* Block for ms, device or no device. */
    void (*sleep)(void *ctx, uint32_t ms);
    uint64_t (*now_ms)(void *ctx);
} bt_ugen;

typedef struct bt_usb_counters {
    uint32_t reads_done;
    uint32_t reads_failed;
    uint32_t stalls;        /* halted endpoints seen, each cleared once    */
    uint32_t start_failures;
    uint32_t writes;
    uint32_t write_failures;
} bt_usb_counters;

typedef struct bt_usb {
    bt_ugen k;
    bt_log_fn log;
    void *log_arg;
    bt_rx_fn rx;
    void *rx_arg;
    bool open;
    uint8_t interface; /* function 0's interface number: wIndex of a command */
    char node[24];
    bool started[BT_USB_SLOTS];
    bool clear_stall[BT_USB_SLOTS];
    bool out_done;
    int out_status;
    unsigned failed_run; /* failed reads in a row, to keep a dead device from spinning us */
    bt_usb_counters ct;
    uint8_t buf[BT_USB_SLOTS][BT_USB_BUFFER];
} bt_usb;

void bt_usb_init(bt_usb *u, const bt_ugen *k, bt_log_fn log, void *log_arg);
bt_transport bt_usb_transport(bt_usb *u);

/* The test a device must pass before anything is sent to it: an interface
 * (alternate setting 0) with 0x82 interrupt, 0x81 bulk and 0x01 bulk, and
 * an interrupt endpoint 0x85 somewhere in the same configuration. */
bool bt_usb_find_function(const uint8_t *descriptor, size_t len, uint8_t *interface_number);

/* The console's transport, ready to hand to bt_host_new. PS5 build only. */
bt_transport bt_ps5_transport(bt_log_fn log, void *log_arg);

#endif
