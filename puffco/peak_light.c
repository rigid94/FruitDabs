/*
 * A light as the device keeps it, in one of two forms:
 *
 *   table form    the light's value is 8 bytes that name a colour array, a
 *                 value of its own with four bytes per colour;
 *   program form  the light's value is a CBOR map of a few hundred bytes
 *                 with the colours in it, three bytes each.
 *
 * Writing always reads the value again first, changes only the bytes meant,
 * and puts the whole value back at its old length.
 */
#include <stdio.h>
#include <string.h>

#include "peak_internal.h"

#define PATH 24

static bool light_path(char out[PATH], int slot)
{
    if (slot < 0 || slot >= PEAK_LIGHTS)
        return false;
    if (slot == PEAK_LIGHT_LANTERN)
        snprintf(out, PATH, "/p/app/ltrn/colr");
    else
        snprintf(out, PATH, "/u/app/hc/%d/colr", slot);
    return true;
}

/* The array a table-form light names: byte 6 has it twice, marked by bit 3
 * of each half. 0: not a form we know. */
static int array_number(const uint8_t head[8])
{
    uint8_t low = head[6] & 0x0F, high = head[6] >> 4;

    return low == high && (low & 8) ? low & 7 : 0;
}

static void array_path(char out[PATH], const uint8_t head[8])
{
    snprintf(out, PATH, "/u/app/led/ca/%d", array_number(head));
}

/* ---- CBOR, as much of it as finding one value takes --------------------------- */

#define CBOR_DEPTH 8

enum { CBOR_UINT, CBOR_NINT, CBOR_BYTES, CBOR_TEXT, CBOR_ARRAY, CBOR_MAP, CBOR_TAG, CBOR_SIMPLE };

struct cbor {
    const uint8_t *p;
    size_t n;
    size_t at;
};

/* Read the head of an item, stepping over tags. False at the end of the
 * value and for an indefinite length. */
static bool cbor_head(struct cbor *c, int *major, uint32_t *arg)
{
    for (int tags = 0; tags < 4; tags++) {
        unsigned info;
        uint64_t v;

        if (c->at >= c->n)
            return false;
        *major = c->p[c->at] >> 5;
        info = c->p[c->at++] & 0x1F;
        v = info;
        if (info >= 24) {
            unsigned more;

            if (info > 27)
                return false;
            more = 1u << (info - 24);
            if (c->n - c->at < more)
                return false;
            v = 0;
            for (unsigned i = 0; i < more; i++)
                v = v << 8 | c->p[c->at++];
        }
        /* capped: no length here comes near it, and other numbers are only
         * stepped over */
        *arg = v > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)v;
        if (*major != CBOR_TAG)
            return true;
    }
    return false;
}

static bool cbor_skip(struct cbor *c, int depth)
{
    uint32_t arg;
    int major;

    if (depth > CBOR_DEPTH || !cbor_head(c, &major, &arg))
        return false;
    switch (major) {
    case CBOR_BYTES:
    case CBOR_TEXT:
        if (c->n - c->at < arg)
            return false;
        c->at += arg;
        return true;
    case CBOR_ARRAY:
    case CBOR_MAP: {
        uint64_t items = major == CBOR_MAP ? 2ull * arg : arg;

        if (items > c->n - c->at) /* each takes a byte at least */
            return false;
        for (uint64_t i = 0; i < items; i++)
            if (!cbor_skip(c, depth + 1))
                return false;
        return true;
    }
    default:
        return true; /* the head was all of it */
    }
}

/* c stands at a map: move it to the value of a key. */
static bool cbor_enter(struct cbor *c, const char *key, int depth)
{
    uint32_t pairs, arg;
    int major;

    if (!cbor_head(c, &major, &pairs) || major != CBOR_MAP)
        return false;
    for (uint32_t i = 0; i < pairs; i++) {
        struct cbor k = *c;

        if (!cbor_head(&k, &major, &arg))
            return false;
        if (major == CBOR_TEXT && arg == strlen(key) && k.n - k.at >= arg &&
            memcmp(k.p + k.at, key, arg) == 0) {
            c->at = k.at + arg;
            return true;
        }
        if (!cbor_skip(c, depth) || !cbor_skip(c, depth))
            return false;
    }
    return false;
}

