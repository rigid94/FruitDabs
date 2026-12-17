/*
 * Colours by name, mood lights as runs of colours, and telling from a run
 * read back from the device which mood it is.
 *
 * The run made here for a given mood, colour and length must stay the same
 * for ever: it is the only record, on the device, of what was chosen.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "peak.h"

static const double TWO_PI = 6.283185307179586476925286766559;

/* ---- the preset colours --------------------------------------------------- */

static const struct {
    const char *name;
    peak_rgb value;
} presets[PEAK_COLOURS] = {
    {"Red", {255, 0, 0}},      {"Orange", {255, 80, 0}},   {"Yellow", {255, 200, 0}},
    {"Green", {0, 255, 0}},    {"Teal", {0, 255, 140}},    {"Cyan", {0, 200, 255}},
    {"Blue", {0, 0, 255}},     {"Purple", {128, 0, 255}},  {"Pink", {255, 0, 160}},
    {"White", {255, 255, 255}},
};

const char *peak_colour_name(int index)
{
    return index >= 0 && index < PEAK_COLOURS ? presets[index].name : "";
}

peak_rgb peak_colour_value(int index)
{
    return presets[index >= 0 && index < PEAK_COLOURS ? index : PEAK_COLOURS - 1].value;
}

int peak_colour_find(peak_rgb c)
{
    for (int i = 0; i < PEAK_COLOURS; i++)
        if (peak_rgb_same(presets[i].value, c))
            return i;
    return -1;
}

char *peak_colour_text(peak_rgb c, char out[PEAK_COLOUR_TEXT])
{
    int i = peak_colour_find(c);

    if (i >= 0)
        snprintf(out, PEAK_COLOUR_TEXT, "%s", presets[i].name);
    else
        snprintf(out, PEAK_COLOUR_TEXT, "#%02X%02X%02X", c.r, c.g, c.b);
    return out;
}

/* ---- arithmetic on colours -------------------------------------------------- */

static uint8_t channel(double v)
{
    if (!(v > 0.0))
        return 0;
    return v >= 255.0 ? 255 : (uint8_t)lround(v);
}

static peak_rgb blend(peak_rgb a, peak_rgb b, double w)
{
    peak_rgb c = {channel(a.r + (b.r - a.r) * w), channel(a.g + (b.g - a.g) * w),
                  channel(a.b + (b.b - a.b) * w)};
    return c;
}

struct hsv {
    double h; /* degrees, 0 to under 360 */
    double s, v;
};

static struct hsv to_hsv(peak_rgb c)
{
    double r = c.r / 255.0, g = c.g / 255.0, b = c.b / 255.0;
    double most = fmax(r, fmax(g, b)), least = fmin(r, fmin(g, b));
    double span = most - least;
    struct hsv o = {0.0, 0.0, most};

    if (span <= 0.0)
        return o;
    o.s = span / most;
    if (most == r)
        o.h = 60.0 * ((g - b) / span);
    else if (most == g)
        o.h = 60.0 * ((b - r) / span + 2.0);
    else
        o.h = 60.0 * ((r - g) / span + 4.0);
    if (o.h < 0.0)
        o.h += 360.0;
    return o;
}

static peak_rgb from_hsv(double h, double s, double v)
{
    double sector, f, p, q, t, r, g, b;
    peak_rgb c;

    h = fmod(h, 360.0);
    if (h < 0.0)
        h += 360.0;
    sector = floor(h / 60.0);
    f = h / 60.0 - sector;
    p = v * (1.0 - s);
    q = v * (1.0 - s * f);
    t = v * (1.0 - s * (1.0 - f));
    switch ((int)sector % 6) {
    case 0: r = v; g = t; b = p; break;
    case 1: r = q; g = v; b = p; break;
    case 2: r = p; g = v; b = t; break;
    case 3: r = p; g = q; b = v; break;
    case 4: r = t; g = p; b = v; break;
    default: r = v; g = p; b = q; break;
    }
    c.r = channel(r * 255.0);
    c.g = channel(g * 255.0);
    c.b = channel(b * 255.0);
    return c;
}

/* ---- the moods ---------------------------------------------------------------- */

static const char *const mood_names[PEAK_MOOD_CUSTOM + 1] = {
    "Off",   "Breathe", "Shift",  "Duo",   "Rainbow", "Sunset",
    "Ocean", "Aurora",  "Ember",  "Candy", "Custom",
};

