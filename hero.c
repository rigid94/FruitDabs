/* hero.c - see hero.h. Every picture here is computed: there are no image files behind them. The device is the one
   of the app's icon (tools/make_icon.py), drawn from the same shapes at a fifth of its size. */
#include "hero.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

/* The pictures are made of sines, exponentials and angles, several for every pixel, and the console's math library takes
   most of a frame's time over them. These are close enough for pictures (off by less than 0.0003) and inlined. */
static inline float fast_sin(float x) {
    float u = x * 0.15915494f; u -= floorf(u + 0.5f);             /* turns, -0.5 .. 0.5; folded to a quarter each way */
    u = u > 0.25f ? 0.5f - u : u < -0.25f ? -0.5f - u : u;
    float a = u * 6.2831853f, q = a * a;
    return a * (1 + q * (-1 / 6.0f + q * (1 / 120.0f + q * (-1 / 5040.0f + q / 362880.0f))));
}
static inline float fast_cos(float x) { return fast_sin(x + 1.5707963f); }
static inline float fast_exp(float x) {
    if (x < -30) return 0;
    if (x > 60) x = 60;
    x *= 1.44269504f;
    float w = floorf(x), f = x - w; union { uint32_t u; float f; } two = { (uint32_t)((int)w + 127) << 23 };
    return two.f * (1 + f * (0.69314718f + f * (0.24022651f + f * (0.05550411f + f * 0.01012219f))));
}
static inline float fast_atan2(float y, float x) {
    float ax = fabsf(x), ay = fabsf(y), mx = ax > ay ? ax : ay, mn = ax > ay ? ay : ax, z = mx > 0 ? mn / mx : 0, q = z * z;
    float a = ((-0.0464964749f * q + 0.15931422f) * q - 0.327622764f) * q * z + z;
    if (ay > ax) a = 1.5707963f - a;
    if (x < 0) a = 3.1415927f - a;
    return y < 0 ? -a : a;
}
#define sinf fast_sin
#define cosf fast_cos
#define expf fast_exp
#define atan2f fast_atan2

typedef struct { float r, g, b; } col_t;
static const col_t WHITE = { 255, 255, 255 };
static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static float sstep(float e0, float e1, float x) { float t = clampf((x - e0) / (e1 - e0), 0, 1); return t * t * (3 - 2 * t); }
static float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static float fractf(float x) { return x - floorf(x); }
static col_t mul(col_t c, float k) { return (col_t){ c.r * k, c.g * k, c.b * k }; }
static col_t mix(col_t a, col_t b, float t) { return (col_t){ lerpf(a.r, b.r, t), lerpf(a.g, b.g, t), lerpf(a.b, b.b, t) }; }
static void add(col_t *p, col_t c, float k) { p->r += c.r * k; p->g += c.g * k; p->b += c.b * k; }
static void over(col_t *p, col_t c, float a) { p->r += (c.r - p->r) * a; p->g += (c.g - p->g) * a; p->b += (c.b - p->b) * a; }

#define TAU 6.2831853f
#define CX 128.0f
#define CY 128.0f
#define RING 100.0f          /* the ring's radius: embers and sparks have the 27 pixels outside it */

/* ---- noise: a hash on a lattice, smoothed; three octaves of it ---- */
static float hash1(uint32_t n) { n = (n ^ 61u) ^ (n >> 16); n *= 9u; n ^= n >> 4; n *= 0x27d4eb2du; n ^= n >> 15; return (float)(n & 0xffffff) / 16777215.0f; }
static float hash2(int x, int y) { return hash1((uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u); }
static float g_lat[256][256];                                     /* hash2 at the first 256 x 256 points; it repeats after them */
static void lattice(void) {
    static bool made; if (made) return;
    for (int y = 0; y < 256; y++) for (int x = 0; x < 256; x++) g_lat[y][x] = hash2(x, y);
    made = true;
}
static inline float vnoise(float x, float y) {
    int xi = (int)floorf(x), yi = (int)floorf(y);
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    const float *a = g_lat[yi & 255], *b = g_lat[(yi + 1) & 255]; int x0 = xi & 255, x1 = (xi + 1) & 255;
    return lerpf(lerpf(a[x0], a[x1], fx), lerpf(b[x0], b[x1], fx), fy);
}
static float fbm(float x, float y) { return 0.5f * vnoise(x, y) + 0.32f * vnoise(2.03f * x + 11.7f, 2.03f * y + 4.1f) + 0.18f * vnoise(4.1f * x + 2.3f, 4.1f * y + 8.9f); }

/* ---- colours ---- */
void hsv_rgb(float h, float s, float v, uint8_t rgb[3]) {
    h = fmodf(h, 360); if (h < 0) h += 360;
    float f[3];
    for (int k = 0; k < 3; k++) {                                /* each channel: a clipped triangle wave of the hue */
        float d = fabsf(fmodf(h / 60 + 6 - 2 * k + 3, 6) - 3);    /* 0 at the channel's hue, 3 opposite it */
        f[k] = v * (1 - s * clampf(d - 1, 0, 1));
    }
    for (int k = 0; k < 3; k++) rgb[k] = (uint8_t)(clampf(f[k], 0, 1) * 255 + 0.5f);
}
void rgb_hsv(const uint8_t rgb[3], float *h, float *s, float *v) {
    float c[3] = { rgb[0] / 255.0f, rgb[1] / 255.0f, rgb[2] / 255.0f };
    int hi = c[1] > c[0] ? 1 : 0; if (c[2] > c[hi]) hi = 2;
    float mx = c[hi], mn = fminf(c[0], fminf(c[1], c[2])), d = mx - mn, hh = 0;
    if (d > 0) hh = 60 * (2 * hi + (c[(hi + 1) % 3] - c[(hi + 2) % 3]) / d);
    if (hh < 0) hh += 360;
    *h = hh; *s = mx > 0 ? d / mx : 0; *v = mx;
}
/* a light's colour at full brightness (a dark pick still lights the hero); white if it is black */
static col_t bright(const uint8_t rgb[3]) {
    float m = rgb[0] > rgb[1] ? rgb[0] : rgb[1]; if (rgb[2] > m) m = rgb[2];
    if (m < 8) return WHITE;
    return (col_t){ rgb[0] * 255.0f / m, rgb[1] * 255.0f / m, rgb[2] * 255.0f / m };
}

/* ---- shapes: how much of the pixel at (x, y) each covers, 0..1 ---- */
static float box(float x, float y, float cx, float hw, float y0, float y1, float rad) {
    float qx = fabsf(x - cx) - (hw - rad), qy = fabsf(y - (y0 + y1) / 2) - ((y1 - y0) / 2 - rad);
    float ox = fmaxf(qx, 0), oy = fmaxf(qy, 0);
    float d = sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0) - rad;      /* below 0: inside */
    return clampf(0.5f - d, 0, 1);
}
/* how far inside a convex shape the pixel is, in pixels (below 0: outside); its corners go clockwise on screen */
static float inside(float x, float y, const float p[][2], int n) {
    float d = 1e9f;
    for (int i = 0; i < n; i++) {
        const float *a = p[i], *b = p[(i + 1) % n]; float ex = b[0] - a[0], ey = b[1] - a[1];
        float s = (ex * (y - a[1]) - ey * (x - a[0])) / sqrtf(ex * ex + ey * ey);
        if (s < d) d = s;
    }
    return d;
}

/* the light's colour at u, 0..1 round the ring (or along the band): a mood's colours in turn, going round; the hues
   while its colours are not known; else its one colour */