bool peak_light_find_program(const uint8_t *v, size_t n, size_t *at, size_t *len, bool *single)
{
    struct cbor param = {v, n, 0}, c;
    bool zeros = true;
    uint32_t arg;
    int major;

    if (n <= 8 || v[0] >> 5 != CBOR_MAP || !cbor_enter(&param, "lamp", 1) ||
        !cbor_enter(&param, "param", 2))
        return false;
    c = param;
    if (!cbor_enter(&c, "color", 3) || !cbor_head(&c, &major, &arg) || major != CBOR_BYTES ||
        arg < 3 || arg % 3 != 0 || c.n - c.at < arg)
        return false;
    *at = c.at;
    *len = arg;
    for (size_t i = 3; i < arg; i++)
        zeros = zeros && v[c.at + i] == 0;
    /* A run made from black is all zeros too. plDenom tells it apart where
     * the light has one: a steady light's is 1. */
    c = param;
    if (zeros && cbor_enter(&c, "plDenom", 3) && cbor_head(&c, &major, &arg) &&
        major == CBOR_UINT && arg != 1)
        zeros = false;
    *single = zeros;
    return true;
}

/* ---- reading ---------------------------------------------------------------------- */

#define VALUE_ROOM (PEAK_LORAX_VALUE_MAX + 1) /* one more, to notice a longer value */

/* Read the value that holds a light's colours and work out where they are. */
static int fetch(peak_lorax *lx, int slot, uint8_t value[VALUE_ROOM], peak_light_map *map)
{
    char path[PATH], text[40];
    size_t n, at, len;
    bool single;
    int rc;

    memset(map, 0, sizeof *map);
    if (!light_path(path, slot))
        return BT_ERR_PARAM;
    rc = peak_lorax_read(lx, path, value, VALUE_ROOM, &n);
    if (rc != 0)
        return rc;
    if (n == 8 && array_number(value) != 0) {
        unsigned plays = value[7] ? value[7] : 32;

        memcpy(map->head, value, 8);
        array_path(path, map->head);
        rc = peak_lorax_read(lx, path, value, VALUE_ROOM, &n);
        if (rc != 0) {
            peak_note(lx->log, "light %d: %s: %s", slot, path, peak_err_text(rc, text));
            return rc;
        }
        if (n < 4 || n % 4 != 0 || n > PEAK_LORAX_VALUE_MAX) {
            peak_note_bytes(lx->log, "light: colour array of an unknown form", value, n);
            return PEAK_ERR_FORM;
        }
        map->table = true;
        map->each = 4;
        map->entries = (uint16_t)(n / 4);
        map->plain = map->entries;
        if (plays > map->entries)
            plays = map->entries;
        map->played = plays <= PEAK_RUN_MAX ? (uint8_t)plays : 0;
    } else if (n <= PEAK_LORAX_VALUE_MAX && peak_light_find_program(value, n, &at, &len, &single)) {
        map->at = (uint16_t)at;
        map->each = 3;
        map->entries = (uint16_t)(len / 3);
        map->plain = single ? 1 : map->entries;
        map->played = single || map->entries > PEAK_RUN_MAX ? 0 : (uint8_t)map->entries;
    } else {
        peak_note_bytes(lx->log, "light of an unknown form", value, n);
        return PEAK_ERR_FORM;
    }
    map->length = (uint16_t)n;
    map->known = true;
    return 0;
}

static peak_rgb colour_at(const uint8_t *value, const peak_light_map *map, unsigned i)
{
    const uint8_t *p = value + map->at + (size_t)i * map->each;
    peak_rgb c = {p[0], p[1], p[2]};

    return c;
}

int peak_light_read(peak_lorax *lx, int slot, peak_light *out, peak_light_map *map)
{
    uint8_t value[VALUE_ROOM];
    unsigned look;
    int rc;

    memset(out, 0, sizeof *out);
    rc = fetch(lx, slot, value, map);
    if (rc != 0)
        return rc;
    out->readable = true;
    out->colour = colour_at(value, map, 0);
    out->played = map->played;
    out->has_tempo = map->table;
    out->tempo = map->table ? map->head[1] : 0;
    out->steady = true;
    look = map->played ? map->played : map->plain;
    for (unsigned i = 0; i < look; i++) {
        peak_rgb c = colour_at(value, map, i);

        if (i < map->played)
            out->run[i] = c;
        if (!peak_rgb_same(c, out->colour))
            out->steady = false;
    }
    return 0;
}

