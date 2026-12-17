/* emoji.c - see emoji.h */
#include <math.h>
#include <stdbool.h>
#include <string.h>
#include "emoji.h"
#include "hero.h"
#include "emoji_data.h"   /* build/: EMOJI_KEY (sorted), EMOJI_DATA (a 16-colour RGBA palette, then 4 bits a pixel) */

#define RI0 0x1F1E6u       /* the regional indicators: two of them are a flag */
#define RI1 0x1F1FFu

static uint32_t next_cp(const char **s) {
    const uint8_t *p = (const uint8_t *)*s; uint32_t c = p[0];
    int n = c < 0xC0 ? 0 : c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1, i = 1;
    if (n) c &= 0x3Fu >> n;
    for (; i <= n; i++) { if ((p[i] & 0xC0) != 0x80) break; c = c << 6 | (p[i] & 0x3F); }
    *s += i;
    return c;
}
static int find(uint32_t key) {
    int lo = 0, hi = EMOJI_COUNT - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (EMOJI_KEY[m] == key) return m;
        if (EMOJI_KEY[m] < key) lo = m + 1; else hi = m - 1;
    }
    return -1;
}

int emoji_split(const char *name, char *text, size_t cap, uint16_t *ids, int max) {
    size_t o = 0; int k = 0; bool joined = false;
    const char *p = name;
    while (*p) {
        const char *q = p; uint32_t c = next_cp(&p);
        if (c == 0xFE0F || c == 0xFE0E || c == 0x20E3 || (c >= 0x1F3FB && c <= 0x1F3FF) || (c >= 0xE0020 && c <= 0xE007F)) continue;
        if (c == 0x200D) { joined = true; continue; }
        int id = -1; bool picture = c >= 0x1F000 && c < 0x20000;   /* (one this table lacks would be a box: dropped) */
        if (c >= RI0 && c <= RI1) {
            const char *r = p; uint32_t d = *r ? next_cp(&r) : 0;
            if (d >= RI0 && d <= RI1) { id = find(0x80000000u | ((c - RI0) * 26 + (d - RI0))); p = r; }
        } else if (c >= 0x2000) id = find(c);
        if (id >= 0 || picture) {
            if (id >= 0 && !joined && k < max) ids[k++] = (uint16_t)id;
            joined = false;
            continue;
        }
        joined = false;
        if (c == ' ' && (o == 0 || text[o - 1] == ' ')) continue;
        size_t n = (size_t)(p - q);
        if (o + n < cap) { memcpy(text + o, q, n); o += n; }
    }
    while (o > 0 && text[o - 1] == ' ') o--;
    if (cap) text[o] = 0;
    return k;
}

void pic_emoji(const uint16_t *ids, int k, int slots, uint8_t *out) {
    static uint8_t rgba[TILE_N * TILE_N * 4];
    static float src[EMOJI_PX * EMOJI_PX][4];                     /* one emoji, colour times alpha */
    memset(rgba, 0, sizeof rgba);
    if (slots < 1) slots = 1;
    if (k > slots) k = slots;
    const float w = (float)TILE_N / (float)slots;
    for (int i = 0; i < k; i++) {
        const uint8_t *e = EMOJI_DATA[ids[i] < EMOJI_COUNT ? ids[i] : 0], *px = e + 64;
        for (int j = 0; j < EMOJI_PX * EMOJI_PX; j++) {
            const uint8_t *c = e + 4 * ((px[j / 2] >> (j & 1 ? 4 : 0)) & 15); float a = c[3] / 255.0f;
            src[j][0] = c[0] * a; src[j][1] = c[1] * a; src[j][2] = c[2] * a; src[j][3] = a;
        }
        int x0 = (int)floorf(i * w), x1 = (int)ceilf((i + 1) * w);
        if (x1 > TILE_N) x1 = TILE_N;
        for (int y = 0; y < TILE_N; y++)
            for (int x = x0; x < x1; x++) {
                float u = (x + 0.5f - i * w) / w * EMOJI_PX - 0.5f, v = (y + 0.5f) / TILE_N * EMOJI_PX - 0.5f;
                int ux = (int)floorf(u), vy = (int)floorf(v); float fu = u - ux, fv = v - vy, acc[4] = { 0, 0, 0, 0 };
                for (int d = 0; d < 4; d++) {
                    int sx = ux + (d & 1), sy = vy + (d >> 1);
                    if (sx < 0 || sy < 0 || sx >= EMOJI_PX || sy >= EMOJI_PX) continue;
                    float wt = (d & 1 ? fu : 1 - fu) * (d >> 1 ? fv : 1 - fv);
                    for (int c = 0; c < 4; c++) acc[c] += src[sy * EMOJI_PX + sx][c] * wt;
                }
                if (acc[3] < 0.004f) continue;
                uint8_t *o = rgba + (y * TILE_N + x) * 4;
                for (int c = 0; c < 3; c++) { float t = acc[c] / acc[3] + 0.5f; o[c] = (uint8_t)(t > 255 ? 255 : t); }
                o[3] = (uint8_t)(acc[3] * 255 + 0.5f);
            }
    }
    pic_bc7a(rgba, out);
}