static col_t light_at(const hero_t *h, float u, float t) {
    if (h->nrun >= 2) {
        float x = fractf(u + h->turn) * h->nrun; int n = h->nrun > HERO_RUN ? HERO_RUN : h->nrun, a = (int)x % n, b = (a + 1) % n; float f = x - floorf(x);
        return mix((col_t){ h->run[a][0], h->run[a][1], h->run[a][2] }, (col_t){ h->run[b][0], h->run[b][1], h->run[b][2] }, f);
    }
    if (h->mood) { uint8_t m[3]; hsv_rgb(u * 360 + t * 40, 0.85f, 1, m); return (col_t){ m[0], m[1], m[2] }; }
    return bright(h->rgb);
}

/* The device, a Peak Pro seen a little from its left, over what is drawn so far: the glass cone at the back with the
   percolator inside it, the dark base with the seam that sweeps round it and its button, the chamber (ribbed metal, a
   dark collar, the cap) on the base's front, and the band of light along the base's foot.
   lit: its lights (0: off); L: their colour (h: a mood's colours along the band, NULL: L); a: how much of it shows */
static const float GLASS[4][2] = { { 140.6f, 44 }, { 152.1f, 44 }, { 163.3f, 148 }, { 121.5f, 140.1f } };
static const float PERC[3][2] = { { 144.2f, 80 }, { 154.2f, 137 }, { 131, 133.5f } };
static const float BASE[6][2] = { { 92.7f, 137.6f }, { 121.5f, 140.1f }, { 163.3f, 148 }, { 159.3f, 211.5f }, { 97.4f, 211.5f }, { 91.6f, 171.6f } };
static void device(col_t *o, float x, float y, col_t L, const hero_t *h, float lit, float dim, float a, float t, bool vapor) {
    if (vapor && y > 6 && y < 52 && fabsf(x - 146) < 40) {        /* vapor off the mouthpiece: a plume that sways as it rises */
        float dx = x - 146, up = (52 - y) / 46, sway = 7 * sinf(y * 0.12f + t * 1.3f) * up, w = 5 + 13 * up, q = (dx - sway) / w;
        float body = expf(-q * q), n = fbm(dx * 0.055f + 5 + 0.2f * sinf(t * 0.4f), y * 0.06f + t * 0.85f);
        float dens = sstep(0.34f, 0.8f, 0.85f * n + 0.3f * body) * body * sstep(6, 20, y) * sstep(52, 44, y);
        add(o, mix(WHITE, L, 0.4f), 0.26f * dens * a * lit);
    }
    if (y > 211 && y < 238) {                                    /* the light on the surface it stands on */
        float q = (x - 128.3f) / 46; add(o, L, 0.34f * lit * a * expf(-q * q) * expf(-(y - 211) / 7));
    }
    if (y < 42 || y > 222 || x < 78 || x > 178) return;
    {   /* the band's glow round the foot */
        float gx = fmaxf(fabsf(x - 128.35f) - 31, 0), gy = fmaxf(fabsf(y - 208.5f) - 3, 0);
        add(o, L, 0.40f * lit * a * expf(-sqrtf(gx * gx + gy * gy) / 6));
    }
    /* the glass: clear, lit from below, a bright outline; inside it the percolator, a ribbed cone */
    float g = inside(x, y, GLASS, 4);
    if (g > -0.5f) {
        float c = clampf(g + 0.5f, 0, 1), up = sstep(44, 148, y), pg = inside(x, y, PERC, 3);
        add(o, WHITE, 0.07f * c * a * dim);
        add(o, L, (0.05f + 0.24f * up * up) * c * a * lit);
        if (pg > -0.5f) {
            float rib = fabsf(fractf((x * 0.55f - y * 0.42f) / 5.5f) - 0.5f) * 2;
            add(o, WHITE, (0.34f * (1 - sstep(0.7f, 1.7f, pg)) + 0.12f * (1 - sstep(0.15f, 0.45f, rib))) * clampf(pg + 0.5f, 0, 1) * a * dim);
        }
        over(o, mul((col_t){ 232, 238, 246 }, dim), c * (1 - sstep(1.1f, 2.3f, g)) * 0.92f * a);
    }
    /* the base: dark, lighter toward the left, with a pale rim; above the seam it is smooth, below it grooved */
    float bi = inside(x, y, BASE, 6), b = fminf(clampf(bi + 0.5f, 0, 1), box(x, y, 128.4f, 36.5f, 100, 211.5f, 8));
    if (b > 0) {
        float sh = lerpf(1.25f, 0.7f, clampf((x - 92) / 72, 0, 1)), w = y - 0.334f * x - 113.8f;
        float groove = 0.5f + 0.5f * sinf((y - 0.62f * x) * (TAU / 6.5f));
        col_t c = mul((col_t){ 50, 53, 62 }, sh * lerpf(1.2f, 0.86f + 0.2f * groove, sstep(-0.8f, 0.8f, w)));
        c = mix(c, (col_t){ 104, 109, 122 }, 0.7f * (1 - sstep(0.3f, 1.3f, fabsf(w))));                  /* the seam */
        c = mix(c, (col_t){ 124, 130, 144 }, 0.8f * (1 - sstep(0.4f, 1.9f, bi)) * sstep(206, 203, y));   /* the rim */
        over(o, mul(c, dim), b * a);
        if (y < 205.5f) add(o, L, 0.5f * lit * a * b * expf(-(205.5f - y) / 9));                         /* the band's light on it */
        float ex = x - 111.8f, ey = y - 177.2f, bd = sqrtf(ex * ex + ey * ey);                           /* the button */
        over(o, mul((col_t){ 20, 21, 25 }, dim), clampf(3.6f - bd, 0, 1) * a * b);
        over(o, mul((col_t){ 112, 118, 130 }, dim), (1 - sstep(0.4f, 1.1f, fabsf(bd - 3.6f))) * 0.8f * a * b);
        float k = b * sstep(204.9f, 205.9f, y);                                                          /* the band of light */
        if (k > 0) {
            col_t lb = h ? light_at(h, 0.2f + 0.3f * (x - 97) / 62, t) : L;
            over(o, lit > 0 ? mul(mix(lb, WHITE, 0.3f), 0.7f + 0.3f * lit) : mul((col_t){ 96, 100, 108 }, dim), k * a);
        }
    }
    /* the chamber, standing in the base's front: ribbed metal, a dark collar, the cap and its knob */
    float k = box(x, y, 108.9f, 10.8f, 126.5f, 140, 1.2f);
    if (k > 0) {
        float m = (x - 98.1f) / 21.6f, v = (150 + 95 * expf(-(m - 0.32f) * (m - 0.32f) / 0.035f) - 45 * m) * (0.84f + 0.16f * sinf(y * (TAU / 2.6f)));
        over(o, mul((col_t){ v, v * 1.02f, v * 1.06f }, dim), k * a);
    }
    k = box(x, y, 108.9f, 11.7f, 116.2f, 128, 2.4f);
    if (k > 0) { float m = (x - 97.2f) / 23.4f, v = 46 + 44 * expf(-(m - 0.3f) * (m - 0.3f) / 0.02f); over(o, mul((col_t){ v, v * 1.03f, v * 1.1f }, dim), k * a); }
    k = box(x, y, 109.6f, 8.4f, 110.6f, 117, 2.6f);
    if (k > 0) { float v = 38 + 54 * sstep(112.6f, 110.8f, y); over(o, mul((col_t){ v, v * 1.03f, v * 1.1f }, dim), k * a); }
    k = box(x, y, 109.6f, 4.9f, 106.2f, 111.4f, 2.2f);
    if (k > 0) { float v = 44 + 60 * sstep(108.4f, 106.6f, y); over(o, mul((col_t){ v, v * 1.03f, v * 1.1f }, dim), k * a); }
}

