/*
 * From "nothing" to "the device answers": open the controller, scan, choose,
 * connect, secure the link, find the Lorax service, unlock it.
 *
 * A connect attempt either ends with the device remembered and in use, or
 * leaves everything that is remembered exactly as it was.
 */
#include <stdio.h>
#include <string.h>

#include "peak_internal.h"

#define SCAN_MS 15000        /* the longest a scan listens                      */
#define SCAN_AFTER_FIRST 4000 /* once a Puffco was heard, for a second one, and
                               * for names, which come in reports of their own */
#define SCAN_SLICE 250
#define PUFF_CORP 0x0C03 /* Bluetooth SIG company identifier */

/* The service and its characteristics, least significant byte first. */
/* e276967f-ea8a-478a-a92e-d78f5dd15dd5 */
static const uint8_t U_SERVICE[16] = {0xD5, 0x5D, 0xD1, 0x5D, 0x8F, 0xD7, 0x2E, 0xA9,
                                      0x8A, 0x47, 0x8A, 0xEA, 0x7F, 0x96, 0x76, 0xE2};
/* 05434bca-cc7f-4ef6-bbb3-b1c520b9800c */
static const uint8_t U_VERSION[16] = {0x0C, 0x80, 0xB9, 0x20, 0xC5, 0xB1, 0xB3, 0xBB,
                                      0xF6, 0x4E, 0x7F, 0xCC, 0xCA, 0x4B, 0x43, 0x05};
/* 60133d5c-5727-4f2c-9697-d842c5292a3c */
static const uint8_t U_COMMAND[16] = {0x3C, 0x2A, 0x29, 0xC5, 0x42, 0xD8, 0x97, 0x96,
                                      0x2C, 0x4F, 0x27, 0x57, 0x5C, 0x3D, 0x13, 0x60};
/* 8dc5ec05-8f7d-45ad-99db-3fbde65dbd9c */
static const uint8_t U_REPLY[16] = {0x9C, 0xBD, 0x5D, 0xE6, 0xBD, 0x3F, 0xDB, 0x99,
                                    0xAD, 0x45, 0x7D, 0x8F, 0x05, 0xEC, 0xC5, 0x8D};
/* 43312cd1-7d34-46ce-a7d3-0a98fd9b4cb8 */
static const uint8_t U_EVENT[16] = {0xB8, 0x4C, 0x9B, 0xFD, 0x98, 0x0A, 0xD3, 0xA7,
                                    0xCE, 0x46, 0x34, 0x7D, 0xD1, 0x2C, 0x31, 0x43};

const char *peak_outcome_name(peak_outcome o)
{
    static const char *const names[] = {
        "connected",   "controller unavailable", "nothing heard", "no Puffco heard", "choice offered",
        "unreachable", "pairing required",       "no Lorax service", "unlock rejected",
    };

    return (unsigned)o < sizeof names / sizeof names[0] ? names[o] : "?";
}

void peak_link_init(peak_link *l, bt_host *bt, const peak_log *log, peak_store *store)
{
    memset(l, 0, sizeof *l);
    l->bt = bt;
    l->log = log;
    l->store = store;
    l->left_handle = -1;
}

static void step(peak_link *l, peak_step s)
{
    if (l->step)
        l->step(l->arg, s);
}

static void address_text(const uint8_t a[6], char out[18])
{
    snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
}

void peak_link_close(peak_link *l)
{
    if (bt_link_up(l->bt))
        bt_disconnect(l->bt);
}

/* Step 1: a controller that works, or false. */
static bool open_controller(peak_link *l)
{
    char text[40];
    int rc;

    if (bt_is_gone(l->bt))
        step(l, PEAK_STEP_REOPENING);
    else if (!bt_is_open(l->bt))
        step(l, PEAK_STEP_OPENING);
    else
        return true;
    rc = bt_open(l->bt);
    if (rc != BT_OK)
        peak_note(l->log, "controller: %s", peak_err_text(rc, text));
    if (rc == BT_OK && l->left_handle >= 0) {
        /* The device is silent while it believes in that link. */
        bt_drop_left_link(l->bt, (uint16_t)l->left_handle);
        l->left_handle = -1;
    }
    return rc == BT_OK;
}

/* ---- scanning -------------------------------------------------------------- */

/* By what the device says it is, never by its name. */
static bool is_puffco(const bt_scan_device *d)
{
    return (d->has_company && d->company == PUFF_CORP) || d->has_uuid;
}

