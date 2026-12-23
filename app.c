// FruitDabs: a Puffco Peak Pro on GTA VI's phone (a FruitBasket app). This file is the pages: what they show, what their
// rows do, and when hero.c's moving pictures are drawn. The Puffco itself is the backend's (puffco/peak.h): it keeps the
// Bluetooth link on a thread of its own. The pages copy its snapshot and post commands to it, and wait for neither.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdarg.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include "phone.h"
#include "app_gen.h"      // EV_PUFFCO_* (from the cells in layout.py)
#include "peak.h"
#include "hero.h"
#include "emoji.h"

static peak_session *g_ps;
static void post(peak_command_kind k) { if (!peak_post_kind(g_ps, k)) phone_log("command %d: the queue is full", (int)k); }
static peak_rgb to_rgb(const uint8_t c[3]) { return (peak_rgb){ c[0], c[1], c[2] }; }
static void from_rgb(peak_rgb c, uint8_t o[3]) { o[0] = c.r; o[1] = c.g; o[2] = c.b; }
static void host_log(void *arg, const char *line) { (void)arg; phone_log("%s", line); }
static double host_clock(void *arg) { (void)arg; return phone_now(); }
// Bluetooth is one app's at a time: FruitBasket's claims say whose (phone_claim). Only the backend's worker calls these.
#define CHIP "bluetooth"                  // (the name every app claims it by)
static int host_take_chip(void *arg, char *who, size_t cap) {
    (void)arg;
    const char *h = phone_holder(CHIP);                          // asked first: phone_claim writes a log line each time
    if (!h[0]) {
        int r = phone_claim(CHIP);
        if (r < 0) r = phone_claim(CHIP);                        // (let go, or only looked at, that very moment: once more)
        if (r != 1) return r;
        h = phone_holder(CHIP);
    }
    snprintf(who, cap, "%s%s", strcmp(h, APP_NAME) ? "" : "an older ", h[0] ? h : "another app");   // (an update: the run before this one)
    return 1;
}
static void host_give_chip(void *arg) { (void)arg; phone_release(CHIP); }

enum { PG_HOME, PG_PROFILES, PG_LIGHTS, PG_STATS, PG_CHOOSE, PG_EDIT, PG_COLOR, PG_ABOUT, PG_BOOST };   // layout.py's pages (About is the SDK's)
#define STORED 4                          // the profiles kept on the PS5, numbered after the Puffco's own
#define ALL_PROFILES (PEAK_PROFILES + STORED)
#define ROW_STATUS 9                      // the list's row whose title is Home's status (the texts are all taken)
#define ROW_WORD   8                      // and one whose title is the word over the hero ("Cheers!"), its value 1 while the backdrop shows + 2 while the hero does
#define ROW_CARE   10                     // Stats' cleaning reminder: how often, and how many dabs are left
#define ROW_LIVE   11                     // Home: "+10°F", its value 1 at temperature; and Lights' lantern timer (subtitle)
#define ROW_SET    12                     // the charge limit (Stats) and Ready Mode's profile (Profiles)
#define ROW_MINE   13                     // the palette's row that adds a colour to My Colors, or takes it out
#define LIST_ROWS  14                     // rows kept outside the chooser: the profiles' 0..7, and these six
enum { BACK_EDIT = 20, BACK_BOOST, BACK_ECOLOR, BACK_LCOLOR };   // layout.py's back_group: rows the selector goes back to
#define BACK_S     0.25                   // so long after a page came up: past the host's own move to its first row
static int g_page;                        // the page on screen (PHONE_EV_PAGE)
static int g_page_req = -1;               // a page this app asked for, until it comes
static int g_back; static double g_back_at;   // the row to go back to (BACK_*) and when, 0: none
static bool g_dirty = true;               // write the page's texts at the next tick
static double g_off_armed, g_forget_armed;   // "press again to confirm", when it was asked
static int g_prev_state = -1;             // the Puffco's state at the last tick, -1: not known
static unsigned g_found_seen;             // the offer of Puffcos (peak_snapshot.offer) the list shows
static double g_start_at;                 // a Start press waiting out START_HOLD_S, 0: none
static double g_press_at;                 // when the last press came
static double g_stop_at, g_boost_at;      // when Stop / Boost were last asked for
#define CHEERS_S 2.5                      // how long "Cheers!" stands where the time left will be
static double g_cheers_at;                // when the chamber came up to temperature
static double g_done_at;                  // when a cycle last ran to its end
static bool g_low_said;                   // the low battery warning has gone out for this discharge
static double g_on_at;                    // since when a Puffco is connected, 0: none is (Home's button says SCAN)
#define START_NEW_S 1.5                   // a Start press this soon after it connected may have been meant for SCAN: not taken
#define START_HOLD_S 0.35                 // Start goes out only if no other press comes this long before and after it
static const uint8_t DEF_RGB[3] = { 0, 255, 150 };   // the icon's green: a light this app can't read

static void show_page(int n) { g_page_req = n; phone_page(n); }

// the texts and ints, sent only when they change (the same slot holds different things on different pages)
static char g_txt[PHONE_TEXTS][200]; static bool g_txt_set[PHONE_TEXTS];
static void T(int i, const char *s) {
    if (!s[0]) s = " ";
    if (g_txt_set[i] && !strcmp(g_txt[i], s)) return;
    snprintf(g_txt[i], sizeof g_txt[i], "%s", s); g_txt_set[i] = true; phone_text(i, s);
}
static int g_int[PHONE_INTS]; static bool g_int_set[PHONE_INTS];
static void I(int i, int v) { if (g_int_set[i] && g_int[i] == v) return; g_int[i] = v; g_int_set[i] = true; phone_int(i, v); }

// a line for Home's status that outranks the worker's for a few seconds ("Starting...")
static char g_note[64]; static double g_note_until;
static void note(const char *s, double now, double secs) { snprintf(g_note, sizeof g_note, "%s", s); g_note_until = now + secs; g_dirty = true; }

// The "Puffcos in Range" page: up as soon as a scan is asked for, with one row that says so, then the Puffcos and a
// row to scan again.
enum { CH_NONE, CH_SCANNING, CH_LIST };
static int g_ch, g_ch_n;                  // the page's state; CH_LIST: the Puffcos listed (the row after them scans again)
static peak_found g_ch_found[PEAK_FOUND_MAX];
static char g_ch_user[PEAK_USER_MAX + 1]; // the app the scan is waiting for, as the row says it ("": it scans)
static void ch_scan_row(const char *user) {
    char b[96];
    snprintf(g_ch_user, sizeof g_ch_user, "%s", user);
    if (user[0]) {
        snprintf(b, sizeof b, "Used by %s. Scans when it's free", user);
        phone_list_row(0, 0, 0, "Bluetooth Is in Use", b);
    } else phone_list_row(0, 0, 0, "Scanning...", "Wake your Puffco so it shows up");
}
static void ch_scan(void) {
    ch_scan_row("");
    phone_list_count(0, 1); phone_list_focus(0, 0);
    if (g_ch == CH_NONE) show_page(PG_CHOOSE);
    if (g_ch != CH_SCANNING) { phone_log("looking for Puffcos"); post(PEAK_CMD_OFFER); }
    g_ch = CH_SCANNING;
}

static const char *state_text(int s) {    // for the pill on Home, in capitals
    switch (s) {
    case PEAK_STATE_OFF: return "OFF";
    case PEAK_STATE_SLEEP: return "ASLEEP";
    case PEAK_STATE_IDLE: return "READY";
    case PEAK_STATE_TEMP_SELECT: return "CHOOSING A PROFILE";
    case PEAK_STATE_PREHEAT: return "HEATING UP";
    case PEAK_STATE_ACTIVE: return "READY TO DAB";
    case PEAK_STATE_FADE: return "FINISHING";
    case PEAK_STATE_SHOW_VERSION: return "SHOWING VERSION";
    case PEAK_STATE_SHOW_BATTERY: return "SHOWING BATTERY";
    case PEAK_STATE_PAIRING: return "PAIRING MODE";
    default: return "CONNECTED";
    }
}
static int g_celsius;                     // the "celsius" setting: temperatures as the device has them, not in °F
static void temp_text(char *b, size_t n, float c, bool ok) {
    if (ok && c > 1) snprintf(b, n, g_celsius ? "%.0f°C" : "%.0f°F", g_celsius ? c : peak_fahrenheit(c)); else snprintf(b, n, "--");
}
static void time_text(char *b, size_t n, float secs) { int s = (int)(secs + 0.5f); if (s < 0) s = 0; snprintf(b, n, "%d:%02d", s / 60, s % 60); }

// k lines as one text, "a~n~b~n~c". A line of a single character gets a space in front: in "~n~1~n~" the game takes
// the "~1~" in the middle for a code of its own, and the line goes with both breaks.
static void lines(char *b, size_t n, int k, ...) {
    va_list ap; va_start(ap, k);
    size_t o = 0; b[0] = 0;
    for (int i = 0; i < k && o + 1 < n; i++) {
        const char *s = va_arg(ap, const char *);
        int chars = 0; for (const char *c = s; *c; c++) if (((uint8_t)*c & 0xC0) != 0x80) chars++;
        int w = snprintf(b + o, n - o, "%s%s%s", i ? "~n~" : "", chars == 1 ? " " : "", s);
        o = w < 0 || (size_t)w >= n - o ? n - 1 : o + (size_t)w;
    }
    va_end(ap);
}

// a name for a line that holds more: its first whole characters, in at most max - 1 bytes. Without its emoji: the
// game's fonts have none (boxes), and only the Puffco's own name gets them drawn beside it (name_show, the chooser)
static void name_cut(char *out, size_t max, const char *name) {
    char t[96]; emoji_split(name, t, sizeof t, NULL, 0);
    size_t k = strnlen(t, max - 1);
    while (k > 0 && ((uint8_t)t[k] & 0xC0) == 0x80) k--;
    memcpy(out, t, k); out[k] = 0;
}

// ---- text that fits its place. The game does not cut or wrap a text: one too long for its place runs over what is
// next to it. Widths are counted as FruitBasket's layout tools count the game's font (phonekit's text_w, a little
// generous: on the console lines came out at 0.82 to 0.93 of it), in hundredths of an em.
#define T17 46                                                    // text sizes in layout units: 17, 15, 14 and 13 pt
#define T15 40
#define T14 38
#define T13 35
#define ROW_W 784                                                 // a row's text area: 864 less a 40-unit margin each side
#define EM(units, size) ((units) * 10000 / ((size) * 108))        // a width in units, at a text size -> em / 100
static int cp_em(const char *s, int *len) {                       // one character's width; *len: its bytes
    uint8_t c = (uint8_t)s[0];
    int n = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    for (int i = 1; i < n; i++) if (((uint8_t)s[i] & 0xC0) != 0x80) { n = i; break; }
    *len = n;
    if (n >= 3) return 120;                                       // an emoji or a symbol: a guess, on the wide side
    if (n == 2) return 68;
    if (c == ' ' || c == '.' || c == ',' || c == ':' || c == ';' || c == '!' || c == '|' || c == 'i' || c == 'l' || c == '\'') return 30;
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '@' || c == '_' || c == 'm' || c == 'w') return 68;
    return 56;
}
static int text_em(const char *s) { int w = 0, n; while (*s) { w += cp_em(s, &n); s += n; } return w; }
// src cut to max (em / 100), with "..." where it was cut
static void fit_em(char *out, size_t cap, const char *src, int max) {
    if (text_em(src) <= max) { snprintf(out, cap, "%s", src); return; }
    int w = 90, n; size_t o = 0;                                  // (90: the three dots)
    while (*src) {
        int e = cp_em(src, &n);
        if (w + e > max || o + (size_t)n + 4 > cap) break;
        memcpy(out + o, src, (size_t)n); o += (size_t)n; w += e; src += n;
    }
    while (o > 0 && out[o - 1] == ' ') o--;
    snprintf(out + o, cap - o, "...");
}
// src on up to maxl lines of at most max (em / 100) each, broken at spaces, "~n~" between them; the last line is cut to
// fit. (A line of one character gets a space in front, as in lines().)
static void wrap_em(char *out, size_t cap, const char *src, int max, int maxl) {
    size_t o = 0; out[0] = 0;
    for (int l = 0; l < maxl; l++) {
        while (*src == ' ') src++;
        if (!*src) break;
        const char *p = src, *brk = NULL; int w = 0, n;
        while (*p) { int e = cp_em(p, &n); if (w + e > max) break; if (*p == ' ') brk = p; w += e; p += n; }
        char line[160];
        if (!*p) { snprintf(line, sizeof line, "%s", src); src = p; }                     // the rest fits
        else if (l == maxl - 1) { fit_em(line, sizeof line, src, max); src += strlen(src); }
        else {
            const char *e = brk ? brk : p; size_t k = (size_t)(e - src);
            if (k >= sizeof line) k = sizeof line - 1;
            memcpy(line, src, k); line[k] = 0; src = e;
        }
        int chars = 0; for (const char *c = line; *c; c++) if (((uint8_t)*c & 0xC0) != 0x80) chars++;
        int wr = snprintf(out + o, cap - o, "%s%s%s", l ? "~n~" : "", chars == 1 ? " " : "", line);
        if (wr < 0 || (size_t)wr >= cap - o) break;
        o += (size_t)wr;
    }
}

// ---- alerts: GTA's own toast, or the PS5's popup when a toast wouldn't be seen. While the game hides its own display
// (watching the TV, for one) it takes toasts, draws none, and plays them all afterwards: toasts_held() sees that. One of
// each kind may wait: the host takes one toast every 2 seconds, from all apps together, and the PS5's popup one every
// 3 seconds from this app.
enum { A_READY, A_CHEERS, A_BATTERY, A_FULL, A_CLEAN, A_SHORTCUT, A_N };
#define CHEERS_AFTER_S 3.2               // "Cheers!" comes this long after "Ready to Dab": past the popup's 3 seconds
static struct { char text[64]; double until, next; bool popup; } g_alert[A_N];   // popup: it goes there, not to a toast
static void alert_in(int k, const char *text, double now, double wait) {
    snprintf(g_alert[k].text, sizeof g_alert[k].text, "%s", text); g_alert[k].next = now + wait; g_alert[k].until = g_alert[k].next + 8;
    g_alert[k].popup = false;
}
static void alert(int k, const char *text, double now) { alert_in(k, text, now, 0); }
// true: the game is holding its toasts back. Its queue (FEED_MGR) has a word of the kinds it shows now, a bit each, at
// +0x14c4, and the same as a byte each from +0x1464; a toast is kind 12. Recorded on 01.002.001 at the TV: both went to 0
// for toasts on the way in and back to 1 on the way out, when the held ones played. Read only. Both have to say it;
// anything unreadable is "no".
#define TOAST_KIND 12
static uint64_t g_feed_addr;              // the address of the pointer to the queue in this game, 0: not known (yet)
static bool toasts_held(void) {
    uint64_t q = 0; uint32_t kinds = 0; uint8_t shown = 1;
    if (!g_feed_addr && phone_syms_ready()) g_feed_addr = phone_sym("FEED_MGR");
    if (!g_feed_addr || phone_game_read(g_feed_addr, &q, sizeof q) || !q) return false;
    if (phone_game_read(q + 0x14c4, &kinds, sizeof kinds) || phone_game_read(q + 0x1464 + TOAST_KIND, &shown, 1)) return false;
    return !(kinds >> TOAST_KIND & 1) && !shown;
}
// true: said. false: the place it goes to is taken just now, ask again shortly.
static bool alert_send(int k) {
    const char *b = g_alert[k].text;
    if (!g_alert[k].popup && toasts_held()) { g_alert[k].popup = true; phone_log("alert: %s (no toast: the game holds them back now)", b); }
    if (!g_alert[k].popup) {
        int r = phone_toasts_supported() ? phone_toast(APP_NAME, b) : PHONE_TOAST_OFF;
        if (r == PHONE_TOAST_LIMITED || r == PHONE_TOAST_BUSY) return false;
        if (r == 0) { phone_log("alert: %s (toast)", b); return true; }
        g_alert[k].popup = true;                                 // (FruitBasket shows no toasts)
    }
    char m[80]; snprintf(m, sizeof m, APP_NAME ": %s", b);
    int r = phone_notify(m); if (r == -2) return false;          // (-2: its own limit)
    phone_log("alert: %s (PS5 popup%s)", b, r ? " failed" : ""); return true;
}
static void alerts_tick(double now) {
    for (int k = 0; k < A_N; k++) {
        if (!g_alert[k].until || now < g_alert[k].next) continue;
        if (k == A_CHEERS && g_alert[A_READY].until) continue;    // (it comes after "Ready to Dab", never before it)
        if (now > g_alert[k].until || alert_send(k)) g_alert[k].until = 0;
        else g_alert[k].next = now + 0.5;
    }
}

// ---- the shortcuts: the left stick pressed in with one more button, and nothing else, for a second, with the phone
// put away. L3 + Square starts a heat cycle, L3 + Circle stops it, L3 + Cross boosts. Off until they're turned on (the
// "shortcut" setting): the first heats a real device. The buttons held are read from the game, as FruitBasket's own
// controller feed reads them: the word at PAD0 + 0x30 of the shared address table (sdk/game), read-only. A game build
// the table doesn't cover has no PAD0, and no shortcuts.
enum { SC_START, SC_STOP, SC_BOOST };
static const struct { uint16_t buttons; int does; } SHORTCUTS[] = {
    { PHONE_PAD_L3 | PHONE_PAD_SQUARE, SC_START }, { PHONE_PAD_L3 | PHONE_PAD_CIRCLE, SC_STOP }, { PHONE_PAD_L3 | PHONE_PAD_CROSS, SC_BOOST } };