/* a small light added over the picture (embers, sparks, bubbles) */
static void splat(uint8_t *rgba, float x, float y, float rad, col_t c, float amp) {
    if (amp <= 0.01f) return;
    int x0 = (int)floorf(x - 2.5f * rad), x1 = (int)ceilf(x + 2.5f * rad), y0 = (int)floorf(y - 2.5f * rad), y1 = (int)ceilf(y + 2.5f * rad);
    for (int py = y0 < 0 ? 0 : y0; py <= y1 && py < HERO_N; py++)
        for (int px = x0 < 0 ? 0 : x0; px <= x1 && px < HERO_N; px++) {
            float ex = px + 0.5f - x, ey = py + 0.5f - y, w = amp * expf(-(ex * ex + ey * ey) / (rad * rad));
            float fx = px + 0.5f - CX, fy = py + 0.5f - CY; w *= 1 - sstep(118, 127, sqrtf(fx * fx + fy * fy));
            uint8_t *q = rgba + (py * HERO_N + px) * 4;
            float v[3] = { q[0] + c.r * w, q[1] + c.g * w, q[2] + c.b * w };
            for (int i = 0; i < 3; i++) q[i] = (uint8_t)(v[i] > 255 ? 255 : v[i]);
        }
}

void hero_render(uint8_t *rgba, const hero_t *h, double tt) {
    lattice();
    const float t = (float)fmod(tt, 3600.0), s = h->since;
    const int mode = h->mode;
    const bool heating = mode == HERO_PREHEAT || mode == HERO_ACTIVE;
    const col_t BLUE = { 70, 150, 255 }, base = mode == HERO_SEARCH ? BLUE : light_at(h, 0.25f, t);
    const float in = sstep(0, 0.7f, s), breath = 0.5f + 0.5f * sinf(t * 1.7f);
    /* the device: there while nothing heats; it fades out as a cycle starts and comes back after the burst */
    const float dev_a = heating ? 1 - sstep(0, 0.45f, s) : mode == HERO_DONE ? sstep(1.7f, 2.7f, s) : 1;
    const float lit = mode == HERO_OFFLINE ? 0 : 0.55f + 0.45f * breath, dim = mode == HERO_OFFLINE ? 0.6f : mode == HERO_SEARCH ? 0.72f : 1;
    const float heat = clampf(h->heat, 0, 1), left = clampf(h->left, 0, 1);
    const float frac = mode == HERO_PREHEAT ? fmaxf(heat, 0.004f) : left;       /* how far round the arc reaches */
    const float ha = frac * TAU, hx = CX + RING * sinf(ha), hy = CY - RING * cosf(ha);   /* the arc's head */
    const float tint = mode == HERO_OFFLINE ? 0 : mode == HERO_SEARCH ? 0.5f : mode == HERO_IDLE ? 0.8f
                     : mode == HERO_PREHEAT ? 1.4f + 2.2f * heat : mode == HERO_ACTIVE ? 3.8f : 0.8f + 3 * (1 - sstep(0.4f, 2.4f, s));

    for (int y = 0; y < HERO_N; y++)
        for (int x = 0; x < HERO_N; x++) {
            const float fx = x + 0.5f, fy = y + 0.5f, dx = fx - CX, dy = fy - CY, r = sqrtf(dx * dx + dy * dy), v = r - RING;
            float a = atan2f(dx, -dy); if (a < 0) a += TAU;        /* 0 at the top, clockwise */
            const float p = a / TAU, pos = a * RING;               /* 0..1 round the ring, and in pixels along it */
            const col_t C = mode == HERO_SEARCH ? BLUE : light_at(h, p, t);     /* the light, here on the ring */
            col_t o = mul(C, 0.04f * tint * (1 - sstep(30, 126, r)));
            const float line = 1 - sstep(1.2f, 2.8f, fabsf(v)), thin = 1 - sstep(0.5f, 1.6f, fabsf(v)), glow = expf(-fabsf(v) / 5);
            add(&o, mode == HERO_OFFLINE || mode == HERO_SEARCH || mode == HERO_IDLE ? (col_t){ 46, 48, 54 } : mul(C, 0.3f), thin);

            if (mode == HERO_IDLE)                                 /* the ring is the Puffco's light: its colour, a mood's going round */
                add(&o, C, (0.66f + 0.14f * breath) * line + 0.2f * glow);
            if (mode == HERO_SEARCH) {                             /* a radar: rings widening from the device, a sweep round the ring */
                for (int i = 0; i < 3; i++) {
                    float rr = fmodf(t * 34 + i * 34, 102), w = 1 - sstep(0.8f, 2.8f, fabsf(r - rr - 6));
                    add(&o, BLUE, 0.5f * w * (1 - rr / 102) * sstep(0, 14, rr));
                }
                float behind = fractf(fractf(t * 0.45f) - p);
                add(&o, BLUE, (line + 0.3f * glow) * expf(-behind * 6));
                add(&o, WHITE, 0.5f * line * expf(-behind * 40));
            }
            if (heating) {
                const float inside = 1 - sstep(RING - 9, RING - 5, r);
                if (mode == HERO_PREHEAT) {
                    /* the dial fills with glowing liquid as the chamber heats: a wavy surface, brighter with depth */
                    float ly = CY + 94 - heat * 188 + 2.5f * sinf(fx * 0.07f + t * 2.4f) + 1.5f * sinf(fx * 0.13f - t * 1.7f), depth = fy - ly;
                    if (inside > 0 && depth > -3) {
                        float body = sstep(-1, 1, depth) * (0.10f + 0.08f * sstep(0, 90, depth) + 0.05f * vnoise(fx * 0.05f, fy * 0.05f - t * 0.7f));
                        add(&o, C, (body + 0.5f * (1 - sstep(0, 2.4f, fabsf(depth)))) * inside * in);
                    }
                    /* the arc, from the top to how hot it is, and its head: a white-hot point with a flare */
                    float m = clampf(pos * 0.5f, 0, 1) * clampf(frac * TAU * RING - pos + 1, 0, 1);
                    add(&o, C, (0.95f * line + 0.34f * glow) * m * in);
                    float ex = fx - hx, ey = fy - hy, hd = sqrtf(ex * ex + ey * ey);
                    add(&o, WHITE, (0.9f * (1 - sstep(1.4f, 3.0f, hd)) + 0.35f * expf(-fabsf(ex) / 12) * expf(-fabsf(ey) * 1.3f)
                                    + 0.35f * expf(-fabsf(ey) / 12) * expf(-fabsf(ex) * 1.3f)) * in);
                    add(&o, C, 0.8f * expf(-hd / 4.5f) * in);
                } else {
                    /* at temperature: vapor swirls in the dial (two layers of noise turning against each other, thin
                       in the middle so the numbers stay clear); the ring glows, the time left is the bright part of it */
                    float c1 = cosf(t * 0.35f), s1 = sinf(t * 0.35f), c2 = cosf(-t * 0.22f), s2 = sinf(-t * 0.22f);
                    float n = 0.75f * fbm((dx * c1 - dy * s1) * 0.035f + 3.1f, (dx * s1 + dy * c1) * 0.035f)
                            + 0.4f * vnoise((dx * c2 - dy * s2) * 0.07f + 9, (dx * s2 + dy * c2) * 0.07f);
                    float dens = sstep(0.42f, 0.85f, n) * inside * (0.35f + 0.65f * r / RING) * in;
                    add(&o, C, 0.36f * dens); add(&o, WHITE, 0.09f * dens);
                    add(&o, C, (0.5f + 0.14f * sinf(t * 2.2f)) * line + 0.22f * glow);
                    float m = clampf(pos * 0.5f, 0, 1) * clampf(frac * TAU * RING - pos + 1, 0, 1);
                    add(&o, mix(C, WHITE, 0.45f), (0.6f * line + 0.2f * glow) * m);
                    float ex = fx - hx, ey = fy - hy, hd = sqrtf(ex * ex + ey * ey);
                    add(&o, WHITE, 0.8f * (1 - sstep(1.4f, 3.0f, hd)) * sstep(0, 0.02f, frac));
                }
            }
            if (mode == HERO_DONE) {                               /* a burst: a wave out of the middle, rays, then a calm full ring */
                float rr = lerpf(16, 126, clampf(s / 0.8f, 0, 1));
                add(&o, mix(C, WHITE, 0.5f), (1 - sstep(1, 5, fabsf(r - rr))) * (1 - sstep(0.3f, 0.8f, s)));
                float kk = p * 24, f = fabsf(fractf(kk) - 0.5f) * TAU * r / 24, r1 = 58 + 62 * sstep(0, 0.7f, s);
                add(&o, C, 0.7f * (1 - sstep(0.5f, 1.7f, f)) * sstep(56, 62, r) * (1 - sstep(r1 - 6, r1, r)) * (1 - sstep(0.8f, 1.9f, s)));
                add(&o, C, (0.6f * line + 0.2f * glow) * (1 - 0.5f * sstep(2, 3.2f, s)));
            }
            if (h->boost >= 0 && h->boost < 0.9f) {                /* a boost: a white ripple out to the ring */
                float rr = RING * h->boost / 0.9f;
                add(&o, WHITE, 0.55f * (1 - h->boost / 0.9f) * (1 - sstep(1, 4.5f, fabsf(r - rr))));
            }
            if (dev_a > 0) device(&o, fx, fy, base, mode == HERO_SEARCH ? NULL : h, lit, dim, dev_a, t, mode == HERO_IDLE);
            const float edge = 1 - sstep(119, 127.5f, r);          /* nothing reaches the square's edge */
            uint8_t *q = rgba + (y * HERO_N + x) * 4;
            q[0] = (uint8_t)clampf(o.r * edge, 0, 255); q[1] = (uint8_t)clampf(o.g * edge, 0, 255); q[2] = (uint8_t)clampf(o.b * edge, 0, 255); q[3] = 255;
        }

    /* the small lights, each on its own course from a number of its own */
    if (mode == HERO_PREHEAT) {
        for (int i = 0; i < 26; i++) {                             /* embers: off the arc's head, outward and back along the ring */
            float a1 = hash1(i * 7 + 1), a2 = hash1(i * 7 + 2), a3 = hash1(i * 7 + 3), a4 = hash1(i * 7 + 4);
            float u = fractf(t * (0.6f + 0.6f * a1) + a2), out = (8 + 26 * a3) * u, back = (6 + 34 * a4) * u;
            float x = hx + sinf(ha) * out - cosf(ha) * back + 3 * sinf(u * 7 + a2 * 9), y = hy - cosf(ha) * out - sinf(ha) * back - 12 * u * u;
            splat(rgba, x, y, 1.0f + 1.1f * a1, mix(base, WHITE, 0.6f * (1 - u)), 0.95f * powf(1 - u, 1.5f) * in);
        }
        float ly = CY + 94 - heat * 188;
        for (int i = 0; i < 9; i++) {                              /* bubbles rising through the liquid */
            float a1 = hash1(i * 5 + 101), a2 = hash1(i * 5 + 102), u = fractf(t * (0.25f + 0.3f * a1) + a2);
            float x = CX + (a2 - 0.5f) * 150 + 3 * sinf(t * 2 + i), y = CY + 92 - u * (CY + 92 - ly), ex = x - CX, ey = y - CY;
            if (ex * ex + ey * ey < 86 * 86 && y > ly + 3) splat(rgba, x, y, 1.6f + a1, base, 0.3f * in * (1 - u * 0.5f));
        }
    }
    if (mode == HERO_ACTIVE) for (int i = 0; i < 16; i++) {        /* sparks drifting off the ring */
        float a1 = hash1(i * 3 + 201), a2 = hash1(i * 3 + 202), a3 = hash1(i * 3 + 203);
        float ang = a1 * TAU + t * (0.15f + 0.25f * a2), u = fractf(t * (0.35f + 0.3f * a2) + a3), rad = RING + 4 + 20 * u;
        splat(rgba, CX + rad * sinf(ang), CY - rad * cosf(ang), 1.0f + a3, mix(base, WHITE, 0.4f), 0.75f * (1 - u) * (1 - u) * in);
    }
    if (mode == HERO_DONE) for (int i = 0; i < 18; i++) {          /* twinkles after the burst */
        float a1 = hash1(i * 3 + 301), a2 = hash1(i * 3 + 302), a3 = hash1(i * 3 + 303), tw = fmaxf(sinf(t * 5 + a3 * TAU), 0);
        float rad = 34 + 84 * a2;
        splat(rgba, CX + rad * sinf(a1 * TAU), CY - rad * cosf(a1 * TAU), 1.3f, WHITE, tw * tw * tw * tw * sstep(0.2f, 0.6f, s) * (1 - sstep(2.0f, 3.0f, s)));
    }

    /* outside the ring the picture is light on a clear ground: each pixel as opaque as it is bright, its colour at full
       strength, so that over the backdrop it adds to what is there */
    for (int y = 0; y < HERO_N; y++)
        for (int x = 0; x < HERO_N; x++) {
            const float dx = x + 0.5f - CX, dy = y + 0.5f - CY, r = sqrtf(dx * dx + dy * dy), clear = sstep(RING - 1, RING + 3, r);
            if (clear <= 0) continue;
            uint8_t *q = rgba + (y * HERO_N + x) * 4; int m = q[0] > q[1] ? q[0] : q[1]; if (q[2] > m) m = q[2];
            const float a = lerpf(255, m, clear), faint = 1 - sstep(4, 20, a);    /* (a faint pixel's colour is mostly rounding: the light's instead) */
            const float c[3] = { q[0], q[1], q[2] }, b[3] = { base.r, base.g, base.b };
            for (int i = 0; i < 3; i++) q[i] = (uint8_t)clampf(lerpf(a >= 1 ? c[i] * 255 / a : 0, b[i], faint) + 0.5f, 0, 255);
            q[3] = (uint8_t)clampf(a + 0.5f, 0, 255);
        }
}