static bool any_puffco(const peak_link *l)
{
    for (int i = 0; i < bt_scan_count(l->bt); i++)
        if (is_puffco(bt_scan_get(l->bt, i)))
            return true;
    return false;
}

static void note_heard(peak_link *l)
{
    peak_note(l->log, "scan: %d devices heard", l->heard);
    for (int i = 0; i < bt_scan_count(l->bt); i++) {
        const bt_scan_device *d = bt_scan_get(l->bt, i);
        char address[18], company[8] = "none", name[BT_NAME_MAX + 1];
        const char *why = "";

        address_text(d->addr, address);
        if (d->has_company)
            snprintf(company, sizeof company, "%04X", d->company);
        peak_text_clean(name, sizeof name, (const uint8_t *)d->name, strlen(d->name));
        if (is_puffco(d))
            why = d->has_company && d->company == PUFF_CORP
                      ? ", a Puffco by its company id"
                      : ", a Puffco by its service UUID";
        peak_note(l->log, "scan: %s type %u, %d dBm, %u reports, name \"%s\", company %s, Lorax UUID %s%s",
                  address, d->addr_type, d->rssi, d->reports, name, company,
                  d->has_uuid ? "yes" : "no", why);
    }
}

static void keep_found(peak_link *l, const bt_scan_device *d)
{
    peak_found f;
    int at;

    memset(&f, 0, sizeof f);
    memcpy(f.address, d->addr, 6);
    f.address_type = d->addr_type;
    f.rssi = d->rssi;
    f.remembered = peak_store_find(l->store, d->addr, d->addr_type) >= 0;
    if (peak_text_clean(f.name, sizeof f.name, (const uint8_t *)d->name, strlen(d->name)) == 0)
        snprintf(f.name, sizeof f.name, "Puffco");

    /* strongest first; a full list loses its weakest */
    at = l->found_count;
    while (at > 0 && l->found[at - 1].rssi < f.rssi)
        at--;
    if (at == PEAK_FOUND_MAX)
        return;
    if (l->found_count < PEAK_FOUND_MAX)
        l->found_count++;
    for (int i = l->found_count - 1; i > at; i--)
        l->found[i] = l->found[i - 1];
    l->found[at] = f;
}

static peak_outcome scan(peak_link *l)
{
    uint64_t end;
    bool heard_one = false;
    char text[40];
    int rc;

    l->found_count = 0;
    l->heard = 0;
    memset(l->found, 0, sizeof l->found);
    step(l, PEAK_STEP_SCANNING);
    rc = bt_scan_start(l->bt, U_SERVICE);
    if (rc != BT_OK) {
        peak_note(l->log, "scan: %s", peak_err_text(rc, text));
        return peak_link_lost(rc) ? PEAK_NO_CONTROLLER : PEAK_NOTHING_HEARD;
    }
    end = bt_now(l->bt) + SCAN_MS;
    while (bt_now(l->bt) < end) {
        uint64_t left = end - bt_now(l->bt);

        rc = bt_scan_listen(l->bt, left < SCAN_SLICE ? (uint32_t)left : SCAN_SLICE);
        if (rc < 0)
            return PEAK_NO_CONTROLLER;
        if (!heard_one && any_puffco(l)) {
            uint64_t enough = bt_now(l->bt) + SCAN_AFTER_FIRST;

            heard_one = true;
            if (enough < end)
                end = enough;
        }
    }
    bt_scan_stop(l->bt);
    l->heard = bt_scan_count(l->bt);
    note_heard(l);
    for (int i = 0; i < bt_scan_count(l->bt); i++)
        if (is_puffco(bt_scan_get(l->bt, i)))
            keep_found(l, bt_scan_get(l->bt, i));
    if (l->found_count > 0)
        return PEAK_CHOICE;
    /* Not one device of any kind: the controller may have been taken away
     * while it listened. The stop just sent would have found out. */
    if (bt_is_gone(l->bt))
        return PEAK_NO_CONTROLLER;
    return l->heard > 0 ? PEAK_NO_PUFFCO : PEAK_NOTHING_HEARD;
}

/* ---- securing the link ------------------------------------------------------- */