#define SHORTCUT_HOLD_S  1.0
static int g_shortcut;                    // the setting
static uint64_t g_pad_addr;               // PAD0 + 0x30 in this game, 0: not known (yet)
static int g_pad_known = -1;              // 1: the game has it, 0: not this build, -1: not asked yet
static uint16_t g_chord;                  // the shortcut's buttons being held, 0: none
static double g_chord_t0; static bool g_chord_done;
static void shortcut_tick(const peak_snapshot *s, double now) {
    if (g_pad_known < 0 && phone_syms_ready()) {
        uint64_t p = phone_sym("PAD0");
        g_pad_addr = p ? p + 0x30 : 0; g_pad_known = p != 0; g_dirty = true;
        phone_log("shortcuts: the controller word is %s", p ? "there" : "not known for this game");
    }
    uint32_t raw = 0; int does = -1;
    if (!g_shortcut || !g_pad_addr || phone_game_read(g_pad_addr, &raw, sizeof raw) != PHONE_GAME_OK) { g_chord = 0; return; }
    uint16_t held = (uint16_t)(((raw >> 8) & 0xffu) | ((raw & 0xffu) << 8));   // (as foreground_pad.h reads it)
    for (unsigned i = 0; i < sizeof SHORTCUTS / sizeof SHORTCUTS[0]; i++) if (held == SHORTCUTS[i].buttons) does = SHORTCUTS[i].does;
    if (does < 0) { g_chord = 0; return; }
    if (held != g_chord) { g_chord = held; g_chord_t0 = now; g_chord_done = false; }   // (another button: the second starts over)
    if (g_chord_done || now - g_chord_t0 < SHORTCUT_HOLD_S) return;
    g_chord_done = true;                                         // once per press: let go before the next
    bool on = s->link == PEAK_LINK_ONLINE;
    int st = on && (s->have & PEAK_HAVE_STATE) ? s->state : -1;
    bool heating = st == PEAK_STATE_PREHEAT || st == PEAK_STATE_ACTIVE;
    if (!on) alert(A_SHORTCUT, "Not Connected to the Puffco", now);
    else if (does == SC_START) {
        if (heating) alert(A_SHORTCUT, "Already Heating", now);
        else { phone_log("shortcut: starting a cycle"); post(PEAK_CMD_START); alert(A_SHORTCUT, "Heating Up", now); }
    } else if (does == SC_STOP) {
        if (!heating) alert(A_SHORTCUT, "Not Heating", now);
        else { phone_log("shortcut: stopping the cycle"); post(PEAK_CMD_STOP); g_stop_at = now; alert(A_SHORTCUT, "Stopped", now); }
    } else {
        if (st == PEAK_STATE_PREHEAT) alert(A_SHORTCUT, "Not at Temperature Yet", now);
        else if (!heating) alert(A_SHORTCUT, "Not Heating", now);
        else { phone_log("shortcut: boosting"); post(PEAK_CMD_BOOST); g_boost_at = now; alert(A_SHORTCUT, "Boosted", now); }
    }
}

// ---- the lights' colours, for the pictures: a profile's (k 0..3) or the lantern's (PEAK_LIGHT_LANTERN)
// (a mood light's: the first colour of its run)
static bool rgb_of(const peak_light *lt, uint8_t rgb[3], bool *mood) {
    *mood = false; memcpy(rgb, DEF_RGB, 3);
    if (!lt->readable) return false;
    *mood = !lt->steady;
    if (lt->colour.r + lt->colour.g + lt->colour.b >= 24) { from_rgb(lt->colour, rgb); }   // (a light that is off: the green)
    return true;
}
static bool light_rgb(const peak_snapshot *s, int k, uint8_t rgb[3], bool *mood) {
    static const peak_light none;
    return rgb_of(s->link == PEAK_LINK_ONLINE ? &s->lights[k] : &none, rgb, mood);
}
static void colour_text(const uint8_t rgb[3], char *o, size_t n);
// a light's colour in words: mood m of colour rgb. The moods with colours of their own have none to name
static void mood_color_text(int m, const uint8_t rgb[3], char *o, size_t n) {
    if (peak_mood_uses_colour(m)) colour_text(rgb, o, n); else snprintf(o, n, "Mood Light");
}
static void light_text(const peak_snapshot *s, int k, char *o, size_t n) {
    const peak_light *lt = &s->lights[k];
    if (s->link != PEAK_LINK_ONLINE || !lt->readable) snprintf(o, n, "--");
    else { uint8_t c[3]; from_rgb(lt->colour, c); mood_color_text(peak_light_mood(lt), c, o, n); }
}
// a mood row's step: the moods in turn, and the light's own run among them while it has one
static int mood_step(const peak_light *lt, int m, bool left) {
    int n = PEAK_MOODS + (peak_light_mood(lt) == PEAK_MOOD_CUSTOM ? 1 : 0);
    return (m + (left ? n - 1 : 1)) % n;
}

// ---- the profiles kept on the PS5: the Puffco has room for four, these are four more. Choosing one swaps it with the
// profile in use, so nothing is lost: that one takes its place here. They are in <phone_dir()>/profiles.txt.
// A swap in three steps, each of which can be the last one: the Puffco's profile is written to the file (it has both
// then), the PS5's goes to the Puffco, and once the Puffco says it is saved the first takes the second's place. A swap
// that stops in between stays in the file, both profiles with it, until it is finished (its row again) or the Puffco is
// seen to hold one of the two. Nothing is written to the Puffco but by a press.
static struct { bool used; peak_profile p; peak_light l; } g_more[STORED];
static struct { bool on, asked; /* the save is on its way */ int k, to; uint8_t addr[6]; peak_profile p; peak_light l; /* the Puffco's */ } g_swap;
static const peak_profile *prof_at(const peak_snapshot *s, int i) { return i < PEAK_PROFILES ? &s->profiles[i] : &g_more[i - PEAK_PROFILES].p; }
static const peak_light *light_at(const peak_snapshot *s, int i) { return i < PEAK_PROFILES ? &s->lights[i] : &g_more[i - PEAK_PROFILES].l; }
static bool there(const peak_snapshot *s, int i) { return i >= PEAK_PROFILES || s->link == PEAK_LINK_ONLINE; }   // it can be looked at now
static bool in_swap(int i) { return g_swap.on && (i == g_swap.to || i == PEAK_PROFILES + g_swap.k); }
static void run_done(peak_light *l) {                             // what follows from a light's run
    l->colour = l->run[0]; l->steady = true;
    for (int i = 1; i < l->played; i++) l->steady = l->steady && peak_rgb_same(l->run[i], l->run[0]);
}
static void more_empty(int k) {                                   // an empty place: what the editor starts from
    peak_profile *p = &g_more[k].p; peak_light *l = &g_more[k].l;
    memset(&g_more[k], 0, sizeof g_more[k]);
    p->valid = p->has_boost = true; snprintf(p->name, sizeof p->name, "Profile %d", PEAK_PROFILES + k + 1);
    p->temp = (500 - 32) / 1.8f; p->time = 45; p->boost_temp = 10 / 1.8f; p->boost_time = 15;
    l->readable = l->has_tempo = true; l->tempo = 40; l->played = PEAK_RUN_MAX;
    memset(l->run, 255, sizeof l->run); run_done(l);
}
static void prof_write(FILE *f, const peak_profile *p, const peak_light *l) {
    fprintf(f, "%.3f %.2f %.3f %.2f %d %d ", p->temp, p->time, p->has_boost ? p->boost_temp : -1.f, p->boost_time, l->has_tempo ? l->tempo : -1, l->readable ? l->played : -1);
    for (int i = 0; i < l->played && l->readable; i++) fprintf(f, "%02x%02x%02x", l->run[i].r, l->run[i].g, l->run[i].b);
    fprintf(f, "- %s\n", p->name);                               // ("-" ends the colours, and stands for none)
}
static bool prof_parse(const char *t, peak_profile *p, peak_light *l) {
    char hex[PEAK_RUN_MAX * 6 + 2]; int tempo, played, at = 0;
    memset(p, 0, sizeof *p); memset(l, 0, sizeof *l);
    if (sscanf(t, "%f %f %f %f %d %d %193s %n", &p->temp, &p->time, &p->boost_temp, &p->boost_time, &tempo, &played, hex, &at) < 7 || !at) return false;
    if (!(p->temp > 100 && p->temp < 400) || !(p->time > 0 && p->time < 600) || tempo > 255 || played < -1 || played > PEAK_RUN_MAX) return false;
    int n = played > 0 ? played : 0;
    if (strlen(hex) != (size_t)n * 6 + 1 || hex[n * 6] != '-') return false;
    snprintf(p->name, sizeof p->name, "%.31s", t + at); p->name[strcspn(p->name, "\r\n")] = 0;
    if (!p->name[0]) return false;
    p->valid = true; p->has_boost = p->boost_temp >= 0 && p->boost_temp < 100 && p->boost_time >= 0 && p->boost_time < 600; p->no_boost = !p->has_boost;
    for (int i = 0; i < n; i++) { unsigned r, g, b; if (sscanf(hex + i * 6, "%2x%2x%2x", &r, &g, &b) != 3) return false; l->run[i] = (peak_rgb){ (uint8_t)r, (uint8_t)g, (uint8_t)b }; }
    l->readable = n > 0; l->played = (uint8_t)n; l->has_tempo = tempo >= 0; l->tempo = l->has_tempo ? (uint8_t)tempo : 0;
    if (n) run_done(l);
    return true;
}
static void more_path(char *p, size_t n, const char *ext) { snprintf(p, n, "%s/profiles.txt%s", phone_dir(), ext); }
static bool g_more_late;                                          // the file has yet to be written again
static bool more_save(void) {
    char p[256], tmp[256]; more_path(p, sizeof p, ""); more_path(tmp, sizeof tmp, ".new");
    g_more_late = true;
    FILE *f = fopen(tmp, "w"); if (!f) { phone_log("profiles: can't write %s", tmp); return false; }
    fprintf(f, "FruitDabs profiles 1\n");
    for (int k = 0; k < STORED; k++) if (g_more[k].used) { fprintf(f, "slot %d ", k); prof_write(f, &g_more[k].p, &g_more[k].l); }
    if (g_swap.on) {
        const uint8_t *a = g_swap.addr;
        fprintf(f, "swap %d %d %02x%02x%02x%02x%02x%02x ", g_swap.k, g_swap.to, a[0], a[1], a[2], a[3], a[4], a[5]); prof_write(f, &g_swap.p, &g_swap.l);
    }
    bool ok = fflush(f) == 0 && fsync(fileno(f)) == 0; ok = fclose(f) == 0 && ok;
    if (!ok || rename(tmp, p) != 0) { phone_log("profiles: not saved"); return false; }
    g_more_late = false;
    return true;
}
static void more_take(int k, const peak_profile *p, const peak_light *l);
static void more_load(void) {
    char p[256], line[400]; int k, to, at, n = 0; unsigned a[6];
    for (k = 0; k < STORED; k++) more_empty(k);
    memset(&g_swap, 0, sizeof g_swap);
    more_path(p, sizeof p, "");
    FILE *f = fopen(p, "r"); if (!f) return;
    while (fgets(line, sizeof line, f)) {
        peak_profile q; peak_light l; at = 0;
        if (sscanf(line, "slot %d %n", &k, &at) == 1 && at && k >= 0 && k < STORED && prof_parse(line + at, &q, &l)) {
            g_more[k].used = true; g_more[k].p = q; g_more[k].l = l; n++;
        } else if (sscanf(line, "swap %d %d %2x%2x%2x%2x%2x%2x %n", &k, &to, &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &at) == 8 && at
                   && k >= 0 && k < STORED && to >= 0 && to < PEAK_PROFILES && prof_parse(line + at, &q, &l)) {
            g_swap.on = true; g_swap.k = k; g_swap.to = to; g_swap.p = q; g_swap.l = l;
            for (int i = 0; i < 6; i++) g_swap.addr[i] = (uint8_t)a[i];
        }
    }
    fclose(f);
    if (g_swap.on && !g_more[g_swap.k].used) { more_take(g_swap.k, &g_swap.p, &g_swap.l); g_swap.on = false; n++; }   // (the other half is gone: this one is kept)
    phone_log("profiles: %d on the PS5%s", n, g_swap.on ? ", and a swap to finish" : "");
}

// ---- saves on the Puffco: one at a time, from the editor, the boost page or a swap. The backend answers each of them,
// also one it had to drop
enum { SV_NONE, SV_EDIT, SV_BOOST, SV_SWAP };
static struct { int who; unsigned seen; } g_sv;
static bool sv_post(int who, const peak_command *w, const peak_snapshot *s) {
    if (g_sv.who || !peak_post(g_ps, w)) return false;
    g_sv.who = who; g_sv.seen = s->save;
    return true;
}

// a word on a profile's row for a few seconds, in place of its temperature and time
static struct { int row; char text[64]; double until; } g_pm;
static void row_says(int row, const char *t, double now) { g_pm.row = row; snprintf(g_pm.text, sizeof g_pm.text, "%s", t); g_pm.until = now + 4; g_dirty = true; }

static bool near_(float a, float b, float d) { return fabsf(a - b) <= d; }
static bool same_profile(const peak_profile *a, const peak_light *al, const peak_profile *b, const peak_light *bl) {
    if (strcmp(a->name, b->name) || !near_(a->temp, b->temp, 0.3f) || !near_(a->time, b->time, 0.6f)) return false;
    if (a->has_boost && b->has_boost && (!near_(a->boost_temp, b->boost_temp, 0.3f) || !near_(a->boost_time, b->boost_time, 0.6f))) return false;
    if (!al->readable || !bl->readable) return true;
    if (al->has_tempo && bl->has_tempo && al->tempo != bl->tempo) return false;
    int m = peak_light_mood(al);
    if (m != peak_light_mood(bl)) return false;
    if (m == PEAK_MOOD_CUSTOM && al->played == bl->played) return !memcmp(al->run, bl->run, sizeof al->run[0] * al->played);
    return !(peak_mood_uses_colour(m) || m == PEAK_MOOD_CUSTOM) || peak_rgb_same(al->colour, bl->colour);
}
// all of a profile of the Puffco's has been read (a light or a boost it can't give is waited for only so long)
static bool read_through(const peak_snapshot *s, int i, double now) {
    const peak_profile *p = &s->profiles[i];
    return p->valid && ((s->lights[i].readable && (p->has_boost || p->no_boost)) || (g_on_at && now - g_on_at > 20));
}
static peak_command whole_save(const peak_snapshot *s, int to, const peak_profile *p, const peak_light *l) {   // all of p and l that the Puffco takes there
    const peak_light *at = &s->lights[to];
    peak_command w = { .kind = PEAK_CMD_SAVE, .profile = (uint8_t)to, .parts = PEAK_SAVE_NAME | PEAK_SAVE_TEMP | PEAK_SAVE_TIME, .temp = p->temp, .time = p->time };
    snprintf(w.name, sizeof w.name, "%s", p->name);
    if (at->readable && l->readable) {
        int m = at->played < PEAK_MOOD_RUN_MIN ? PEAK_MOOD_OFF : peak_light_mood(l);
        w.colour = l->colour; w.mood = (uint8_t)m; w.parts |= PEAK_SAVE_LIGHT;
        if (m == PEAK_MOOD_CUSTOM) { w.parts ^= PEAK_SAVE_LIGHT | PEAK_SAVE_RUN; w.mood = 0; w.run_count = l->played; memcpy(w.run, l->run, sizeof w.run); }
        if (at->has_tempo && l->has_tempo) { w.parts |= PEAK_SAVE_TEMPO; w.tempo = l->tempo; }
    }
    if (s->profiles[to].has_boost && p->has_boost) { w.parts |= PEAK_SAVE_BOOST; w.boost_temp = p->boost_temp; w.boost_time = p->boost_time; }
    return w;
}
// the Puffco's profile p, l takes place k. What the Puffco has no such thing for stays as it is there
static void more_take(int k, const peak_profile *p, const peak_light *l) {
    peak_profile q = *p; peak_light m = *l; const peak_profile *oq = &g_more[k].p; const peak_light *om = &g_more[k].l;
    if (!q.has_boost) { q.has_boost = oq->has_boost; q.no_boost = oq->no_boost; q.boost_temp = oq->boost_temp; q.boost_time = oq->boost_time; }
    if (!m.readable) m = *om;
    else {
        if (!m.has_tempo && om->has_tempo) { m.has_tempo = true; m.tempo = om->tempo; }
        if (m.played < PEAK_MOOD_RUN_MIN) { for (int i = 0; i < PEAK_RUN_MAX; i++) m.run[i] = m.colour; m.played = PEAK_RUN_MAX; run_done(&m); }   // (one colour: as a run, so a mood can go on it)
    }
    g_more[k].used = true; g_more[k].p = q; g_more[k].l = m;
}
static void swap_finish(double now) {                             // the Puffco has the PS5's: its own takes that one's place
    int k = g_swap.k;
    more_take(k, &g_swap.p, &g_swap.l); g_swap.on = g_swap.asked = false; more_save();
    phone_log("swap: done, profile %d is the Puffco's old one", PEAK_PROFILES + k + 1);
    row_says(PEAK_PROFILES + k, "Swapped", now);
}
static void swap_saved(bool ok, double now) {
    g_swap.asked = false;
    if (!g_swap.on) return;
    if (ok) swap_finish(now); else { phone_log("swap: the Puffco did not save all of it"); g_dirty = true; }   // (swap_tick looks at what it has)
}
static void swap_tick(const peak_snapshot *s, double now) {
    static double late_at;
    if (g_more_late && now >= late_at) { late_at = now + 5; more_save(); }
    if (!g_swap.on || g_swap.asked || s->link != PEAK_LINK_ONLINE || memcmp(s->address, g_swap.addr, 6) || !read_through(s, g_swap.to, now)) return;
    const peak_profile *p = &s->profiles[g_swap.to]; const peak_light *l = &s->lights[g_swap.to];
    if (same_profile(p, l, &g_swap.p, &g_swap.l)) {               // nothing got there: as it was before
        g_swap.on = false; more_save(); phone_log("swap: nothing was changed"); row_says(PEAK_PROFILES + g_swap.k, "Didn't Swap, Try Again", now);
    } else if (same_profile(p, l, &g_more[g_swap.k].p, &g_more[g_swap.k].l)) swap_finish(now);
}
static void swap_event(int k, double now) {                       // Cross on one of the PS5's rows
    peak_snapshot s; peak_read(g_ps, &s); int row = PEAK_PROFILES + k; char b[64];
    if (g_swap.asked) { row_says(row, "Still Swapping", now); return; }
    if (s.link != PEAK_LINK_ONLINE) { row_says(row, "Not Connected", now); return; }
    if (g_swap.on && memcmp(g_swap.addr, s.address, 6)) {         // one begun with another Puffco: its profile moves to an empty place
        int e = 0; while (e < STORED && g_more[e].used) e++;
        if (e == STORED) { row_says(row, "Another Puffco's Swap Isn't Finished", now); return; }
        more_take(e, &g_swap.p, &g_swap.l); g_swap.on = false; more_save(); g_dirty = true;
        phone_log("swap: the other Puffco's profile is on the PS5 as %d now", PEAK_PROFILES + e + 1);
        if (e == k) { row_says(row, "The Other Puffco's Profile", now); return; }
    }
    if (g_swap.on && g_swap.k != k) { snprintf(b, sizeof b, "Finish the Swap on Profile %d First", PEAK_PROFILES + g_swap.k + 1); row_says(row, b, now); return; }
    int to = g_swap.on ? g_swap.to : (s.have & PEAK_HAVE_PROFILE) && s.profile < PEAK_PROFILES ? s.profile : -1;
    if (to < 0) { row_says(row, "Choose One on the Puffco First", now); return; }
    if (!read_through(&s, to, now)) { row_says(row, "Still Reading the Puffco", now); return; }
    if (!g_more[k].used) {                                        // an empty place: a copy, and nothing goes to the Puffco
        more_take(k, &s.profiles[to], &s.lights[to]);
        if (more_save()) row_says(row, "Copied Here", now); else { more_empty(k); g_more_late = false; row_says(row, "Couldn't Save on the PS5", now); }
        phone_log("profile %d copied to %d", to + 1, row + 1);
        return;
    }
    if ((s.have & PEAK_HAVE_STATE) && peak_is_heating(s.state)) { row_says(row, "A Heat Cycle Is Running", now); return; }
    if (g_sv.who) { row_says(row, "Still Saving, Try Again", now); return; }
    bool fresh = !g_swap.on;
    if (fresh) {
        g_swap.on = true; g_swap.k = k; g_swap.to = to; memcpy(g_swap.addr, s.address, 6); g_swap.p = s.profiles[to]; g_swap.l = s.lights[to];
        if (!more_save()) { g_swap.on = g_more_late = false; row_says(row, "Couldn't Save on the PS5", now); return; }
    }
    peak_command w = whole_save(&s, to, &g_more[k].p, &g_more[k].l);
    phone_log("swapping profile %d with %d", to + 1, row + 1);
    if (sv_post(SV_SWAP, &w, &s)) { g_swap.asked = true; g_pm.until = 0; g_dirty = true; return; }
    if (fresh) { g_swap.on = false; more_save(); }
    row_says(row, "Didn't Swap, Try Again", now);
}