/* ---- the backdrop: what moves behind the ring, over the phone's whole width. Worked out in layout units from the
   ring's middle (-432 .. 432 across, -256 .. 256 down); the ring is 200 of them away. ---- */
#define RING_U 200.0f
static bool back_of(int mode) { return mode == HERO_IDLE || mode == HERO_PREHEAT || mode == HERO_ACTIVE || mode == HERO_DONE; }
static float back_in(const hero_t *h) { return sstep(0, 0.9f, h->since); }
bool back_any(const hero_t *h) { return back_of(h->mode) || (back_of(h->was) && h->since < 0.9f); }
static float gauss(float x) { return expf(-x * x); }

/* one mode's backdrop at (x, y), k of it, added to o */
static void back_mode(col_t *o, int mode, const hero_t *h, float x, float y, float r, col_t C, float t, float k) {
    if (mode == HERO_IDLE) {                                       /* at rest: ribbons of light that sway slowly across */
        for (int i = 0; i < 3; i++) {
            float ph = i * 2.1f, sp = 0.22f + 0.07f * i;
            float yc = -110 + 110 * i + 62 * sinf(x * 0.0062f + t * sp + ph) + 30 * sinf(x * 0.0141f - t * sp * 1.6f + ph * 1.7f);
            float d = y - yc, curtain = 0.45f + 0.55f * vnoise(x * 0.014f + t * 0.12f + i * 7, i * 3.3f + t * 0.16f);
            /* a bright lower edge, and the light trailing off above it */
            float b = d > 0 ? gauss(d / 15) : 0.55f * expf(d / 62) + 0.45f * gauss(d / 22);
            add(o, light_at(h, x / BACK_UW + 0.5f + 0.17f * i, t), k * (0.40f - 0.06f * i) * b * curtain);
        }
    }
    if (mode == HERO_PREHEAT) {                                    /* heating: heat that rises like fire, higher and faster with the temperature */
        float heat = clampf(h->heat, 0, 1), up = (256 - y) / BACK_UH;      /* 0 at the bottom, 1 at the top */
        float lick = fbm(x * 0.0125f + 0.5f * sinf(y * 0.018f + t * 1.4f), y * 0.0085f + t * (0.9f + 0.5f * heat));
        float reach = 0.38f + 0.62f * heat, d = lick * 1.35f + 0.24f - up / reach * 0.62f;
        float body = sstep(0.30f, 0.80f, d), core = sstep(0.62f, 1.0f, d);
        const col_t FIRE = { 255, 96, 16 }, HOT = { 255, 214, 120 };
        add(o, mix(C, FIRE, 0.5f), k * (0.34f + 0.16f * heat) * body);
        add(o, HOT, k * (0.16f + 0.20f * heat) * core);
        add(o, mix(C, FIRE, 0.35f), k * (0.10f + 0.28f * heat) * expf(-fmaxf(r - RING_U, 0) / 60) * (0.8f + 0.2f * sinf(t * 5)));   /* the ring's own heat */
    }
    if (mode == HERO_ACTIVE) {                                     /* at temperature: clouds that turn round the ring, and waves out of it */
        float a = t * 0.16f + 60 / (r + 60), c1 = cosf(a), s1 = sinf(a), c2 = cosf(-t * 0.09f), s2 = sinf(-t * 0.09f);
        /* (the noise is read through noise: wisps, not blots) */
        float qx = (x * c1 - y * s1) * 0.0075f, qy = (x * s1 + y * c1) * 0.0075f, wx = vnoise(qx * 1.3f + 5, qy * 1.3f + t * 0.13f), wy = vnoise(qx * 1.3f + 21, qy * 1.3f - t * 0.11f);
        float n = 0.72f * fbm(qx + 1.9f * wx + 2.7f, qy + 1.9f * wy + t * 0.07f) + 0.34f * vnoise((x * c2 - y * s2) * 0.006f + 13, (x * s2 + y * c2) * 0.006f);
        float dens = sstep(0.28f, 0.95f, n), wisp = 1 - fabsf(2 * fractf(n * 2.2f) - 1);
        add(o, C, k * (0.46f * dens + 0.13f * wisp * wisp * dens)); add(o, WHITE, k * 0.16f * dens * dens * dens);
        for (int i = 0; i < 3; i++) {
            float u = fractf(t / 4.2f + i / 3.0f), w = gauss((r - RING_U - 270 * u) / (7 + 16 * u));
            add(o, mix(C, WHITE, 0.25f), k * 0.55f * w * (1 - u) * (1 - u) * sstep(0, 0.05f, u));
        }
    }
    if (mode == HERO_DONE) {                                       /* the end: one wave across the screen, the light going down after it */
        float s = h->since, rr = RING_U * 0.6f + 420 * sstep(0, 1.1f, s);
        add(o, mix(C, WHITE, 0.45f), k * 0.8f * gauss((r - rr) / 26) * (1 - sstep(0.5f, 1.2f, s)));
        add(o, C, k * 0.30f * expf(-fmaxf(r - RING_U, 0) / 120) * (1 - sstep(1.0f, 4.2f, s)));
    }
}
#ifdef HERO_TOOLS
/* the home icon: Home at rest with a rainbow mood. The device with its light, the ring, and the backdrop's ribbons and
   dust, here behind the device too and brighter than on Home, so that they show at the icon's size. */