/* One attempt at connecting, and what it has learned so far. */
struct attempt {
    peak_remembered d;   /* what will be remembered if it works out */
    bool known;          /* the device was remembered               */
    bool secured;        /* as far as we were told                  */
    bool by_key;         /* ... with the stored key                 */
    bool paired;         /* a pairing was tried in this attempt     */
    bool refused;        /* ... and the device is not in pairing mode */
};

/* Step 5. False when the link is gone. */
static bool pair(peak_link *l, struct attempt *a)
{
    bt_bond bond;
    int rc;

    step(l, PEAK_STEP_PAIRING);
    a->paired = true;
    a->secured = false;
    a->by_key = false;
    rc = bt_pair(l->bt, &bond);
    if (rc == BT_ERR_TIMEOUT)
        rc = bt_pair(l->bt, &bond); /* the link is still there: once more from the top */
    if (rc == BT_OK) {
        a->secured = true;
        a->d.has_key = bond.bonded;
        memcpy(a->d.key, bond.key, 16);
        a->d.ediv = bond.ediv;
        memcpy(a->d.rand, bond.rand, 8);
        a->d.key_size = bond.bonded ? bond.key_size : 0;
        return true;
    }
    if (rc > 0)
        peak_note(l->log, "pairing: refused, reason %02X", (unsigned)rc);
    else
        peak_note(l->log, "pairing: %s", bt_err_name(rc));
    a->refused = rc == BT_SMP_NOT_SUPPORTED;
    /* Why it failed may be that the device has gone without a word. */
    return !peak_link_lost(rc) && !peak_link_lost(bt_link_check(l->bt));
}

/* Steps 4 and 5. False when the link is gone. */
static bool secure(peak_link *l, struct attempt *a)
{
    int rc;

    if (a->d.has_key) {
        step(l, PEAK_STEP_ENCRYPTING);
        rc = bt_encrypt(l->bt, a->d.key, a->d.ediv, a->d.rand, BT_ENC_WAIT_STORED_KEY);
        if (rc < 0)
            return false;
        if (rc == BT_ENC_ON || rc == BT_ENC_PROBABLY_ON) {
            a->secured = a->by_key = true;
            return true;
        }
        peak_note(l->log, "the stored key is no good any more (%d); pairing", rc);
    }
    return pair(l, a);
}

/* ---- the Lorax service ---------------------------------------------------------- */

/* Read the version, which only an encrypted link allows; turn the replies
 * on. stored: the handles are from an earlier connection and may be wrong. */
static int use_handles(peak_link *l, const peak_handles *h, bool stored)
{
    uint8_t v[16];
    size_t n = 0;
    int rc;

    if (h->version) {
        rc = bt_gatt_read(l->bt, h->version, v, sizeof v, &n);
        if (rc == BT_OK)
            peak_note_bytes(l->log, "lorax: protocol version", v, n);
        else if (stored || rc < 0 || bt_att_needs_pairing(rc))
            return rc;
        else
            peak_note(l->log, "lorax: the version cannot be read (ATT error %02X); going on",
                      (unsigned)rc);
    }
    rc = bt_gatt_subscribe(l->bt, h->reply_cccd, false);
    if (rc != BT_OK)
        return rc;
    if (h->event && h->event_cccd) {
        rc = bt_gatt_subscribe(l->bt, h->event_cccd, false);
        if (peak_link_lost(rc))
            return rc;
    }
    return BT_OK;
}

/* Discovery's answers are the longest of all, and so the likeliest to lose a
 * part on every one of the stack's tries; and what is found is kept for
 * good. One more round is worth it, if the link is still there. */
static bool once_more(peak_link *l, int rc)
{
    return rc == BT_ERR_PROTOCOL ||
           (rc == BT_ERR_TIMEOUT && !peak_link_lost(bt_link_check(l->bt)));
}

#define TWICE(call) (once_more(l, rc = (call)) ? (rc = (call)) : rc)

