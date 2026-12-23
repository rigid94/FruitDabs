/*
 * Extra Bright: more light than full brightness gives.
 *
 * A pure colour lights one or two of the three LEDs in each lamp. With some
 * white mixed in all three work, so there is more light, in a paler colour.
 * The device knows nothing of this: it is given the paler colours. What each
 * light had is kept in a file on the console, per device, so that the pages
 * go on showing the colours that were chosen and switching it off brings them
 * back exactly.
 *
 *   fruitdabs-bright 1
 *   device C01122334455 on=1
 *   light 4 FF00A0FF00A0...        (the colours chosen, of the device above it)
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "peak_internal.h"

static const char HEADER[] = "fruitdabs-bright 1";

/* Three tenths of the way from each channel to the strongest one: a colour of
 * full saturation comes out at 70 %. Its brightest channel, black and the
 * grays stay as they are. */
peak_rgb peak_brighter(peak_rgb c)
{
    int most = c.r > c.g ? c.r : c.g;
    peak_rgb o;

    if (c.b > most)
        most = c.b;
    o.r = (uint8_t)(c.r + ((most - c.r) * 3 + 5) / 10);
    o.g = (uint8_t)(c.g + ((most - c.g) * 3 + 5) / 10);
    o.b = (uint8_t)(c.b + ((most - c.b) * 3 + 5) / 10);
    return o;
}

peak_bright_device *peak_bright_of(peak_bright *b, const uint8_t address[6], bool make)
{
    peak_bright_device *d;

    for (int i = 0; i < b->count; i++)
        if (memcmp(b->device[i].address, address, 6) == 0)
            return &b->device[i];
    if (!make)
        return NULL;
    if (b->count == PEAK_BRIGHT_DEVICES) { /* the one that came first makes room */
        memmove(&b->device[0], &b->device[1], sizeof b->device[0] * (PEAK_BRIGHT_DEVICES - 1));
        b->count--;
    }
    d = &b->device[b->count++];
    memset(d, 0, sizeof *d);
    memcpy(d->address, address, 6);
    return d;
}

bool peak_bright_save(const peak_bright *b, const char *path)
{
    char next[500];
    bool ok;
    FILE *f;

    if ((size_t)snprintf(next, sizeof next, "%s.new", path) >= sizeof next || !(f = fopen(next, "wb")))
        return false;
    ok = fprintf(f, "%s\n", HEADER) > 0;
    for (int i = 0; ok && i < b->count; i++) {
        const peak_bright_device *d = &b->device[i];
        const uint8_t *a = d->address;

        ok = fprintf(f, "device %02X%02X%02X%02X%02X%02X on=%d\n", a[5], a[4], a[3], a[2], a[1], a[0], d->on) > 0;
        for (int k = 0; ok && k < PEAK_LIGHTS; k++) {
            if (d->was[k].n == 0)
                continue;
            ok = fprintf(f, "light %d ", k) > 0;
            for (int j = 0; ok && j < d->was[k].n; j++)
                ok = fprintf(f, "%02X%02X%02X", d->was[k].run[j].r, d->was[k].run[j].g, d->was[k].run[j].b) > 0;
            ok = ok && fputc('\n', f) != EOF;
        }
    }
    ok = ok && fflush(f) == 0 && fsync(fileno(f)) == 0;
    if (fclose(f) != 0)
        ok = false;
    if (ok && rename(next, path) == 0)
        return true;
    unlink(next);
    return false;
}

void peak_bright_load(peak_bright *b, const char *path)
{
    char line[256];
    peak_bright_device *d = NULL;
    FILE *f = fopen(path, "rb");

    memset(b, 0, sizeof *b);
    if (!f)
        return;
    if (!fgets(line, sizeof line, f) || strncmp(line, HEADER, sizeof HEADER - 1) != 0) {
        fclose(f);
        return;
    }
    while (fgets(line, sizeof line, f)) {
        unsigned a[6], slot;
        int on, at = 0;

        if (sscanf(line, "device %2x%2x%2x%2x%2x%2x on=%d", &a[5], &a[4], &a[3], &a[2], &a[1], &a[0], &on) == 7) {
            uint8_t address[6];

            for (int i = 0; i < 6; i++)
                address[i] = (uint8_t)a[i];
            d = b->count < PEAK_BRIGHT_DEVICES ? peak_bright_of(b, address, true) : NULL;
            if (d)
                d->on = on != 0;
        } else if (d && sscanf(line, "light %u %n", &slot, &at) == 1 && at && slot < PEAK_LIGHTS) {
            size_t n = strspn(line + at, "0123456789ABCDEF");

            /* a line that was cut off holds no colours to go by */
            if (n == 0 || n % 6 != 0 || n > 6 * PEAK_RUN_MAX || line[at + n] != '\n')
                continue;
            for (size_t j = 0; j < n / 6; j++) {
                unsigned r, g, c;

                if (sscanf(line + at + 6 * j, "%2x%2x%2x", &r, &g, &c) == 3)
                    d->was[slot].run[j] = (peak_rgb){(uint8_t)r, (uint8_t)g, (uint8_t)c};
            }
            d->was[slot].n = (uint8_t)(n / 6);
        }
    }
    fclose(f);
}