void pic_icon(uint8_t *rgba, int n) {
    lattice();
    const float t = 4, zoom = 1.13f, wide = 3.3f;            /* t: a moment when the ribbons cross well */
    hero_t h; memset(&h, 0, sizeof h); h.mode = h.was = HERO_IDLE; h.mood = 1; h.boost = -1; h.since = 9;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            col_t acc = { 0, 0, 0 };
            for (int s = 0; s < 9; s++) {
                float u = (x + (s % 3 + 0.5f) / 3) / n, v = (y + (s / 3 + 0.5f) / 3) / n;
                float hx = 128 + (u - 0.5f) * 256 / zoom, hy = 128 + (v - 0.5f) * 256 / zoom, dx = hx - CX, dy = hy - CY, r = sqrtf(dx * dx + dy * dy);
                float an = atan2f(dx, -dy); if (an < 0) an += TAU;
                const col_t C = light_at(&h, an / TAU, t);
                col_t o = mix((col_t){ 14, 13, 24 }, (col_t){ 4, 4, 9 }, v);
                back_mode(&o, HERO_IDLE, &h, dx * wide, dy * wide * 0.75f, r * wide, C, t, 2.5f);
                for (int i = 0; i < 26; i++) {
                    float a1 = hash1(i * 5 + 401), a2 = hash1(i * 5 + 402), a3 = hash1(i * 5 + 403), ex = dx - (a1 - 0.5f) * 220, ey = dy - (a2 - 0.5f) * 220, w = 1.2f + 1.5f * a3;
                    add(&o, mix(light_at(&h, a1, t), WHITE, 0.55f), 0.9f * a3 * expf(-(ex * ex + ey * ey) / (w * w)));
                }
                o = mul(o, 1 - 0.45f * (1 - sstep(RING - 14, RING, r)));
                add(&o, C, 0.95f * (1 - sstep(1.7f, 3.5f, fabsf(r - RING))) + 0.42f * expf(-fabsf(r - RING) / 7));
                float out = fmaxf(-fmaxf(inside(hx, hy, GLASS, 4), inside(hx, hy, BASE, 6)), 0);
                o = mul(o, 1 - 0.55f * expf(-out / 9));            /* (a little darker right round the device) */
                device(&o, hx, hy, light_at(&h, 0.35f, t), &h, 1, 1.35f, 1, t, false);
                add(&acc, (col_t){ clampf(o.r, 0, 255), clampf(o.g, 0, 255), clampf(o.b, 0, 255) }, 1 / 9.0f);
            }
            uint8_t *q = rgba + (y * n + x) * 4;
            q[0] = (uint8_t)clampf(acc.r, 0, 255); q[1] = (uint8_t)clampf(acc.g, 0, 255); q[2] = (uint8_t)clampf(acc.b, 0, 255); q[3] = 255;
        }
}
#endif
static void back_dot(uint8_t *rgba, float x, float y, float rad, col_t c, float amp) {      /* a small light, in layout units */
    const float ux = (float)BACK_UW / BACK_W, uy = (float)BACK_UH / BACK_H;
    if (amp <= 0.01f) return;
    amp *= sstep(-256, -226, y) * sstep(256, 206, y);
    int x0 = (int)floorf((x - 2.4f * rad + BACK_UW / 2) / ux), x1 = (int)ceilf((x + 2.4f * rad + BACK_UW / 2) / ux);
    int y0 = (int)floorf((y - 2.4f * rad + BACK_UH / 2) / uy), y1 = (int)ceilf((y + 2.4f * rad + BACK_UH / 2) / uy);
    for (int py = y0 < 0 ? 0 : y0; py <= y1 && py < BACK_H; py++)
        for (int px = x0 < 0 ? 0 : x0; px <= x1 && px < BACK_W; px++) {
            float ex = (px + 0.5f) * ux - BACK_UW / 2 - x, ey = (py + 0.5f) * uy - BACK_UH / 2 - y, w = amp * expf(-(ex * ex + ey * ey) / (rad * rad));
            uint8_t *q = rgba + (py * BACK_W + px) * 4;
            q[0] = (uint8_t)clampf(q[0] + c.r * w, 0, 255); q[1] = (uint8_t)clampf(q[1] + c.g * w, 0, 255); q[2] = (uint8_t)clampf(q[2] + c.b * w, 0, 255);
        }
}
static void back_dots(uint8_t *rgba, int mode, const hero_t *h, float t, float k) {
    if (mode == HERO_IDLE) for (int i = 0; i < 22; i++) {          /* dust that drifts and twinkles */
        float a1 = hash1(i * 5 + 401), a2 = hash1(i * 5 + 402), a3 = hash1(i * 5 + 403), a4 = hash1(i * 5 + 404);
        float x = (fractf(a1 + t * (0.006f + 0.010f * a3)) - 0.5f) * (BACK_UW + 40), y = (a2 - 0.5f) * 480 + 22 * sinf(t * (0.3f + 0.3f * a4) + a1 * TAU);
        float tw = 0.5f + 0.5f * sinf(t * (0.7f + a4) + a3 * TAU);
        back_dot(rgba, x, y, 5 + 4 * a4, mix(light_at(h, a1, t), WHITE, 0.45f), k * (0.12f + 0.5f * tw * tw));
    }
    if (mode == HERO_PREHEAT) {
        float heat = clampf(h->heat, 0, 1); int n = 22 + (int)(34 * heat);
        for (int i = 0; i < n; i++) {                              /* embers, all across, rising */
            float a1 = hash1(i * 5 + 501), a2 = hash1(i * 5 + 502), a3 = hash1(i * 5 + 503), a4 = hash1(i * 5 + 504);
            float u = fractf(t * (0.22f + 0.30f * a3) + a2);
            float x = (a1 - 0.5f) * 840 + 26 * sinf(u * (5 + 5 * a4) + a2 * TAU), y = 246 - 500 * u;
            back_dot(rgba, x, y, 5 + 4 * a4, mix((col_t){ 255, 120, 30 }, (col_t){ 255, 236, 180 }, (1 - u) * a3), k * 0.95f * (1 - u) * sstep(0, 0.08f, u));
        }
    }
    if (mode == HERO_ACTIVE) for (int i = 0; i < 34; i++) {        /* sparks carried outward with the waves */
        float a1 = hash1(i * 5 + 601), a2 = hash1(i * 5 + 602), a3 = hash1(i * 5 + 603), a4 = hash1(i * 5 + 604);
        float u = fractf(t * (0.12f + 0.14f * a3) + a2), ang = a1 * TAU + 0.5f * u, rad = RING_U + 12 + 270 * u;
        back_dot(rgba, rad * sinf(ang), -rad * cosf(ang), 5 + 4 * a4, mix(light_at(h, a1, t), WHITE, 0.5f), k * 0.8f * (1 - u) * sstep(0, 0.1f, u));
    }
    if (mode == HERO_DONE) for (int i = 0; i < 60; i++) {          /* and a shower of them at the end, in all the colours of the light */
        float a1 = hash1(i * 5 + 701), a2 = hash1(i * 5 + 702), a3 = hash1(i * 5 + 703), a4 = hash1(i * 5 + 704), s = h->since;
        float go = 1 - expf(-s * (1.3f + a3)), rad = RING_U * 0.8f + (90 + 260 * a2) * go;
        back_dot(rgba, rad * sinf(a1 * TAU), -rad * cosf(a1 * TAU) + 26 * s * s, 5 + 5 * a4, mix(light_at(h, a2, t), WHITE, 0.6f * a3),
                 k * (0.6f + 0.4f * sinf(t * 9 + a4 * TAU)) * (1 - sstep(1.4f + 1.6f * a4, 2.6f + 1.8f * a4, s)));
    }
}
void back_render(uint8_t *rgba, const hero_t *h, double tt) {
    lattice();
    const float t = (float)fmod(tt, 3600.0), in = back_in(h), out = h->was != h->mode ? 1 - in : 0;
    const bool a = back_of(h->mode) && in > 0, b = back_of(h->was) && out > 0;
    hero_t old = *h;                                               /* the mode before: where it had got to */
    if (h->was == HERO_DONE) old.since = 4.5f;
    for (int y = 0; y < BACK_H; y++)
        for (int x = 0; x < BACK_W; x++) {
            const float ux = (x + 0.5f) * BACK_UW / BACK_W - BACK_UW / 2, uy = (y + 0.5f) * BACK_UH / BACK_H - BACK_UH / 2, r = sqrtf(ux * ux + uy * uy);
            col_t o = { 0, 0, 0 };
            if (r > RING_U - 24) {                                 /* (what is inside the ring hides the rest) */
                float an = atan2f(ux, -uy); if (an < 0) an += TAU;
                const col_t C = light_at(h, an / TAU, t);
                if (b) back_mode(&o, h->was, &old, ux, uy, r, C, t, out);
                if (a) back_mode(&o, h->mode, h, ux, uy, r, C, t, in);
                o = mul(o, sstep(-256, -214, uy) * sstep(254, 150, uy));   /* no hard edge under the title or over the name */
            }
            const float dith = hash2(x, y);                        /* (dark gradients would show as bands) */
            uint8_t *q = rgba + (y * BACK_W + x) * 4;
            q[0] = (uint8_t)clampf(o.r + dith, 0, 255); q[1] = (uint8_t)clampf(o.g + dith, 0, 255); q[2] = (uint8_t)clampf(o.b + dith, 0, 255); q[3] = 255;
        }
    if (b) back_dots(rgba, h->was, &old, t, out);
    if (a) back_dots(rgba, h->mode, h, t, in);
}