// ---- the profile editor (page PG_EDIT): a copy of one profile, the Puffco's or one of the PS5's, changed with the rows
// there and written by "Save". It stays as it is while the palette is up for its light.
enum { ED_NONE, ED_SAVING, ED_SAVED, ED_FAILED, ED_OFFLINE, ED_HEATING, ED_NOMOOD, ED_NOTEMPO, ED_SWAP };
static const char *state_line(int state, int i) {                // what became of the last press, in the head of the editor and of the boost page
    switch (state) {
    case ED_SAVING: return "Saving...";
    case ED_SAVED: return i < PEAK_PROFILES ? "Saved to the Puffco" : "Saved on the PS5";
    case ED_FAILED: return "Didn't Save, Try Again";
    case ED_OFFLINE: return "Not Connected";
    case ED_HEATING: return "A Heat Cycle Is Running";
    case ED_NOMOOD: return "This Light Keeps to One Color";
    case ED_NOTEMPO: return "This Light Has No Tempo to Set";
    case ED_SWAP: return "Finish Its Swap on Profiles First";
    default: return "No Changes";
    }
}
static struct { bool open; int i; peak_profile p; int state; double t0;
                bool color; uint8_t rgb[3]; /* a colour chosen for its light */
                int mood; /* a mood chosen for it, -1: none */
                int tempo; /* a tempo chosen for it, -1: none */ } g_ed = { .mood = -1, .tempo = -1 };
static void ed_load(const peak_snapshot *s, int i) { g_ed.i = i; g_ed.p = *prof_at(s, i); g_ed.state = ED_NONE; g_ed.color = false; g_ed.mood = -1; g_ed.tempo = -1; }
// the light as the editor has it: what was chosen here, else what the Puffco has
static int ed_mood(const peak_snapshot *s) { return g_ed.mood >= 0 ? g_ed.mood : peak_light_mood(light_at(s, g_ed.i)); }
// A mood light's tempo: one byte the Puffco keeps with a light. Its own moods have 26 to 65 there; which way is
// faster is the Puffco's to show, so the rows give the number as it is
static int tempo_step(int t, bool left) {
    const int d = PEAK_TEMPO_STEP; int v = (t + d / 2) / d * d + (left ? -d : d);
    return v < PEAK_TEMPO_MIN ? PEAK_TEMPO_MIN : v > PEAK_TEMPO_MAX ? PEAK_TEMPO_MAX : v;
}
static void tempo_text(const peak_light *lt, bool on, int chosen, char *b, size_t n) {
    if (!on || !lt->readable || !lt->has_tempo) snprintf(b, n, "--"); else snprintf(b, n, "%d", chosen >= 0 ? chosen : lt->tempo);
}
static int ed_tempo(const peak_snapshot *s) { return g_ed.tempo >= 0 ? g_ed.tempo : light_at(s, g_ed.i)->tempo; }
static bool ed_tempo_differs(const peak_snapshot *s) { const peak_light *lt = light_at(s, g_ed.i); return lt->readable && lt->has_tempo && g_ed.tempo >= 0 && g_ed.tempo != lt->tempo; }
static void ed_base(const peak_snapshot *s, uint8_t rgb[3]) {
    const peak_light *lt = light_at(s, g_ed.i);
    if (g_ed.color) memcpy(rgb, g_ed.rgb, 3); else from_rgb(lt->colour, rgb);
}
static bool ed_light_differs(const peak_snapshot *s) {
    const peak_light *lt = light_at(s, g_ed.i);
    if (!lt->readable || (!g_ed.color && g_ed.mood < 0)) return false;
    int m = ed_mood(s), dm = peak_light_mood(lt); uint8_t c[3]; ed_base(s, c);
    if (m == PEAK_MOOD_CUSTOM) return false;                             // (the run it has, left alone)
    if (m != dm) return true;
    return peak_mood_uses_colour(m) && !peak_rgb_same(lt->colour, to_rgb(c));
}
static unsigned ed_what(const peak_snapshot *s) {                       // the parts that differ from what the Puffco has
    const peak_profile *o = prof_at(s, g_ed.i), *p = &g_ed.p;
    if (!p->valid || !o->valid) return 0;
    float dt = p->temp - o->temp, ds = p->time - o->time;
    bool col = ed_light_differs(s);
    return (strcmp(p->name, o->name) ? PEAK_SAVE_NAME : 0) | (dt > 0.2f || dt < -0.2f ? PEAK_SAVE_TEMP : 0) | (ds > 0.5f || ds < -0.5f ? PEAK_SAVE_TIME : 0)
         | (col ? PEAK_SAVE_LIGHT : 0) | (ed_tempo_differs(s) ? PEAK_SAVE_TEMPO : 0);
}
static void ed_open(const peak_snapshot *s) {
    ed_load(s, s->link == PEAK_LINK_ONLINE && (s->have & PEAK_HAVE_PROFILE) && s->profile < PEAK_PROFILES ? s->profile : 0);
    g_ed.open = true; g_dirty = true;
}
static bool ed_new(void) { return g_ed.i >= PEAK_PROFILES && !g_more[g_ed.i - PEAK_PROFILES].used; }   // an empty place: Save fills it
static bool dot_shows(int i);
static void head_line(const peak_snapshot *s, int i, char *b, size_t n) {   // which profile a page is about
    bool used = i < PEAK_PROFILES && s->link == PEAK_LINK_ONLINE && (s->have & PEAK_HAVE_PROFILE) && s->profile == i;
    snprintf(b, n, "Profile %d of %d%s", i + 1, ALL_PROFILES, used ? ", In Use" : i >= PEAK_PROFILES ? ", on the PS5" : "");
}
static void step_name(int i, const peak_profile *p, bool ok, char *b, size_t n) {   // its number and name, for the stepper that goes through them
    char cut[40], name[48] = "";
    if (!ok || !p->valid) { snprintf(b, n, "%d", i + 1); return; }
    name_cut(cut, sizeof cut, p->name);                          // the name: what the stepper's value leaves it (layout.py: 150 pt)
    fit_em(name, sizeof name, cut, EM(405, T17) - text_em("2: "));
    snprintf(b, n, "%d: %s", i + 1, name[0] ? name : "--");
}
static void ed_texts(const peak_snapshot *s) {                           // the editor's page (layout.py)
    const peak_profile *p = &g_ed.p;
    char b[160], col[16], l1[64];
    I(5, dot_shows(g_ed.i) ? g_ed.i + 1 : 0);
    head_line(s, g_ed.i, l1, sizeof l1);
    step_name(g_ed.i, p, true, b, sizeof b); T(0, b);
    if (!p->valid) {
        T(1, "--"); T(4, "--"); T(6, "--"); T(7, "--"); T(8, "--");
        lines(b, sizeof b, 2, l1, s->link == PEAK_LINK_ONLINE ? "Reading..." : "Not Connected"); T(5, b);
        return;
    }
    temp_text(b, sizeof b, p->temp, true); T(1, b);
    time_text(b, sizeof b, p->time); T(4, b);
    const peak_light *lt = light_at(s, g_ed.i); bool lit = there(s, g_ed.i) && lt->readable;
    if (lit) { uint8_t c[3]; ed_base(s, c); mood_color_text(ed_mood(s), c, col, sizeof col); } else snprintf(col, sizeof col, "--");
    T(6, col); T(7, lit ? peak_mood_name(ed_mood(s)) : "--");
    tempo_text(lt, there(s, g_ed.i), g_ed.tempo, col, sizeof col); T(8, col);
    const char *ch = g_ed.state != ED_NONE ? state_line(g_ed.state, g_ed.i) : ed_what(s) ? "Not Saved Yet" : ed_new() ? "Empty: Save Puts This Here" : "No Changes";
    lines(b, sizeof b, 2, l1, ch); T(5, b);
}
static void col_open(int target, const uint8_t rgb[3], bool from_edit);
static bool ed_store(const peak_snapshot *s) {                    // Save, for a profile of the PS5's
    int k = g_ed.i - PEAK_PROFILES; peak_light l = g_more[k].l, was = l; peak_profile old = g_more[k].p; bool used = g_more[k].used;
    if (ed_light_differs(s)) {
        int m = ed_mood(s); uint8_t c[3]; ed_base(s, c);
        if (!peak_mood_make(m, to_rgb(c), l.run, l.played)) return false;
        run_done(&l);
    }
    if (l.has_tempo) l.tempo = (uint8_t)ed_tempo(s);
    g_more[k].used = true; g_more[k].p = g_ed.p; g_more[k].l = l;
    if (more_save()) { phone_log("profile %d saved on the PS5", g_ed.i + 1); return true; }
    g_more[k].used = used; g_more[k].p = old; g_more[k].l = was; g_more_late = false;
    return false;
}
// a press on one of the editor's rows. left: D-pad Left on a Left / Right row
static void ed_event(int e, bool left) {
    peak_snapshot s; peak_read(g_ps, &s);
    if (!g_ed.open) ed_open(&s);                                 // (a press that outran the page event)
    peak_profile *p = &g_ed.p;
    g_dirty = true;
    if (e == EV_PUFFCO_EPROF) { ed_load(&s, (g_ed.i + (left ? ALL_PROFILES - 1 : 1)) % ALL_PROFILES); return; }
    if (!p->valid) return;
    if (g_ed.state == ED_SAVING) return;
    g_ed.state = ED_NONE;
    if (e == EV_PUFFCO_ETEMP) {                                  // in steps of the unit shown: 5 °F or 2 °C
        if (g_celsius) {
            int v = (int)(p->temp + 0.5f) + (left ? -2 : 2);
            p->temp = (float)(v < 205 ? 205 : v > 326 ? 326 : v);
        } else {
            int f = (int)((peak_fahrenheit(p->temp) + 2.5f) / 5) * 5 + (left ? -5 : 5);
            p->temp = ((f < 400 ? 400 : f > 620 ? 620 : f) - 32) / 1.8f;
        }
    } else if (e == EV_PUFFCO_ETIME) {
        int t = (int)((p->time + 2.5f) / 5) * 5 + (left ? -5 : 5);
        p->time = (float)(t < 15 ? 15 : t > 120 ? 120 : t);
    } else if (e == EV_PUFFCO_ECOLOR) {                          // the palette, from the colour it has
        uint8_t rgb[3]; bool mood;
        if (!light_at(&s, g_ed.i)->readable) return;             // (a light this app can't read: left alone)
        if (g_ed.color) memcpy(rgb, g_ed.rgb, 3); else rgb_of(light_at(&s, g_ed.i), rgb, &mood);
        col_open(g_ed.i, rgb, true);
    } else if (e == EV_PUFFCO_EMOOD) {                           // the next mood (saved with the rest)
        const peak_light *lt = light_at(&s, g_ed.i);
        if (!there(&s, g_ed.i) || !lt->readable) return;
        if (lt->played < PEAK_MOOD_RUN_MIN) { g_ed.state = ED_NOMOOD; return; }
        g_ed.mood = mood_step(lt, ed_mood(&s), left);
    } else if (e == EV_PUFFCO_ETEMPO) {                          // its tempo (saved with the rest)
        const peak_light *lt = light_at(&s, g_ed.i);
        if (!there(&s, g_ed.i) || !lt->readable) return;
        if (!lt->has_tempo) { g_ed.state = ED_NOTEMPO; return; }
        g_ed.tempo = tempo_step(ed_tempo(&s), left);
    } else if (e == EV_PUFFCO_ENAME) {
        int r = phone_text_input("Profile Name", p->name, PEAK_PROFILE_NAME_MAX);   // -> PHONE_EV_TEXT
        if (r != 0) phone_log("the keyboard didn't open: %d", r);
    } else if (e == EV_PUFFCO_ESAVE) {
        unsigned what = ed_what(&s);
        bool on = s.link == PEAK_LINK_ONLINE, st = on && (s.have & PEAK_HAVE_STATE);
        if (!what && !ed_new()) return;
        if (in_swap(g_ed.i)) { g_ed.state = ED_SWAP; return; }
        if (g_ed.i >= PEAK_PROFILES) { bool ok = ed_store(&s); if (ok) ed_load(&s, g_ed.i); g_ed.state = ok ? ED_SAVED : ED_FAILED; return; }
        if (!on) { g_ed.state = ED_OFFLINE; return; }
        if (st && peak_is_heating(s.state)) { g_ed.state = ED_HEATING; return; }
        uint8_t c[3]; ed_base(&s, c);
        peak_command w = { .kind = PEAK_CMD_SAVE, .profile = (uint8_t)g_ed.i, .parts = (uint8_t)what, .mood = (uint8_t)ed_mood(&s), .tempo = (uint8_t)ed_tempo(&s),
                           .colour = to_rgb(c), .temp = p->temp, .time = p->time };
        snprintf(w.name, sizeof w.name, "%s", p->name);
        phone_log("saving profile %d (parts %u)", g_ed.i + 1, what);
        g_ed.state = sv_post(SV_EDIT, &w, &s) ? ED_SAVING : ED_FAILED; g_ed.t0 = phone_now();
    }
}
// the text of the keyboard that just closed, trimmed and at most max bytes long; NULL: backed out of, or nothing in it
static char *typed(size_t max) {
    static char t[PHONE_TEXT_MAX * 3 + 1];
    if (phone_text_input_result(t, sizeof t) != PHONE_TEXT_OK) return NULL;
    for (char *c = t; *c; c++) if ((uint8_t)*c < 0x20 || *c == '~') *c = ' ';   // ('~' starts the phone's text codes)
    char *a = t; while (*a == ' ') a++;
    size_t n = strlen(a); while (n > 0 && a[n - 1] == ' ') n--;
    if (n > max) { n = max; while (n > 0 && ((uint8_t)a[n] & 0xC0) == 0x80) n--; }
    a[n] = 0;
    return n ? a : NULL;
}
static void ed_named(void) {                                      // the keyboard closed: a profile's name
    const char *a = g_ed.open && g_ed.p.valid ? typed(PEAK_PROFILE_NAME_MAX) : NULL;
    if (!a) return;                                              // (a profile keeps a name)
    memset(g_ed.p.name, 0, sizeof g_ed.p.name); snprintf(g_ed.p.name, sizeof g_ed.p.name, "%s", a);
    g_ed.state = ED_NONE; g_dirty = true;
}

// ---- Home's "Rename This Puffco": the keyboard, then the name goes to the Puffco it was opened for
static bool g_rename; static uint8_t g_rename_addr[6];
static void rename_open(double now) {
    peak_snapshot s; peak_read(g_ps, &s);
    if (s.link != PEAK_LINK_ONLINE) { note("Not Connected", now, 3); return; }
    if ((s.have & PEAK_HAVE_STATE) && peak_is_heating(s.state)) { note("A Heat Cycle Is Running", now, 4); return; }
    int r = phone_text_input("Puffco Name", s.name, PEAK_RENAME_MAX);   // -> PHONE_EV_TEXT
    if (r != 0) { phone_log("the keyboard didn't open: %d", r); note("The Keyboard Didn't Open", now, 4); return; }
    g_rename = true; memcpy(g_rename_addr, s.address, 6);
}
static void rename_typed(double now) {
    peak_snapshot s; peak_read(g_ps, &s);
    const char *a = typed(PEAK_RENAME_MAX);
    g_rename = false;
    if (!a || !strcmp(a, s.name)) return;
    if (s.link != PEAK_LINK_ONLINE || memcmp(s.address, g_rename_addr, 6)) { note("Not Connected", now, 3); return; }
    peak_command w = { .kind = PEAK_CMD_RENAME }; snprintf(w.name, sizeof w.name, "%s", a);
    peak_post(g_ps, &w);
}
// the worker's side of the editor: a save that finished, profiles that arrived
static void ed_saved(const peak_snapshot *s, bool ok) {
    if (!g_ed.open || g_ed.state != ED_SAVING) return;
    if (ok) ed_load(s, g_ed.i);
    g_ed.state = ok ? ED_SAVED : ED_FAILED; g_dirty = true;
}
static void ed_tick(const peak_snapshot *s, double now) {
    if (!g_ed.open) return;
    if (g_ed.state == ED_SAVING) {
        if (now - g_ed.t0 > 20) { g_ed.state = ED_FAILED; g_dirty = true; }   // (the link went with the command)
    } else if (!g_ed.p.valid && prof_at(s, g_ed.i)->valid) { ed_load(s, g_ed.i); g_dirty = true; }
}

