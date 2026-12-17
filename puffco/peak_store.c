/*
 * The remembered devices, and their file: a few lines of text.
 *
 *   fruitdabs-puffcos 1
 *   device address=C01122334455 type=1 use=1 key=<32 hex digits, or -> ediv=1A2B
 *          rand=<16 hex digits> size=16 handles=0012,0014,0017,0010,0015,0018
 *   end 1
 *
 * (each device on one line). The address is written as people read it, most
 * significant byte first; keys are in the order they travel in. A file that
 * is not exactly like this, from the first line to the last, counts as no
 * file at all: half a list of keys is worth less than none.
 */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "peak_internal.h"

static const char HEADER[] = "fruitdabs-puffcos 1";

/* ---- the list --------------------------------------------------------------- */

int peak_store_find(const peak_store *st, const uint8_t address[6], uint8_t address_type)
{
    for (int i = 0; i < st->count; i++)
        if (st->device[i].address_type == address_type &&
            memcmp(st->device[i].address, address, 6) == 0)
            return i;
    return -1;
}

static bool same_device(const peak_remembered *a, const peak_remembered *b)
{
    const peak_handles *x = &a->handles, *y = &b->handles;

    if (memcmp(a->address, b->address, 6) != 0 || a->address_type != b->address_type ||
        a->has_key != b->has_key)
        return false;
    if (a->has_key && (memcmp(a->key, b->key, 16) != 0 || a->ediv != b->ediv ||
                       memcmp(a->rand, b->rand, 8) != 0 || a->key_size != b->key_size))
        return false;
    return x->command == y->command && x->reply == y->reply && x->event == y->event &&
           x->version == y->version && x->reply_cccd == y->reply_cccd &&
           x->event_cccd == y->event_cccd;
}

bool peak_store_commit(peak_store *st, const peak_remembered *d)
{
    int at = peak_store_find(st, d->address, d->address_type);
    bool changed = at != 0 || !st->in_use || !same_device(&st->device[0], d);

    if (at < 0) {
        if (st->count < PEAK_REMEMBERED_MAX)
            st->count++;
        at = st->count - 1; /* a full list loses the one used longest ago */
    }
    for (; at > 0; at--)
        st->device[at] = st->device[at - 1];
    st->device[0] = *d;
    st->in_use = true;
    return changed;
}

void peak_store_forget(peak_store *st)
{
    if (!st->in_use || st->count < 1)
        return;
    st->count--;
    for (int i = 0; i < st->count; i++)
        st->device[i] = st->device[i + 1];
    memset(&st->device[st->count], 0, sizeof st->device[0]);
    st->in_use = false;
}

/* ---- writing ------------------------------------------------------------------- */

static void put_hex(FILE *f, const uint8_t *p, size_t n, bool reversed)
{
    for (size_t i = 0; i < n; i++)
        fprintf(f, "%02X", p[reversed ? n - 1 - i : i]);
}

static void put_device(FILE *f, const peak_remembered *d, bool in_use)
{
    const peak_handles *h = &d->handles;

    fprintf(f, "device address=");
    put_hex(f, d->address, 6, true);
    fprintf(f, " type=%u use=%u key=", d->address_type, in_use);
    if (d->has_key)
        put_hex(f, d->key, 16, false);
    else
        fputc('-', f);
    fprintf(f, " ediv=%04X rand=", d->ediv);
    put_hex(f, d->rand, 8, false);
    fprintf(f, " size=%u handles=%04X,%04X,%04X,%04X,%04X,%04X\n", d->key_size, h->command,
            h->reply, h->event, h->version, h->reply_cccd, h->event_cccd);
}

bool peak_store_save(const peak_store *st, const char *path)
{
    char temp[512];
    FILE *f;
    bool ok;

    if ((size_t)snprintf(temp, sizeof temp, "%s.new", path) >= sizeof temp)
        return false;
    f = fopen(temp, "wb");
    if (!f)
        return false;
    chmod(temp, 0600); /* the keys in it open the devices */
    fprintf(f, "%s\n", HEADER);
    for (int i = 0; i < st->count; i++)
        put_device(f, &st->device[i], i == 0 && st->in_use);
    fprintf(f, "end %d\n", st->count);
    ok = fflush(f) == 0 && !ferror(f);
    if (ok)
        fsync(fileno(f));
    if (fclose(f) != 0)
        ok = false;
    if (ok && rename(temp, path) == 0)
        return true;
    remove(temp);
    return false;
}