static int discover(peak_link *l, peak_handles *h)
{
    const bt_gatt_char *reply = NULL, *event = NULL;
    uint16_t first = 0, last = 0;
    bt_gatt_char c[24];
    int n = 0, rc;

    memset(h, 0, sizeof *h);
    if (TWICE(bt_gatt_find_service(l->bt, U_SERVICE, &first, &last)) != BT_OK)
        return rc;
    if (TWICE(bt_gatt_find_chars(l->bt, first, last, c, 24, &n)) != BT_OK)
        return rc;
    for (int i = 0; i < n; i++) {
        if (c[i].uuid_len != 16)
            continue;
        if (memcmp(c[i].uuid, U_COMMAND, 16) == 0) {
            h->command = c[i].value_handle;
        } else if (memcmp(c[i].uuid, U_REPLY, 16) == 0) {
            h->reply = c[i].value_handle;
            reply = &c[i];
        } else if (memcmp(c[i].uuid, U_EVENT, 16) == 0) {
            h->event = c[i].value_handle;
            event = &c[i];
        } else if (memcmp(c[i].uuid, U_VERSION, 16) == 0) {
            h->version = c[i].value_handle;
        }
    }
    peak_note(l->log, "lorax: service %04X to %04X; command %04X, reply %04X, event %04X, version %04X",
              first, last, h->command, h->reply, h->event, h->version);
    if (!h->command || !reply)
        return BT_ERR_NOT_FOUND;
    if (TWICE(bt_gatt_find_cccd(l->bt, reply, &h->reply_cccd)) != BT_OK)
        return rc;
    if (event) {
        if (TWICE(bt_gatt_find_cccd(l->bt, event, &h->event_cccd)) != BT_OK)
            h->event_cccd = 0;
        if (peak_link_lost(rc))
            return rc;
    }
    return BT_OK;
}

static bool stored_handles(const peak_handles *h)
{
    return h->command && h->reply && h->reply_cccd;
}

/* Step 7, once: with the stored handles if there are any, else, or if they
 * turn out not to lead anywhere, with fresh ones. */
static int open_lorax(peak_link *l, peak_handles *h)
{
    char text[40];
    int rc;

    if (stored_handles(h)) {
        rc = use_handles(l, h, true);
        if (rc == BT_OK || bt_att_needs_pairing(rc) || peak_link_lost(rc))
            return rc;
        peak_note(l->log, "lorax: the stored handles fail (%s); looking again",
                  rc > 0 ? "ATT error" : peak_err_text(rc, text));
    }
    rc = discover(l, h);
    if (rc == BT_OK)
        rc = use_handles(l, h, false);
    if (rc != BT_OK)
        memset(h, 0, sizeof *h);
    return rc;
}

/* ---- a connect attempt ------------------------------------------------------------- */

/* What a failure of steps 7 and 8 means. */
static peak_outcome judge(const struct attempt *a, int rc, peak_outcome otherwise)
{
    if (rc == BT_ERR_GONE || rc == BT_ERR_CLOSED)
        return PEAK_NO_CONTROLLER;
    if (rc == BT_ERR_LINK_DOWN)
        return PEAK_UNREACHABLE;
    if (a->refused)
        return PEAK_NEEDS_PAIRING; /* a plain link: the device answers nothing on it */
    /* Silence on a link known to be encrypted is bad reception, and says
     * nothing about what the device is or would accept. */
    if (rc == BT_ERR_TIMEOUT && a->secured)
        return PEAK_UNREACHABLE;
    return otherwise;
}