// ---- the boost settings (page PG_BOOST): what a boost adds to a profile's heat cycle, kept as the editor keeps its
// changes. "Save to All Profiles" writes them one after another, each when the one before it is answered
static struct { bool open, read; /* its boost is known */ int i; float temp, time; int state; } g_bo;
static struct { unsigned left; /* a bit for each of the Puffco's still to write */ float temp, time; bool failed; } g_ball;
static void bo_load(const peak_snapshot *s, int i) { const peak_profile *p = prof_at(s, i); g_bo.i = i; g_bo.read = p->valid && p->has_boost; g_bo.temp = p->boost_temp; g_bo.time = p->boost_time; g_bo.state = ED_NONE; }
static void bo_open(const peak_snapshot *s) {
    bo_load(s, s->link == PEAK_LINK_ONLINE && (s->have & PEAK_HAVE_PROFILE) && s->profile < PEAK_PROFILES ? s->profile : 0);
    g_bo.open = true; g_dirty = true;
}
static bool bo_differs(const peak_profile *p, float temp, float time) { return p->valid && p->has_boost && (!near_(p->boost_temp, temp, 0.2f) || !near_(p->boost_time, time, 0.5f)); }
static void bo_texts(const peak_snapshot *s) {
    const peak_profile *p = prof_at(s, g_bo.i); char b[160], l1[64], t[16];
    bool can = there(s, g_bo.i) && p->valid && p->has_boost;
    I(5, dot_shows(g_bo.i) ? g_bo.i + 1 : 0);
    head_line(s, g_bo.i, l1, sizeof l1);
    step_name(g_bo.i, p, there(s, g_bo.i), b, sizeof b); T(0, b);
    if (can) snprintf(b, sizeof b, g_celsius ? "+%.0f°C" : "+%.0f°F", g_celsius ? g_bo.temp : g_bo.temp * 1.8f); else snprintf(b, sizeof b, "--");
    T(1, b);
    if (can) { time_text(t, sizeof t, g_bo.time); snprintf(b, sizeof b, "+%s", t); } else snprintf(b, sizeof b, "--");
    T(4, b);
    const char *ch = g_bo.state != ED_NONE ? state_line(g_bo.state, g_bo.i) : !there(s, g_bo.i) ? "Not Connected" : p->no_boost ? "This Puffco Has No Boost Settings"
                   : !can ? "Reading..." : bo_differs(p, g_bo.temp, g_bo.time) ? "Not Saved Yet" : "No Changes";
    lines(b, sizeof b, 2, l1, ch); T(5, b);
}
static bool bo_post(const peak_snapshot *s, int i, float temp, float time) {
    peak_command w = { .kind = PEAK_CMD_SAVE, .profile = (uint8_t)i, .parts = PEAK_SAVE_BOOST, .boost_temp = temp, .boost_time = time };
    phone_log("saving the boost of profile %d: %.1f °C, %.0f s", i + 1, temp, time);
    return sv_post(SV_BOOST, &w, s);
}
static void bo_done(const peak_snapshot *s, bool ok) {
    if (!g_bo.open || g_bo.state != ED_SAVING) return;
    if (ok) bo_load(s, g_bo.i);
    g_bo.state = ok ? ED_SAVED : ED_FAILED; g_dirty = true;
}
static void bo_next(const peak_snapshot *s) {                     // the next of "all"
    int i = 0; while (i < PEAK_PROFILES && !(g_ball.left & 1u << i)) i++;
    if (i == PEAK_PROFILES) { bo_done(s, !g_ball.failed); return; }
    g_ball.left &= ~(1u << i);
    if (!bo_post(s, i, g_ball.temp, g_ball.time)) { g_ball.left = 0; bo_done(s, false); }
}
static void bo_saved(const peak_snapshot *s, bool ok) {
    if (!ok) g_ball.failed = true;
    if (s->link != PEAK_LINK_ONLINE) g_ball.left = 0;             // (the rest was meant for this connection)
    bo_next(s);
}
static void bo_tick(const peak_snapshot *s) {                     // the page was open before it was read
    const peak_profile *p = prof_at(s, g_bo.i);
    if (g_bo.open && !g_bo.read && p->valid && p->has_boost) { bo_load(s, g_bo.i); g_dirty = true; }
}
static void bo_event(int e, bool left) {
    peak_snapshot s; peak_read(g_ps, &s);
    if (!g_bo.open) bo_open(&s);                                 // (a press that outran the page event)
    g_dirty = true;
    if (e == EV_PUFFCO_BPROF) {                                  // the Puffco's, and those the PS5 has
        int i = g_bo.i;
        do i = (i + (left ? ALL_PROFILES - 1 : 1)) % ALL_PROFILES; while (i >= PEAK_PROFILES && !g_more[i - PEAK_PROFILES].used);
        if (g_bo.state != ED_SAVING) bo_load(&s, i);
        return;
    }
    const peak_profile *p = prof_at(&s, g_bo.i);
    if (g_bo.state == ED_SAVING || !there(&s, g_bo.i) || !p->valid || !p->has_boost) return;
    g_bo.state = ED_NONE;
    if (e == EV_PUFFCO_BTEMP) {                                  // in steps of the unit shown: 2 °F or 1 °C
        if (g_celsius) { int v = (int)(g_bo.temp + 0.5f) + (left ? -1 : 1); g_bo.temp = (float)(v < 1 ? 1 : v > 20 ? 20 : v); }
        else { int f = (int)(g_bo.temp * 1.8f + 0.5f); f = left ? (f - 1) / 2 * 2 : (f + 2) / 2 * 2; g_bo.temp = (f < 2 ? 2 : f > 36 ? 36 : f) / 1.8f; }
        return;
    }
    if (e == EV_PUFFCO_BTIME) { int t = (int)(g_bo.time + 0.5f); t = left ? (t - 1) / 5 * 5 : (t + 5) / 5 * 5; g_bo.time = (float)(t < 5 ? 5 : t > 60 ? 60 : t); return; }
    bool all = e == EV_PUFFCO_BALL, on = s.link == PEAK_LINK_ONLINE; unsigned todo = 0, mine = 0;
    for (int i = 0; i < ALL_PROFILES; i++) {
        if ((!all && i != g_bo.i) || (i >= PEAK_PROFILES && !g_more[i - PEAK_PROFILES].used) || !bo_differs(prof_at(&s, i), g_bo.temp, g_bo.time)) continue;
        if (in_swap(i)) { g_bo.state = ED_SWAP; return; }
        if (i < PEAK_PROFILES) todo |= 1u << i; else mine |= 1u << (i - PEAK_PROFILES);
    }
    if (all && !on) { g_bo.state = ED_OFFLINE; return; }
    if (!todo && !mine) { if (all) g_bo.state = ED_SAVED; return; }
    if (todo && (s.have & PEAK_HAVE_STATE) && peak_is_heating(s.state)) { g_bo.state = ED_HEATING; return; }
    if (todo && g_sv.who) { g_bo.state = ED_FAILED; return; }
    for (int k = 0; k < STORED; k++) if (mine & 1u << k) { g_more[k].p.boost_temp = g_bo.temp; g_more[k].p.boost_time = g_bo.time; }
    bool ok = !mine || more_save();
    if (!todo) { g_bo.state = ok ? ED_SAVED : ED_FAILED; return; }
    g_ball.left = todo; g_ball.temp = g_bo.temp; g_ball.time = g_bo.time; g_ball.failed = !ok;
    g_bo.state = ED_SAVING;
    bo_next(&s);
}
// the answers to the saves (sv_post), each to the page or the swap that asked
static void sv_tick(const peak_snapshot *s, double now) {
    if (!g_sv.who || s->save == g_sv.seen) return;
    int who = g_sv.who; g_sv.who = SV_NONE;
    if (who == SV_SWAP) swap_saved(s->save_ok, now); else if (who == SV_BOOST) bo_saved(s, s->save_ok); else ed_saved(s, s->save_ok);
}


// ---- the moving pictures (hero.c draws them) ----
// Home's hero, on the live page's picture. Frames go out only while Home is on screen, and none for a moment after a
// press: the press and the Bluetooth link come first.
static struct { int mode, was; double t0, frame_at, quiet_until, last; float temp, heat0, heat; bool temp_ok;
                uint8_t rgba[HERO_N * HERO_N * 4], bc7[HERO_BC7]; uint32_t prev[HERO_N * HERO_N]; } g_h = { .mode = -1, .was = -1 };
// Behind it, over the phone's whole width: the backdrop, on PIC_ART0 and 1 side by side. The other pages paint those two,
// so it is hidden (the value of the list's row ROW_WORD) from leaving Home until its own frames are there again.
static int g_back_n;                                              // frames sent since it was hidden
// The hero's texture is lent to other apps while this one is off screen (FruityMusic's widget paints its picture there), and
// the host paints ours again only once we are on screen: hidden from leaving the screen until the host says ours is there.
#define VEIL_S 0.7                                                // (it paints within a 0.5 s pass: shown by then at the latest)
static bool g_hero_on, g_hero_sent; static double g_veil_at;      // it shows; its first frame went out; when the wait began
static void word_value(bool back) { phone_list_value(0, ROW_WORD, (back ? 1 : 0) + (g_hero_on ? 2 : 0)); }
static void back_hide(void) { g_back_n = 0; word_value(false); }
static void hero_hide(void) { g_hero_on = g_hero_sent = false; g_veil_at = 0; back_hide(); }
static void hero_fresh(void) { memset(g_h.prev, 0, sizeof g_h.prev); g_h.frame_at = 0; back_hide(); }   // (all of it is encoded again)
static int hero_mode(const peak_snapshot *s, double now) {
    if (s->link != PEAK_LINK_ONLINE) return s->link == PEAK_LINK_BUSY || g_ch == CH_SCANNING ? HERO_SEARCH : HERO_OFFLINE;
    int st = (s->have & PEAK_HAVE_STATE) ? s->state : -1;
    if (st == PEAK_STATE_PREHEAT) return HERO_PREHEAT;
    if (st == PEAK_STATE_ACTIVE) return HERO_ACTIVE;
    if (g_done_at && now - g_done_at < 4.5) return HERO_DONE;
    return HERO_IDLE;
}
static float heat_target(const peak_snapshot *s) {                       // °C, 0: not known
    unsigned ok = s->have;
    return (ok & PEAK_HAVE_TARGET) && s->target > 1 ? s->target : (ok & PEAK_HAVE_PROFILE_TEMP) ? s->profile_temp : 0;
}
static void hero_tick(const peak_snapshot *s, double now) {
    unsigned ok = s->link == PEAK_LINK_ONLINE ? s->have : 0;
    int mode = hero_mode(s, now);
    float dt = g_h.last ? (float)(now - g_h.last) : 0; g_h.last = now;
    if (dt > 0.5f) dt = 0.5f;
    if (ok & PEAK_HAVE_HEATER) {                                           // the temperature shown glides to the one read (once a second)
        if (!g_h.temp_ok) g_h.temp = s->heater; else g_h.temp += (s->heater - g_h.temp) * (1 - expf(-dt * 2.5f));
        g_h.temp_ok = true;
    } else g_h.temp_ok = false;
    static int drawn; static double cost;                                  // frames of this mode, and the time they took
    if (mode != g_h.mode) {
        if (drawn > 20) phone_log("Home's picture %d: %d frames, %.1f ms each", g_h.mode, drawn, cost / drawn * 1000);
        drawn = 0; cost = 0;
        if (mode == HERO_PREHEAT) g_h.heat0 = g_h.temp_ok ? g_h.temp : 25;
        g_h.was = g_h.mode; g_h.mode = mode; g_h.t0 = now; g_h.frame_at = 0; g_dirty = true;
    }
    if (!g_hero_on && g_page == PG_HOME && phone_shown() != 0) {
        if (!g_veil_at) g_veil_at = now;
        if ((g_hero_sent && phone_picture_shown(PIC_HERO)) || now - g_veil_at >= VEIL_S) { g_hero_on = true; word_value(g_back_n >= 2); }
        else if (g_hero_sent) return;                                      // (one frame, then the answer about it)
    }
    if (g_page != PG_HOME || !phone_live_picture_supported() || !phone_live_picture_visible()) return;
    if (now < g_h.quiet_until || now < g_h.frame_at) return;
    hero_t h; memset(&h, 0, sizeof h);
    h.mode = mode; h.was = g_h.was; h.since = (float)(now - g_h.t0); h.left = 1; h.boost = -1;
    int prof = (ok & PEAK_HAVE_PROFILE) && s->profile < PEAK_PROFILES ? s->profile : -1;
    if (prof >= 0) light_rgb(s, prof, h.rgb, &h.mood); else memcpy(h.rgb, DEF_RGB, 3);
    if (h.mood && s->lights[prof].played > 1) {                     // a mood light: its own colours, once round in 8 seconds
        _Static_assert(PEAK_RUN_MAX <= HERO_RUN, "a run fits the hero");
        h.nrun = s->lights[prof].played;
        for (int i = 0; i < h.nrun; i++) from_rgb(s->lights[prof].run[i], h.run[i]);
        h.turn = (float)fmod(now / PEAK_PREVIEW_SECONDS, 1.0); h.mood = false;
    }
    float tgt = heat_target(s);
    if (mode == HERO_PREHEAT) {
        float d = tgt - g_h.heat0;
        h.heat = !g_h.temp_ok ? 0 : d > 1 ? (g_h.temp - g_h.heat0) / d : 1;
        g_h.heat = h.heat < 0 ? 0 : h.heat > 1 ? 1 : h.heat;
    }
    h.heat = g_h.heat;
    if (mode == HERO_ACTIVE && s->cycle_start && s->cycle_length > 0) {
        float l = 1 - (float)((now - s->cycle_start) / s->cycle_length);
        h.left = l < 0 ? 0 : l > 1 ? 1 : l;
    }
    if (g_boost_at && now - g_boost_at < 3) h.boost = (float)(now - g_boost_at);
    hero_render(g_h.rgba, &h, now);
    if (pic_bc7(g_h.rgba, HERO_N, HERO_N, g_h.bc7, g_h.prev)) phone_picture(PIC_HERO, g_h.bc7, HERO_BC7);
    g_hero_sent = true;
    if (back_any(&h)) {
        static uint8_t px[BACK_W * BACK_H * 4], bc7[2][TILE_BC7];
        back_render(px, &h, now);
        phone_sync_frames(3u << PIC_ART0);
        for (int q = 0; q < 2; q++) { pic_bc7(px + q * TILE_N * 4, BACK_W, TILE_N, bc7[q], NULL); phone_frame(PIC_ART0 + q, bc7[q], TILE_BC7); }
        if (++g_back_n == 2) word_value(true);
    } else if (g_back_n) back_hide();
    // 20 frames a second while something moves fast, 10 for the idle vapor, 2 for the device with no link
    bool fast = mode == HERO_SEARCH || mode == HERO_PREHEAT || mode == HERO_ACTIVE || mode == HERO_DONE || now - g_h.t0 < 0.8;
    double took = phone_now() - now, step = fast ? 0.05 : mode == HERO_IDLE ? 0.1 : 0.5;
    drawn++; cost += took;
    g_h.frame_at = now + (took * 2 > step ? took * 2 : step);              // (at most half the time goes into drawing: presses and Bluetooth need the rest)
}

// what a profile's light looks like: its colours into `run`, how many (1: one colour, 0: not known). For the profile
// in the editor, the light chosen there while it is not saved yet
static int look_run(const peak_snapshot *s, int i, peak_rgb run[PEAK_RUN_MAX]) {
    const peak_light *lt = light_at(s, i); bool mood;
    if (!there(s, i) || !lt->readable) return 0;
    if (g_ed.open && g_ed.i == i && (g_ed.color || g_ed.mood >= 0) && ed_mood(s) != PEAK_MOOD_CUSTOM) {
        int m = ed_mood(s); uint8_t c[3]; ed_base(s, c);
        if (m == PEAK_MOOD_OFF || lt->played < PEAK_MOOD_RUN_MIN) { run[0] = to_rgb(c); return 1; }
        peak_mood_make(m, to_rgb(c), run, lt->played);
        return lt->played;
    }
    if (lt->steady) { uint8_t c[3]; rgb_of(lt, c, &mood); run[0] = to_rgb(c); return 1; }
    if (lt->played < 2) { run[0] = (peak_rgb){ 255, 255, 255 }; return 1; }     // (a mood light whose colours this can't show: white)
    memcpy(run, lt->run, sizeof *run * lt->played);
    return lt->played;
}
// the profiles' dots: each in its light's colour, a ring round the one in use. A mood light's dot plays its colours
// while Profiles, the editor or the boost page is on screen (5 frames a second), and shows the first of them elsewhere.
// The dots of the PS5's four are on the art pictures, which the other pages paint: only those three pages have them, and
// they stay hidden (the values of the list's rows 4..7) until they have been painted again
static bool g_dots_stale;                                         // the chooser put its rows' emoji on the dots' pictures
#define MORE_S 0.15                                               // from their painting until they show
static double g_more_at; static bool g_more_shown;                // when they were painted, 0: not yet; they show
static bool dots_page(int n) { return n == PG_PROFILES || n == PG_EDIT || n == PG_BOOST; }
static bool dot_shows(int i) { return i < PEAK_PROFILES || g_more_shown; }
static void more_values(void) { for (int k = 0; k < STORED; k++) phone_list_value(0, PEAK_PROFILES + k, g_more_shown && g_more[k].used ? 1 : 0); }
static void more_hide(void) { g_more_at = 0; g_more_shown = false; more_values(); }
static int dot_picture(int i) { return i < PEAK_PROFILES ? PIC_DOT0 + i : PIC_ART0 + i - PEAK_PROFILES; }
static void dots_tick(const peak_snapshot *s, double now) {
    static struct { uint8_t rgb[3]; bool ring, set; } was[ALL_PROFILES];
    if (g_page == PG_CHOOSE) return;                              // (they are the chooser's while it is up)
    if (g_dots_stale) { memset(was, 0, sizeof was); g_dots_stale = false; }
    static uint8_t bc7[ALL_PROFILES][TILE_BC7]; static peak_rgb run[PEAK_RUN_MAX];
    static double frame_at;
    bool on = s->link == PEAK_LINK_ONLINE, live = dots_page(g_page) && phone_shown() == 1, due = now >= frame_at;
    uint32_t frames = 0; int count = dots_page(g_page) ? ALL_PROFILES : PEAK_PROFILES;
    if (count == ALL_PROFILES && !g_more_at) { for (int i = PEAK_PROFILES; i < count; i++) was[i].set = false; g_more_at = now; }
    if (count == ALL_PROFILES && !g_more_shown && now - g_more_at >= MORE_S) { g_more_shown = true; g_dirty = true; }
    for (int i = 0; i < count; i++) {
        uint8_t rgb[3] = { 110, 110, 118 };
        int n = look_run(s, i, run);
        bool moving = n > 1 && live;
        if (moving && !due && was[i].set) continue;
        if (n > 0) from_rgb(moving ? peak_run_colour_at(run, n, now) : run[0], rgb);
        bool ring = on && (s->have & PEAK_HAVE_PROFILE) && s->profile == i;
        if (was[i].set && !memcmp(was[i].rgb, rgb, 3) && was[i].ring == ring) continue;
        memcpy(was[i].rgb, rgb, 3); was[i].ring = ring; was[i].set = true;
        pic_dot(rgb, ring, bc7[i]);
        if (moving) frames |= 1u << i; else phone_picture(dot_picture(i), bc7[i], TILE_BC7);
    }
    if (!frames) return;
    uint32_t mask = 0; for (int i = 0; i < count; i++) if (frames & (1u << i)) mask |= 1u << dot_picture(i);
    phone_sync_frames(mask);
    for (int i = 0; i < count; i++) if (frames & (1u << i)) phone_frame(dot_picture(i), bc7[i], TILE_BC7);
    frame_at = now + 0.2;
}