/* Sunset to Candy: four stops, evenly round the loop. */
static const peak_rgb stops[PEAK_MOOD_CANDY - PEAK_MOOD_SUNSET + 1][4] = {
    {{255, 94, 0}, {255, 0, 102}, {122, 0, 255}, {255, 0, 102}},
    {{0, 64, 255}, {0, 200, 255}, {0, 255, 160}, {0, 200, 255}},
    {{0, 255, 128}, {0, 192, 255}, {128, 64, 255}, {0, 192, 255}},
    {{255, 32, 0}, {255, 128, 0}, {255, 192, 64}, {255, 128, 0}},
    {{255, 0, 160}, {255, 224, 0}, {0, 208, 255}, {160, 0, 255}},
};

const char *peak_mood_name(int mood)
{
    return mood >= 0 && mood <= PEAK_MOOD_CUSTOM ? mood_names[mood] : "";
}

bool peak_mood_uses_colour(int mood)
{
    return mood >= PEAK_MOOD_OFF && mood <= PEAK_MOOD_DUO;
}

bool peak_mood_make(int mood, peak_rgb base, peak_rgb *run, int n)
{
    struct hsv hsv = to_hsv(base);
    peak_rgb other;

    if (mood < PEAK_MOOD_OFF || mood > PEAK_MOOD_CANDY || n < 1 || n > PEAK_RUN_MAX ||
        (mood != PEAK_MOOD_OFF && n < PEAK_MOOD_RUN_MIN))
        return false;
    other = from_hsv(hsv.h + 150.0, hsv.s < 0.3 ? 1.0 : hsv.s, hsv.v);

    for (int i = 0; i < n; i++) {
        double t = (double)i / n;
        double w = 0.5 - 0.5 * cos(TWO_PI * t); /* 0 at the start, 1 half way round */

        switch (mood) {
        case PEAK_MOOD_OFF:
            run[i] = base;
            break;
        case PEAK_MOOD_BREATHE: {
            double k = 1.0 - 0.9 * w;

            run[i] = (peak_rgb){channel(base.r * k), channel(base.g * k), channel(base.b * k)};
            break;
        }
        case PEAK_MOOD_SHIFT:
            run[i] = from_hsv(hsv.h + 40.0 * sin(TWO_PI * t), hsv.s, hsv.v);
            break;
        case PEAK_MOOD_DUO:
            run[i] = blend(base, other, w);
            break;
        case PEAK_MOOD_RAINBOW:
            run[i] = from_hsv(360.0 * t, 1.0, 1.0);
            break;
        default: {
            const peak_rgb *stop = stops[mood - PEAK_MOOD_SUNSET];
            int at = 4 * i / n; /* whole numbers: an entry on a stop is the stop */
            double f = (double)(4 * i % n) / n;

            run[i] = blend(stop[at], stop[(at + 1) % 4], f * f * (3.0 - 2.0 * f));
            break;
        }
        }
    }
    /* The colour a mood was made from is read back from its first entry: it
     * is there bit for bit, whatever the trip through HSV did. */
    if (peak_mood_uses_colour(mood))
        run[0] = base;
    return true;
}

/* Are two runs the same, give or take `slack` in every channel? */
static bool runs_match(const peak_rgb *a, const peak_rgb *b, int n, int slack)
{
    for (int i = 0; i < n; i++)
        if (abs(a[i].r - b[i].r) > slack || abs(a[i].g - b[i].g) > slack || abs(a[i].b - b[i].b) > slack)
            return false;
    return true;
}

int peak_light_mood(const peak_light *light)
{
    peak_rgb made[PEAK_RUN_MAX];
    int n = light->played;

    if (!light->readable || light->steady)
        return PEAK_MOOD_OFF;
    if (n < PEAK_MOOD_RUN_MIN || n > PEAK_RUN_MAX)
        return PEAK_MOOD_CUSTOM;
    /* Exactly one of ours first; then one that is off by a single step here and
     * there: runs made in single precision (builds before this backend) round that way. */
    for (int slack = 0; slack <= 1; slack++)
        for (int mood = PEAK_MOOD_BREATHE; mood <= PEAK_MOOD_CANDY; mood++)
            if (peak_mood_make(mood, light->run[0], made, n) && runs_match(light->run, made, n, slack))
                return mood;
    return PEAK_MOOD_CUSTOM;
}

peak_rgb peak_run_colour_at(const peak_rgb *run, int n, double seconds)
{
    static const peak_rgb black = {0, 0, 0};
    double at;
    int i;

    if (n < 1)
        return black;
    if (seconds - seconds != 0.0) /* infinite or NaN */
        return run[0];
    at = fmod(seconds, PEAK_PREVIEW_SECONDS) / PEAK_PREVIEW_SECONDS;
    if (at < 0.0)
        at += 1.0;
    at *= n;
    i = (int)at;
    if (i >= n) /* rounding at the very end of the loop */
        return run[0];
    return blend(run[i], run[(i + 1) % n], at - i);
}