static peak_outcome attempt_steps(peak_link *l, struct attempt *a)
{
    bool stored = stored_handles(&a->d.handles);
    uint16_t seq;
    char text[40];
    int rc;

    step(l, PEAK_STEP_CONNECTING);
    rc = bt_connect(l->bt, a->d.address, a->d.address_type);
    if (rc == BT_ERR_GONE || rc == BT_ERR_CLOSED)
        return PEAK_NO_CONTROLLER;
    if (rc != BT_OK)
        return PEAK_UNREACHABLE;

    if (!secure(l, a))
        return bt_is_gone(l->bt) ? PEAK_NO_CONTROLLER : PEAK_UNREACHABLE;
    bt_att_exchange_mtu(l->bt);

    step(l, PEAK_STEP_SERVICE);
    rc = open_lorax(l, &a->d.handles);
    if (bt_att_needs_pairing(rc) && a->secured && a->by_key && !a->paired) {
        /* The device had turned the key down, and the news was lost. */
        peak_note(l->log, "the link is not encrypted after all; pairing");
        if (!pair(l, a))
            return bt_is_gone(l->bt) ? PEAK_NO_CONTROLLER : PEAK_UNREACHABLE;
        step(l, PEAK_STEP_SERVICE);
        rc = open_lorax(l, &a->d.handles);
    }
    if (rc != BT_OK) {
        peak_note(l->log, "lorax: the service could not be opened: %s",
                  rc > 0 ? "ATT error" : peak_err_text(rc, text));
        return bt_att_needs_pairing(rc) ? PEAK_NEEDS_PAIRING : judge(a, rc, PEAK_NO_SERVICE);
    }

    step(l, PEAK_STEP_UNLOCKING);
    peak_lorax_begin(&l->lorax, l->bt, l->log, a->d.handles.command, a->d.handles.reply);
    rc = peak_lorax_unlock(&l->lorax);
    if (rc == BT_ERR_TIMEOUT && stored && a->secured) {
        /* Handles that have moved can still be there to write to, and lead
         * nowhere. */
        peak_note(l->log, "lorax: no answer through the stored handles; looking again");
        memset(&a->d.handles, 0, sizeof a->d.handles);
        rc = open_lorax(l, &a->d.handles);
        if (rc != BT_OK)
            return judge(a, rc, PEAK_NO_SERVICE);
        seq = l->lorax.seq; /* they count on: the connection is the same */
        peak_lorax_begin(&l->lorax, l->bt, l->log, a->d.handles.command, a->d.handles.reply);
        l->lorax.seq = seq;
        rc = peak_lorax_unlock(&l->lorax);
    }
    if (rc != 0)
        return judge(a, rc, PEAK_UNLOCK_REJECTED);

    /* Name and firmware: nice to have. */
    rc = peak_read_name(&l->lorax, l->name, sizeof l->name);
    if (!peak_link_lost(rc))
        rc = peak_read_firmware(&l->lorax, l->firmware, sizeof l->firmware);
    if (peak_link_lost(rc))
        return bt_is_gone(l->bt) ? PEAK_NO_CONTROLLER : PEAK_UNREACHABLE;
    return PEAK_CONNECTED;
}

static peak_outcome connect_to(peak_link *l, const peak_found *target)
{
    struct attempt a;
    peak_outcome o;
    char address[18];
    int at;

    memset(&a, 0, sizeof a);
    l->peer = *target;
    l->name[0] = 0;
    l->firmware[0] = 0;
    l->bonded = false;
    at = peak_store_find(l->store, target->address, target->address_type);
    if (at >= 0) {
        a.d = l->store->device[at];
        a.known = true;
    }
    memcpy(a.d.address, target->address, 6);
    a.d.address_type = target->address_type;
    address_text(target->address, address);
    peak_note(l->log, "connecting to %s \"%s\" (%s)", address, target->name,
              !a.known ? "new" : a.d.has_key ? "remembered" : "remembered, without a key");

    o = attempt_steps(l, &a);
    bt_log_counters(l->bt);
    if (o != PEAK_CONNECTED) {
        peak_note(l->log, "connecting to %s: %s", address, peak_outcome_name(o));
        peak_link_close(l);
        return o;
    }
    l->bonded = a.d.has_key;
    if (!a.d.has_key)
        peak_note(l->log, "no key came with the pairing: the next connection pairs again");
    if (l->name[0] == 0)
        snprintf(l->name, sizeof l->name, "%s", target->name[0] ? target->name : "Puffco");
    l->store_changed = peak_store_commit(l->store, &a.d);
    return PEAK_CONNECTED;
}

/* ---- the three ways in ---------------------------------------------------------------- */

static bool begin(peak_link *l)
{
    l->store_changed = false;
    peak_link_close(l); /* only one link exists */
    return open_controller(l);
}

peak_outcome peak_link_offer(peak_link *l)
{
    l->found_count = 0;
    return begin(l) ? scan(l) : PEAK_NO_CONTROLLER;
}

peak_outcome peak_link_pick(peak_link *l, const peak_found *pick)
{
    peak_found target = *pick;

    target.name[sizeof target.name - 1] = 0;
    return begin(l) ? connect_to(l, &target) : PEAK_NO_CONTROLLER;
}

peak_outcome peak_link_connect(peak_link *l)
{
    peak_found target;
    peak_outcome o;

    if (!begin(l))
        return PEAK_NO_CONTROLLER;
    memset(&target, 0, sizeof target);
    if (l->store->in_use) {
        memcpy(target.address, l->store->device[0].address, 6);
        target.address_type = l->store->device[0].address_type;
        target.remembered = true;
    } else {
        o = scan(l);
        if (o != PEAK_CHOICE || l->found_count != 1)
            return o;
        target = l->found[0];
    }
    return connect_to(l, &target);
}