// the four quarters of the art picture (the colour palette; on Stats the chart, in the top two), shown together
static uint8_t g_art[HERO_N * HERO_N * 4], g_art_bc7[4][TILE_BC7];
static void art_send(int n, bool still) {
    uint32_t mask = 0;
    for (int q = 0; q < n; q++) {
        pic_bc7(g_art + ((q / 2) * TILE_N * HERO_N + (q % 2) * TILE_N) * 4, HERO_N, TILE_N, g_art_bc7[q], NULL);
        mask |= 1u << (PIC_ART0 + q);
    }
    if (!still) phone_sync_frames(mask);
    for (int q = 0; q < n; q++) {
        if (still) phone_picture(PIC_ART0 + q, g_art_bc7[q], TILE_BC7); else phone_frame(PIC_ART0 + q, g_art_bc7[q], TILE_BC7);
    }
}

// ---- the lantern's mood (Lights): the row steps through the moods, and the one it rests on is written a moment
// after the last press, so stepping past five of them writes one. Its colour stays the lantern's
static struct { int mood; /* the one chosen, -1: none */ double at; /* when it is written, 0: it was */ double until; } g_lm = { .mood = -1 };
static int lm_mood(const peak_snapshot *s) { return g_lm.mood >= 0 ? g_lm.mood : peak_light_mood(&s->lights[PEAK_LIGHT_LANTERN]); }
static void lm_send(int m, const uint8_t rgb[3]) {
    peak_post(g_ps, &(peak_command){ .kind = PEAK_CMD_LANTERN_LIGHT, .colour = to_rgb(rgb), .mood = (uint8_t)m });
    g_lm.mood = m; g_lm.at = 0; g_lm.until = phone_now() + 8; g_dirty = true;   // (shown until the lantern's light is read again)
}
static void lm_event(bool left, double now) {
    peak_snapshot s; peak_read(g_ps, &s);
    const peak_light *lt = &s.lights[PEAK_LIGHT_LANTERN];
    if (s.link != PEAK_LINK_ONLINE || !lt->readable) { note("The Lantern's Light Hasn't Been Read Yet", now, 4); return; }
    if (lt->played < PEAK_MOOD_RUN_MIN) { note("This Lantern Keeps to One Color", now, 4); return; }
    g_lm.mood = mood_step(lt, lm_mood(&s), left); g_lm.at = now + 1.0; g_lm.until = 0; g_dirty = true;
}
static void lm_tick(const peak_snapshot *s, double now) {
    const peak_light *lt = &s->lights[PEAK_LIGHT_LANTERN];
    if (g_lm.mood < 0) return;
    if (s->link != PEAK_LINK_ONLINE || !lt->readable) { g_lm.mood = -1; g_dirty = true; return; }
    if (g_lm.at) {
        if (now < g_lm.at) return;
        if (g_lm.mood == peak_light_mood(lt)) { g_lm.mood = -1; g_dirty = true; return; }   // (back where it was: nothing to write)
        uint8_t c[3]; from_rgb(lt->colour, c);
        phone_log("lantern mood: %s", peak_mood_name(g_lm.mood));
        lm_send(g_lm.mood, c);
    } else if (now >= g_lm.until || peak_light_mood(lt) == g_lm.mood) { g_lm.mood = -1; g_dirty = true; }
}

// ---- the lantern's tempo (Lights): written a moment after the last press, as its mood is
static struct { int tempo; /* the one chosen, -1: none */ double at, until; } g_ltp = { .tempo = -1 };
static void ltp_event(bool left, double now) {
    peak_snapshot s; peak_read(g_ps, &s);
    const peak_light *lt = &s.lights[PEAK_LIGHT_LANTERN];
    if (s.link != PEAK_LINK_ONLINE || !lt->readable) { note("The Lantern's Light Hasn't Been Read Yet", now, 4); return; }
    if (!lt->has_tempo) { note("This Lantern Has No Tempo to Set", now, 4); return; }
    g_ltp.tempo = tempo_step(g_ltp.tempo >= 0 ? g_ltp.tempo : lt->tempo, left); g_ltp.at = now + 1.0; g_ltp.until = 0; g_dirty = true;
}
static void ltp_tick(const peak_snapshot *s, double now) {
    const peak_light *lt = &s->lights[PEAK_LIGHT_LANTERN];
    if (g_ltp.tempo < 0) return;
    if (s->link != PEAK_LINK_ONLINE || !lt->readable || !lt->has_tempo) { g_ltp.tempo = -1; g_dirty = true; return; }
    if (g_ltp.at) {
        if (now < g_ltp.at) return;
        if (g_ltp.tempo == lt->tempo) { g_ltp.tempo = -1; g_dirty = true; return; }   // (back where it was: nothing to write)
        phone_log("lantern tempo: %d", g_ltp.tempo);
        peak_post(g_ps, &(peak_command){ .kind = PEAK_CMD_LANTERN_TEMPO, .tempo = (uint8_t)g_ltp.tempo });
        g_ltp.at = 0; g_ltp.until = now + 8; g_dirty = true;       // (shown until the lantern's light is read again)
    } else if (now >= g_ltp.until || lt->tempo == g_ltp.tempo) { g_ltp.tempo = -1; g_dirty = true; }
}

// ---- the colour page: a colour for a profile's light (from_edit; target: which one's. Back to the editor, which keeps
// the colour until it saves) or the lantern's (written when it is chosen). While the selector is on the palette the
// colour is the one in its frame, and Cross takes it; below, Hue, Saturation and Brightness turn it by hand, until Save.
// Passing over the palette's rows on the way down there changes nothing: only Left / Right do.
#define PICK_AFTER_S 0.4                  // (Cross that opened the page, pressed twice, must not pick)
static struct { bool open, from_edit; int target; float h, s, v;
                bool on, moved; int row, col;                       // the palette: has the selector; was used; its frame
                float row_shown, col_shown; double frame_at, again_at, opened; uint8_t rgb_shown[3]; bool on_shown; unsigned mine_shown; } g_col;
// My Colors: the user's own, in the row under the palette. In the settings as RRGGBB one after another, oldest first
static struct { uint8_t c[PAL_COLS][3]; int n; } g_my;
static void my_load(void) {
    char t[6 * PAL_COLS + 1]; unsigned r, g, b;
    phone_pref_text("my_colors", t, sizeof t, ""); g_my.n = 0;
    for (const char *p = t; g_my.n < PAL_COLS && strspn(p, "0123456789ABCDEF") >= 6 && sscanf(p, "%2x%2x%2x", &r, &g, &b) == 3; p += 6) {
        uint8_t *c = g_my.c[g_my.n++]; c[0] = (uint8_t)r; c[1] = (uint8_t)g; c[2] = (uint8_t)b;
    }
}
static void my_save(void) {
    char t[6 * PAL_COLS + 1] = "";
    for (int i = 0; i < g_my.n; i++) snprintf(t + 6 * i, 7, "%02X%02X%02X", g_my.c[i][0], g_my.c[i][1], g_my.c[i][2]);
    phone_pref_set_text("my_colors", t);
}
static int my_find(const uint8_t rgb[3]) { for (int i = 0; i < g_my.n; i++) if (!memcmp(g_my.c[i], rgb, 3)) return i; return -1; }
static int my_add(const uint8_t rgb[3]) {                          // its place; with no room left the oldest goes
    int i = my_find(rgb); if (i >= 0) return i;
    if (g_my.n == PAL_COLS) { memmove(g_my.c[0], g_my.c[1], 3 * (PAL_COLS - 1)); g_my.n--; }
    memcpy(g_my.c[g_my.n++], rgb, 3); my_save();
    return g_my.n - 1;
}
static void my_remove(int i) { memmove(g_my.c[i], g_my.c[i + 1], 3 * (size_t)(g_my.n - 1 - i)); g_my.n--; my_save(); }

static bool col_free(void) { return g_col.on && g_col.row == PAL_MINE && g_col.col >= g_my.n; }   // the frame is on a free place of My Colors
static void cell_rgb(uint8_t rgb[3]) {                             // the colour in the frame; on a free place the one there is
    if (col_free()) hsv_rgb(g_col.h, g_col.s, g_col.v, rgb);
    else if (g_col.row == PAL_MINE) memcpy(rgb, g_my.c[g_col.col], 3);
    else pal_rgb(g_col.row, g_col.col, rgb);
}
static void col_rgb(uint8_t rgb[3]) { if (g_col.on) cell_rgb(rgb); else hsv_rgb(g_col.h, g_col.s, g_col.v, rgb); }
static void col_set(const uint8_t rgb[3]) {
    float h; rgb_hsv(rgb, &h, &g_col.s, &g_col.v);
    if (g_col.s > 0) g_col.h = h;                                 // (white keeps the hue there was)
    if (g_col.v < 0.1f) g_col.v = 1;
}
static void col_open(int target, const uint8_t rgb[3], bool from_edit) {
    memset(&g_col, 0, sizeof g_col);
    col_set(rgb);
    g_col.open = true; g_col.from_edit = from_edit; g_col.target = target; g_col.opened = phone_now();
    // the selector comes up on the top row: the frame in the light's own column, or the one nearest in hue
    int r, c = 0;
    if (!pal_find(rgb, &r, &c)) {
        float best = 1e9f;
        for (int i = 0; i < PAL_COLS; i++) {
            uint8_t p[3]; float h, s, v; pal_rgb(0, i, p); rgb_hsv(p, &h, &s, &v);
            float d = fabsf(h - g_col.h); if (d > 180) d = 360 - d;
            if (d < best) { best = d; c = i; }
        }
    }
    g_col.on = true; g_col.col = c; g_col.col_shown = (float)c;
    g_dirty = true; show_page(PG_COLOR);
}
static void pal_leave(void) {                                      // off the palette: its colour comes along if it was used
    if (!g_col.on) return;
    if (g_col.moved) { uint8_t rgb[3]; cell_rgb(rgb); col_set(rgb); }
    g_col.on = g_col.moved = false; g_dirty = true;
}
enum { PAL_NONE, PAL_FOCUS, PAL_MOVE, PAL_PICK };
static int pal_event(int e, int *row) {                            // which of a row's three events e is
#define ROWS_OF(n) { EV_PUFFCO_##n##0, EV_PUFFCO_##n##1, EV_PUFFCO_##n##2, EV_PUFFCO_##n##3, EV_PUFFCO_##n##4, EV_PUFFCO_##n##5, EV_PUFFCO_##n##6 }
    static const uint8_t ev[3][PAL_MINE + 1] = { ROWS_OF(PF), ROWS_OF(PP), ROWS_OF(PC) };
#undef ROWS_OF
    for (int k = 0; k < 3; k++) for (int r = 0; r <= PAL_MINE; r++) if (ev[k][r] == e) { *row = r; return PAL_FOCUS + k; }
    return PAL_NONE;
}
static void pal_focus(int row) {
    if (row == PAL_MINE && g_col.on && g_col.row != PAL_MINE && g_col.moved) { uint8_t rgb[3]; cell_rgb(rgb); col_set(rgb); }   // (to keep it there)
    g_col.on = true; g_col.row = row; g_dirty = true;
}
static void colour_text(const uint8_t rgb[3], char *o, size_t n) { // a colour's name: a preset's, the palette's, or #RRGGBB
    int r, c; char t[PEAK_COLOUR_TEXT];
    if (peak_colour_find(to_rgb(rgb)) < 0 && pal_find(rgb, &r, &c)) pal_name(r, c, o, n);
    else snprintf(o, n, "%s", peak_colour_text(to_rgb(rgb), t));
}
static void col_texts(const peak_snapshot *s) {
    char b[96], nm[40] = ""; uint8_t rgb[3]; float h = g_col.h, sa = g_col.s, v = g_col.v;
    if (!g_col.from_edit) snprintf(b, sizeof b, "Lantern");
    else {
        const peak_profile *p = g_ed.open && g_ed.i == g_col.target ? &g_ed.p : prof_at(s, g_col.target);
        if (p->valid) { char cut[40]; name_cut(cut, sizeof cut, p->name); fit_em(nm, sizeof nm, cut, EM(760, T17) - text_em("'s light")); }
        if (nm[0]) snprintf(b, sizeof b, "%s's Light", nm); else snprintf(b, sizeof b, "Profile %d's Light", g_col.target + 1);
    }
    T(1, b);
    col_rgb(rgb);
    if (g_col.on) rgb_hsv(rgb, &h, &sa, &v);
    snprintf(b, sizeof b, "%.0f°", h); T(6, b);
    snprintf(b, sizeof b, "%.0f%%", sa * 100); T(7, b);
    snprintf(b, sizeof b, "%.0f%%", v * 100); T(5, b);
    colour_text(rgb, nm, sizeof nm); snprintf(b, sizeof b, "%s%s", col_free() ? "Add " : "", nm); T(0, b);
    phone_list_row(0, ROW_MINE, 0, my_find(rgb) >= 0 ? "Remove" : "Add", "");
}
static void col_take(void) {                                       // the colour chosen, to where it belongs
    uint8_t rgb[3]; col_rgb(rgb);
    char nm[32]; colour_text(rgb, nm, sizeof nm);
    g_col.open = false;
    // a mood made from the light's colour stays, in the new colour; one with colours of its own gives way to it
    peak_snapshot s; peak_read(g_ps, &s);
    if (!g_col.from_edit) {
        int m = lm_mood(&s); if (!peak_mood_uses_colour(m)) m = PEAK_MOOD_OFF;
        lm_send(m, rgb);
        phone_log("lantern color: %s (mood %s)", nm, peak_mood_name(m)); show_page(PG_LIGHTS);
    } else {
        if (g_ed.open && g_ed.i == g_col.target) {
            if (!peak_mood_uses_colour(ed_mood(&s))) g_ed.mood = PEAK_MOOD_OFF;
            g_ed.color = true; memcpy(g_ed.rgb, rgb, 3); g_ed.state = ED_NONE;
        }
        show_page(PG_EDIT);
    }
}
static void col_event(int e, bool left, double now) {
    if (!g_col.open) return;
    int rep = phone_repeat(), row, k = pal_event(e, &row);         // (rep: held, bigger steps)
    g_dirty = true;
    if (k == PAL_MOVE) {
        pal_focus(row); g_col.moved = true;
        g_col.col = (g_col.col + (left ? PAL_COLS - 1 : 1)) % PAL_COLS;
        return;
    }
    if (k == PAL_PICK) {
        if (now - g_col.opened < PICK_AFTER_S) return;
        pal_focus(row);
        if (!col_free()) { col_take(); return; }
        uint8_t rgb[3]; col_rgb(rgb);                              // a free place: the colour there is goes in, and the page stays
        g_col.col = my_add(rgb); phone_log("my colors: %d", g_my.n);
        return;
    }
    pal_leave();
    if (e == EV_PUFFCO_CMINE) {
        uint8_t rgb[3]; col_rgb(rgb); int i = my_find(rgb);
        if (i >= 0) my_remove(i); else my_add(rgb);
        phone_log("my colors: %d", g_my.n); return;
    }
    if (e == EV_PUFFCO_HUE) {
        float d = rep >= 4 ? 15 : 5;
        g_col.h = fmodf(roundf(g_col.h / 5) * 5 + (left ? -d : d) + 360, 360);
        if (g_col.s < 0.05f) g_col.s = 1;                         // (white has no hue to turn)
    } else if (e == EV_PUFFCO_SAT) {
        float v = roundf(g_col.s * 20) / 20 + (left ? -0.05f : 0.05f); g_col.s = v < 0 ? 0 : v > 1 ? 1 : v;
    } else if (e == EV_PUFFCO_VAL) {
        float v = roundf(g_col.v * 20) / 20 + (left ? -0.05f : 0.05f); g_col.v = v < 0.1f ? 0.1f : v > 1 ? 1 : v;
    } else if (e == EV_PUFFCO_CSAVE) col_take();
    else if (e == EV_PUFFCO_CCANCEL) { g_col.open = false; show_page(g_col.from_edit ? PG_EDIT : PG_LIGHTS); }
}
static void col_tick(double now) {                                 // the picture: while the frame glides, on a change, and now and then
    if (g_page != PG_COLOR || !g_col.open || phone_shown() != 1 || now < g_col.frame_at) return;
    uint8_t rgb[3]; col_rgb(rgb);
    float dc = g_col.col - g_col.col_shown, dr = g_col.row - g_col.row_shown;
    bool glides = dc != 0 || dr != 0;
    unsigned mine = (unsigned)g_my.n; for (int i = 0; i < g_my.n; i++) for (int k = 0; k < 3; k++) mine = mine * 31 + g_my.c[i][k];
    if (!glides && now < g_col.again_at && !memcmp(rgb, g_col.rgb_shown, 3) && g_col.on == g_col.on_shown && mine == g_col.mine_shown) return;
    g_col.col_shown = fabsf(dc) < 0.06f ? (float)g_col.col : g_col.col_shown + dc * 0.55f;
    g_col.row_shown = fabsf(dr) < 0.06f ? (float)g_col.row : g_col.row_shown + dr * 0.55f;
    pic_palette(g_art, g_col.col_shown, g_col.row_shown, g_col.on, rgb, (const uint8_t (*)[3])g_my.c, g_my.n);
    g_col.mine_shown = mine;
    art_send(4, false);
    memcpy(g_col.rgb_shown, rgb, 3); g_col.on_shown = g_col.on;
    g_col.frame_at = now + 0.033; g_col.again_at = now + 0.7;
}

