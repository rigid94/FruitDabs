/*
 * Everything that needs no device: colours and moods (against numbers worked
 * out by hand), decoding, text, the CBOR walk, the remembered devices and
 * their file, the two notification rules.
 */
#include <math.h>
#include <unistd.h>

#include "peak_internal.h"
#include "testkit.h"

#define CHECK_RGB(c, R, G, B)                                                          \
    do {                                                                               \
        peak_rgb tk_c = (c);                                                           \
        tk_checks++;                                                                   \
        if (tk_c.r != (R) || tk_c.g != (G) || tk_c.b != (B)) {                         \
            tk_failed++;                                                               \
            printf("  FAIL %s:%d: %s is %d, %d, %d; expected %d, %d, %d\n", __FILE__,  \
                   __LINE__, #c, tk_c.r, tk_c.g, tk_c.b, (R), (G), (B));               \
        }                                                                              \
    } while (0)

static void colours(void)
{
    char t[PEAK_COLOUR_TEXT];

    for (int i = 0; i < PEAK_COLOURS; i++) {
        CHECK_EQ(peak_colour_find(peak_colour_value(i)), i);
        CHECK(strcmp(peak_colour_text(peak_colour_value(i), t), peak_colour_name(i)) == 0);
    }
    CHECK_RGB(peak_colour_value(1), 255, 80, 0);
    CHECK_RGB(peak_colour_value(4), 0, 255, 140);
    CHECK_RGB(peak_colour_value(7), 128, 0, 255);
    CHECK_RGB(peak_colour_value(9), 255, 255, 255);
    CHECK_RGB(peak_colour_value(-1), 255, 255, 255);
    CHECK_EQ(peak_colour_find((peak_rgb){255, 80, 1}), -1);
    CHECK(strcmp(peak_colour_text((peak_rgb){255, 80, 1}, t), "#FF5001") == 0);
    CHECK(strcmp(peak_colour_name(10), "") == 0 && strcmp(peak_colour_name(-1), "") == 0);
}

/* ---- moods ------------------------------------------------------------------------ */

static void moods_from_a_colour(void)
{
    peak_rgb r[PEAK_RUN_MAX];

    CHECK(peak_mood_make(PEAK_MOOD_OFF, (peak_rgb){1, 2, 3}, r, 3));
    for (int i = 0; i < 3; i++)
        CHECK_RGB(r[i], 1, 2, 3);

    /* four entries: w is 0, 1/2, 1, 1/2; the factor 1, 0.55, 0.1, 0.55 */
    CHECK(peak_mood_make(PEAK_MOOD_BREATHE, (peak_rgb){200, 100, 0}, r, 4));
    CHECK_RGB(r[0], 200, 100, 0);
    CHECK_RGB(r[1], 110, 55, 0);
    CHECK_RGB(r[2], 20, 10, 0);
    CHECK_RGB(r[3], 110, 55, 0);

    /* red swayed by 0, +40, 0, -40 degrees: 40/60 of 255 is 170 */
    CHECK(peak_mood_make(PEAK_MOOD_SHIFT, (peak_rgb){255, 0, 0}, r, 4));
    CHECK_RGB(r[0], 255, 0, 0);
    CHECK_RGB(r[1], 255, 170, 0);
    CHECK_RGB(r[2], 255, 0, 0);
    CHECK_RGB(r[3], 255, 0, 170);

    /* 200, 0, 0 turned 150 degrees is 0, 200, 100 */
    CHECK(peak_mood_make(PEAK_MOOD_DUO, (peak_rgb){200, 0, 0}, r, 4));
    CHECK_RGB(r[0], 200, 0, 0);
    CHECK_RGB(r[1], 100, 100, 50);
    CHECK_RGB(r[2], 0, 200, 100);
    CHECK_RGB(r[3], 100, 100, 50);

    /* a grey has no hue: its partner is fully saturated, 0, 100, 50 */
    CHECK(peak_mood_make(PEAK_MOOD_DUO, (peak_rgb){100, 100, 100}, r, 4));
    CHECK_RGB(r[0], 100, 100, 100);
    CHECK_RGB(r[1], 50, 100, 75);
    CHECK_RGB(r[2], 0, 100, 50);
}

static void moods_with_their_own_colours(void)
{
    static const peak_rgb any = {9, 9, 9};
    peak_rgb r[PEAK_RUN_MAX];

    CHECK(peak_mood_make(PEAK_MOOD_RAINBOW, any, r, 6));
    CHECK_RGB(r[0], 255, 0, 0);
    CHECK_RGB(r[1], 255, 255, 0);
    CHECK_RGB(r[2], 0, 255, 0);
    CHECK_RGB(r[3], 0, 255, 255);
    CHECK_RGB(r[4], 0, 0, 255);
    CHECK_RGB(r[5], 255, 0, 255);
    CHECK(peak_mood_make(PEAK_MOOD_RAINBOW, any, r, 8));
    CHECK_RGB(r[1], 255, 191, 0); /* 45 degrees: 191.25 */

    /* with 16 entries, entry 1 is a quarter of the way to the second stop;
     * smoothed, 0.0625 x 2.5 = 0.15625 */
    CHECK(peak_mood_make(PEAK_MOOD_SUNSET, any, r, 16));
    CHECK_RGB(r[0], 255, 94, 0);
    CHECK_RGB(r[1], 255, 79, 16); /* 79.31, 15.94 */
    CHECK_RGB(r[2], 255, 47, 51); /* half way */
    CHECK_RGB(r[4], 255, 0, 102);
    CHECK_RGB(r[8], 122, 0, 255);
    CHECK_RGB(r[12], 255, 0, 102);
    CHECK(peak_mood_make(PEAK_MOOD_OCEAN, any, r, 16));
    CHECK_RGB(r[0], 0, 64, 255);
    CHECK_RGB(r[1], 0, 85, 255); /* 85.25 */
    CHECK_RGB(r[8], 0, 255, 160);
    CHECK(peak_mood_make(PEAK_MOOD_AURORA, any, r, 16));
    CHECK_RGB(r[1], 0, 245, 148); /* 245.16, 147.84 */
    CHECK_RGB(r[8], 128, 64, 255);
    CHECK(peak_mood_make(PEAK_MOOD_EMBER, any, r, 8));
    CHECK_RGB(r[3], 255, 160, 32);
    CHECK_RGB(r[6], 255, 128, 0);
    CHECK(peak_mood_make(PEAK_MOOD_CANDY, any, r, 8));
    CHECK_RGB(r[2], 255, 224, 0);
    CHECK_RGB(r[5], 80, 104, 255);
    CHECK_RGB(r[6], 160, 0, 255);
}

static void moods_that_cannot_be_made(void)
{
    static const peak_rgb base = {255, 0, 0};
    peak_rgb r[PEAK_RUN_MAX + 1], was[PEAK_RUN_MAX + 1];

    memset(r, 0x77, sizeof r);
    memcpy(was, r, sizeof r);
    CHECK(!peak_mood_make(PEAK_MOOD_BREATHE, base, r, 3));
    CHECK(!peak_mood_make(PEAK_MOOD_CANDY, base, r, 33));
    CHECK(!peak_mood_make(PEAK_MOOD_OFF, base, r, 0));
    CHECK(!peak_mood_make(PEAK_MOOD_CUSTOM, base, r, 32));
    CHECK(!peak_mood_make(-1, base, r, 32));
    CHECK_MEM(r, was, sizeof r);
    CHECK(strcmp(peak_mood_name(PEAK_MOOD_EMBER), "Ember") == 0);
    CHECK(strcmp(peak_mood_name(PEAK_MOOD_CUSTOM), "Custom") == 0);
    CHECK(strcmp(peak_mood_name(11), "") == 0);
    for (int m = 0; m <= PEAK_MOOD_CUSTOM; m++)
        CHECK_EQ(peak_mood_uses_colour(m), m <= 3);
}

static peak_light light_of(const peak_rgb *run, int n)
{
    peak_light l;

    memset(&l, 0, sizeof l);
    l.readable = l.steady = true;
    l.played = (uint8_t)n;
    l.colour = run[0];
    memcpy(l.run, run, (size_t)n * sizeof run[0]);
    for (int i = 1; i < n; i++)
        l.steady = l.steady && peak_rgb_same(run[i], run[0]);
    return l;
}

/* Every mood, made from all sorts of colours at every length, is named as
 * itself, and its first entry is the colour it was made from. */
static void moods_are_named(void)
{
    static const peak_rgb bases[] = {{255, 0, 0},    {255, 80, 0},  {0, 255, 140}, {128, 0, 255},
                                     {255, 255, 255}, {13, 77, 201}, {90, 10, 50},  {200, 190, 30}};

    for (int n = PEAK_MOOD_RUN_MIN; n <= PEAK_RUN_MAX; n++)
        for (size_t b = 0; b < sizeof bases / sizeof bases[0]; b++)
            for (int m = 1; m < PEAK_MOODS; m++) {
                peak_rgb r[PEAK_RUN_MAX];
                peak_light l;

                CHECK(peak_mood_make(m, bases[b], r, n));
                if (peak_mood_uses_colour(m))
                    CHECK(peak_rgb_same(r[0], bases[b]));
                l = light_of(r, n);
                /* white has no hue to sway: nothing moves */
                if (l.steady)
                    CHECK(m == PEAK_MOOD_SHIFT && bases[b].r == bases[b].g);
                CHECK_EQ(peak_light_mood(&l), l.steady ? PEAK_MOOD_OFF : m);
            }
}

static void other_runs_are_custom(void)
{
    peak_rgb r[PEAK_RUN_MAX];
    peak_light l;

    peak_mood_make(PEAK_MOOD_BREATHE, (peak_rgb){255, 80, 0}, r, 32);
    r[9].g = (uint8_t)(r[9].g + 9);
    l = light_of(r, 32);
    CHECK_EQ(peak_light_mood(&l), PEAK_MOOD_CUSTOM);
    r[9].g = (uint8_t)(r[9].g - 8); /* one step off: another rounding, still ours */
    l = light_of(r, 32);
    CHECK_EQ(peak_light_mood(&l), PEAK_MOOD_BREATHE);

    r[0] = r[1] = (peak_rgb){1, 2, 3};
    r[2] = (peak_rgb){3, 2, 1};
    l = light_of(r, 3); /* too short for any of ours */
    CHECK_EQ(peak_light_mood(&l), PEAK_MOOD_CUSTOM);
    CHECK(!peak_light_takes_mood(&l));

    memset(&l, 0, sizeof l);
    CHECK_EQ(peak_light_mood(&l), PEAK_MOOD_OFF);
    CHECK(!peak_light_takes_mood(&l));
}

static void preview(void)
{
    static const peak_rgb r[4] = {{0, 0, 0}, {100, 0, 0}, {200, 40, 0}, {60, 0, 0}};

    CHECK_RGB(peak_run_colour_at(r, 4, 0.0), 0, 0, 0);
    CHECK_RGB(peak_run_colour_at(r, 4, 2.0), 100, 0, 0);
    CHECK_RGB(peak_run_colour_at(r, 4, 3.0), 150, 20, 0);
    CHECK_RGB(peak_run_colour_at(r, 4, 7.0), 30, 0, 0); /* last to first */
    CHECK_RGB(peak_run_colour_at(r, 4, 8.0 * 1000 + 2.0), 100, 0, 0);
    CHECK_RGB(peak_run_colour_at(r, 4, -1.0), 30, 0, 0);
    CHECK_RGB(peak_run_colour_at(r, 1, 5.5), 0, 0, 0);
    CHECK_RGB(peak_run_colour_at(r, 4, (double)NAN), 0, 0, 0);
    CHECK_RGB(peak_run_colour_at(r, 0, 1.0), 0, 0, 0);
}

/* ---- decoding ------------------------------------------------------------------------ */

static bool battery_float(float f, bool capacity, float *out)
{
    uint8_t v[4];

    peak_wr_float(v, f);
    return peak_decode_battery(v, 4, capacity, out);
}

static bool battery_int(uint32_t i, bool capacity, float *out)
{
    uint8_t v[4] = {(uint8_t)i, (uint8_t)(i >> 8), (uint8_t)(i >> 16), (uint8_t)(i >> 24)};

    return peak_decode_battery(v, 4, capacity, out);
}

static void battery(void)
{
    float p = -1;

    CHECK(battery_float(73.0f, false, &p) && p == 73.0f);
    CHECK(battery_float(0.0f, false, &p) && p == 0.0f);
    CHECK(battery_float(0.5f, false, &p) && p == 50.0f);
    CHECK(battery_float(1.0f, false, &p) && p == 100.0f);
    CHECK(battery_float(100.4f, false, &p) && p == 100.0f);
    p = 42.0f;
    CHECK(!battery_float(101.0f, false, &p));
    CHECK(!battery_float(-5.0f, false, &p));
    CHECK(!battery_float(NAN, false, &p));
    CHECK(!battery_float(INFINITY, false, &p));
    CHECK(!battery_float(3000.0f, true, &p)); /* a capacity, not "3000 %" */
    CHECK(!battery_int(3000, true, &p));      /* nor 30 % */
    CHECK(p == 42.0f);
    CHECK(battery_int(88, false, &p) && p == 88.0f);
    CHECK(battery_int(735, false, &p) && fabsf(p - 73.5f) < 0.001f);
    CHECK(battery_int(7350, false, &p) && fabsf(p - 73.5f) < 0.001f);
    CHECK(!battery_int(20000, false, &p));
    CHECK(peak_decode_battery((const uint8_t *)"\x40\x00", 2, false, &p) && p == 64.0f);
    CHECK(peak_decode_battery((const uint8_t *)"\x40\x00\xFF", 3, false, &p) && p == 64.0f);
    CHECK(peak_decode_battery((const uint8_t *)"\x33", 1, false, &p) && p == 51.0f);
    CHECK(!peak_decode_battery((const uint8_t *)"\xC8", 1, false, &p));
    CHECK(!peak_decode_battery((const uint8_t *)"", 0, false, &p));
}

static void dabs(void)
{
    uint8_t v[4];
    uint32_t n = 0;

    peak_wr_float(v, 1234.0f);
    CHECK(peak_decode_dabs(v, 4, &n) && n == 1234);
    peak_wr_float(v, 1234.6f);
    CHECK(peak_decode_dabs(v, 4, &n) && n == 1235);
    CHECK(peak_decode_dabs((const uint8_t *)"\xD2\x04\0\0", 4, &n) && n == 1234);
    CHECK(peak_decode_dabs((const uint8_t *)"\0\0\0\0", 4, &n) && n == 0);
    CHECK(peak_decode_dabs((const uint8_t *)"\xD2\x04", 2, &n) && n == 1234);
    n = 7;
    peak_wr_float(v, 6e6f); /* neither a float nor an integer in range */
    CHECK(!peak_decode_dabs(v, 4, &n));
    CHECK(!peak_decode_dabs(v, 1, &n));
    CHECK_EQ(n, 7);
}

static void firmware_is(const char *bytes, size_t n, const char *want)
{
    char out[PEAK_FIRMWARE_MAX + 1];

    memset(out, 'z', sizeof out);
    peak_decode_firmware((const uint8_t *)bytes, n, out, sizeof out);
    tk_checks++;
    if (strcmp(out, want) != 0) {
        tk_failed++;
        printf("  FAIL firmware reads \"%s\", expected \"%s\"\n", out, want);
    }
}

static void firmware(void)
{
    char tiny[2] = {'x', 'y'};

    firmware_is("\x13", 1, "X");
    firmware_is("\x15", 1, "Z");
    firmware_is("\x16", 1, "AA");
    firmware_is("\x27", 1, "AR");
    firmware_is("\x27\0\0\0", 4, "AR");
    firmware_is("\xFF", 1, "IZ");
    firmware_is("1.2.3", 5, "1.2.3");
    firmware_is("1.2~\x01  \0xx", 10, "1.2");
    firmware_is("a~b\x80", 4, "a b");
    firmware_is("\0\0\0\0", 4, "");
    firmware_is("", 0, "");
    firmware_is("0123456789abcdefgh", 18, "0123456789abcde");
    peak_decode_firmware((const uint8_t *)"\x27", 1, tiny, 2);
    CHECK_EQ(tiny[0], 0); /* "AR" does not fit: nothing rather than "A" */
    peak_decode_firmware((const uint8_t *)"9.9", 3, tiny, 2);
    CHECK(strcmp(tiny, "9") == 0);
    peak_decode_firmware((const uint8_t *)"\x27", 1, tiny, 0);
}

static void text(void)
{
    static const char smile[] = "\xF0\x9F\x98\x80";
    char out[32];
    uint8_t s[40];

    CHECK_EQ(peak_text_clean(out, sizeof out, (const uint8_t *)"a~b\tc  \0zzz", 11), 5);
    CHECK(strcmp(out, "a b c") == 0);
    CHECK_EQ(peak_text_clean(out, sizeof out, (const uint8_t *)"~~ ", 3), 0);
    CHECK(strcmp(out, "") == 0);
    memcpy(s, smile, 4);
    CHECK_EQ(peak_text_clean(out, sizeof out, s, 4), 4);
    CHECK_MEM(out, smile, 5);

    /* a four-byte character across the 31st byte */
    for (int at = 26; at <= 31; at++) {
        memset(s, 'n', sizeof s);
        memcpy(s + at, smile, 4);
        CHECK_EQ(peak_text_fit(s, 36, 31), at + 4 <= 31 ? 31 : at);
    }
    CHECK_EQ(peak_text_fit((const uint8_t *)"ab\xC3", 3, 31), 2);   /* cut already */
    CHECK_EQ(peak_text_fit((const uint8_t *)"ab\xC3\xA9", 4, 31), 4);
    CHECK_EQ(peak_text_fit((const uint8_t *)"\xE2\x82\xAC", 3, 2), 0);
    CHECK_EQ(peak_text_fit((const uint8_t *)"", 0, 31), 0);
    CHECK_EQ(peak_text_fit((const uint8_t *)"\x80\x80\x80\x80\x80", 5, 4), 4); /* no UTF-8: as it is */
}

/* ---- finding the colours in a program-form light ------------------------------------------ */

static void program_form(void)
{
    /* {"v": 1, "lamp": {"name": "x", "param": {"color": h'010203000000'}}} */
    static const uint8_t ok[] = {0xA2, 0x61, 'v',  0x01, 0x64, 'l',  'a', 'm', 'p', 0xA2, 0x64, 'n',
                                 'a',  'm',  'e',  0x61, 'x',  0x65, 'p', 'a', 'r', 'a',  'm',  0xA1,
                                 0x65, 'c',  'o',  'l',  'o',  'r',  0x46, 1,  2,   3,    0,    0, 0};
    uint8_t v[200];
    size_t at, len;
    bool single;

    CHECK(peak_light_find_program(ok, sizeof ok, &at, &len, &single));
    CHECK_EQ(at, 31);
    CHECK_EQ(len, 6);
    CHECK(single);

    /* cut anywhere, it is not a light; and nothing is read past the end */
    for (size_t n = 0; n < sizeof ok; n++) {
        uint8_t *exact = malloc(n ? n : 1);

        memcpy(exact, ok, n);
        CHECK(!peak_light_find_program(exact, n, &at, &len, &single));
        free(exact);
    }
    memcpy(v, ok, sizeof ok);
    v[30] = 0x44; /* four bytes: not a multiple of three */
    CHECK(!peak_light_find_program(v, sizeof ok, &at, &len, &single));
    v[30] = 0x66; /* text, not bytes */
    CHECK(!peak_light_find_program(v, sizeof ok, &at, &len, &single));
    v[30] = 0x5F; /* indefinite length */
    CHECK(!peak_light_find_program(v, sizeof ok, &at, &len, &single));
    v[30] = 0x46;
    v[34] = 9;
    CHECK(peak_light_find_program(v, sizeof ok, &at, &len, &single) && !single);
    v[0] = 0x82; /* an array */
    CHECK(!peak_light_find_program(v, sizeof ok, &at, &len, &single));

    /* nested deeper than anybody would, and lengths that run away */
    memset(v, 0x81, sizeof v);
    memcpy(v, "\xA2\x61v", 3);
    CHECK(!peak_light_find_program(v, sizeof v, &at, &len, &single));
    memcpy(v, "\xA2\x61v\x9B\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF", 12);
    CHECK(!peak_light_find_program(v, sizeof v, &at, &len, &single));
    memcpy(v, "\xBB\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF", 9);
    CHECK(!peak_light_find_program(v, sizeof v, &at, &len, &single));

    /* any bytes at all: no crash, no overrun (the sanitizers are watching) */
    srand(5);
    for (int i = 0; i < 200000; i++) {
        size_t n = (size_t)(rand() % 60);
        uint8_t *exact = malloc(n ? n : 1);

        for (size_t k = 0; k < n; k++)
            exact[k] = k < sizeof ok && rand() % 12 ? ok[k] : (uint8_t)rand();
        if (peak_light_find_program(exact, n, &at, &len, &single))
            CHECK(len >= 3 && len % 3 == 0 && at + len <= n);
        free(exact);
    }
}

/* ---- remembered devices ---------------------------------------------------------------------- */

static peak_remembered device(uint8_t n)
{
    peak_remembered d;

    memset(&d, 0, sizeof d);
    for (int i = 0; i < 6; i++)
        d.address[i] = (uint8_t)(n + i);
    d.address_type = n & 1;
    d.has_key = true;
    for (int i = 0; i < 16; i++)
        d.key[i] = (uint8_t)(n * 3 + i);
    d.ediv = (uint16_t)(0x1234 + n);
    for (int i = 0; i < 8; i++)
        d.rand[i] = (uint8_t)(0xF0 ^ (n + i));
    d.key_size = 16;
    d.handles = (peak_handles){20, 22, 25, 18, 23, 26};
    return d;
}

static void remembering(void)
{
    peak_store st;
    peak_remembered d[6];

    memset(&st, 0, sizeof st);
    for (int i = 0; i < 6; i++)
        d[i] = device((uint8_t)(10 * i));
    peak_store_forget(&st); /* nothing to forget */
    CHECK_EQ(st.count, 0);
    for (int i = 0; i < 4; i++)
        CHECK(peak_store_commit(&st, &d[i]));
    CHECK(!peak_store_commit(&st, &d[3])); /* the same again: no news */
    CHECK_EQ(st.count, 4);
    CHECK_EQ(peak_store_find(&st, d[0].address, d[0].address_type), 3);
    CHECK_EQ(peak_store_find(&st, d[0].address, d[0].address_type ^ 1), -1);
    CHECK(peak_store_commit(&st, &d[0])); /* to the front: 0 3 2 1 */
    CHECK_EQ(peak_store_find(&st, d[1].address, d[1].address_type), 3);
    CHECK(peak_store_commit(&st, &d[4])); /* 1, used longest ago, goes */
    CHECK_EQ(st.count, 4);
    CHECK_EQ(peak_store_find(&st, d[1].address, d[1].address_type), -1);
    CHECK_EQ(peak_store_find(&st, d[4].address, d[4].address_type), 0);
    d[4].key[7] ^= 1;
    CHECK(peak_store_commit(&st, &d[4]));
    CHECK_EQ(st.count, 4);
    CHECK_EQ(st.device[0].key[7], d[4].key[7]);

    peak_store_forget(&st);
    CHECK_EQ(st.count, 3);
    CHECK(!st.in_use);
    CHECK_EQ(peak_store_find(&st, d[0].address, d[0].address_type), 0);
    peak_store_forget(&st); /* none is in use: the others stay */
    CHECK_EQ(st.count, 3);
    CHECK(peak_store_commit(&st, &d[0])); /* in use again: that is news */
    CHECK(st.in_use);
}

static char *slurp(const char *path, size_t *n)
{
    static char buf[4096];
    FILE *f = fopen(path, "rb");

    *n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
    buf[*n] = 0;
    if (f)
        fclose(f);
    return buf;
}

static void spew(const char *path, const char *text, size_t n)
{
    FILE *f = fopen(path, "wb");

    CHECK(f && fwrite(text, 1, n, f) == n);
    if (f)
        fclose(f);
}

static void the_store_file(void)
{
    char path[] = "/tmp/peak_store_XXXXXX", temp[64], good[4096];
    peak_store st, back;
    peak_remembered d;
    size_t n;

    CHECK(close(mkstemp(path)) == 0);
    snprintf(temp, sizeof temp, "%s.new", path);
    memset(&st, 0, sizeof st);
    CHECK(peak_store_save(&st, path));
    CHECK(peak_store_load(&back, path));
    CHECK_EQ(back.count, 0);

    for (int i = 0; i < 4; i++) {
        d = device((uint8_t)(0x21 + 16 * i));
        if (i == 1) {
            d.has_key = false;
            memset(d.key, 0, 16);
        }
        peak_store_commit(&st, &d);
    }
    CHECK(peak_store_save(&st, path));
    CHECK(access(temp, F_OK) != 0); /* renamed, not left behind */
    CHECK(peak_store_load(&back, path));
    CHECK_EQ(back.count, 4);
    CHECK(back.in_use);
    for (int i = 0; i < 4; i++)
        CHECK_MEM(&back.device[i], &st.device[i], sizeof st.device[i]);

    /* cut short anywhere, or with one byte changed in what it is made of */
    memcpy(good, slurp(path, &n), sizeof good);
    for (size_t cut = 0; cut < n; cut++) {
        spew(path, good, cut);
        CHECK(!peak_store_load(&back, path));
        CHECK_EQ(back.count, 0);
        CHECK(!back.in_use);
    }
    good[18] = '2'; /* another version */
    spew(path, good, n);
    CHECK(!peak_store_load(&back, path));
    good[18] = '1';
    good[n++] = 'x'; /* something after the end */
    spew(path, good, n);
    CHECK(!peak_store_load(&back, path));
    n--;
    for (size_t i = 0; i < n; i++) {
        char was = good[i];

        good[i] = '!';
        spew(path, good, n);
        CHECK(!peak_store_load(&back, path));
        good[i] = was;
    }
    spew(path, good, n);
    CHECK(peak_store_load(&back, path));
    remove(path);
    CHECK(!peak_store_load(&back, path)); /* none at all */
    CHECK(!peak_store_save(&st, "/nowhere/at/all"));
}

/* ---- notifications ------------------------------------------------------------------------------- */

static void ready_to_dab(void)
{
    peak_watch w;
    peak_snapshot s;

    memset(&w, 0, sizeof w);
    memset(&s, 0, sizeof s);
    s.link = PEAK_LINK_ONLINE;
    s.state = PEAK_STATE_ACTIVE;
    CHECK_EQ(peak_watch_step(&w, &s), 0); /* not read yet */
    s.have = PEAK_HAVE_STATE;
    CHECK_EQ(peak_watch_step(&w, &s), 0); /* found at temperature */
    s.state = PEAK_STATE_FADE;
    CHECK_EQ(peak_watch_step(&w, &s), 0);
    s.state = PEAK_STATE_PREHEAT;
    CHECK_EQ(peak_watch_step(&w, &s), 0);
    s.state = PEAK_STATE_ACTIVE;
    CHECK_EQ(peak_watch_step(&w, &s), PEAK_EVENT_READY);
    CHECK_EQ(peak_watch_step(&w, &s), 0); /* once */
    s.state = PEAK_STATE_PREHEAT;
    CHECK_EQ(peak_watch_step(&w, &s), 0);
    /* lost while heating; back when it is hot: nobody saw it happen */
    s.link = PEAK_LINK_BUSY;
    CHECK_EQ(peak_watch_step(&w, &s), 0);
    s.link = PEAK_LINK_ONLINE;
    s.state = PEAK_STATE_ACTIVE;
    CHECK_EQ(peak_watch_step(&w, &s), 0);
}

static void low_battery(void)
{
    peak_watch w;
    peak_snapshot s;

    memset(&w, 0, sizeof w);
    memset(&s, 0, sizeof s);
    s.link = PEAK_LINK_ONLINE;
    s.battery = 10;
    CHECK_EQ(peak_watch_step(&w, &s), 0); /* not read yet */
    s.have = PEAK_HAVE_BATTERY | PEAK_HAVE_CHARGE;
    s.charge = PEAK_CHARGE_STOPPED;
    s.battery = 15.1f;
    CHECK_EQ(peak_watch_step(&w, &s), 0);
    s.battery = 15;
    CHECK_EQ(peak_watch_step(&w, &s), PEAK_EVENT_LOW_BATTERY);
    s.battery = 16;
    CHECK_EQ(peak_watch_step(&w, &s), 0);
    s.battery = 14;
    CHECK_EQ(peak_watch_step(&w, &s), 0); /* one per discharge */
    s.charge = PEAK_CHARGE_BULK;
    CHECK_EQ(peak_watch_step(&w, &s), 0);
    s.charge = PEAK_CHARGE_STOPPED;
    CHECK_EQ(peak_watch_step(&w, &s), PEAK_EVENT_LOW_BATTERY); /* it had been on the charger */
    s.battery = 20;
    CHECK_EQ(peak_watch_step(&w, &s), 0);
    s.battery = 12;
    CHECK_EQ(peak_watch_step(&w, &s), PEAK_EVENT_LOW_BATTERY);
    /* a dropped link does not ring it again */
    s.link = PEAK_LINK_IDLE;
    peak_watch_step(&w, &s);
    s.link = PEAK_LINK_ONLINE;
    CHECK_EQ(peak_watch_step(&w, &s), 0);
}

static void small_helpers(void)
{
    char t[40];

    CHECK(fabsf(peak_fahrenheit(PEAK_TEMP_MIN_C) - 400.0f) < 0.01f);
    CHECK(fabsf(peak_fahrenheit(PEAK_TEMP_MAX_C) - 620.0f) < 0.01f);
    for (int s = 0; s < 16; s++)
        CHECK_EQ(peak_is_heating(s), s >= 7 && s <= 9);
    CHECK(strstr(peak_err_text(6, t), "06") != NULL);
    CHECK(peak_err_text(PEAK_ERR_CHANGED, t)[0] != 0 && peak_err_text(BT_ERR_TIMEOUT, t)[0] != 0);
    CHECK(strcmp(peak_outcome_name(PEAK_NEEDS_PAIRING), "pairing required") == 0);
    CHECK(strcmp(peak_outcome_name((peak_outcome)77), "?") == 0);
}

int main(void)
{
    RUN(colours);
    RUN(moods_from_a_colour);
    RUN(moods_with_their_own_colours);
    RUN(moods_that_cannot_be_made);
    RUN(moods_are_named);
    RUN(other_runs_are_custom);
    RUN(preview);
    RUN(battery);
    RUN(dabs);
    RUN(firmware);
    RUN(text);
    RUN(program_form);
    RUN(remembering);
    RUN(the_store_file);
    RUN(ready_to_dab);
    RUN(low_battery);
    RUN(small_helpers);
    return tk_finish("peak data");
}