/* ---- BC7, mode 6: one pair of RGBA endpoints (7 bits a channel and a shared low bit each) and 16 indices of 4 bits.
   The endpoints are the corners of the block's box of colours, paired by how each channel runs with the widest one;
   each pixel takes the nearest of the 16 steps between them. Blocks go in the texture's tiled order (FruitBasket's
   picture.tile_order: 16 x 16-block tiles, the address bits y0 y1 x0 x1 y2 x2 y3 x3). ---- */
static uint32_t tile_addr(uint32_t x, uint32_t y, uint32_t bw) {
    static const uint8_t from[8] = { 0, 1, 0, 1, 2, 2, 3, 3 }, is_x[8] = { 0, 0, 1, 1, 0, 1, 0, 1 };
    uint32_t m = 0;
    for (int b = 0; b < 8; b++) m |= ((is_x[b] ? x : y) >> from[b] & 1) << b;
    return ((y >> 4) * (bw >> 4) + (x >> 4)) << 8 | m;
}
static void bc7_block(int px[16][4], uint8_t *blk) {
    int lo[4], hi[4], wide = 0;
    for (int k = 0; k < 4; k++) {
        lo[k] = hi[k] = px[0][k];
        for (int i = 1; i < 16; i++) { if (px[i][k] < lo[k]) lo[k] = px[i][k]; if (px[i][k] > hi[k]) hi[k] = px[i][k]; }
        if (hi[k] - lo[k] > hi[wide] - lo[wide]) wide = k;
    }
    for (int k = 0; k < 4; k++) {                                /* a channel that falls where the widest rises: swap its ends */
        if (k == wide) continue;
        long cov = 0, mk = lo[k] + hi[k], mw = lo[wide] + hi[wide];
        for (int i = 0; i < 16; i++) cov += (2 * px[i][k] - mk) * (2 * px[i][wide] - mw);
        if (cov < 0) { int s = lo[k]; lo[k] = hi[k]; hi[k] = s; }
    }
    /* the low bit of an endpoint is one bit for all four channels: alpha's, so that 0 and 255 come out exact */
    int p0 = lo[3] & 1, p1 = hi[3] & 1, e0[4], e1[4], idx[16];
    long den = 0;
    for (int k = 0; k < 4; k++) { e0[k] = (lo[k] & ~1) | p0; e1[k] = (hi[k] & ~1) | p1; den += (long)(e1[k] - e0[k]) * (e1[k] - e0[k]); }
    for (int i = 0; i < 16; i++) {
        long dot = 0;
        for (int k = 0; k < 4; k++) dot += (long)(px[i][k] - e0[k]) * (e1[k] - e0[k]);
        long q = den ? (15 * dot + den / 2) / den : 0;
        idx[i] = q < 0 ? 0 : q > 15 ? 15 : (int)q;
    }
    if (idx[0] > 7) {                                             /* the first index has 3 bits: turn the block round */
        for (int k = 0; k < 4; k++) { int s = e0[k]; e0[k] = e1[k]; e1[k] = s; }
        int s = p0; p0 = p1; p1 = s;
        for (int i = 0; i < 16; i++) idx[i] = 15 - idx[i];
    }
    uint64_t a = 1u << 6, b = (uint64_t)p1 | (uint64_t)idx[0] << 1;
    for (int k = 0; k < 4; k++) a |= (uint64_t)(e0[k] >> 1) << (7 + 14 * k) | (uint64_t)(e1[k] >> 1) << (14 + 14 * k);
    a |= (uint64_t)p0 << 63;
    for (int i = 1; i < 16; i++) b |= (uint64_t)idx[i] << (4 * i);
    memcpy(blk, &a, 8); memcpy(blk + 8, &b, 8);
}
int pic_bc7(const uint8_t *rgba, int stride, int n, uint8_t *out, uint32_t *prev) {
    int changed = 0;
    for (int by = 0; by < n / 4; by++)
        for (int bx = 0; bx < n / 4; bx++) {
            int px[16][4]; bool dirty = !prev;
            for (int i = 0; i < 16; i++) {
                int x = bx * 4 + i % 4, y = by * 4 + i / 4;
                const uint8_t *p = rgba + ((size_t)y * stride + x) * 4;
                px[i][0] = p[0]; px[i][1] = p[1]; px[i][2] = p[2]; px[i][3] = p[3];
                if (prev) {
                    uint32_t v = (uint32_t)(p[3] ? p[3] : 1) << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];   /* (never 0: clear black is not a cleared prev) */
                    if (prev[y * n + x] != v) { dirty = true; prev[y * n + x] = v; }
                }
            }
            if (!dirty) continue;
            changed++;
            bc7_block(px, out + 16 * tile_addr((uint32_t)bx, (uint32_t)by, (uint32_t)n / 4));
        }
    return changed;
}