// ---- settings of the Puffco's turned with Left / Right: the charge limit (Stats), Ready Mode's profile (Profiles) and the
// lantern's timer (Lights). Each is written a moment after the last press and shown as chosen until the Puffco has it.
// Ready Mode heats by itself, so what is only passed on the way to another profile must not get there.
typedef struct { bool on; int v; double at, until; } late_t;
static late_t g_limit, g_ready;
static double g_lantern_at;                                        // when the lantern gets its new timer, 0: it has it
static const int LANTERN_STEPS[] = { 15, 30, 60, 120, 240 };       // minutes
#define LANTERN_STEPS_N ((int)(sizeof LANTERN_STEPS / sizeof LANTERN_STEPS[0]))
static int g_lantern_min;                                          // the setting
static bool late_due(late_t *l, bool there_, int is, double now) { // true: write it now
    if (!l->on) return false;
    if (!there_ || (l->at ? now >= l->at && l->v == is : now >= l->until || l->v == is)) { l->on = false; g_dirty = true; return false; }
    if (!l->at || now < l->at) return false;
    l->at = 0; l->until = now + 8; return true;
}
static int limit_of(const peak_snapshot *s) { return (int)(s->charge_limit + 0.5f); }
static bool has_(const peak_snapshot *s, unsigned bit) { return s->link == PEAK_LINK_ONLINE && (s->have & bit); }
static void set_event(int e, bool left, double now) {
    peak_snapshot s; peak_read(g_ps, &s);
    if (e == EV_PUFFCO_LTIME) {
        int i = 0; while (i < LANTERN_STEPS_N - 1 && LANTERN_STEPS[i] < g_lantern_min) i++;
        g_lantern_min = LANTERN_STEPS[(i + (left ? LANTERN_STEPS_N - 1 : 1)) % LANTERN_STEPS_N];
        phone_pref_set_int("lantern_min", g_lantern_min); g_lantern_at = now + 1.0; g_dirty = true;
        return;
    }
    bool lim = e == EV_PUFFCO_CLIMIT; late_t *l = lim ? &g_limit : &g_ready;
    if (!has_(&s, lim ? PEAK_HAVE_CHARGE_LIMIT : PEAK_HAVE_READY_MODE)) return;   // (its row says "--")
    int v = l->on ? l->v : lim ? limit_of(&s) : s.ready_mode;
    if (lim) { v = left ? (v + 4) / 5 * 5 - 5 : v / 5 * 5 + 5; v = v < PEAK_LIMIT_MIN ? PEAK_LIMIT_MIN : v > 100 ? 100 : v; }
    else v = (v + 1 + (left ? PEAK_PROFILES : 1)) % (PEAK_PROFILES + 1) - 1;
    l->on = true; l->v = v; l->at = now + 1.0; g_dirty = true;
}
static void set_tick(const peak_snapshot *s, double now) {
    if (late_due(&g_limit, has_(s, PEAK_HAVE_CHARGE_LIMIT), limit_of(s), now)) {
        phone_log("charge limit: %d %%", g_limit.v);
        peak_post(g_ps, &(peak_command){ .kind = PEAK_CMD_CHARGE_LIMIT, .percent = (float)g_limit.v });
    }
    if (late_due(&g_ready, has_(s, PEAK_HAVE_READY_MODE), s->ready_mode, now)) {
        phone_log("ready mode: %d", g_ready.v + 1);
        peak_post(g_ps, &(peak_command){ .kind = PEAK_CMD_READY_MODE, .profile = g_ready.v < 0 ? PEAK_READY_OFF : (uint8_t)g_ready.v });
    }
    if (g_lantern_at && now >= g_lantern_at) {                     // (one that is off gets it with the switch)
        g_lantern_at = 0;
        if (s->link == PEAK_LINK_ONLINE && s->lantern) peak_post(g_ps, &(peak_command){ .kind = PEAK_CMD_LANTERN_TIME, .time = 60.f * (float)g_lantern_min });
    }
}
static void span_text(char *o, size_t n, float seconds) {          // "45 Min", "1 h 5 min"
    int m = (int)(seconds / 60 + 0.5f); if (m < 1) m = 1;
    if (m < 60) snprintf(o, n, "%d Min", m); else if (m % 60) snprintf(o, n, "%d h %d min", m / 60, m % 60); else snprintf(o, n, m == 60 ? "1 Hour" : "%d Hours", m / 60);
}
static void set_rows(const peak_snapshot *s) {
    char lim[16] = "--", rdy[48] = "--", t[24], heat[24];
    if (has_(s, PEAK_HAVE_CHARGE_LIMIT)) snprintf(lim, sizeof lim, "%d%%", g_limit.on ? g_limit.v : limit_of(s));
    if (has_(s, PEAK_HAVE_READY_MODE)) {
        int p = g_ready.on ? g_ready.v : s->ready_mode;
        if (p < 0) snprintf(rdy, sizeof rdy, "Off"); else step_name(p, &s->profiles[p], s->profiles[p].valid, rdy, sizeof rdy);
    }
    phone_list_row(0, ROW_SET, 0, lim, rdy);
    span_text(t, sizeof t, 60.f * (float)g_lantern_min); snprintf(heat, sizeof heat, "+%s", g_celsius ? "5°C" : "10°F");
    phone_list_row(0, ROW_LIVE, 0, heat, t);
    phone_list_value(0, ROW_LIVE, has_(s, PEAK_HAVE_STATE) && s->state == PEAK_STATE_ACTIVE);
}
// what is left on this charge, or how long until it is charged: the line under Home's battery
static void battery_line(const peak_snapshot *s, unsigned ok, char *b, size_t n) {
    char t[24]; bool limited = (ok & PEAK_HAVE_CHARGE_LIMIT) && limit_of(s) < 100;
    snprintf(b, n, " ");
    if (!(ok & PEAK_HAVE_BATTERY) || !(ok & PEAK_HAVE_CHARGE)) return;
    if (s->charge <= PEAK_CHARGE_TOPPING_UP) {
        if ((ok & PEAK_HAVE_TO_FULL) && s->to_full >= 30) { span_text(t, sizeof t, s->to_full); snprintf(b, n, "Full in %s", t); }
        else snprintf(b, n, "Charging");
    } else if (s->charge == PEAK_CHARGE_FULL) snprintf(b, n, limited ? "At Its Limit" : "Full");
    else if (ok & PEAK_HAVE_DABS_LEFT) { int d = (int)(s->dabs_left + 0.5f); snprintf(b, n, d == 1 ? "%d Dab Left" : "%d Dabs Left", d); }
    else snprintf(b, n, "On Battery");
}

// ---- dabs a day, kept in <phone_dir()>/history.txt. The Puffco only counts its dabs in all: a day's are what the
// count went up by while this app saw it. What it went up by while the app was away is shared out over the days since
// it was last seen, the newest first to get the odd ones.
#define HIST_MAX 400
#define CHART_DAYS 14
static struct { int day[HIST_MAX], n[HIST_MAX], count;            // days (since 1970, local time), oldest first
                bool have_last; uint8_t addr[6]; uint32_t last; int last_day;   // the Puffco last counted, its count then
                unsigned ver; } g_hist;
static int today(void) {
    time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm);
    int y = tm.tm_year + 1900, m = tm.tm_mon + 1, d = tm.tm_mday;       // (days from civil, Howard Hinnant's)
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400; unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153u * (unsigned)(m + (m > 2 ? -3 : 9)) + 2) / 5 + (unsigned)d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int)doe - 719468;
}
static void hist_path(char *p, size_t n, const char *ext) { snprintf(p, n, "%s/history.txt%s", phone_dir(), ext); }
static void hist_load(void) {
    char p[256], line[96]; hist_path(p, sizeof p, "");
    FILE *f = fopen(p, "r"); if (!f) return;
    while (fgets(line, sizeof line, f)) {
        unsigned a[6], c; int d, n;
        if (sscanf(line, "last %2x%2x%2x%2x%2x%2x %u %d", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &c, &d) == 8) {
            for (int i = 0; i < 6; i++) g_hist.addr[i] = (uint8_t)a[i];
            g_hist.last = c; g_hist.last_day = d; g_hist.have_last = true;
        } else if (sscanf(line, "day %d %d", &d, &n) == 2 && n > 0 && g_hist.count < HIST_MAX
                   && (!g_hist.count || d > g_hist.day[g_hist.count - 1])) {
            g_hist.day[g_hist.count] = d; g_hist.n[g_hist.count++] = n;
        }
    }
    fclose(f);
    phone_log("history: %d days with dabs", g_hist.count);
}
static void hist_save(void) {
    char p[256], tmp[256]; hist_path(p, sizeof p, ""); hist_path(tmp, sizeof tmp, ".new");
    FILE *f = fopen(tmp, "w"); if (!f) { phone_log("history: can't write %s", tmp); return; }
    fprintf(f, "FruitDabs history 1\n");
    if (g_hist.have_last) {
        const uint8_t *a = g_hist.addr;
        fprintf(f, "last %02x%02x%02x%02x%02x%02x %u %d\n", a[0], a[1], a[2], a[3], a[4], a[5], g_hist.last, g_hist.last_day);
    }
    for (int i = 0; i < g_hist.count; i++) fprintf(f, "day %d %d\n", g_hist.day[i], g_hist.n[i]);
    bool ok = fflush(f) == 0; ok = fclose(f) == 0 && ok;
    if (!ok || rename(tmp, p) != 0) phone_log("history: not saved");
}
static void hist_add(int day, int n) {
    if (n <= 0) return;
    int k = g_hist.count;                                         // where the day goes: they stay in order
    while (k > 0 && g_hist.day[k - 1] >= day) k--;
    if (k < g_hist.count && g_hist.day[k] == day) { g_hist.n[k] += n; return; }
    if (g_hist.count == HIST_MAX) {                               // full: the oldest day goes
        if (k == 0) return;
        memmove(g_hist.day, g_hist.day + 1, sizeof(int) * (HIST_MAX - 1)); memmove(g_hist.n, g_hist.n + 1, sizeof(int) * (HIST_MAX - 1));
        g_hist.count--; k--;
    }
    memmove(g_hist.day + k + 1, g_hist.day + k, sizeof(int) * (size_t)(g_hist.count - k));
    memmove(g_hist.n + k + 1, g_hist.n + k, sizeof(int) * (size_t)(g_hist.count - k));
    g_hist.day[k] = day; g_hist.n[k] = n; g_hist.count++;
}
static int hist_on(int day) { for (int i = g_hist.count - 1; i >= 0 && g_hist.day[i] >= day; i--) if (g_hist.day[i] == day) return g_hist.n[i]; return 0; }
static void hist_tick(const peak_snapshot *s) {
    if (s->link != PEAK_LINK_ONLINE || !(s->have & PEAK_HAVE_DABS)) return;
    uint32_t c = s->dabs; int td = today();
    if (!g_hist.have_last || memcmp(g_hist.addr, s->address, 6)) {   // a Puffco not counted before: from here on
        memcpy(g_hist.addr, s->address, 6); g_hist.last = c; g_hist.last_day = td; g_hist.have_last = true;
        hist_save(); return;
    }
    if (c == g_hist.last && td == g_hist.last_day) return;
    if (c > g_hist.last && c - g_hist.last < 2000) {
        int d = (int)(c - g_hist.last), gap = td - g_hist.last_day;
        if (gap <= 1 || gap > 60) hist_add(td, d);
        else for (int j = 1; j <= gap; j++) hist_add(g_hist.last_day + j, d / gap + (j > gap - d % gap ? 1 : 0));
        phone_log("history: %d more dab%s", d, d == 1 ? "" : "s");
        g_hist.ver++; g_dirty = true;
    }
    g_hist.last = c; g_hist.last_day = td;
    hist_save();
}
// ---- the cleaning reminder: a notification every so many dabs (Stats: how many, 0 is off) counted from when "I Cleaned
// It" was last pressed. Each Puffco has its own count, in the settings under its address
static const int CLEAN_STEPS[] = { 0, 10, 15, 20, 25, 30, 40, 50, 75, 100 };
#define CLEAN_STEPS_N ((int)(sizeof CLEAN_STEPS / sizeof CLEAN_STEPS[0]))
static int g_clean_every;                 // the setting
static struct { bool known; uint8_t addr[6]; int dabs, base /* the lifetime count when it was cleaned */, said /* reminders since */; } g_cl;
static void clean_key(char *b, size_t n, const char *what) { const uint8_t *a = g_cl.addr; snprintf(b, n, "%s_%02x%02x%02x%02x%02x%02x", what, a[0], a[1], a[2], a[3], a[4], a[5]); }
static void clean_set(int base, int said) {
    char k[40]; g_cl.base = base; g_cl.said = said; g_dirty = true;
    clean_key(k, sizeof k, "cleaned"); phone_pref_set_int(k, base); clean_key(k, sizeof k, "reminded"); phone_pref_set_int(k, said);
}
static void clean_tick(const peak_snapshot *s, double now) {
    if (s->link != PEAK_LINK_ONLINE || !(s->have & PEAK_HAVE_DABS)) return;
    if (!g_cl.known || memcmp(g_cl.addr, s->address, 6)) {
        char k[40]; memcpy(g_cl.addr, s->address, 6); g_cl.known = true; g_dirty = true;
        clean_key(k, sizeof k, "cleaned"); g_cl.base = phone_pref_int(k, -1); clean_key(k, sizeof k, "reminded"); g_cl.said = phone_pref_int(k, 0);
    }
    g_cl.dabs = (int)s->dabs;
    if (g_cl.base < 0 || g_cl.base > g_cl.dabs) clean_set(g_cl.dabs, 0);   // a Puffco not counted before, or one that counts from 0 again: from here on
    if (!g_clean_every || ((s->have & PEAK_HAVE_STATE) && peak_is_heating(s->state))) return;   // (not in the middle of a dab)
    int since = g_cl.dabs - g_cl.base;
    if (since / g_clean_every <= g_cl.said) return;
    char b[64]; snprintf(b, sizeof b, "Time to Clean Your Puffco: %d Dabs", since);
    clean_set(g_cl.base, since / g_clean_every); alert(A_CLEAN, b, now);
}
static void clean_event(int e, bool left) {
    if (e == EV_PUFFCO_CLEANED) { if (g_cl.known) { clean_set(g_cl.dabs, 0); phone_log("cleaned at %d dabs", g_cl.dabs); } return; }
    int i = 0; while (i < CLEAN_STEPS_N - 1 && CLEAN_STEPS[i] < g_clean_every) i++;
    g_clean_every = CLEAN_STEPS[(i + (left ? CLEAN_STEPS_N - 1 : 1)) % CLEAN_STEPS_N];
    phone_pref_set_int("clean_every", g_clean_every); g_dirty = true;
    if (g_cl.known && g_clean_every) clean_set(g_cl.base, (g_cl.dabs - g_cl.base) / g_clean_every);   // (one already due shows on its row)
}
static void clean_row(void) {
    char a[24] = "Off", b[32] = "--"; int since = g_cl.dabs - g_cl.base, more = g_clean_every - since;
    if (g_clean_every) snprintf(a, sizeof a, "%d Dabs", g_clean_every);
    if (g_cl.known && !g_clean_every) snprintf(b, sizeof b, since == 1 ? "%d Dab Ago" : "%d Dabs Ago", since);
    else if (g_cl.known) { if (more > 0) snprintf(b, sizeof b, more == 1 ? "%d Dab Left" : "%d Dabs Left", more); else snprintf(b, sizeof b, "Due Now"); }
    phone_list_row(0, ROW_CARE, 0, a, b);
}

// today's, the run of days up to today (or yesterday, while today has none yet), the longest run, and a day's average
// over the days since the first one counted (30 at most)
static void hist_stats(int *tod, int *streak, int *best, float *avg, int vals[CHART_DAYS]) {
    int td = today(), run = 0, prev = 0;
    *tod = hist_on(td); *streak = *best = 0;
    for (int i = 0; i < g_hist.count; i++) {
        run = i && g_hist.day[i] == prev + 1 ? run + 1 : 1; prev = g_hist.day[i];
        if (run > *best) *best = run;
    }
    for (int d = *tod ? td : td - 1; hist_on(d) > 0; d--) (*streak)++;
    for (int i = 0; i < CHART_DAYS; i++) vals[i] = hist_on(td - (CHART_DAYS - 1 - i));
    *avg = 0;
    if (g_hist.count) {
        int span = td - g_hist.day[0] + 1, sum = 0; if (span > 30) span = 30; if (span < 1) span = 1;
        for (int d = td - span + 1; d <= td; d++) sum += hist_on(d);
        *avg = (float)sum / (float)span;
    }
}
// the chart: its bars come up when Stats does, and again when a dab is counted
static struct { double t0, frame_at; bool still; unsigned ver; bool shapes; /* the shortcuts' shapes are on PIC_ART2 */ } g_chart;
static void chart_tick(double now) {
    if (g_page != PG_STATS || phone_shown() != 1) return;
    if (!g_chart.shapes) {                                         // (the colour palette paints that quarter too)
        static uint8_t bc7[TILE_BC7]; static bool drawn;
        if (!drawn) { pic_shapes(bc7); drawn = true; }
        phone_picture(PIC_ART0 + 2, bc7, TILE_BC7); g_chart.shapes = true;
    }
    if (g_chart.ver != g_hist.ver) { g_chart.ver = g_hist.ver; g_chart.still = false; if (now - g_chart.t0 > 1.2) g_chart.t0 = now - 0.7; }
    if (g_chart.still || now < g_chart.frame_at) return;
    int tod, streak, best, vals[CHART_DAYS]; float avg;
    hist_stats(&tod, &streak, &best, &avg, vals);
    float grow = (float)((now - g_chart.t0) / 1.1); if (grow > 1) grow = 1;
    memset(g_art, 0, sizeof g_art);
    pic_chart(g_art, vals, CHART_DAYS, avg, grow);
    g_chart.still = grow >= 1;
    art_send(2, g_chart.still);                                   // (the last one as a still: it is sent again if it gets lost)
    g_chart.frame_at = now + 0.05;
}