/* ---- writing ------------------------------------------------------------------------ */

/* Whether a light is still kept where and how it was when last read. What
 * colours it has does not matter: they are about to be replaced. */
static bool same_place(const peak_light_map *was, const peak_light_map *is)
{
    if (was->table != is->table || was->length != is->length || was->at != is->at ||
        is->entries < was->entries)
        return false;
    return !was->table || (was->head[6] == is->head[6] && was->head[7] == is->head[7]);
}

static int fetch_again(peak_lorax *lx, int slot, const peak_light_map *map,
                       uint8_t value[VALUE_ROOM], peak_light_map *now)
{
    int rc;

    if (slot < 0 || slot >= PEAK_LIGHTS || !map->known)
        return BT_ERR_PARAM;
    rc = fetch(lx, slot, value, now);
    if (rc == PEAK_ERR_FORM || (rc == 0 && !same_place(map, now))) {
        peak_note(lx->log, "light %d: no longer what was read last; nothing written", slot);
        return PEAK_ERR_CHANGED;
    }
    return rc;
}

static void set_colour(uint8_t *value, const peak_light_map *map, unsigned i, peak_rgb c)
{
    uint8_t *p = value + map->at + (size_t)i * map->each;

    p[0] = c.r;
    p[1] = c.g;
    p[2] = c.b; /* a fourth byte is left as it is */
}

static int put_back(peak_lorax *lx, int slot, const peak_light_map *map, const uint8_t *value)
{
    char path[PATH];

    if (map->table)
        array_path(path, map->head);
    else
        light_path(path, slot);
    return peak_lorax_write(lx, path, 0, value, map->length);
}

int peak_light_write_colour(peak_lorax *lx, int slot, const peak_light_map *map, peak_rgb c)
{
    uint8_t value[VALUE_ROOM];
    peak_light_map now;
    int rc = fetch_again(lx, slot, map, value, &now);

    if (rc != 0)
        return rc;
    for (unsigned i = 0; i < now.plain; i++)
        set_colour(value, &now, i, c);
    return put_back(lx, slot, &now, value);
}

int peak_light_write_run(peak_lorax *lx, int slot, const peak_light_map *map, const peak_rgb *run,
                         int n)
{
    static const peak_rgb black = {0, 0, 0};
    uint8_t value[VALUE_ROOM];
    peak_light_map now;
    int rc;

    if (slot < 0 || slot >= PEAK_LIGHTS || !map->known)
        return BT_ERR_PARAM;
    if (map->played < PEAK_MOOD_RUN_MIN)
        return PEAK_ERR_NO_RUN;
    if (n != map->played)
        return PEAK_ERR_LENGTH;
    rc = fetch_again(lx, slot, map, value, &now);
    if (rc != 0)
        return rc;
    if (now.played != map->played)
        return PEAK_ERR_CHANGED;
    for (unsigned i = 0; i < now.entries; i++)
        set_colour(value, &now, i, i < (unsigned)n ? run[i] : black);
    return put_back(lx, slot, &now, value);
}

int peak_light_write_tempo(peak_lorax *lx, int slot, const peak_light_map *map, uint8_t tempo)
{
    uint8_t head[9];
    char path[PATH];
    size_t n;
    int rc;

    if (!light_path(path, slot) || !map->known)
        return BT_ERR_PARAM;
    if (!map->table)
        return PEAK_ERR_FORM; /* it has no tempo we could set */
    rc = peak_lorax_read(lx, path, head, sizeof head, &n);
    if (rc != 0)
        return rc;
    if (n != 8 || memcmp(head, map->head, 8) != 0) {
        peak_note(lx->log, "light %d: no longer what was read last; tempo not written", slot);
        return PEAK_ERR_CHANGED;
    }
    if (head[1] == tempo)
        return 0;
    head[1] = tempo;
    return peak_lorax_write(lx, path, 0, head, 8);
}
