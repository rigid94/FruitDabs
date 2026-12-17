/*
 * The small conversions between the device's bytes and what the pages show,
 * and the log helpers everything uses.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "peak_internal.h"

const char *peak_err_text(int rc, char out[40])
{
    const char *t = NULL;

    switch (rc) {
    case PEAK_ERR_VALUE: t = "value not understood"; break;
    case PEAK_ERR_FORM: t = "light kept in an unknown form"; break;
    case PEAK_ERR_CHANGED: t = "changed underneath"; break;
    case PEAK_ERR_NO_RUN: t = "it holds a single colour"; break;
    case PEAK_ERR_LENGTH: t = "run of the wrong length"; break;
    default: break;
    }
    if (t)
        snprintf(out, 40, "%s", t);
    else if (rc > 0)
        snprintf(out, 40, "the device answered with status %02X", (unsigned)rc & 0xFF);
    else
        snprintf(out, 40, "%s", bt_err_name(rc));
    return out;
}

/* ---- logging -------------------------------------------------------------- */

static void __attribute__((format(printf, 3, 0))) say(const peak_log *lg, bool host,
                                                      const char *fmt, va_list ap)
{
    char text[400];

    if (!lg || !lg->line)
        return;
    vsnprintf(text, sizeof text, fmt, ap);
    lg->line(lg->arg, host, text);
}

void peak_note(const peak_log *lg, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    say(lg, false, fmt, ap);
    va_end(ap);
}

void peak_tell(const peak_log *lg, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    say(lg, true, fmt, ap);
    va_end(ap);
}

void peak_note_bytes(const peak_log *lg, const char *what, const uint8_t *data, size_t n)
{
    char hex[3 * 48 + 1] = "";
    size_t show = n < 48 ? n : 48;

    for (size_t i = 0; i < show; i++)
        snprintf(hex + 3 * i, 4, " %02X", data[i]);
    peak_note(lg, "%s: %zu bytes:%s%s", what, n, hex, show < n ? " ..." : "");
}

/* ---- text ------------------------------------------------------------------- */

size_t peak_text_fit(const uint8_t *in, size_t n, size_t most)
{
    size_t keep = n < most ? n : most;
    size_t lead = keep;
    size_t need;

    /* Find the byte the last character starts with, and see whether all of
     * the character is there. At most three bytes continue one. */
    while (lead > 0 && keep - lead < 3 && (in[lead - 1] & 0xC0) == 0x80)
        lead--;
    if (lead == 0 || in[lead - 1] < 0xC0)
        return keep; /* plain ASCII, or not UTF-8 at all: nothing to protect */
    lead--;
    need = in[lead] >= 0xF0 ? 4 : in[lead] >= 0xE0 ? 3 : 2;
    return keep - lead < need ? lead : keep;
}

size_t peak_text_clean(char *out, size_t cap, const uint8_t *in, size_t n)
{
    size_t len = 0;

    if (cap == 0)
        return 0;
    while (len < n && in[len] != 0)
        len++;
    len = peak_text_fit(in, len, cap - 1);
    for (size_t i = 0; i < len; i++)
        out[i] = in[i] < 0x20 || in[i] == '~' ? ' ' : (char)in[i];
    while (len > 0 && out[len - 1] == ' ')
        len--;
    out[len] = 0;
    return len;
}

/* ---- numbers ------------------------------------------------------------------ */

uint32_t peak_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

float peak_rd_float(const uint8_t *p)
{
    uint32_t bits = peak_rd32(p);
    float v;

    memcpy(&v, &bits, sizeof v);
    return v;
}

void peak_wr_float(uint8_t *p, float v)
{
    uint32_t bits;

    memcpy(&bits, &v, sizeof bits);
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(bits >> (8 * i));
}

bool peak_decode_battery(const uint8_t *v, size_t n, bool capacity, float *percent)
{
    float p;

    if (n >= 4) {
        float f = peak_rd_float(v);
        float size = fabsf(f);

        if (f == 0.0f) {
            p = 0.0f;
        } else if (peak_finite((double)f) && size >= 1e-6f && size <= 1e6f) {
            p = f > 0.0f && f <= 1.0f ? f * 100.0f : f;
        } else {
            int32_t i = (int32_t)peak_rd32(v);

            if (i >= 0 && i <= 100)
                p = (float)i;
            else if (i > 100 && i <= 1000 && !capacity)
                p = (float)i / 10.0f;
            else if (i > 1000 && i <= 10000 && !capacity)
                p = (float)i / 100.0f;
            else
                return false;
        }
    } else if (n >= 2) {
        p = (float)peak_rd16(v);
    } else if (n == 1) {
        p = (float)v[0];
    } else {
        return false;
    }
    if (!(p >= 0.0f && p <= 100.5f))
        return false;
    *percent = p > 100.0f ? 100.0f : p;
    return true;
}

bool peak_decode_dabs(const uint8_t *v, size_t n, uint32_t *total)
{
    if (n >= 4) {
        float f = peak_rd_float(v);
        uint32_t i = peak_rd32(v);

        if (f >= 1.0f && f < 5e6f)
            *total = (uint32_t)lroundf(f);
        else if (i < 5000000u)
            *total = i;
        else
            return false;
        return true;
    }
    if (n >= 2) {
        *total = peak_rd16(v);
        return true;
    }
    return false;
}

char *peak_decode_firmware(const uint8_t *v, size_t n, char *out, size_t cap)
{
    bool number = n >= 1 && v[0] != 0;
    size_t len = 0;

    if (cap == 0)
        return out;
    for (size_t i = 1; i < n; i++)
        number = number && v[i] == 0;
    if (number) {
        /* The number plus 5, counted as a spreadsheet names its columns. */
        unsigned left = v[0] + 5u;
        char back[4];

        while (left > 0 && len < sizeof back) {
            left--;
            back[len++] = (char)('A' + left % 26);
            left /= 26;
        }
        if (len + 1 > cap)
            len = 0; /* half a version would be a wrong one */
        for (size_t i = 0; i < len; i++)
            out[i] = back[len - 1 - i];
        out[len] = 0;
        return out;
    }
    while (len < n && v[len] != 0 && len + 1 < cap) {
        out[len] = v[len] >= 0x20 && v[len] < 0x7F && v[len] != '~' ? (char)v[len] : ' ';
        len++;
    }
    while (len > 0 && out[len - 1] == ' ')
        len--;
    out[len] = 0;
    return out;
}