// ---- the pages' texts (layout.py lists what each has) ----
static void profile_line(const peak_snapshot *s, int i, char *heat, size_t n) {
    const peak_profile *p = &s->profiles[i]; char t[16], m[16];
    if (s->link != PEAK_LINK_ONLINE || !p->valid) { snprintf(heat, n, "--"); return; }
    temp_text(t, sizeof t, p->temp, true); time_text(m, sizeof m, p->time);
    snprintf(heat, n, "%s for %s", t, m);
}
// The Puffco's name on Home: its text in TEXT(2) and its emoji beside it, which the app draws (emoji.h) into
// PIC_ART0 + 3, a picture Home has no other use for. Their number goes in the status row's value: layout.py has a copy
// of the line for each number, the text and then a picture that many emoji wide.
#define NAME_EMOJI_W 62                                           // layout.py: NAME_E, and the gap before them
#define NAME_EMOJI_GAP 11
static struct { uint16_t ids[EMOJI_SHOWN]; int k; bool painted; } g_nm;
static void name_show(const char *name) {
    char plain[48], b[64]; uint16_t ids[EMOJI_SHOWN] = { 0 }; static uint8_t bc7[TILE_BC7];
    int k = emoji_split(name, plain, sizeof plain, ids, EMOJI_SHOWN);
    fit_em(b, sizeof b, plain, EM(804 - k * NAME_EMOJI_W - (k ? NAME_EMOJI_GAP : 0), 59));   // (22 pt, the page less its margins)
    T(2, b);
    phone_list_value(0, ROW_STATUS, k);
    if (!k || (g_nm.painted && k == g_nm.k && !memcmp(ids, g_nm.ids, sizeof ids))) return;
    pic_emoji(ids, k, k, bc7); phone_picture(PIC_ART0 + 3, bc7, TILE_BC7);
    memcpy(g_nm.ids, ids, sizeof ids); g_nm.k = k; g_nm.painted = true;
}
static void home_texts(const peak_snapshot *s, double now) {
    char b[192], t[24];
    bool on = s->link == PEAK_LINK_ONLINE; unsigned ok = on ? s->have : 0;
    int st = (ok & PEAK_HAVE_STATE) ? s->state : -1;
    float tgt = heat_target(s); const char *word = " ";
    // over the hero: the temperature on its way up, then the time left; nothing over the device at rest
    if (g_h.mode == HERO_PREHEAT && g_h.temp_ok) {
        snprintf(b, sizeof b, "%.0f°", g_celsius ? g_h.temp : peak_fahrenheit(g_h.temp)); T(0, b);
        if (tgt > 1) { temp_text(t, sizeof t, tgt, true); snprintf(b, sizeof b, "HEATING TO %s", t); T(9, b); } else T(9, "HEATING UP");
    } else if (g_h.mode == HERO_ACTIVE) {
        if (s->cycle_start && s->cycle_length > 0) {                 // (the Puffco's own count; an estimate on one that keeps it to itself)
            float left = s->cycle_length - (float)(now - s->cycle_start);
            time_text(b, sizeof b, left > 0 ? left : 0); T(0, b);
        } else { snprintf(b, sizeof b, "%.0f°", g_celsius ? g_h.temp : peak_fahrenheit(g_h.temp)); T(0, g_h.temp_ok ? b : " "); }
        if (tgt > 1) { temp_text(t, sizeof t, tgt, true); snprintf(b, sizeof b, "READY AT %s", t); T(9, b); } else T(9, "READY TO DAB");
        if (g_cheers_at && now - g_cheers_at < CHEERS_S) { word = "Cheers!"; T(0, " "); }   // (then the time left)
    }
    else { T(0, " "); T(9, " "); if (g_h.mode == HERO_DONE && now - g_h.t0 < 1.8) word = "Enjoy!"; }
    if (g_ch == CH_NONE) phone_list_row(0, ROW_WORD, 0, word, "");
    name_show(s->name[0] ? s->name : "No Puffco Yet");
    T(5, on ? state_text(st) : s->link == PEAK_LINK_BUSY ? "CONNECTING" : "NOT CONNECTED");
    {   // the card: the profile in use and its heat
        int p = (ok & PEAK_HAVE_PROFILE) ? s->profile : -1; char nm[48] = "", heat[48] = "--", cut[40] = "";
        I(5, p >= 0 && p < PEAK_PROFILES ? p + 1 : 0);
        if (p >= 0 && p < PEAK_PROFILES && s->profiles[p].valid) { name_cut(cut, sizeof cut, s->profiles[p].name); profile_line(s, p, heat, sizeof heat); }
        else if (p >= 0) {                                       // not read yet, or one of the Puffco app's own
            if ((ok & PEAK_HAVE_PROFILE_NAME) && s->profile_name[0]) name_cut(cut, 24, s->profile_name);
            if ((ok & PEAK_HAVE_PROFILE_TEMP) && (ok & PEAK_HAVE_PROFILE_TIME)) { char m[16]; temp_text(t, sizeof t, s->profile_temp, true); time_text(m, sizeof m, s->profile_time); snprintf(heat, sizeof heat, "%s for %s", t, m); }
        }
        if (!on && s->link == PEAK_LINK_IDLE && s->pair_failed) lines(b, sizeof b, 2, "Pairing Failed", "Is it in Pairing Mode?");
        else if (!on) lines(b, sizeof b, 2, s->link == PEAK_LINK_BUSY ? "Connecting" : "Not Connected", s->link == PEAK_LINK_BUSY ? "Or Find Another" : "Find Your Puffco");
        else {
            if (!cut[0]) { if (p >= 0 && p < PEAK_PROFILES) snprintf(cut, sizeof cut, "Profile %d", p + 1); else snprintf(cut, sizeof cut, p >= 0 ? "Another Profile" : "Reading..."); }
            fit_em(nm, sizeof nm, cut, EM(367, T14));            // (layout.py: the card less the dot and START)
            lines(b, sizeof b, 2, nm, heat);
        }
        T(8, b);
    }
    I(0, (ok & PEAK_HAVE_BATTERY) ? (int)(s->battery + 0.5f) : 0);
    if (ok & PEAK_HAVE_BATTERY) snprintf(b, sizeof b, "%.0f%%", s->battery); else snprintf(b, sizeof b, "--");
    T(6, b);
    battery_line(s, ok, b, sizeof b); T(1, b);
    temp_text(b, sizeof b, g_h.temp_ok ? g_h.temp : 0, on && g_h.temp_ok); T(7, b);
    if (!(ok & PEAK_HAVE_HEATER)) { T(4, " "); I(4, 0); }
    else {
        float top = tgt > 100 ? tgt : 260, f = (g_h.temp - 20) / (top - 20);
        I(4, (int)((f < 0 ? 0 : f > 1 ? 1 : f) * 100 + 0.5f));
        if (st == PEAK_STATE_PREHEAT && tgt > 1) { temp_text(t, sizeof t, tgt, true); snprintf(b, sizeof b, "Heating to %s", t); T(4, b); }
        else if (st == PEAK_STATE_ACTIVE) T(4, "At Temperature");
        else T(4, g_h.temp < 45 ? "Cool" : g_h.temp < 100 ? "Warm" : "Hot");
    }
}
// The backend's status as the pages show it. Its short ones ("Lantern on.") are labels: every word gets a capital but the
// small ones, and the full stop goes. A longer line, or one of two sentences, stays a sentence.
static const char *status_text(const char *st) {
    static char b[64]; static const char *const small[] = { "a", "an", "and", "as", "at", "by", "for", "in", "of", "or", "the", "to", NULL };
    size_t n = strnlen(st, sizeof b - 1);
    memcpy(b, st, n); b[n] = 0;
    if (n > 36) return b;
    for (const char *p = b; (p = strstr(p, ". ")); p++) if (p == b || p[-1] != '.') return b;
    if (n > 1 && b[n - 1] == '.' && b[n - 2] != '.') b[--n] = 0;
    for (size_t i = 0; i < n; ) {
        size_t e = i; while (e < n && b[e] != ' ') e++;
        bool keep = false;
        for (int k = 0; small[k]; k++) keep = keep || (strlen(small[k]) == e - i && !strncmp(b + i, small[k], e - i));
        if ((!keep || i == 0 || e == n) && b[i] >= 'a' && b[i] <= 'z') b[i] = (char)(b[i] - 32);
        i = e + 1;
    }
    return b;
}
static void status_row(const peak_snapshot *s, double now) {             // Home's status, on up to two lines
    char b[192];
    const char *m = g_off_armed ? "Press Power Off Again to Confirm" : g_forget_armed ? "Press Forget Again to Confirm"
                  : now < g_note_until ? g_note : s->status[0] ? status_text(s->status) : "Starting...";
    wrap_em(b, sizeof b, m, EM(ROW_W, T15), 2);
    phone_list_row(0, ROW_STATUS, 0, b, "");
}
static void profiles_rows(const peak_snapshot *s, double now) {          // Profiles: the list's rows 0..7 (the chooser has them while it is up)
    bool on = s->link == PEAK_LINK_ONLINE;
    for (int i = 0; i < PEAK_PROFILES; i++) {
        const peak_profile *p = &s->profiles[i]; char nm[48] = "", cut[40] = "", heat[40], sub[64];
        if (on && p->valid) { name_cut(cut, sizeof cut, p->name); fit_em(nm, sizeof nm, cut, EM(600, T17)); }
        if (!nm[0]) snprintf(nm, sizeof nm, "Profile %d", i + 1);
        profile_line(s, i, heat, sizeof heat);
        bool used = on && (s->have & PEAK_HAVE_PROFILE) && s->profile == i;
        snprintf(sub, sizeof sub, "%s%s", heat, used ? ", In Use" : "");
        if (g_swap.on && g_swap.asked && i == g_swap.to) snprintf(sub, sizeof sub, "Swapping...");
        phone_list_row(0, i, 0, nm, sub);
    }
    for (int k = 0; k < STORED; k++) {                           // the PS5's
        const peak_profile *p = &g_more[k].p; int row = PEAK_PROFILES + k; char nm[48] = "", cut[40], t[16], m[16], sub[64];
        name_cut(cut, sizeof cut, p->name); fit_em(nm, sizeof nm, cut, EM(600, T17));
        if (!nm[0]) snprintf(nm, sizeof nm, "Profile %d", row + 1);
        temp_text(t, sizeof t, p->temp, true); time_text(m, sizeof m, p->time); snprintf(sub, sizeof sub, "%s for %s", t, m);
        if (g_swap.on && g_swap.k == k) snprintf(sub, sizeof sub, g_swap.asked ? "Swapping..." : "Swap Not Finished: Press It Again");
        if (now < g_pm.until && g_pm.row == row) snprintf(sub, sizeof sub, "%s", g_pm.text);
        else if (!g_more[k].used) snprintf(sub, sizeof sub, "Keep a Copy of the One in Use");
        phone_list_row(0, row, 0, g_more[k].used ? nm : "Empty", sub);
    }
    more_values();
}
static void lights_texts(const peak_snapshot *s, double now) {
    char b[160]; bool on = s->link == PEAK_LINK_ONLINE; unsigned ok = on ? s->have : 0;
    I(0, (on && s->lantern ? 1 : 0) | ((ok & PEAK_HAVE_STEALTH) && s->stealth ? 2 : 0) | (on && s->extra_bright ? 4 : 0));
    light_text(s, PEAK_LIGHT_LANTERN, b, sizeof b); T(6, b);
    T(7, on && s->lights[PEAK_LIGHT_LANTERN].readable ? peak_mood_name(lm_mood(s)) : "--");
    { char t[8]; tempo_text(&s->lights[PEAK_LIGHT_LANTERN], on, g_ltp.tempo, t, sizeof t); T(8, t); }
    if (ok & PEAK_HAVE_BRIGHTNESS) {
        int m = 0; for (int i = 0; i < 4; i++) if (s->brightness[i] > m) m = s->brightness[i];
        snprintf(b, sizeof b, "%d%%", (m * 100 + 127) / 255);
    } else snprintf(b, sizeof b, "--");
    T(1, b);
    // what the last press did; once that was the lantern, when it goes out
    char off[64]; bool lit = on && s->lantern && s->lantern_left > 0 && (!strncmp(s->status, "Lantern", 7) || !strncmp(s->status, "Connected", 9));
    if (lit) { char t[24]; span_text(t, sizeof t, s->lantern_left); snprintf(off, sizeof off, "Lantern Turns Off in %s", t); }
    fit_em(b, sizeof b, !on ? "Not Connected" : now < g_note_until ? g_note : lit ? off : status_text(s->status), EM(ROW_W, T13));
    T(5, b);
}
static void stats_texts(const peak_snapshot *s) {
    static const char *cn[] = { "None", "Standard", "3DXL", "3D", "Proxy", "Proxy" };
    char b[96], d[16] = "--", n[16] = "--";
    bool on = s->link == PEAK_LINK_ONLINE; unsigned ok = on ? s->have : 0;
    int tod, streak, best, vals[CHART_DAYS]; float avg;
    hist_stats(&tod, &streak, &best, &avg, vals);
    if (ok & PEAK_HAVE_DABS) {
        unsigned x = s->dabs;
        if (x >= 1000) snprintf(d, sizeof d, "%u,%03u", x / 1000, x % 1000); else snprintf(d, sizeof d, "%u", x);
        if (s->dabs_base_valid && x >= s->dabs_base) snprintf(n, sizeof n, "%u", x - s->dabs_base);
    }
    T(0, d); T(4, n);
    if (g_hist.count) snprintf(b, sizeof b, "%.1f", avg); else snprintf(b, sizeof b, "--");
    T(9, b);
    snprintf(b, sizeof b, "%d", tod); T(6, b);
    snprintf(b, sizeof b, streak == 1 ? "%d Day" : "%d Days", streak); T(7, b);
    snprintf(b, sizeof b, best == 1 ? "%d Day" : "%d Days", best); T(1, b);
    lines(b, sizeof b, 2, on && s->firmware[0] ? s->firmware : "--", (ok & PEAK_HAVE_CHAMBER) ? (s->chamber < 6 ? cn[s->chamber] : "?") : "--");
    T(8, b);
    T(5, g_celsius ? "°C" : "°F");
    bool sc = g_shortcut && g_pad_known != 0;                    // on: the row shows the buttons' shapes (layout.py), no text
    I(0, sc); T(2, sc ? " " : g_shortcut ? "Not Available" : "Off");
}
static void ui_texts(const peak_snapshot *s, double now) {
    bool on = s->link == PEAK_LINK_ONLINE;
    I(1, 100); I(2, on); I(6, on);
    if (g_ch == CH_NONE) { profiles_rows(s, now); status_row(s, now); clean_row(); set_rows(s); phone_list_count(0, LIST_ROWS); }
    switch (g_page) {
    case PG_HOME: home_texts(s, now); break;
    case PG_LIGHTS: lights_texts(s, now); break;
    case PG_STATS: stats_texts(s); break;
    case PG_EDIT: if (g_ed.open) ed_texts(s); break;
    case PG_COLOR: if (g_col.open) col_texts(s); break;
    case PG_BOOST: if (g_bo.open) bo_texts(s); break;
    }
}

void app_init(void) {
    I(0, 0); I(1, 100); I(2, 0); I(4, 0); I(5, 0); I(6, 0);
    for (int i = 0; i < PHONE_TEXTS; i++) if (i != 3) T(i, " ");   // (text 3 is the host's)
    T(2, "FruitDabs"); T(5, "STARTING");
    phone_list_row(0, ROW_STATUS, 0, "Starting...", ""); phone_list_row(0, ROW_WORD, 0, " ", ""); phone_list_count(0, LIST_ROWS);
    g_celsius = phone_pref_int("celsius", 0) != 0;
    g_shortcut = phone_pref_int("shortcut", 0) != 0;
    g_clean_every = phone_pref_int("clean_every", 20); if (g_clean_every < 0) g_clean_every = 0;
    g_lantern_min = phone_pref_int("lantern_min", 120); if (g_lantern_min < 1) g_lantern_min = 120;
    hist_load();
    more_load();
    my_load();
    g_ps = peak_session_new(&(peak_host){ .log = host_log, .clock = host_clock, .take_chip = host_take_chip, .give_chip = host_give_chip,
                                       .folder = phone_dir(), .app = APP_NAME " " APP_VERSION });
    if (!g_ps) { phone_log("no memory for the backend"); exit(1); }
#ifndef FRUITDABS_TEST                     // (tests/test_ui.c plays the backend's worker itself)
    if (peak_session_start_console(g_ps) != 0) phone_log("the Bluetooth thread did not start");
#endif
    phone_log(APP_NAME " " APP_VERSION " started");
}

// Stopped, uninstalled, or a newer run took over: hang up. The controller keeps a link whose app is gone, and the Puffco
// stays hidden from the next run for as long. A heat cycle goes on by itself, as it does when the link drops.
#define HANG_UP_S 2.5
void app_stop(void) {
    peak_snapshot s; double t0 = phone_now();
    if (!g_ps) return;
    peak_read(g_ps, &s); if (s.link == PEAK_LINK_IDLE) return;
    post(PEAK_CMD_DISCONNECT);
    do { usleep(20000); peak_read(g_ps, &s); } while (s.link != PEAK_LINK_IDLE && phone_now() - t0 < HANG_UP_S);
    phone_log("stopping: %s after %.2f s", s.link == PEAK_LINK_IDLE ? "hung up" : "still busy", phone_now() - t0);
}
void app_tick(double now) {
    static unsigned seen = ~0u; static double slow_at, ui_at;
    static peak_snapshot s;
    if (peak_change(g_ps) != seen) { seen = peak_read(g_ps, &s); g_dirty = true; }
    bool on = s.link == PEAK_LINK_ONLINE; unsigned ok = on ? s.have : 0;
    int st = (ok & PEAK_HAVE_STATE) ? s.state : -1;
    char b[192];

    if (on != (g_on_at > 0)) g_on_at = on ? now : 0;
    // A Start press goes out once its moment has passed with no other press (app_event).
    if (g_start_at && now >= g_start_at) {
        g_start_at = 0;
        if (g_page != PG_HOME || phone_shown() == 0) phone_log("Start dropped: Home is not on screen");
        else if (!on) note("Not Connected", now, 3);
        else { phone_log("Start"); post(PEAK_CMD_START); }
    }
    // "Ready to Dab", once per cycle and with the phone open or put away. Not for a cycle that was already at
    // temperature when the app connected.
    if (st == PEAK_STATE_ACTIVE && g_prev_state >= 0 && g_prev_state != PEAK_STATE_ACTIVE) {
        float c = heat_target(&s);
        if (c > 1) { char t[16]; temp_text(t, sizeof t, c, true); snprintf(b, sizeof b, "Ready to Dab at %s", t); }
        else snprintf(b, sizeof b, "Ready to Dab");
        alert(A_READY, b, now); alert_in(A_CHEERS, "Cheers!", now, CHEERS_AFTER_S); g_cheers_at = now;
    }
    // a Start the Puffco said yes to without heating: in pairing mode it does that
    static unsigned failed; static bool failed_known;
    if (failed_known && s.start_failed != failed) alert(A_SHORTCUT, st == PEAK_STATE_PAIRING ? "Not Heating: It's in Pairing Mode" : "The Puffco Didn't Start Heating", now);
    failed = s.start_failed; failed_known = true;
    if (st != PEAK_STATE_ACTIVE) g_alert[A_READY].until = g_alert[A_CHEERS].until = 0;       // (too late to say it)
    // a cycle that ran to its end (not one that was stopped): the hero's burst
    if (g_prev_state == PEAK_STATE_ACTIVE && st >= 0 && st != PEAK_STATE_ACTIVE && now - g_stop_at > 8) g_done_at = now;
    if (st != g_prev_state) g_dirty = true;
    g_prev_state = st;

    if (now - slow_at >= 0.05) {                                  // (the live page ticks every few milliseconds)
        slow_at = now;
        if (g_off_armed && now - g_off_armed > 3) { g_off_armed = 0; g_dirty = true; }
        if (g_forget_armed && now - g_forget_armed > 3) { g_forget_armed = 0; g_dirty = true; }
        // a low battery, once per discharge: at 15 %, and again only after it has charged or been above 20 %
        if (ok & PEAK_HAVE_BATTERY) {
            bool charging = (ok & PEAK_HAVE_CHARGE) && s.charge <= 2;     // (2: full, on the charger)
            if (charging || s.battery >= 20) g_low_said = false;
            else if (s.battery <= 15 && !g_low_said) {
                g_low_said = true;
                snprintf(b, sizeof b, "Battery at %.0f%%. Time to charge it", s.battery); alert(A_BATTERY, b, now);
            }
        }
        // full on the charger, once per charge: it has to be seen charging first, and below 95 % (one that is topped up
        // on the charger goes back and forth). One that says "done" when it is full (4, also for "unplugged") counts too
        static bool filling;
        bool limited = (ok & PEAK_HAVE_CHARGE_LIMIT) && limit_of(&s) < 100;   // (then it stops there, and may say "stopped")
        float most = limited ? (float)limit_of(&s) : 100;
        if ((ok & PEAK_HAVE_CHARGE) && (ok & PEAK_HAVE_BATTERY)) {
            if (s.charge <= PEAK_CHARGE_TOPPING_UP) { if (s.battery <= most - 5) filling = true; }
            else if (s.charge != PEAK_CHARGE_STOPPED || (limited && s.battery >= most - 1.5f)) {
                if (limited) snprintf(b, sizeof b, "Charged to %.0f%%", s.battery); else snprintf(b, sizeof b, "Fully Charged");
                if (filling && (s.charge == PEAK_CHARGE_FULL || s.battery >= most - 1.5f)) alert(A_FULL, b, now);
                filling = false;
            }
        }
        shortcut_tick(&s, now);
        clean_tick(&s, now);
        alerts_tick(now);
        sv_tick(&s, now);
        swap_tick(&s, now);
        ed_tick(&s, now);
        bo_tick(&s);
        if (g_back_at && now >= g_back_at) { g_back_at = 0; phone_list_focus(0, g_back); }
        lm_tick(&s, now);
        ltp_tick(&s, now);
        set_tick(&s, now);
        hist_tick(&s);
        dots_tick(&s, now);
        if (g_ch == CH_SCANNING && strcmp(s.in_use_by, g_ch_user)) ch_scan_row(s.in_use_by);
        if (s.offer != g_found_seen) {                           // the scan is done: the list
            g_found_seen = s.offer;
            if (g_ch == CH_SCANNING) {                               // (not for a list that was left meanwhile)
                for (int i = 0; i < s.found_count; i++) {
                    const peak_found *f = &s.found[i];
                    snprintf(b, sizeof b, "%s, %s Signal, Ending %02X:%02X", f->remembered ? "Paired" : "New",
                             f->rssi >= -60 ? "Strong" : f->rssi >= -75 ? "Good" : "Weak", f->address[1], f->address[0]);
                    // its name, and the name's emoji as the row's icon: a picture of its own (the dots', then the art's)
                    char plain[48], nm[48]; uint16_t ids[EMOJI_SHOWN] = { 0 }; static uint8_t bc7[TILE_BC7];
                    int k = emoji_split(f->name, plain, sizeof plain, ids, EMOJI_SHOWN);
                    fit_em(nm, sizeof nm, plain[0] ? plain : k ? " " : "Puffco", EM(640 - k * 46, 36));   // (the list's title: 36 units)
                    if (k) { pic_emoji(ids, k, EMOJI_SHOWN, bc7); phone_picture(i < 4 ? PIC_DOT0 + i : PIC_ART0 + i - 4, bc7, TILE_BC7); g_dots_stale = true; }
                    phone_list_row(0, i, k ? i + 1 : 0, nm, b);
                }
                if (s.found_count) phone_list_row(0, s.found_count, 0, "Scan Again", "Wake a Puffco that isn't listed first");
                else phone_list_row(0, 0, 0, "No Puffco Found", "Wake it, then choose this to scan again");
                phone_list_count(0, s.found_count + 1); phone_list_focus(0, 0);
                memcpy(g_ch_found, s.found, sizeof g_ch_found); g_ch_n = s.found_count; g_ch = CH_LIST;
            }
        }
    }
    hero_tick(&s, now);
    col_tick(now);
    chart_tick(now);
    // the texts: when something changed, and ten times a second for what moves by itself (the temperature, the time left)
    if (g_dirty || now >= ui_at) { g_dirty = false; ui_at = now + 0.1; ui_texts(&s, now); }
}