void pic_bc7a(const uint8_t *rgba, uint8_t *out) {
    for (int by = 0; by < TILE_N / 4; by++)
        for (int bx = 0; bx < TILE_N / 4; bx++) {
            int px[16][4], sum[3] = { 0, 0, 0 }, cover = 0;
            for (int i = 0; i < 16; i++) {
                const uint8_t *p = rgba + ((by * 4 + i / 4) * TILE_N + bx * 4 + i % 4) * 4;
                for (int k = 0; k < 4; k++) px[i][k] = p[k];
                for (int k = 0; k < 3; k++) sum[k] += p[k] * p[3];
                cover += p[3];
            }
            if (cover) for (int i = 0; i < 16; i++) if (!px[i][3]) for (int k = 0; k < 3; k++) px[i][k] = sum[k] / cover;
            bc7_block(px, out + 16 * tile_addr((uint32_t)bx, (uint32_t)by, TILE_N / 4));
        }
}

/* a profile's colour: a disc, and for the profile in use a white ring round it (far enough from the disc that no
   block holds both) */
void pic_dot(const uint8_t rgb[3], bool ring, uint8_t *out) {
    const float c = TILE_N / 2.0f;
    for (int by = 0; by < TILE_N / 4; by++)
        for (int bx = 0; bx < TILE_N / 4; bx++) {
            int px[16][4];
            for (int i = 0; i < 16; i++) {
                float x = bx * 4 + i % 4 + 0.5f - c, y = by * 4 + i / 4 + 0.5f - c, r = sqrtf(x * x + y * y);
                float disc = clampf(40.5f - r, 0, 1), rg = ring ? clampf(3.0f - fabsf(r - 55), 0, 1) : 0;
                bool white = r > 47;
                for (int k = 0; k < 3; k++) px[i][k] = white ? 255 : rgb[k];
                px[i][3] = (int)((white ? rg : disc) * 255 + 0.5f);
            }
            bc7_block(px, out + 16 * tile_addr((uint32_t)bx, (uint32_t)by, TILE_N / 4));
        }
}

/* the shortcuts' buttons. Drawn where they are seen, 384 x 128, each texel being three of those across (so three
   samples a texel): a square, a circle and a cross of the same weight */
void pic_shapes(uint8_t *out) {
    const float half = 6.5f;
    for (int by = 0; by < TILE_N / 4; by++)
        for (int bx = 0; bx < TILE_N / 4; bx++) {
            int px[16][4];
            for (int i = 0; i < 16; i++) {
                int tx = bx * 4 + i % 4, ty = by * 4 + i / 4; float cov = 0;
                for (int sx = 0; sx < 3; sx++) {
                    float u = tx * 3 + sx + 0.5f, v = ty + 0.5f - 64; int which = (int)(u / 128);
                    float x = u - (64 + 128 * which), ax = fabsf(x), ay = fabsf(v), c;
                    if (which == 0) c = clampf(half + 0.5f - fabsf(fmaxf(ax, ay) - 37.5f), 0, 1);
                    else if (which == 1) c = clampf(half + 0.5f - fabsf(sqrtf(x * x + v * v) - 41.5f), 0, 1);
                    else {
                        float d1 = fabsf(x - v) * 0.70710678f, d2 = fabsf(x + v) * 0.70710678f, d = fminf(d1, d2), along = fmaxf(d1, d2);
                        c = clampf(half + 0.5f - d, 0, 1) * clampf(60.5f - along, 0, 1);
                    }
                    cov += c;
                }
                px[i][0] = px[i][1] = px[i][2] = 255; px[i][3] = (int)(cov / 3 * 255 + 0.5f);
            }
            bc7_block(px, out + 16 * tile_addr((uint32_t)bx, (uint32_t)by, TILE_N / 4));
        }
}

static const struct { const char *name; uint8_t c[3]; } PAL[PAL_COLS] = {
    { "Red", { 255, 0, 0 } }, { "Orange", { 255, 80, 0 } }, { "Yellow", { 255, 200, 0 } }, { "Lime", { 140, 255, 0 } },
    { "Green", { 0, 255, 0 } }, { "Teal", { 0, 255, 140 } }, { "Cyan", { 0, 200, 255 } }, { "Azure", { 0, 90, 255 } },
    { "Blue", { 0, 0, 255 } }, { "Purple", { 128, 0, 255 } }, { "Pink", { 255, 0, 160 } } };
static const char *const PAL_KIND[PAL_ROWS] = { "", "Light ", "Soft ", "Dim ", "Low ", "Faint " };