/* ---- reading --------------------------------------------------------------------- */

/* Each reader steps *p over what it took, or fails. */

static bool take_text(const char **p, const char *text)
{
    size_t n = strlen(text);

    if (strncmp(*p, text, n) != 0)
        return false;
    *p += n;
    return true;
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static bool take_hex(const char **p, uint8_t *out, size_t n, bool reversed)
{
    for (size_t i = 0; i < n; i++) {
        int high = hex_digit((*p)[0]);
        int low = high < 0 ? -1 : hex_digit((*p)[1]);

        if (low < 0)
            return false;
        out[reversed ? n - 1 - i : i] = (uint8_t)(high << 4 | low);
        *p += 2;
    }
    return true;
}

static bool take_word(const char **p, uint16_t *out)
{
    uint8_t b[2];

    if (!take_hex(p, b, 2, true))
        return false;
    *out = peak_rd16(b);
    return true;
}

static bool take_number(const char **p, unsigned most, unsigned *out)
{
    unsigned v = 0;
    int digits = 0;

    while (**p >= '0' && **p <= '9' && digits < 4) {
        v = v * 10 + (unsigned)(**p - '0');
        (*p)++;
        digits++;
    }
    *out = v;
    return digits > 0 && v <= most;
}

static bool take_device(const char *p, peak_remembered *d, bool *in_use)
{
    peak_handles *h = &d->handles;
    unsigned type, use, size;

    memset(d, 0, sizeof *d);
    if (!take_text(&p, "device address=") || !take_hex(&p, d->address, 6, true) ||
        !take_text(&p, " type=") || !take_number(&p, 255, &type) || !take_text(&p, " use=") ||
        !take_number(&p, 1, &use) || !take_text(&p, " key="))
        return false;
    d->has_key = *p != '-';
    if (d->has_key ? !take_hex(&p, d->key, 16, false) : !take_text(&p, "-"))
        return false;
    if (!take_text(&p, " ediv=") || !take_word(&p, &d->ediv) || !take_text(&p, " rand=") ||
        !take_hex(&p, d->rand, 8, false) || !take_text(&p, " size=") ||
        !take_number(&p, 16, &size) || !take_text(&p, " handles=") ||
        !take_word(&p, &h->command) || !take_text(&p, ",") || !take_word(&p, &h->reply) ||
        !take_text(&p, ",") || !take_word(&p, &h->event) || !take_text(&p, ",") ||
        !take_word(&p, &h->version) || !take_text(&p, ",") || !take_word(&p, &h->reply_cccd) ||
        !take_text(&p, ",") || !take_word(&p, &h->event_cccd) || *p != 0)
        return false;
    d->address_type = (uint8_t)type;
    d->key_size = (uint8_t)size;
    *in_use = use == 1;
    return true;
}

/* One line without its end. False at the end of the file, for a line too
 * long, and for one that does not end. */
static bool next_line(FILE *f, char *line, size_t cap)
{
    size_t n;

    if (!fgets(line, (int)cap, f))
        return false;
    n = strlen(line);
    if (n == 0 || line[n - 1] != '\n')
        return false;
    line[n - 1] = 0;
    return true;
}

static bool load(peak_store *st, FILE *f)
{
    char line[320];

    if (!next_line(f, line, sizeof line) || strcmp(line, HEADER) != 0)
        return false;
    for (;;) {
        bool in_use;
        const char *p = line;
        unsigned count;

        if (!next_line(f, line, sizeof line))
            return false;
        if (take_text(&p, "end "))
            return take_number(&p, PEAK_REMEMBERED_MAX, &count) && *p == 0 &&
                   (int)count == st->count && fgetc(f) == EOF;
        if (st->count == PEAK_REMEMBERED_MAX ||
            !take_device(line, &st->device[st->count], &in_use))
            return false;
        if (peak_store_find(st, st->device[st->count].address,
                            st->device[st->count].address_type) >= 0)
            return false; /* the same device twice */
        if (in_use && st->count > 0)
            return false; /* only the first can be the one in use */
        if (in_use)
            st->in_use = true;
        st->count++;
    }
}

bool peak_store_load(peak_store *st, const char *path)
{
    FILE *f = fopen(path, "rb");
    bool ok;

    memset(st, 0, sizeof *st);
    if (!f)
        return false;
    ok = load(st, f);
    fclose(f);
    if (!ok)
        memset(st, 0, sizeof *st);
    return ok;
}