// the page an event's row is on: a press counts only while its page is on screen (or on its way: show_page)
static int ev_page(int e) {
    switch (e) {
    case EV_PUFFCO_START: case EV_PUFFCO_BOOST: case EV_PUFFCO_STOP: case EV_PUFFCO_SWITCH: case EV_PUFFCO_ADDHEAT: case EV_PUFFCO_ADDTIME:
    case EV_PUFFCO_RENAME: case EV_PUFFCO_DISCONNECT: case EV_PUFFCO_FORGET: case EV_PUFFCO_POWEROFF: return PG_HOME;
    case EV_PUFFCO_PROF0: case EV_PUFFCO_PROF1: case EV_PUFFCO_PROF2: case EV_PUFFCO_PROF3:
    case EV_PUFFCO_PROF4: case EV_PUFFCO_PROF5: case EV_PUFFCO_PROF6: case EV_PUFFCO_PROF7: case EV_PUFFCO_EDIT: case EV_PUFFCO_BOPEN: case EV_PUFFCO_READY: return PG_PROFILES;
    case EV_PUFFCO_BPROF: case EV_PUFFCO_BTEMP: case EV_PUFFCO_BTIME: case EV_PUFFCO_BSAVE: case EV_PUFFCO_BALL: return PG_BOOST;
    case EV_PUFFCO_LANTERN: case EV_PUFFCO_LCOLOR: case EV_PUFFCO_LMOOD: case EV_PUFFCO_LTEMPO: case EV_PUFFCO_BRT: case EV_PUFFCO_STEALTH:
    case EV_PUFFCO_LTIME: case EV_PUFFCO_XBRIGHT: return PG_LIGHTS;
    case EV_PUFFCO_UNITS: case EV_PUFFCO_SHORTCUT: case EV_PUFFCO_CEVERY: case EV_PUFFCO_CLEANED: case EV_PUFFCO_CLIMIT: return PG_STATS;
    case EV_PUFFCO_EPROF: case EV_PUFFCO_ETEMP: case EV_PUFFCO_ETIME: case EV_PUFFCO_ECOLOR: case EV_PUFFCO_EMOOD: case EV_PUFFCO_ETEMPO: case EV_PUFFCO_ENAME: case EV_PUFFCO_ESAVE: return PG_EDIT;
    case EV_PUFFCO_HUE: case EV_PUFFCO_SAT: case EV_PUFFCO_VAL: case EV_PUFFCO_CSAVE: case EV_PUFFCO_CCANCEL: case EV_PUFFCO_CMINE: return PG_COLOR;
    }
    int row; if (pal_event(e, &row) != PAL_NONE) return PG_COLOR;
    return -1;
}

void app_event(int ev) {
    double now = phone_now();
    if (ev == PHONE_EV_SHOWN) { peak_set_on_screen(g_ps, true); g_dirty = true; hero_hide(); hero_fresh(); g_chart.t0 = now; g_chart.still = false; g_chart.shapes = false; g_nm.painted = false; more_hide(); return; }
    if (ev == PHONE_EV_HIDDEN) {
        peak_set_on_screen(g_ps, false); hero_hide();
        if (g_start_at) { g_start_at = 0; phone_log("Start dropped: the phone was put away"); }
        return;
    }
    if (ev == PHONE_EV_GAME) { g_feed_addr = 0; g_pad_addr = 0; g_pad_known = -1; g_chord = 0; return; }   // another game process: ask again
    if (ev == PHONE_EV_TEXT) { if (g_rename) rename_typed(now); else ed_named(); return; }
    if (ev == EV_LOOK_NOP || ev == EV_FB_LINKF || ev == EV_FB_TABF) return;   // (the places where Cross does nothing; the host's own, from an older one)
    int row;                                                     // the selector moved on the colour page: not a press
    if (ev == EV_PUFFCO_PFOFF || pal_event(ev, &row) == PAL_FOCUS) {
        if (!g_col.open || g_page != PG_COLOR) return;
        if (ev == EV_PUFFCO_PFOFF) pal_leave(); else pal_focus(row);
        return;
    }
    // Once a Puffco was picked from the list, the phone may send its row again with every Cross on the other pages. Nobody
    // pressed that one: it must not count as the other press that holds Start (or Scan) back.
    if (PHONE_EV_IS_ROW(ev) && g_page != PG_CHOOSE && g_page_req != PG_CHOOSE) return;

    // Anything from here on is a press or a page change. Start is the one press that heats a real device, so it goes
    // out only when it came alone: none other for START_HOLD_S before it, none until START_HOLD_S after it.
    double before = g_press_at; g_press_at = now;
    g_h.quiet_until = now + 0.4;
    g_dirty = true;
    if (g_start_at) { g_start_at = 0; phone_log("Start dropped: event %d came with it", ev); note("Start canceled: press it once more", now, 4); }

    if (ev >= PHONE_EV_PAGE(0) && ev < PHONE_EV_PAGE(16)) {
        int n = ev - PHONE_EV_PAGE(0), was = g_page;
        g_page = n; g_page_req = -1;
        static int next;                                         // (the row to go back to after a page that only passes by)
        g_back = next ? next : was == PG_EDIT && n == PG_PROFILES ? BACK_EDIT : was == PG_BOOST && n == PG_PROFILES ? BACK_BOOST
               : was == PG_COLOR && n == PG_EDIT ? BACK_ECOLOR : was == PG_COLOR && n == PG_LIGHTS && !g_col.from_edit ? BACK_LCOLOR : 0;
        next = 0; g_back_at = g_back ? now + BACK_S : 0;
        if (!dots_page(n) || !dots_page(was)) more_hide();       // (the art pictures: another page's now, or were)
        if (n != PG_BOOST) g_bo.open = false;
        // Circle on the colour page goes up to the tab: a profile's colour belongs to the editor, which is still open
        if (was == PG_COLOR && n == PG_PROFILES && g_col.open && g_col.from_edit && g_ed.open) { g_col.open = false; next = BACK_ECOLOR; g_back_at = 0; show_page(PG_EDIT); return; }
        if (n != PG_COLOR) g_col.open = false;
        if (n != PG_EDIT && n != PG_COLOR && g_ed.open) g_ed.open = false;   // the editor is closed, what it changed is dropped
        if (n != PG_CHOOSE && g_ch != CH_NONE) { g_ch = CH_NONE; post(PEAK_CMD_RESUME); }   // left with no choice made
        if (was == PG_HOME && n != PG_HOME) back_hide();
        if (n == PG_HOME) { hero_fresh(); g_nm.painted = false; }   // (the host put the still back while it was away)
        if (n == PG_STATS) { g_chart.t0 = now; g_chart.still = false; g_chart.frame_at = 0; g_chart.shapes = false; }
        if (n == PG_COLOR) g_col.frame_at = 0;
        g_off_armed = g_forget_armed = 0;
        return;
    }
    if (PHONE_EV_IS_ROW(ev)) {                                   // one of the Puffcos in the list
        int i = PHONE_EV_ROW_OF(ev);
        if (g_ch == CH_SCANNING) return;                         // (the row that says so)
        if (g_ch == CH_LIST && i >= 0 && i < g_ch_n) {
            phone_log("chose Puffco %d of %d", i + 1, g_ch_n);
            peak_post(g_ps, &(peak_command){ .kind = PEAK_CMD_PICK, .pick = g_ch_found[i] });
            g_ch = CH_NONE; show_page(PG_HOME);
        } else ch_scan();                                        // "Scan Again"
        return;
    }
    bool left = PHONE_EV_IS_LEFT(ev); int e = left ? ev & ~PHONE_EV_LEFT : ev;
    int pg = ev_page(e);
    if (pg < 0) return;
    if (pg != g_page && pg != g_page_req) { phone_log("event %d dropped: its page (%d) is not on screen (%d)", e, pg, g_page); return; }

    if (e == EV_PUFFCO_START) {
        if (now - before < START_HOLD_S) { phone_log("Start dropped: it came %.2f s after another press", now - before); return; }
        if (!g_on_at) { ch_scan(); return; }                     // (the button says SCAN)
        if (now - g_on_at < START_NEW_S) { phone_log("Start dropped: connected %.1f s ago", now - g_on_at); note("Connected. Press Start again to heat", now, 4); return; }
        g_start_at = now + START_HOLD_S; note("Starting...", now, 4);
        return;
    }
    if (e == EV_PUFFCO_SWITCH) { ch_scan(); return; }
    if (e == EV_PUFFCO_RENAME) { if (!left) rename_open(now); return; }
    if (e == EV_PUFFCO_EDIT) {                                   // Profiles: open the editor on the profile in use
        peak_snapshot s; peak_read(g_ps, &s);
        ed_open(&s); ed_texts(&s);                               // (its texts first: the page comes up with them)
        show_page(PG_EDIT);
        return;
    }
    if (e == EV_PUFFCO_BOPEN) {                                  // and the boost settings, on the same one
        peak_snapshot s; peak_read(g_ps, &s);
        bo_open(&s); bo_texts(&s); show_page(PG_BOOST);
        return;
    }
    if (pg == PG_BOOST) { if (left && (e == EV_PUFFCO_BSAVE || e == EV_PUFFCO_BALL)) return; bo_event(e, left); return; }
    if (e == EV_PUFFCO_CEVERY || e == EV_PUFFCO_CLEANED) { if (!left || e == EV_PUFFCO_CEVERY) clean_event(e, left); return; }
    if (pg == PG_EDIT) { if (left && (e == EV_PUFFCO_ENAME || e == EV_PUFFCO_ESAVE || e == EV_PUFFCO_ECOLOR)) return; ed_event(e, left); return; }
    if (pg == PG_COLOR) { if (left && (e == EV_PUFFCO_CSAVE || e == EV_PUFFCO_CCANCEL || e == EV_PUFFCO_CMINE)) return; col_event(e, left, now); return; }
    if (e == EV_PUFFCO_BRT) { post(left ? PEAK_CMD_DIMMER : PEAK_CMD_BRIGHTER); return; }
    if (e == EV_PUFFCO_CLIMIT || e == EV_PUFFCO_READY || e == EV_PUFFCO_LTIME) { set_event(e, left, now); return; }
    if (e == EV_PUFFCO_LMOOD) { lm_event(left, now); return; }
    if (e == EV_PUFFCO_LTEMPO) { ltp_event(left, now); return; }
    if (left) return;
    if (e == EV_PUFFCO_LCOLOR) {                                 // the lantern's colour: the palette
        peak_snapshot s; peak_read(g_ps, &s);
        uint8_t rgb[3]; bool mood;
        if (s.link != PEAK_LINK_ONLINE || !s.lights[PEAK_LIGHT_LANTERN].readable) { note("The Lantern's Light Hasn't Been Read Yet", now, 4); return; }
        light_rgb(&s, PEAK_LIGHT_LANTERN, rgb, &mood);
        col_open(PEAK_LIGHT_LANTERN, rgb, false);
        return;
    }
    for (int k = 0; k < STORED; k++) if (e == (int[]){ EV_PUFFCO_PROF4, EV_PUFFCO_PROF5, EV_PUFFCO_PROF6, EV_PUFFCO_PROF7 }[k]) { swap_event(k, now); return; }
    if (e == EV_PUFFCO_SHORTCUT) {
        g_shortcut = !g_shortcut; phone_pref_set_int("shortcut", g_shortcut);
        phone_log("shortcuts %s", g_shortcut ? "on" : "off");
        return;
    }
    if (e == EV_PUFFCO_UNITS) {
        g_celsius = !g_celsius; phone_pref_set_int("celsius", g_celsius);
        phone_log("temperatures in %s", g_celsius ? "°C" : "°F");
        return;
    }
    if (e == EV_PUFFCO_POWEROFF) {
        if (!g_off_armed) { g_off_armed = now; g_forget_armed = 0; return; }   // first press: ask to confirm
        g_off_armed = 0;
    } else if (e == EV_PUFFCO_FORGET) {
        if (!g_forget_armed) { g_forget_armed = now; g_off_armed = 0; return; }
        g_forget_armed = 0;
    } else g_off_armed = g_forget_armed = 0;
    if (e == EV_PUFFCO_STOP) { g_stop_at = now; note("Stopping...", now, 3); }
    if (e == EV_PUFFCO_BOOST || e == EV_PUFFCO_ADDHEAT || e == EV_PUFFCO_ADDTIME) {   // (only at temperature)
        peak_snapshot s; peak_read(g_ps, &s);
        if (s.link == PEAK_LINK_ONLINE && (s.have & PEAK_HAVE_STATE) && s.state != PEAK_STATE_ACTIVE) {
            note(s.state == PEAK_STATE_PREHEAT ? "Not at Temperature Yet" : "Not Heating", now, 3);
            phone_log("%s not sent: state %d", e == EV_PUFFCO_BOOST ? "boost" : "more", s.state);
            return;
        }
        g_boost_at = now; note(e == EV_PUFFCO_BOOST ? "Boosting..." : e == EV_PUFFCO_ADDHEAT ? "Adding Heat..." : "Adding Time...", now, 3);
    }
    if (e == EV_PUFFCO_XBRIGHT) {                                // it takes a few seconds: another press meanwhile would turn it back
        static double sent; peak_snapshot s; peak_read(g_ps, &s);
        if (peak_waiting(g_ps) || (now - sent < 20 && !strncmp(s.status, "Changing", 8))) return;
        sent = now;
    }
    peak_command w = { .kind = PEAK_CMD_NONE };
    switch (e) {
    case EV_PUFFCO_ADDHEAT: w.kind = PEAK_CMD_ADD_HEAT; w.temp = g_celsius ? 5 : 10 / 1.8f; break;
    case EV_PUFFCO_ADDTIME: w.kind = PEAK_CMD_ADD_TIME; w.time = 10; break;
    case EV_PUFFCO_XBRIGHT: w.kind = PEAK_CMD_EXTRA_BRIGHT; break;
    case EV_PUFFCO_DISCONNECT: w.kind = PEAK_CMD_DISCONNECT; break;
    case EV_PUFFCO_FORGET: w.kind = PEAK_CMD_FORGET; break;
    case EV_PUFFCO_BOOST: w.kind = PEAK_CMD_BOOST; break;
    case EV_PUFFCO_STOP: w.kind = PEAK_CMD_STOP; break;
    case EV_PUFFCO_POWEROFF: w.kind = PEAK_CMD_POWER_OFF; break;
    case EV_PUFFCO_STEALTH: w.kind = PEAK_CMD_STEALTH; break;
    case EV_PUFFCO_LANTERN: w.kind = PEAK_CMD_LANTERN; w.time = 60.f * (float)g_lantern_min; g_lantern_at = 0; break;
    case EV_PUFFCO_PROF0: case EV_PUFFCO_PROF1: case EV_PUFFCO_PROF2: case EV_PUFFCO_PROF3:
        w.kind = PEAK_CMD_SELECT;
        w.profile = e == EV_PUFFCO_PROF0 ? 0 : e == EV_PUFFCO_PROF1 ? 1 : e == EV_PUFFCO_PROF2 ? 2 : 3;
        break;
    default: return;
    }
    phone_log("event %d: command %d", e, (int)w.kind);
    peak_post(g_ps, &w);
}