void pal_rgb(int row, int col, uint8_t rgb[3]) {
    static const int white[3] = { 0, 90, 153 }, light[3] = { 166, 102, 51 };   /* of 255 */
    for (int k = 0; k < 3; k++) {
        int c = PAL[col].c[k];
        rgb[k] = (uint8_t)(row <= 2 ? c + ((255 - c) * white[row] + 127) / 255 : (c * light[row - 3] + 127) / 255);
    }
}
void pal_name(int row, int col, char *out, size_t n) {
    snprintf(out, n, "%s%s", PAL_KIND[row], PAL[col].name);
}
bool pal_find(const uint8_t rgb[3], int *row, int *col) {
    for (int r = 0; r < PAL_ROWS; r++) for (int c = 0; c < PAL_COLS; c++) {
        uint8_t p[3]; pal_rgb(r, c, p);
        if (!memcmp(p, rgb, 3)) { *row = r; *col = c; return true; }
    }
    return false;
}

/* how far (x, y) is outside a w x h box with round corners around the origin, in units */
static float box_dist(float x, float y, float w, float h, float r) {
    float qx = fabsf(x) - w / 2 + r, qy = fabsf(y) - h / 2 + r, ox = fmaxf(qx, 0), oy = fmaxf(qy, 0);
    return sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0) - r;
}

void pic_palette(uint8_t *rgba, float col, float row, float on, const uint8_t rgb[3], const uint8_t (*mine)[3], int n) {
    const float gw = PAL_COLS * PAL_W * PAL_SX, gh = PAL_ROWS * PAL_H * PAL_SY, mid = PAL_X * PAL_SX + gw / 2;
    const float cx = (PAL_X + (col + 0.5f) * PAL_W) * PAL_SX, cy = (PAL_Y + (row + 0.5f) * PAL_H + PAL_GAP * clampf(row - (PAL_ROWS - 1), 0, 1)) * PAL_SY;
    const int my = PAL_Y + PAL_ROWS * PAL_H + PAL_GAP;               /* the top of the user's row */
    const float fw = PAL_W * PAL_SX + 10, fh = PAL_H * PAL_SY + 10, line = 8, aa = 2.6f;       /* the frame: a little over its colour */
    uint8_t cell[PAL_ROWS][PAL_COLS][3];
    for (int r = 0; r < PAL_ROWS; r++) for (int c = 0; c < PAL_COLS; c++) pal_rgb(r, c, cell[r][c]);
    for (int y = 0; y < HERO_N; y++) for (int x = 0; x < HERO_N; x++) {
        float X = (x + 0.5f) * PAL_SX, Y = (y + 0.5f) * PAL_SY, v[3] = { 0, 0, 0 };
        uint8_t *p = rgba + (y * HERO_N + x) * 4;
        int c = (x - PAL_X) / PAL_W, r = (y - PAL_Y) / PAL_H;
        if (x >= PAL_X && y >= PAL_Y && c < PAL_COLS && r < PAL_ROWS) {
            float a = clampf(0.5f - box_dist(X - mid, Y - (PAL_Y * PAL_SY + gh / 2), gw, gh, 18) / aa, 0, 1);
            for (int k = 0; k < 3; k++) v[k] = cell[r][c][k] * a;
        } else if (x >= PAL_X && c < PAL_COLS && y >= my && y < my + PAL_H) {      /* each of the user's in a box of its own */
            float bx = X - (PAL_X + (c + 0.5f) * PAL_W) * PAL_SX, by = Y - (my + PAL_H / 2.0f) * PAL_SY;
            float a = clampf(0.5f - box_dist(bx, by, PAL_W * PAL_SX - 8, PAL_H * PAL_SY - 6, 12) / aa, 0, 1);
            float plus = c != n ? 0 : clampf(0.5f - fminf(fmaxf(fabsf(bx) - 11, fabsf(by) - 2), fmaxf(fabsf(by) - 11, fabsf(bx) - 2)) / aa, 0, 1);
            for (int k = 0; k < 3; k++) v[k] = c < n ? mine[c][k] * a : 44 * a + (150 - 44) * plus;
        } else if (y >= 4 && y < 36) {                                /* the bar: the colour chosen */
            float a = clampf(0.5f - box_dist(X - mid, Y - 40, gw, 64, 18) / aa, 0, 1);
            for (int k = 0; k < 3; k++) v[k] = rgb[k] * a;
        }
        if (on > 0) {
            float d = box_dist(X - cx, Y - cy, fw, fh, 12);
            if (d < line + 14) {
                float shade = clampf(1 - (d - line) / 12, 0, 1) * 0.55f * on, in = clampf(0.5f - d / aa, 0, 1) * on;
                float frame = clampf(0.5f - (d - line) / aa, 0, 1) * on;
                for (int k = 0; k < 3; k++) {
                    v[k] *= 1 - shade;
                    v[k] += (255 - v[k]) * frame;
                    v[k] += (rgb[k] - v[k]) * in;
                }
            }
        }
        for (int k = 0; k < 3; k++) p[k] = (uint8_t)clampf(v[k] + 0.5f, 0, 255);
        p[3] = 255;
    }
}

void pic_chart(uint8_t *rgba, const int *vals, int n, float avg, float grow) {
    const int W = HERO_N, H = HERO_N / 2, x0 = 4, x1 = W - 4, y0 = 10, y1 = H - 6;
    int mx = 1; for (int i = 0; i < n; i++) if (vals[i] > mx) mx = vals[i];
    if (avg > mx) mx = (int)avg + 1;
    const int top = mx <= 5 ? 5 : mx <= 10 ? 10 : (mx + 9) / 10 * 10;      /* a round number at the top */
    const float slot = (float)(x1 - x0) / (n > 0 ? n : 1), bw = slot * 0.6f;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint8_t *p = rgba + (y * W + x) * 4;
            float c[3] = { 0, 0, 0 };
            if (y == y1 || y == (y0 + y1) / 2 || y == y0) c[0] = c[1] = c[2] = 38;                /* the floor, half way, the top */
            if (n > 0 && x >= x0 && x < x1) {
                int i = (int)((x - x0) / slot); if (i >= n) i = n - 1;
                float g = clampf(grow * (1 + 0.7f) - 0.7f * i / n, 0, 1); g = 1 - (1 - g) * (1 - g) * (1 - g);   /* one after another, easing out */
                float hgt = vals[i] > 0 ? fmaxf((float)vals[i] / top * (y1 - y0) * g, 2 * g) : 0;
                float cxb = x0 + slot * (i + 0.5f), ax = bw / 2 - fabsf(x + 0.5f - cxb), ay = y + 0.5f - (y1 - hgt), rad = fminf(bw / 2, 4);
                float cov = clampf(ax + 0.5f, 0, 1) * clampf(ay + 0.5f, 0, 1);
                if (ay < rad && ax < rad) { float qx = rad - ax, qy = rad - ay; cov = clampf(rad + 0.5f - sqrtf(qx * qx + qy * qy), 0, 1); }   /* round shoulders */
                if (y >= y1 || hgt <= 0) cov = 0;
                if (cov > 0) {
                    bool today = i == n - 1; float up = clampf(ay / (y1 - y0), 0, 1);           /* lighter at the top of a bar */
                    float bar[3] = { today ? 120 : 40, today ? 245 : 205 - 60 * up, today ? 150 : 110 + 60 * up };
                    for (int k = 0; k < 3; k++) c[k] = c[k] * (1 - cov) + bar[k] * cov;
                }
            }
            if (avg > 0) {
                float ya = y1 - avg / top * (y1 - y0);
                if (fabsf(y + 0.5f - ya) < 0.8f && (x / 4) % 2 == 0 && x < x0 + (x1 - x0) * grow) c[0] = c[1] = c[2] = 190;
            }
            p[0] = (uint8_t)c[0]; p[1] = (uint8_t)c[1]; p[2] = (uint8_t)c[2]; p[3] = 255;
        }
}
