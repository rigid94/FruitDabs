// The pages on the PC: app.c against FruitBasket's desktop phone (sdk/desktop). The backend's worker isn't started
// (FRUITDABS_TEST): this test plays it, by publishing the snapshots it would and taking the commands the presses post.
// No Puffco, no console.
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include "phone.h"
// the alerts as they go out: the game's toasts and the PS5's popups, with the limits both have
static struct { char text[96]; double at; } pops[16], toasts[16]; static int npop, ntoast, toast_rc;
static int test_notify(const char *m) {
    double t = phone_now(); if (npop && t - pops[npop - 1].at < 3) return -2;
    if (npop < 16) { snprintf(pops[npop].text, sizeof pops[0].text, "%s", m); pops[npop++].at = t; } return 0;
}
static int test_toast(const char *title, const char *b) {
    (void)title; if (toast_rc) return toast_rc;
    double t = phone_now(); if (ntoast && t - toasts[ntoast - 1].at < 2) return PHONE_TOAST_LIMITED;
    if (ntoast < 16) { snprintf(toasts[ntoast].text, sizeof toasts[0].text, "%s", b); toasts[ntoast++].at = t; } return 0;
}
static int test_toasts_supported(void) { return 1; }
// the game's toast queue: 0xffffffff shows every kind, 0xffffe2f8 is what it held at the TV
static uint32_t feed_kinds = 0xffffffff; static uint8_t feed_shown = 1; static bool feed_gone;
static int test_syms_ready(void) { return 1; }
static uint64_t test_sym(const char *n) { return !strcmp(n, "FEED_MGR") ? 0x1000 : !strcmp(n, "PAD0") ? 0x3000 : 0; }
static int test_game_read(uint64_t at, void *b, uint32_t n) {
    uint64_t q = 0x20000;
    if (feed_gone) return PHONE_GAME_FAULT;
    if (at == 0x1000 && n == 8) memcpy(b, &q, 8); else if (at == q + 0x14c4 && n == 4) memcpy(b, &feed_kinds, 4);
    else if (at == q + 0x1470 && n == 1) memcpy(b, &feed_shown, 1); else return PHONE_GAME_FAULT;
    return 0;
}
// FruitBasket's claims (the desktop phone has none): who else has Bluetooth, and what phone_claim answers next
static char chip_user[32]; static bool chip_ours; static int chip_errors, chip_claims;
static const char *test_holder(const char *w) { return strcmp(w, "bluetooth") ? "?" : chip_user; }
static int test_claim(const char *w) {
    chip_claims++; if (chip_errors) { chip_errors--; return -1; }
    if (strcmp(w, "bluetooth") || chip_user[0]) return 1;
    chip_ours = true; return 0;
}
static void test_release(const char *w) { if (!strcmp(w, "bluetooth")) chip_ours = false; }
// the settings, kept as the console keeps them (the desktop phone forgets them)
static struct { char key[64]; int v; } prefs_[32]; static int nprefs_;
static int test_pref_int(const char *k, int d) { for (int i = 0; i < nprefs_; i++) if (!strcmp(prefs_[i].key, k)) return prefs_[i].v; return d; }
static int test_pref_set_int(const char *k, int v) {
    int i = 0; while (i < nprefs_ && strcmp(prefs_[i].key, k)) i++;
    if (i == nprefs_) { if (nprefs_ == 32) return -1; snprintf(prefs_[nprefs_++].key, sizeof prefs_[0].key, "%s", k); }
    prefs_[i].v = v; return 0;
}
static char pref_text_[128];                                     // (the one text setting there is: My Colors)
static void test_pref_text(const char *k, char *b, size_t n, const char *d) { (void)k; snprintf(b, n, "%s", pref_text_[0] ? pref_text_ : d); }
static int test_pref_set_text(const char *k, const char *v) { (void)k; snprintf(pref_text_, sizeof pref_text_, "%s", v); return 0; }
#define phone_pref_text test_pref_text
#define phone_pref_set_text test_pref_set_text
#define phone_pref_int test_pref_int
#define phone_pref_set_int test_pref_set_int
#define phone_holder test_holder
#define phone_claim test_claim
#define phone_release test_release
#define phone_syms_ready test_syms_ready
#define phone_sym test_sym
#define phone_game_read test_game_read
#define phone_notify test_notify
#define phone_toast test_toast
#define phone_toasts_supported test_toasts_supported
#include "../app.c"
#include "phone_desktop.h"

static peak_snapshot W;                                          // the Puffco as the worker knows it
#define ED(...) do { { __VA_ARGS__; } peak_publish(g_ps, &W); } while (0)
static peak_command C;                                           // the last command taken

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static const struct desktop_screen *S;
static void run(int ms) { for (; ms > 0; ms -= 33) desktop_advance(33); }
static void press(int ev) { run(600); desktop_event(ev); }       // a press that comes alone
static void page(int n) { desktop_event(PHONE_EV_PAGE(n)); run(200); }
static int cmd(void) { memset(&C, 0, sizeof C); return peak_take(g_ps, &C) ? (int)C.kind : PEAK_CMD_NONE; }
static bool has(const char *text, const char *part) { return strstr(text, part) != NULL; }

static void online(void) {
    ED(
        peak_snapshot *s = &W;
        s->link = PEAK_LINK_ONLINE; snprintf(s->name, sizeof s->name, "Test Peak"); snprintf(s->firmware, sizeof s->firmware, "AR");
        snprintf(s->status, sizeof s->status, "Connected");
        memcpy(s->address, "\x11\x22\x33\x44\x55\x66", 6);
        s->have = PEAK_HAVE_BATTERY | PEAK_HAVE_CHARGE | PEAK_HAVE_STATE | PEAK_HAVE_HEATER | PEAK_HAVE_TARGET | PEAK_HAVE_PROFILE | PEAK_HAVE_PROFILE_TEMP | PEAK_HAVE_PROFILE_TIME | PEAK_HAVE_STEALTH | PEAK_HAVE_BRIGHTNESS
                 | PEAK_HAVE_CHAMBER | PEAK_HAVE_DABS;
        s->battery = 81; s->charge = 3; s->state = PEAK_STATE_IDLE; s->heater = 24; s->target = 252; s->profile = 1;
        s->profile_temp = 252; s->profile_time = 45; s->stealth = 0; memset(s->brightness, 204, 4); s->chamber = 3; s->dabs = 1234;
        s->dabs_base = 1234; s->dabs_base_valid = true; s->lantern = 0;
        static const char *names[] = { "Low", "A very long profile name here", "Cloud", "Peak" };
        static const uint8_t cols[][3] = { { 0, 0, 255 }, { 255, 80, 0 }, { 0, 255, 0 }, { 255, 0, 160 } };
        for (int i = 0; i < PEAK_PROFILES; i++) {
            s->profiles[i].valid = true; snprintf(s->profiles[i].name, sizeof s->profiles[i].name, "%s", names[i]);
            s->profiles[i].temp = 232 + 10 * i; s->profiles[i].time = 30 + 15 * i;
            s->profiles[i].has_boost = true; s->profiles[i].boost_temp = 10 / 1.8f; s->profiles[i].boost_time = 15;
            s->lights[i].readable = true; s->lights[i].steady = i != 3; s->lights[i].colour = to_rgb(cols[i]);
            // lights that play 32 colours: one colour all through, and for profile 4 a run of the Puffco app's
            s->lights[i].played = 32;
            s->lights[i].has_tempo = true; s->lights[i].tempo = 40;
            for (int k = 0; k < 32; k++) { s->lights[i].run[k] = to_rgb(cols[i]); if (i == 3) s->lights[i].run[k].g = (uint8_t)(7 * k); }
        }
        peak_light *ln = &s->lights[PEAK_LIGHT_LANTERN];
        ln->readable = true; ln->steady = true; ln->colour = (peak_rgb){ 255, 255, 255 }; ln->played = 15; memset(ln->run, 255, 45);
        ln->has_tempo = true; ln->tempo = 40);
}
// the device's side of a light that was written: mood m of colour (r, g, b)
static void lit(int k, int m, uint8_t r, uint8_t g, uint8_t b) {
    peak_rgb c = { r, g, b };
    ED(peak_light *lt = &W.lights[k]; peak_mood_make(m, c, lt->run, lt->played); lt->colour = c; lt->steady = m == PEAK_MOOD_OFF);
}
// does picture i change in the next `ms`?
static bool moves(int i, int ms) {
    static uint8_t was[TILE_BC7];
    if (!S->pictures[i].data || S->pictures[i].size != TILE_BC7) return false;
    memcpy(was, S->pictures[i].data, TILE_BC7); run(ms);
    return memcmp(was, S->pictures[i].data, TILE_BC7) != 0;
}

// would the host show Home's picture? It drops a frame, and says nothing, unless each of its blocks is BC7 mode 6
static int hero_bad(void) {
    const uint8_t *p = S->pictures[PIC_HERO].data; int bad = 0;
    if (!p) return -1;
    for (int i = 0; i < HERO_BC7; i += 16) bad += (p[i] & 0x7f) != 0x40;
    return bad;
}
#define HERO_OK(when) CHECK(hero_bad() == 0, "the host would drop the hero's frame %s: %d blocks", when, hero_bad())
// the ring's pixel at `turn` of the way round, as it was drawn
static const uint8_t *ring_at(float turn) {
    float a = turn * 6.2831853f; int x = (int)(128 + 100 * cosf(a)), y = (int)(128 + 100 * sinf(a));
    return g_h.rgba + (y * HERO_N + x) * 4;
}

// the backdrop behind the ring: shown, moving, and of blocks the phone can show
static void back_ok(const char *when) {
    static uint8_t a[TILE_BC7]; int bad = 0;
    const uint8_t *p = S->pictures[PIC_ART0].data;
    CHECK(S->rows[ROW_WORD].value == 3 && p && S->pictures[PIC_ART0 + 1].data, "no backdrop %s", when);
    if (!p) return;
    memcpy(a, p, sizeof a); run(400); p = S->pictures[PIC_ART0].data;
    for (int i = 0; i < TILE_BC7; i += 16) bad += (p[i] & 0x7f) != 0x40;
    CHECK(!bad && memcmp(a, p, sizeof a), "the backdrop %s: %d bad blocks, or it stands still", when, bad);
}

int main(void) {
    remove("history.txt"); remove("profiles.txt");
    desktop_caps(~0u);
    desktop_start();
    desktop_phone(1, 1, 1);
    S = desktop_screen();
    page(PG_HOME);

    // ---- the backend's status: a short one is a label, a longer one or two sentences stay as they are
    {   static const char *const t[][2] = { { "Lantern on.", "Lantern On" }, { "Heating up.", "Heating Up" }, { "Connecting...", "Connecting..." }, { "Opening the Puffco's service...", "Opening the Puffco's Service..." },
            { "Puffco out of reach or asleep.", "Puffco Out of Reach or Asleep" }, { "Connection lost. Reconnecting in 5 s...", "Connection lost. Reconnecting in 5 s..." },
            { "Scanning... Wake the Puffco with its button.", "Scanning... Wake the Puffco with its button." }, { "", "" } };
        for (size_t i = 0; i < sizeof t / sizeof *t; i++) CHECK(!strcmp(status_text(t[i][0]), t[i][1]), "status \"%s\" shown as \"%s\"", t[i][0], status_text(t[i][0]));
    }

    // ---- not connected
    run(700);
    CHECK(!strcmp(S->texts[5], "NOT CONNECTED"), "pill: \"%s\"", S->texts[5]);
    CHECK(S->ints[2] == 0 && S->ints[1] == 100, "ints %d %d", S->ints[2], S->ints[1]);
    CHECK(S->pictures[PIC_HERO].data && S->pictures[PIC_HERO].size == HERO_BC7, "no hero frame"); HERO_OK("with no Puffco");
    CHECK(S->rows[ROW_WORD].value == 2, "with no Puffco: the hero and no backdrop, not %d", (int)S->rows[ROW_WORD].value);
    CHECK(S->row_count == LIST_ROWS && !strcmp(S->rows[ROW_STATUS].title, "Starting..."), "status row: %d \"%s\"", S->row_count, S->rows[ROW_STATUS].title);
    // the card: nothing cut off, and its button scans
    CHECK(!strcmp(S->texts[8], "Not Connected~n~Find Your Puffco"), "card with no Puffco: \"%s\"", S->texts[8]);
    ED(W.link = PEAK_LINK_BUSY); run(200);
    CHECK(!strcmp(S->texts[8], "Connecting~n~Or Find Another"), "card while connecting: \"%s\"", S->texts[8]);
    ED(W.link = PEAK_LINK_IDLE); run(200);
    press(EV_PUFFCO_START); run(600);
    CHECK(cmd() == PEAK_CMD_OFFER && g_ch == CH_SCANNING, "SCAN didn't scan");
    page(PG_HOME); CHECK(cmd() == PEAK_CMD_RESUME, "left the list: no resume");

    // ---- connected, at rest
    run(3000); online(); run(300);                               // (the "Not Connected" that answered Start has gone)
    CHECK(!strcmp(S->texts[5], "READY"), "pill: \"%s\"", S->texts[5]);
    CHECK(!strcmp(S->texts[2], "Test Peak"), "name: \"%s\"", S->texts[2]);
    CHECK(!strcmp(S->texts[6], "81%") && S->ints[0] == 81 && !strcmp(S->texts[1], "On Battery"), "battery: \"%s\" %d \"%s\"", S->texts[6], S->ints[0], S->texts[1]);
    CHECK(has(S->texts[8], "A very") && has(S->texts[8], "...") && has(S->texts[8], "~n~468°F for 0:45"), "card: \"%s\"", S->texts[8]);
    CHECK(S->ints[5] == 2, "the card's dot: %d", S->ints[5]);
    HERO_OK("at rest"); back_ok("at rest");
    page(PG_STATS); CHECK(!(S->rows[ROW_WORD].value & 1), "the backdrop still shows as Stats paints its pictures"); page(PG_HOME); run(300); back_ok("back from Stats");
    {   // put away, another app may paint on the hero's texture: it is hidden until its own frame is there again
        desktop_phone(1, 1, 0); run(100); CHECK(S->rows[ROW_WORD].value == 0, "the hero shows while the app is off screen: %d", (int)S->rows[ROW_WORD].value);
        desktop_phone(1, 1, 1); CHECK(S->rows[ROW_WORD].value == 0, "the hero shows at once as the app opens");
        run(1500); HERO_OK("opened again"); back_ok("opened again");
    }
    {   // the ring is the light of the profile in use: its colour, and a mood's colours going round
        int was = W.profile; peak_light keep = W.lights[0]; uint8_t a[3]; const uint8_t *p = ring_at(0.1f);
        static uint8_t sent[HERO_BC7];
        ED(W.profile = 0); lit(0, PEAK_MOOD_OFF, 255, 0, 0); run(1200);
        CHECK(p[0] > 60 && p[0] > 3 * p[1] && p[0] > 3 * p[2], "a red light's ring: %d %d %d", p[0], p[1], p[2]); HERO_OK("with a red light");
        lit(0, PEAK_MOOD_OFF, 0, 0, 255); run(1200);
        CHECK(p[2] > 60 && p[2] > 2 * p[0], "a blue light's ring: %d %d %d", p[0], p[1], p[2]);
        lit(0, PEAK_MOOD_RAINBOW, 255, 0, 0); run(1200); memcpy(a, p, 3); memcpy(sent, S->pictures[PIC_HERO].data, sizeof sent); run(2000);
        CHECK(abs(a[0] - p[0]) + abs(a[1] - p[1]) + abs(a[2] - p[2]) > 90, "a rainbow's ring stands still: %d %d %d", p[0], p[1], p[2]);
        CHECK(memcmp(sent, S->pictures[PIC_HERO].data, sizeof sent), "a rainbow's ring: no new frame sent"); HERO_OK("with a rainbow");
        ED(W.profile = was; W.lights[0] = keep); run(300);
    }
    CHECK(!strcmp(S->texts[7], "75°F") && !strcmp(S->texts[4], "Cool"), "bowl: \"%s\" \"%s\"", S->texts[7], S->texts[4]);
    CHECK(!strcmp(S->texts[0], " ") && !strcmp(S->texts[9], " "), "over the hero at rest: \"%s\" \"%s\"", S->texts[0], S->texts[9]);
    CHECK(!strcmp(S->rows[ROW_STATUS].title, "Connected"), "status: \"%s\"", S->rows[ROW_STATUS].title);
    CHECK(!strcmp(S->rows[2].title, "Cloud") && !strcmp(S->rows[2].subtitle, "486°F for 1:00"), "row 2: \"%s\" \"%s\"", S->rows[2].title, S->rows[2].subtitle);
    CHECK(has(S->rows[1].subtitle, ", In Use"), "row 1: \"%s\"", S->rows[1].subtitle);
    for (int i = 0; i < 4; i++) CHECK(S->pictures[PIC_DOT0 + i].data != NULL, "dot %d not painted", i);

    // ---- Start: only a press that comes alone, on Home, and not one meant for SCAN as the Puffco connects
    ED(W.link = PEAK_LINK_BUSY); run(200); ED(W.link = PEAK_LINK_ONLINE); run(700); desktop_event(EV_PUFFCO_START); run(600);
    CHECK(cmd() == PEAK_CMD_NONE, "Start went out 0.7 s after the Puffco connected");
    run(1000);
    press(EV_PUFFCO_START);
    run(200); CHECK(cmd() == PEAK_CMD_NONE, "Start went out at once");
    CHECK(has(S->rows[ROW_STATUS].title, "Starting"), "status while Start waits: \"%s\"", S->rows[ROW_STATUS].title);
    run(300); CHECK(cmd() == PEAK_CMD_START, "Start didn't go out");
    press(EV_PUFFCO_START); run(100); desktop_event(EV_PUFFCO_BOOST);          // another press right after it
    CHECK(cmd() == PEAK_CMD_NONE, "Boost went out with nothing heating"); run(200);
    CHECK(!strcmp(S->rows[ROW_STATUS].title, "Not Heating") && !g_boost_at, "Boost at rest says \"%s\"", S->rows[ROW_STATUS].title);
    run(400); CHECK(cmd() == PEAK_CMD_NONE, "Start went out though Boost came with it");
    press(EV_PUFFCO_STOP); run(100); desktop_event(EV_PUFFCO_START);           // right after another press
    CHECK(cmd() == PEAK_CMD_STOP, "Stop"); run(600); CHECK(cmd() == PEAK_CMD_NONE, "Start went out 0.1 s after Stop");
    press(EV_LOOK_NOP); run(100); desktop_event(EV_PUFFCO_START); run(100); desktop_event(EV_LOOK_NOP); run(500);
    CHECK(cmd() == PEAK_CMD_START, "the hero's own no-op press stopped Start");
    page(PG_PROFILES);
    press(EV_PUFFCO_START); run(600); CHECK(cmd() == PEAK_CMD_NONE, "Start went out from the Profiles page");
    press(EV_PUFFCO_BOOST); CHECK(cmd() == PEAK_CMD_NONE, "Boost went out from the Profiles page");
    press(EV_PUFFCO_PROF2); CHECK(cmd() == PEAK_CMD_SELECT && C.profile == 2, "profile 3 not selected");
    page(PG_HOME);
    press(EV_PUFFCO_FORGET); CHECK(cmd() == PEAK_CMD_NONE && has(S->rows[ROW_STATUS].title, "again") == false, "Forget went out at the first press");
    run(100); CHECK(has(S->rows[ROW_STATUS].title, "Forget Again"), "status: \"%s\"", S->rows[ROW_STATUS].title);
    desktop_event(EV_PUFFCO_FORGET); CHECK(cmd() == PEAK_CMD_FORGET, "Forget didn't go out at the second press");
    press(EV_PUFFCO_POWEROFF); run(3500); desktop_event(EV_PUFFCO_POWEROFF); CHECK(cmd() == PEAK_CMD_NONE, "Power off went out 3.5 s later");
    run(600);

    // ---- a heat cycle: the number over the hero, the burst at the end
    ED(W.state = PEAK_STATE_PREHEAT; W.heater = 120); run(3000);
    CHECK(!strcmp(S->texts[5], "HEATING UP") && !strcmp(S->texts[9], "HEATING TO 486°F"), "\"%s\" \"%s\"", S->texts[5], S->texts[9]);
    CHECK(!strcmp(S->texts[0], "248°"), "the temperature over the hero: \"%s\"", S->texts[0]);
    CHECK(S->ints[4] > 30 && S->ints[4] < 55 && !strcmp(S->texts[4], "Heating to 486°F"), "bowl: %d \"%s\"", S->ints[4], S->texts[4]); HERO_OK("while it heats"); back_ok("while it heats");
    press(EV_PUFFCO_BOOST); CHECK(cmd() == PEAK_CMD_NONE, "Boost went out before it was at temperature"); run(200);
    CHECK(!strcmp(S->rows[ROW_STATUS].title, "Not at Temperature Yet"), "Boost while it heats says \"%s\"", S->rows[ROW_STATUS].title);
    npop = ntoast = 0;
    ED(W.state = PEAK_STATE_ACTIVE; W.heater = 252; W.cycle_start = phone_now(); W.cycle_length = 45); run(1000);
    CHECK(npop == 0 && ntoast == 1 && !strcmp(toasts[0].text, "Ready to Dab at 486°F"), "ready: %d popups, %d toasts, \"%s\"", npop, ntoast, toasts[0].text);
    CHECK(!strcmp(S->rows[ROW_WORD].title, "Cheers!") && !strcmp(S->texts[0], " "), "up to temperature: \"%s\" \"%s\"", S->rows[ROW_WORD].title, S->texts[0]);
    CHECK(g_cheers_at > 0 && !g_alert[A_READY].until, "no Ready to Dab");
    back_ok("at temperature"); run(3600); CHECK(!strcmp(S->rows[ROW_WORD].title, " "), "the word stayed: \"%s\"", S->rows[ROW_WORD].title);
    CHECK(!strcmp(S->texts[0], "0:40") && !strcmp(S->texts[9], "READY AT 486°F"), "active: \"%s\" \"%s\"", S->texts[0], S->texts[9]);
    CHECK(npop == 0 && ntoast == 2 && !strcmp(toasts[1].text, "Cheers!"), "cheers: %d popups, %d toasts", npop, ntoast);
    CHECK(toasts[1].at - toasts[0].at >= 3 && toasts[1].at - toasts[0].at < 3.6, "Cheers! came %.1f s after Ready to Dab", toasts[1].at - toasts[0].at);
    CHECK(g_h.mode == HERO_ACTIVE, "hero mode %d", g_h.mode); HERO_OK("at temperature");
    {   // a toast, and only a toast, while the game shows them; the popup alone where FruitBasket shows none
        run(3500); npop = ntoast = 0; alert(A_SHORTCUT, "Heating Up", phone_now()); run(300);
        CHECK(ntoast == 1 && npop == 0 && !strcmp(toasts[0].text, "Heating Up") && !g_alert[A_SHORTCUT].until, "a shortcut: %d toasts, %d popups", ntoast, npop);
        run(3500); npop = ntoast = 0; toast_rc = PHONE_TOAST_OFF; alert(A_SHORTCUT, "Heating Up", phone_now()); run(300); toast_rc = 0;
        CHECK(npop == 1 && ntoast == 0 && !g_alert[A_SHORTCUT].until, "with toasts off: %d popups, %d toasts", npop, ntoast);
        run(3500); npop = ntoast = 0; toast_rc = PHONE_TOAST_BUSY; alert(A_BATTERY, "Battery at 9%", phone_now()); run(300);   // busy: it waits, as a toast
        CHECK(npop == 0 && g_alert[A_BATTERY].until, "with toasts busy: %d popups", npop); toast_rc = 0; run(800);
        CHECK(npop == 0 && ntoast == 1 && !g_alert[A_BATTERY].until, "then: %d popups, %d toasts", npop, ntoast);
        // while the game holds its toasts back: the popup alone, both of a cycle's, and nothing left over for later
        run(3500); npop = ntoast = 0; feed_kinds = 0xffffe2f8; feed_shown = 0;
        alert(A_READY, "Ready to Dab", phone_now()); alert_in(A_CHEERS, "Cheers!", phone_now(), CHEERS_AFTER_S); run(4200);
        CHECK(npop == 2 && ntoast == 0 && !strcmp(pops[0].text, "FruitDabs: Ready to Dab") && !strcmp(pops[1].text, "FruitDabs: Cheers!") && !g_alert[A_CHEERS].until,
              "held back: %d popups, %d toasts", npop, ntoast);
        feed_kinds = 0xffffffff; feed_shown = 1; run(2500); CHECK(ntoast == 0, "a held toast came later: %d", ntoast);
        // one sign without the other, or a queue that can't be read, isn't holding back
        feed_kinds = 0xffffe2f8; CHECK(!toasts_held(), "held by one sign alone"); feed_kinds = 0xffffffff;
        feed_gone = true; CHECK(!toasts_held(), "held by an unreadable queue"); feed_gone = false;
        run(1500); npop = ntoast = 0; alert(A_SHORTCUT, "Heating Up", phone_now()); run(300); CHECK(npop == 0 && ntoast == 1, "afterwards: %d popups, %d toasts", npop, ntoast);
    }
    ED(W.state = PEAK_STATE_FADE; W.cycle_start = 0); run(500);
    CHECK(g_h.mode == HERO_DONE && !strcmp(S->rows[ROW_WORD].title, "Enjoy!") && !strcmp(S->texts[0], " "), "after the cycle: mode %d \"%s\" \"%s\"", g_h.mode, S->rows[ROW_WORD].title, S->texts[0]); HERO_OK("after the cycle");
    ED(W.state = PEAK_STATE_IDLE); run(5000);
    CHECK(g_h.mode == HERO_IDLE && !strcmp(S->texts[0], " "), "back at rest: mode %d \"%s\"", g_h.mode, S->texts[0]);
    ED(W.state = PEAK_STATE_ACTIVE); run(300); press(EV_PUFFCO_BOOST); CHECK(cmd() == PEAK_CMD_BOOST && g_boost_at > 0, "Boost at temperature");
    // more heat and time in the middle of a dab: only then, and Home says when they work
    CHECK(S->rows[ROW_LIVE].value == 1 && !strcmp(S->rows[ROW_LIVE].title, "+10°F"), "more: %d \"%s\"", S->rows[ROW_LIVE].value, S->rows[ROW_LIVE].title);
    press(EV_PUFFCO_ADDHEAT); CHECK(cmd() == PEAK_CMD_ADD_HEAT && near_(C.temp, 10 / 1.8f, 0.01f), "more heat: %.2f", C.temp);
    press(EV_PUFFCO_ADDTIME); CHECK(cmd() == PEAK_CMD_ADD_TIME && C.time == 10, "more time: %.1f", C.time);
    ED(W.cycle_start = phone_now() - 20; W.cycle_length = 60; W.cycle_told = true); run(3000); CHECK(!strcmp(S->texts[0], "0:37") || !strcmp(S->texts[0], "0:36"), "the countdown: \"%s\"", S->texts[0]);
    ED(W.state = PEAK_STATE_PREHEAT); run(200); CHECK(S->rows[ROW_LIVE].value == 0, "gray before it is hot");
    press(EV_PUFFCO_ADDHEAT); press(EV_PUFFCO_ADDTIME); CHECK(cmd() == PEAK_CMD_NONE && has(S->rows[ROW_STATUS].title, "Not at Temperature"), "sent before it was hot: \"%s\"", S->rows[ROW_STATUS].title);
    ED(W.state = PEAK_STATE_ACTIVE); run(5000);
    press(EV_PUFFCO_STOP); CHECK(cmd() == PEAK_CMD_STOP, "Stop");
    ED(W.state = PEAK_STATE_IDLE); run(300);
    CHECK(g_h.mode == HERO_IDLE, "a stopped cycle got the burst (mode %d)", g_h.mode);
    {   // the line under the battery
#define LINE(want, ...) do { ED(__VA_ARGS__); run(200); CHECK(!strcmp(S->texts[1], want), "the battery's line: \"%s\", not \"%s\"", S->texts[1], want); } while (0)
        unsigned have = W.have;
        LINE("On Battery", W.charge = 3);
        LINE("17 Dabs Left", W.have |= PEAK_HAVE_DABS_LEFT; W.dabs_left = 17.4f); LINE("1 Dab Left", W.dabs_left = 0.8f); LINE("0 Dabs Left", W.dabs_left = 0.2f);
        LINE("Charging", W.charge = 0); LINE("Full in 45 Min", W.have |= PEAK_HAVE_TO_FULL; W.to_full = 2700); LINE("Full in 1 h 5 min", W.to_full = 3900);
        LINE("Full in 2 Hours", W.to_full = 7190); LINE("Charging", W.to_full = 0); LINE("Full", W.charge = 2);
        LINE("At Its Limit", W.have |= PEAK_HAVE_CHARGE_LIMIT; W.charge_limit = 80); LINE("On Battery", W.charge = 3; W.have = have);
    }
    {   // no frames while another page is up
        page(PG_STATS);
        const void *was = S->pictures[PIC_HERO].data; uint8_t first[64]; memcpy(first, g_h.bc7, sizeof first);
        ED(W.state = PEAK_STATE_PREHEAT); run(1000);
        CHECK(was == S->pictures[PIC_HERO].data && !memcmp(first, g_h.bc7, sizeof first), "the hero was drawn with Stats on screen");
        ED(W.state = PEAK_STATE_IDLE); run(300);
    }

    // ---- Stats: the count, a day's dabs, the chart
    CHECK(!strcmp(S->texts[0], "1,234") && !strcmp(S->texts[6], "0") && !strcmp(S->texts[4], "0"), "stats: \"%s\" \"%s\" \"%s\"", S->texts[0], S->texts[6], S->texts[4]);
    CHECK(!strcmp(S->texts[8], "AR~n~3D") && !strcmp(S->texts[5], "°F") && !strcmp(S->texts[2], "Off"), "\"%s\" \"%s\" \"%s\"", S->texts[8], S->texts[5], S->texts[2]);
    // the shortcuts: on, the row shows the buttons' shapes (INT(0) 1) and no text
    CHECK(S->ints[0] == 0, "shapes while off: %d", S->ints[0]);
    press(EV_PUFFCO_SHORTCUT); run(100);
    CHECK(S->ints[0] == 1 && !strcmp(S->texts[2], " "), "shortcuts on: %d \"%s\"", S->ints[0], S->texts[2]);
    press(EV_PUFFCO_SHORTCUT); run(100); CHECK(!strcmp(S->texts[2], "Off") && S->ints[0] == 0, "and off: \"%s\" %d", S->texts[2], S->ints[0]);
    ED(W.dabs = 1236); run(1500);
    CHECK(!strcmp(S->texts[0], "1,236") && !strcmp(S->texts[6], "2") && !strcmp(S->texts[4], "2") && !strcmp(S->texts[7], "1 Day"),
          "after two dabs: \"%s\" \"%s\" \"%s\" \"%s\"", S->texts[0], S->texts[6], S->texts[4], S->texts[7]);
    CHECK(S->pictures[PIC_ART0].data && S->pictures[PIC_ART1].data && g_chart.still, "the chart wasn't painted");
    CHECK(S->pictures[PIC_ART0 + 2].data && S->pictures[PIC_ART0 + 2].size == TILE_BC7 && g_chart.shapes, "the shortcuts' shapes weren't painted");
    {   // what the app missed is shared out over the days since
        g_hist.last_day -= 4; ED(W.dabs = 1246); run(300);
        int td = today();
        CHECK(hist_on(td) == 5 && hist_on(td - 1) == 3 && hist_on(td - 2) == 2 && hist_on(td - 3) == 2 && hist_on(td - 4) == 0,
              "shared out: %d %d %d %d %d", hist_on(td), hist_on(td - 1), hist_on(td - 2), hist_on(td - 3), hist_on(td - 4));
        CHECK(!strcmp(S->texts[7], "4 Days") && !strcmp(S->texts[1], "4 Days"), "streaks: \"%s\" \"%s\"", S->texts[7], S->texts[1]);
        g_hist.count = 0; g_hist.have_last = false; hist_load();
        CHECK(g_hist.count == 4 && g_hist.last == 1246 && hist_on(td) == 5, "history read back: %d days, last %u", g_hist.count, g_hist.last);
    }
    press(EV_PUFFCO_UNITS); run(100); CHECK(!strcmp(S->texts[5], "°C"), "units: \"%s\"", S->texts[5]);
    press(EV_PUFFCO_UNITS); run(100);

    // ---- Profiles: the editor, and the palette for its colour
    page(PG_PROFILES);
    press(EV_PUFFCO_EDIT); run(100);
    CHECK(S->page == PG_EDIT && g_ed.open && g_ed.i == 1, "the editor: page %d, profile %d", S->page, g_ed.i);
    CHECK(has(S->texts[0], "2: A very") && !strcmp(S->texts[1], "468°F") && !strcmp(S->texts[4], "0:45") && !strcmp(S->texts[6], "Orange"),
          "editor: \"%s\" \"%s\" \"%s\" \"%s\"", S->texts[0], S->texts[1], S->texts[4], S->texts[6]);
    CHECK(!strcmp(S->texts[5], "Profile 2 of 8, In Use~n~No Changes") && S->ints[5] == 2, "editor head: \"%s\" %d", S->texts[5], S->ints[5]);
    // its light's mood: stepped through, nothing written until Save; the dot plays the one chosen
    CHECK(!strcmp(S->texts[7], "Off") && !moves(PIC_DOT0 + 1, 600), "mood at first: \"%s\"", S->texts[7]);
    press(EV_PUFFCO_EMOOD); run(100);
    CHECK(!strcmp(S->texts[7], "Breathe") && !strcmp(S->texts[6], "Orange") && has(S->texts[5], "Not Saved Yet"), "mood: \"%s\" \"%s\" \"%s\"", S->texts[7], S->texts[6], S->texts[5]);
    CHECK(moves(PIC_DOT0 + 1, 600) && !moves(PIC_DOT0, 600), "the dot of the profile with a mood plays it, the others stand");
    press(EV_PUFFCO_EMOOD | PHONE_EV_LEFT); run(100);
    CHECK(!strcmp(S->texts[7], "Off") && has(S->texts[5], "No Changes"), "mood back: \"%s\" \"%s\"", S->texts[7], S->texts[5]);
    press(EV_PUFFCO_EMOOD | PHONE_EV_LEFT); run(100);
    CHECK(!strcmp(S->texts[7], "Candy") && !strcmp(S->texts[6], "Mood Light") && has(S->texts[5], "Not Saved Yet"), "the last mood: \"%s\" \"%s\"", S->texts[7], S->texts[6]);
    press(EV_PUFFCO_EMOOD); run(100); CHECK(!strcmp(S->texts[7], "Off") && cmd() == PEAK_CMD_NONE, "round to Off: \"%s\"", S->texts[7]);
    press(EV_PUFFCO_ETEMP); run(100); CHECK(!strcmp(S->texts[1], "475°F"), "temperature up: \"%s\"", S->texts[1]);
    press(EV_PUFFCO_ETIME | PHONE_EV_LEFT); run(100); CHECK(!strcmp(S->texts[4], "0:40"), "time down: \"%s\"", S->texts[4]);
    press(EV_PUFFCO_ECOLOR); run(400);
    CHECK(S->page == PG_COLOR && g_col.open, "the palette: page %d", S->page);
    CHECK(has(S->texts[1], "'s Light") && !strcmp(S->texts[0], "Orange"), "palette: \"%s\" \"%s\"", S->texts[1], S->texts[0]);
    for (int q = 0; q < 4; q++) CHECK(S->pictures[PIC_ART0 + q].data != NULL, "palette quarter %d not painted", q);
    {   // the frame: Left / Right along a row (round its ends), Up / Down by the selector itself (focus events, no press)
        const int pf[] = { EV_PUFFCO_PF0, EV_PUFFCO_PF1, EV_PUFFCO_PF2, EV_PUFFCO_PF3, EV_PUFFCO_PF4, EV_PUFFCO_PF5 };
        press(EV_PUFFCO_PP0); run(100); CHECK(!strcmp(S->texts[0], "Yellow") && !strcmp(S->texts[6], "47°"), "right: \"%s\" \"%s\"", S->texts[0], S->texts[6]);
        desktop_event(EV_PUFFCO_PF1); run(100); CHECK(!strcmp(S->texts[0], "Light Yellow"), "down: \"%s\"", S->texts[0]);
        desktop_event(EV_PUFFCO_PF3); run(100); CHECK(!strcmp(S->texts[0], "Dim Yellow") && !strcmp(S->texts[5], "65%"), "a dim row: \"%s\" \"%s\"", S->texts[0], S->texts[5]);
        for (int i = 0; i < 3; i++) press(EV_PUFFCO_PP3 | PHONE_EV_LEFT);
        run(100); CHECK(!strcmp(S->texts[0], "Dim Pink") && g_col.col == PAL_COLS - 1, "left round the end: \"%s\"", S->texts[0]);
        press(EV_PUFFCO_PP3); run(100); CHECK(!strcmp(S->texts[0], "Dim Red"), "and right again: \"%s\"", S->texts[0]);
        run(1000);
        CHECK(g_col.col_shown == g_col.col && g_col.row_shown == g_col.row, "the frame didn't arrive: %.2f %.2f", g_col.col_shown, g_col.row_shown);
        // every colour comes through whole, whether it is taken from the palette or brought along to the rows below it
        for (int r = 0; r < PAL_ROWS; r++) {
            desktop_event(pf[r]);
            for (int c = 0; c < PAL_COLS; c++) {
                uint8_t want[3], got[3]; char nm[32]; int fr = -1, fc = -1; pal_rgb(r, c, want); pal_name(r, c, nm, sizeof nm);
                g_col.on = g_col.moved = true; g_col.row = r; g_col.col = c; pal_leave(); col_rgb(got);
                CHECK(!g_col.on && !memcmp(want, got, 3), "%s: %d %d %d became %d %d %d", nm, want[0], want[1], want[2], got[0], got[1], got[2]);
                CHECK(pal_find(want, &fr, &fc) && fr == r && fc == c, "%s is in the palette twice (%d %d)", nm, fr, fc);
                CHECK(text_em(nm) <= EM(400, T17), "%s is too long for its row", nm);
                if (!r && peak_colour_find(to_rgb(want)) >= 0) CHECK(!strcmp(nm, peak_colour_name(peak_colour_find(to_rgb(want)))), "%s has another name as a preset", nm);
            }
        }
        for (int i = 0; i < PEAK_COLOURS - 1; i++) { uint8_t c[3]; int r, k;   // (not White)
            from_rgb(peak_colour_value(i), c); CHECK(pal_find(c, &r, &k) && r == 0, "%s is not in the top row", peak_colour_name(i)); }
    }
    {   // My Colors: a free place takes the colour there is, Cross on it again picks it, the row at the bottom adds and removes
        press(EV_PUFFCO_PP0); desktop_event(EV_PUFFCO_PF6); run(100);
        g_col.col = 0; g_dirty = true; run(100); char was[40]; snprintf(was, sizeof was, "%s", S->texts[0]);
        CHECK(!g_my.n && !strncmp(was, "Add ", 4) && !strcmp(S->rows[ROW_MINE].title, "Add"), "a free place: \"%s\"", was);
        press(EV_PUFFCO_PC6); run(100); CHECK(g_my.n == 1 && S->page == PG_COLOR && !strcmp(S->texts[0], was + 4) && !strcmp(S->rows[ROW_MINE].title, "Remove"), "added: %d \"%s\"", g_my.n, S->texts[0]);
        press(EV_PUFFCO_PP6); press(EV_PUFFCO_PC6); run(100); CHECK(g_my.n == 1 && g_col.col == 0, "the same twice: %d", g_my.n);
        desktop_event(EV_PUFFCO_PFOFF); press(EV_PUFFCO_CMINE); run(100); CHECK(!g_my.n && !strcmp(S->rows[ROW_MINE].title, "Add"), "taken out: %d", g_my.n);
        for (int i = 0; i < 13; i++) { press(EV_PUFFCO_HUE); press(EV_PUFFCO_CMINE); }
        uint8_t last[3]; col_rgb(last);
        CHECK(g_my.n == PAL_COLS && my_find(last) == PAL_COLS - 1, "the oldest make room: %d", g_my.n);
        uint8_t all[sizeof g_my.c]; memcpy(all, g_my.c, sizeof all); memset(&g_my, 0, sizeof g_my); my_load();
        CHECK(g_my.n == PAL_COLS && !memcmp(all, g_my.c, sizeof all), "read back from the settings: %d", g_my.n);
        for (unsigned i = 0; i < 40000; i++) { uint8_t c[3] = { (uint8_t)(i * 7), (uint8_t)(i * 31 >> 3), (uint8_t)(i * 13 >> 5) }, o[3]; if (c[0] < 30 && c[1] < 30 && c[2] < 30) continue;
            col_set(c); hsv_rgb(g_col.h, g_col.s, g_col.v, o); if (memcmp(c, o, 3)) { CHECK(0, "#%02X%02X%02X became #%02X%02X%02X", c[0], c[1], c[2], o[0], o[1], o[2]); break; } }
        // picked from there, like any other
        press(EV_PUFFCO_CCANCEL); run(200); press(EV_PUFFCO_ECOLOR); run(600); desktop_event(EV_PUFFCO_PF6); g_col.col = 3; press(EV_PUFFCO_PC6); run(200);
        CHECK(S->page == PG_EDIT && g_ed.color && !memcmp(g_ed.rgb, g_my.c[3], 3), "picked: page %d", S->page);
        g_ed.color = false; phone_pref_set_text("my_colors", "FF0000zz"); my_load(); CHECK(g_my.n == 1, "a bad setting: %d", g_my.n);
        phone_pref_set_text("my_colors", ""); my_load(); press(EV_PUFFCO_ECOLOR); run(400);
    }
    desktop_event(PHONE_EV_PAGE(PG_PROFILES)); run(200);                       // Circle: up to the tab, and back into the editor
    CHECK(S->page == PG_EDIT && g_ed.open && !g_ed.color, "Circle on the palette: page %d, editor %d", S->page, g_ed.open);
    // straight down past the palette: the colour there was, turned by hand; coming from a colour picked with Left / Right: that one
    press(EV_PUFFCO_ECOLOR); run(100); desktop_event(EV_PUFFCO_PF1); desktop_event(EV_PUFFCO_PF5); run(100);
    CHECK(!strcmp(S->texts[0], "Faint Orange"), "over the last row: \"%s\"", S->texts[0]);
    desktop_event(EV_PUFFCO_PFOFF); run(100); CHECK(!strcmp(S->texts[0], "Orange") && !g_col.on, "past the palette: \"%s\"", S->texts[0]);
    press(EV_PUFFCO_HUE); run(100); CHECK(S->texts[0][0] == '#' && !strcmp(S->texts[6], "25°"), "hue: \"%s\" \"%s\"", S->texts[0], S->texts[6]);
    press(EV_PUFFCO_SAT | PHONE_EV_LEFT); run(100); CHECK(!strcmp(S->texts[7], "95%"), "saturation: \"%s\"", S->texts[7]);
    desktop_event(EV_PUFFCO_PF5); run(100); desktop_event(EV_PUFFCO_PFOFF); run(100);
    CHECK(!strcmp(S->texts[7], "95%") && !strcmp(S->texts[6], "25°"), "a look at the palette kept it: \"%s\" \"%s\"", S->texts[6], S->texts[7]);
    desktop_event(EV_PUFFCO_PF5); press(EV_PUFFCO_PP5); desktop_event(EV_PUFFCO_PFOFF); run(100);
    CHECK(!strcmp(S->texts[0], "Faint Yellow"), "a colour brought along: \"%s\"", S->texts[0]);
    press(EV_PUFFCO_VAL); press(EV_PUFFCO_CSAVE); run(200);
    CHECK(S->page == PG_EDIT && g_ed.color && !strcmp(S->texts[6], "#403200"), "turned by hand and saved: \"%s\"", S->texts[6]);
    // the Cross that opened the page, once more in the same moment, picks nothing
    press(EV_PUFFCO_ECOLOR); desktop_event(EV_PUFFCO_PC0); run(100); CHECK(S->page == PG_COLOR && g_col.open, "a double press picked a colour");
    CHECK(S->page == PG_COLOR && !strcmp(S->texts[0], "Yellow"), "the nearest column: \"%s\"", S->texts[0]);
    press(EV_PUFFCO_PC2); run(200);
    CHECK(S->page == PG_EDIT && !strcmp(S->texts[6], "Soft Yellow"), "Cross takes it, in the row that has it: page %d \"%s\"", S->page, S->texts[6]);
    CHECK(cmd() == PEAK_CMD_NONE, "a colour for a profile was sent before Save");
    CHECK(!strcmp(S->texts[1], "475°F"), "the editor lost its changes: \"%s\"", S->texts[1]);
    press(EV_PUFFCO_ECOLOR); run(300); press(EV_PUFFCO_PC0); run(200);
    CHECK(S->page == PG_EDIT && g_ed.color && !strcmp(S->texts[6], "Yellow"), "colour chosen: page %d \"%s\"", S->page, S->texts[6]);
    CHECK(has(S->texts[5], "Not Saved Yet"), "editor head: \"%s\"", S->texts[5]);
    press(EV_PUFFCO_EMOOD); press(EV_PUFFCO_EMOOD); run(100);
    CHECK(!strcmp(S->texts[7], "Shift") && !strcmp(S->texts[6], "Yellow"), "a mood of the colour chosen: \"%s\" \"%s\"", S->texts[7], S->texts[6]);
    press(EV_PUFFCO_ESAVE);
    CHECK(cmd() == PEAK_CMD_SAVE && C.profile == 1 && C.parts == (PEAK_SAVE_TEMP | PEAK_SAVE_TIME | PEAK_SAVE_LIGHT) && C.colour.r == 255 && C.colour.g == 200 && C.colour.b == 0
          && C.mood == PEAK_MOOD_SHIFT, "save: profile %d, parts %u, #%02X%02X%02X, mood %d", C.profile, C.parts, C.colour.r, C.colour.g, C.colour.b, C.mood);
    run(100); CHECK(has(S->texts[5], "Saving"), "editor head: \"%s\"", S->texts[5]);
    lit(1, PEAK_MOOD_SHIFT, 255, 200, 0);
    ED(W.profiles[1].temp = C.temp; W.profiles[1].time = C.time; W.save_ok = true; W.save++);
    run(200); CHECK(has(S->texts[5], "Saved to the Puffco"), "editor head: \"%s\"", S->texts[5]);
    CHECK(!strcmp(S->texts[7], "Shift") && !strcmp(S->texts[6], "Yellow") && g_ed.mood < 0 && !g_ed.color, "the light read back: \"%s\" \"%s\"", S->texts[7], S->texts[6]);
    CHECK(moves(PIC_DOT0 + 1, 600), "the saved mood's dot stands still");
    // a colour chosen: a mood made from the colour keeps going in the new one, a mood with colours of its own gives way
    press(EV_PUFFCO_ECOLOR); run(300); press(EV_PUFFCO_PP0); press(EV_PUFFCO_PP0); press(EV_PUFFCO_PC0); run(200);
    CHECK(!strcmp(S->texts[7], "Shift") && !strcmp(S->texts[6], "Green") && has(S->texts[5], "Not Saved Yet"), "Shift in another colour: \"%s\" \"%s\"", S->texts[7], S->texts[6]);
    press(EV_PUFFCO_EMOOD); press(EV_PUFFCO_EMOOD); run(100);
    CHECK(!strcmp(S->texts[7], "Rainbow") && !strcmp(S->texts[6], "Mood Light"), "Rainbow: \"%s\" \"%s\"", S->texts[7], S->texts[6]);
    press(EV_PUFFCO_ECOLOR); run(300); press(EV_PUFFCO_PP0); press(EV_PUFFCO_PC0); run(200);
    CHECK(!strcmp(S->texts[7], "Off") && !strcmp(S->texts[6], "Teal"), "a colour over Rainbow: \"%s\" \"%s\"", S->texts[7], S->texts[6]);
    press(EV_PUFFCO_ESAVE);
    CHECK(cmd() == PEAK_CMD_SAVE && C.parts == PEAK_SAVE_LIGHT && C.mood == PEAK_MOOD_OFF && C.colour.g == 255 && C.colour.b == 140, "save the colour: parts %u, mood %d", C.parts, C.mood);
    lit(1, PEAK_MOOD_OFF, 0, 255, 140);
    ED(W.save_ok = true; W.save++);
    run(200); CHECK(has(S->texts[5], "Saved to the Puffco") && !moves(PIC_DOT0 + 1, 600), "editor head: \"%s\"", S->texts[5]);
    // a run the Puffco app made: "Custom", among the moods while the light has it, and left alone unless another is chosen
    press(EV_PUFFCO_EPROF); press(EV_PUFFCO_EPROF); run(100);
    CHECK(has(S->texts[0], "4: Peak") && !strcmp(S->texts[7], "Custom") && !strcmp(S->texts[6], "Mood Light") && has(S->texts[5], "No Changes"),
          "profile 4: \"%s\" \"%s\" \"%s\"", S->texts[0], S->texts[7], S->texts[6]);
    CHECK(moves(PIC_DOT0 + 3, 600), "its dot stands still");
    press(EV_PUFFCO_EMOOD | PHONE_EV_LEFT); run(100); CHECK(!strcmp(S->texts[7], "Candy") && has(S->texts[5], "Not Saved Yet"), "from Custom, left: \"%s\"", S->texts[7]);
    press(EV_PUFFCO_EMOOD); run(100); CHECK(!strcmp(S->texts[7], "Custom") && has(S->texts[5], "No Changes"), "and back: \"%s\" \"%s\"", S->texts[7], S->texts[5]);
    press(EV_PUFFCO_ESAVE); CHECK(cmd() == PEAK_CMD_NONE, "nothing to save");
    // a light that holds one colour only (a lamp program with no run)
    ED(W.lights[2].played = 0); press(EV_PUFFCO_EPROF | PHONE_EV_LEFT); run(100);
    press(EV_PUFFCO_EMOOD); run(100);
    CHECK(!strcmp(S->texts[7], "Off") && has(S->texts[5], "Keeps to One Color"), "no run: \"%s\" \"%s\"", S->texts[7], S->texts[5]);
    ED(W.lights[2].played = 32); press(EV_PUFFCO_EPROF | PHONE_EV_LEFT); run(100);
    CHECK(has(S->texts[0], "2: "), "back on profile 2: \"%s\"", S->texts[0]);
    // the tempo: the Puffco's number, in steps of 4, saved with the rest
    CHECK(tempo_step(26, false) == 32 && tempo_step(26, true) == 24 && tempo_step(8, true) == 8 && tempo_step(96, false) == 96, "tempo steps");
    CHECK(!strcmp(S->texts[8], "40") && has(S->texts[5], "No Changes"), "tempo: \"%s\" \"%s\"", S->texts[8], S->texts[5]);
    press(EV_PUFFCO_ETEMPO); run(100); CHECK(!strcmp(S->texts[8], "44") && has(S->texts[5], "Not Saved Yet"), "a step: \"%s\" \"%s\"", S->texts[8], S->texts[5]);
    press(EV_PUFFCO_ETEMPO | PHONE_EV_LEFT); run(100); CHECK(!strcmp(S->texts[8], "40") && has(S->texts[5], "No Changes"), "and back: \"%s\" \"%s\"", S->texts[8], S->texts[5]);
    press(EV_PUFFCO_ETEMPO | PHONE_EV_LEFT); press(EV_PUFFCO_ESAVE);
    CHECK(cmd() == PEAK_CMD_SAVE && C.parts == PEAK_SAVE_TEMPO && C.tempo == 36 && C.profile == 1, "saved: parts %u, tempo %d, profile %d", C.parts, C.tempo, C.profile);
    ED(W.lights[1].tempo = 36; W.save_ok = true; W.save++); run(300);
    CHECK(!strcmp(S->texts[8], "36") && has(S->texts[5], "Saved"), "after the save: \"%s\" \"%s\"", S->texts[8], S->texts[5]);
    ED(W.lights[1].has_tempo = false); press(EV_PUFFCO_ETEMPO); run(100);
    CHECK(!strcmp(S->texts[8], "--") && has(S->texts[5], "No Tempo") && !ed_what(&W), "a light with none: \"%s\" \"%s\"", S->texts[8], S->texts[5]);
    ED(W.lights[1].has_tempo = true); press(EV_PUFFCO_EPROF); press(EV_PUFFCO_EPROF | PHONE_EV_LEFT); run(100);
    press(EV_PUFFCO_ENAME);
    CHECK(desktop_keyboard() != NULL, "the keyboard didn't open");
    desktop_keyboard_finish(PHONE_TEXT_OK, " Terp~s "); run(100);
    CHECK(!strcmp(S->texts[0], "2: Terp s"), "renamed: \"%s\"", S->texts[0]);
    page(PG_PROFILES); CHECK(!g_ed.open, "the editor stayed open");

    // ---- the PS5's four: empty at first, a copy of the profile in use fills one, and from then on Cross swaps
    remove("profiles.txt"); more_load();
    page(PG_LIGHTS); page(PG_PROFILES); run(400);
    CHECK(!strcmp(S->rows[4].title, "Empty") && has(S->rows[4].subtitle, "Keep a Copy") && S->rows[4].value == 0 && S->rows[7].title[0], "empty: \"%s\" \"%s\"", S->rows[4].title, S->rows[4].subtitle);
    peak_profile was1 = W.profiles[1]; peak_light wasl = W.lights[1];
    press(EV_PUFFCO_PROF4); run(300);
    CHECK(cmd() == PEAK_CMD_NONE && g_more[0].used && !strcmp(g_more[0].p.name, was1.name) && S->rows[4].value == 1 && has(S->rows[4].subtitle, "Copied"), "a copy: \"%s\"", S->rows[4].subtitle);
    CHECK(!strcmp(S->rows[4].title, S->rows[1].title) && S->pictures[PIC_ART0].size == TILE_BC7, "its row: \"%s\"", S->rows[4].title);
    // the editor goes on to them, and saves them here
    press(EV_PUFFCO_EDIT); run(300); for (int i = 0; i < 4; i++) press(EV_PUFFCO_EPROF);
    run(100);
    CHECK(g_ed.i == 5 && !strcmp(S->texts[0], "6: Profile 6") && has(S->texts[5], "Profile 6 of 8, on the PS5~n~Empty") && !strcmp(S->texts[1], "500°F") && S->ints[5] == 6, "an empty one: \"%s\" \"%s\"", S->texts[0], S->texts[5]);
    ED(W.link = PEAK_LINK_IDLE); run(100);                        // (no Puffco needed for it)
    press(EV_PUFFCO_ETEMP); press(EV_PUFFCO_EMOOD); press(EV_PUFFCO_EMOOD | PHONE_EV_LEFT); press(EV_PUFFCO_EMOOD | PHONE_EV_LEFT); press(EV_PUFFCO_ETEMPO); run(100);
    CHECK(!strcmp(S->texts[1], "505°F") && !strcmp(S->texts[7], "Candy") && !strcmp(S->texts[8], "44") && has(S->texts[5], "Not Saved Yet"), "changed: \"%s\" \"%s\" \"%s\"", S->texts[1], S->texts[7], S->texts[8]);
    press(EV_PUFFCO_ESAVE); run(100);
    CHECK(cmd() == PEAK_CMD_NONE && has(S->texts[5], "Saved on the PS5") && g_more[1].used && peak_light_mood(&g_more[1].l) == PEAK_MOOD_CANDY && g_more[1].l.tempo == 44, "kept: \"%s\"", S->texts[5]);
    CHECK(moves(PIC_ART0 + 1, 600), "its dot stands still");
    press(EV_PUFFCO_ECOLOR); run(300); CHECK(S->page == PG_COLOR && !strcmp(S->texts[1], "Profile 6's Light"), "its palette: \"%s\"", S->texts[1]);
    press(EV_PUFFCO_PP0); press(EV_PUFFCO_PC0); run(100); CHECK(S->ints[5] == 0, "its dot shows the palette");
    run(400); CHECK(S->page == PG_EDIT && S->ints[5] == 6 && !strcmp(S->texts[7], "Off") && S->row_focus == BACK_ECOLOR, "back from it: %d, focus %d", S->ints[5], S->row_focus);
    press(EV_PUFFCO_ESAVE); run(100); CHECK(g_more[1].l.steady && has(S->texts[5], "Saved on the PS5"), "one color: \"%s\"", S->texts[5]);
    press(EV_PUFFCO_EMOOD); press(EV_PUFFCO_ESAVE); run(100); CHECK(peak_light_mood(&g_more[1].l) == PEAK_MOOD_BREATHE, "a mood again");
    ED(W.link = PEAK_LINK_ONLINE);
    page(PG_PROFILES); run(400); CHECK(S->row_focus == BACK_EDIT, "back from the editor: focus %d", S->row_focus);
    // a swap: both are in the file before anything is sent
    #define FILE_SWAPS() ({ char t_[2000] = ""; FILE *f_ = fopen("profiles.txt", "r"); if (f_) { size_t n_ = fread(t_, 1, sizeof t_ - 1, f_); t_[n_] = 0; fclose(f_); } strstr(t_, "swap 1 1 112233445566") != NULL; })
    #define TAKES() ED(peak_profile *p = &W.profiles[C.profile]; peak_light *l = &W.lights[C.profile]; snprintf(p->name, sizeof p->name, "%s", C.name); p->temp = C.temp; p->time = C.time; \
        if (C.parts & PEAK_SAVE_BOOST) { p->boost_temp = C.boost_temp; p->boost_time = C.boost_time; } if (C.parts & PEAK_SAVE_TEMPO) l->tempo = C.tempo; \
        if (C.parts & PEAK_SAVE_LIGHT) peak_mood_make(C.mood, C.colour, l->run, l->played); if (C.parts & PEAK_SAVE_RUN) memcpy(l->run, C.run, sizeof l->run); run_done(l))
    #define ANSWER(ok_) do { ED(W.save_ok = ok_; W.save++); run(300); } while (0)
    peak_profile kept = g_more[1].p; peak_light keptl = g_more[1].l;
    ED(W.state = PEAK_STATE_PREHEAT); press(EV_PUFFCO_PROF5); run(100); CHECK(cmd() == PEAK_CMD_NONE && has(S->rows[5].subtitle, "Heat Cycle") && !g_swap.on, "while heating: \"%s\"", S->rows[5].subtitle);
    ED(W.state = PEAK_STATE_IDLE); run(200); cmd();
    press(EV_PUFFCO_PROF5); run(100);
    CHECK(cmd() == PEAK_CMD_SAVE && C.profile == 1 && !strcmp(C.name, "Profile 6") && C.mood == PEAK_MOOD_BREATHE && C.tempo == 44 && C.boost_time == 15
          && C.parts == (PEAK_SAVE_NAME | PEAK_SAVE_TEMP | PEAK_SAVE_TIME | PEAK_SAVE_LIGHT | PEAK_SAVE_TEMPO | PEAK_SAVE_BOOST), "swap: \"%s\", parts %u, mood %d", C.name, C.parts, C.mood);
    CHECK(FILE_SWAPS() && has(S->rows[5].subtitle, "Swapping") && has(S->rows[1].subtitle, "Swapping"), "both are kept: \"%s\"", S->rows[5].subtitle);
    peak_command sent = C;
    press(EV_PUFFCO_PROF5); press(EV_PUFFCO_PROF4); run(100); CHECK(cmd() == PEAK_CMD_NONE && has(S->rows[4].subtitle, "Still Swapping"), "one at a time: \"%s\"", S->rows[4].subtitle);
    C = sent; TAKES(); ANSWER(true);
    CHECK(!g_swap.on && !FILE_SWAPS() && same_profile(&g_more[1].p, &g_more[1].l, &was1, &wasl) && has(S->rows[5].subtitle, "Swapped"), "swapped: \"%s\" \"%s\"", g_more[1].p.name, S->rows[5].subtitle);
    CHECK(!strcmp(S->rows[1].title, "Profile 6") && same_profile(&W.profiles[1], &W.lights[1], &kept, &keptl), "on the Puffco: \"%s\"", S->rows[1].title);
    // and back, stopped in the middle: the Puffco has a part of it. Nothing is lost, also not when the app starts again
    press(EV_PUFFCO_PROF5); run(100); CHECK(cmd() == PEAK_CMD_SAVE && !strcmp(C.name, was1.name), "swap back: \"%s\"", C.name);
    ED(snprintf(W.profiles[1].name, sizeof W.profiles[1].name, "%s", C.name)); ANSWER(false);
    CHECK(g_swap.on && !g_swap.asked && FILE_SWAPS() && has(S->rows[5].subtitle, "Not Finished") && cmd() == PEAK_CMD_NONE, "stopped: \"%s\"", S->rows[5].subtitle);
    peak_profile a0 = g_swap.p, b0 = g_more[1].p; peak_light a0l = g_swap.l, b0l = g_more[1].l;
    more_load(); run(300);
    CHECK(g_swap.on && g_swap.k == 1 && g_swap.to == 1 && same_profile(&g_swap.p, &g_swap.l, &a0, &a0l) && same_profile(&g_more[1].p, &g_more[1].l, &b0, &b0l) && cmd() == PEAK_CMD_NONE, "read back: \"%s\" \"%s\"", g_swap.p.name, g_more[1].p.name);
    CHECK(same_profile(&g_swap.p, &g_swap.l, &kept, &keptl) && same_profile(&g_more[1].p, &g_more[1].l, &was1, &wasl), "not the two there were");
    press(EV_PUFFCO_PROF4); run(100); CHECK(cmd() == PEAK_CMD_NONE && has(S->rows[4].subtitle, "Finish the Swap on Profile 6"), "another one waits: \"%s\"", S->rows[4].subtitle);
    press(EV_PUFFCO_EDIT); run(100); press(EV_PUFFCO_ETEMP); press(EV_PUFFCO_ESAVE); run(100);
    CHECK(cmd() == PEAK_CMD_NONE && has(S->texts[5], "Finish Its Swap"), "the editor in the middle of it: \"%s\"", S->texts[5]);
    page(PG_PROFILES); press(EV_PUFFCO_PROF5); run(100); CHECK(cmd() == PEAK_CMD_SAVE && C.profile == 1 && !strcmp(C.name, was1.name), "again: \"%s\"", C.name);
    TAKES(); ANSWER(true); CHECK(!g_swap.on && same_profile(&g_more[1].p, &g_more[1].l, &kept, &keptl) && same_profile(&W.profiles[1], &W.lights[1], &was1, &wasl), "finished: \"%s\"", g_more[1].p.name);
    // refused whole: as it was
    press(EV_PUFFCO_PROF5); run(100); cmd(); ANSWER(false);
    CHECK(!g_swap.on && has(S->rows[5].subtitle, "Didn't Swap") && same_profile(&g_more[1].p, &g_more[1].l, &kept, &keptl) && !FILE_SWAPS(), "refused: \"%s\"", S->rows[5].subtitle);
    // it got there, but the answer did not: seen at the next look, with no press
    press(EV_PUFFCO_PROF5); run(100); cmd(); ANSWER(false); press(EV_PUFFCO_PROF5); run(100); cmd(); TAKES(); more_load(); g_sv.who = 0; run(300);
    CHECK(!g_swap.on && same_profile(&g_more[1].p, &g_more[1].l, &was1, &wasl) && cmd() == PEAK_CMD_NONE, "seen to be done: \"%s\"", g_more[1].p.name);
    press(EV_PUFFCO_PROF5); run(100); CHECK(cmd() == PEAK_CMD_SAVE, "and back"); TAKES(); ANSWER(true);
    // a mood of the Puffco app's keeps its colours; a light of one colour takes one
    ED(W.profile = 3); press(EV_PUFFCO_PROF6); run(100); CHECK(g_more[2].used && !memcmp(g_more[2].l.run, W.lights[3].run, 96), "a custom light copied");
    ED(W.profile = 0); press(EV_PUFFCO_PROF6); run(100);
    CHECK(cmd() == PEAK_CMD_SAVE && C.profile == 0 && (C.parts & PEAK_SAVE_RUN) && !(C.parts & PEAK_SAVE_LIGHT) && C.run_count == 32 && !memcmp(C.run, W.lights[3].run, 96), "sent as it is: parts %u", C.parts);
    ANSWER(false); ED(W.lights[0].played = 0); press(EV_PUFFCO_PROF6); run(100);
    CHECK(cmd() == PEAK_CMD_SAVE && (C.parts & PEAK_SAVE_LIGHT) && !(C.parts & PEAK_SAVE_RUN) && C.mood == PEAK_MOOD_OFF, "to a light of one color: parts %u", C.parts);
    ANSWER(false); ED(W.lights[0].played = 32; W.profile = 1); run(200);
    // another Puffco comes with a swap still open: its profile gets a place of its own
    g_swap.on = true; g_swap.k = 2; g_swap.to = 0; memset(g_swap.addr, 9, 6); g_swap.p = was1; g_swap.l = wasl; snprintf(g_swap.p.name, sizeof g_swap.p.name, "Theirs"); g_pm.until = 0; run(300);
    CHECK(g_swap.on && cmd() == PEAK_CMD_NONE, "it waits"); press(EV_PUFFCO_PROF7); run(100);
    CHECK(!g_swap.on && g_more[3].used && !strcmp(g_more[3].p.name, "Theirs") && cmd() == PEAK_CMD_NONE, "moved: \"%s\"", S->rows[7].title);
    {   // a file that was cut off or written over: what makes sense is kept
        FILE *f = fopen("profiles.txt", "w"); fprintf(f, "FruitDabs profiles 1\nslot 0 nan 45 5 15 40 1 ffffff- A\nslot 1 250 45 5 15 40 2 ffffff- B\nslot 7 250 45 5 15 40 1 ffffff- C\nslot 2 250 45 -1 0 -1 -1 - No Light\nslot 3 250 45 5"); fclose(f);
        more_load(); CHECK(!g_more[0].used && !g_more[1].used && g_more[2].used && !g_more[3].used && !g_more[2].l.readable && !g_more[2].p.has_boost, "a bad file");
        remove("profiles.txt"); more_load();
    }

    // ---- the boost settings
    press(EV_PUFFCO_PROF4); run(100); CHECK(g_more[0].used, "a copy for the boost page");
    press(EV_PUFFCO_BOPEN); run(100);
    CHECK(S->page == PG_BOOST && has(S->texts[0], "2: ") && !strcmp(S->texts[1], "+10°F") && !strcmp(S->texts[4], "+0:15") && has(S->texts[5], "Profile 2 of 8, In Use~n~No Changes"), "boost: \"%s\" \"%s\" \"%s\" \"%s\"", S->texts[0], S->texts[1], S->texts[4], S->texts[5]);
    press(EV_PUFFCO_BSAVE); CHECK(cmd() == PEAK_CMD_NONE, "nothing to save");
    press(EV_PUFFCO_BTEMP); press(EV_PUFFCO_BTIME); press(EV_PUFFCO_BTIME); run(100);
    CHECK(!strcmp(S->texts[1], "+12°F") && !strcmp(S->texts[4], "+0:25") && has(S->texts[5], "Not Saved Yet") && cmd() == PEAK_CMD_NONE, "changed: \"%s\" \"%s\"", S->texts[1], S->texts[4]);
    press(EV_PUFFCO_BSAVE); run(100);
    CHECK(cmd() == PEAK_CMD_SAVE && C.profile == 1 && C.parts == PEAK_SAVE_BOOST && near_(C.boost_temp, 12 / 1.8f, 0.01f) && C.boost_time == 25 && has(S->texts[5], "Saving"), "saved: parts %u, %.2f, %.0f", C.parts, C.boost_temp, C.boost_time);
    ED(W.profiles[1].boost_temp = C.boost_temp; W.profiles[1].boost_time = C.boost_time); ANSWER(true); CHECK(has(S->texts[5], "Saved to the Puffco"), "\"%s\"", S->texts[5]);
    for (int i = 0; i < 20; i++) { press(EV_PUFFCO_BTEMP); press(EV_PUFFCO_BTIME | PHONE_EV_LEFT); }
    run(100); CHECK(!strcmp(S->texts[1], "+36°F") && !strcmp(S->texts[4], "+0:05"), "the ends: \"%s\" \"%s\"", S->texts[1], S->texts[4]);
    for (int i = 0; i < 20; i++) { press(EV_PUFFCO_BTEMP | PHONE_EV_LEFT); press(EV_PUFFCO_BTIME); }
    run(100); CHECK(!strcmp(S->texts[1], "+2°F") && !strcmp(S->texts[4], "+1:00"), "the other ends: \"%s\" \"%s\"", S->texts[1], S->texts[4]);
    // for all: one after another, and the PS5's own
    press(EV_PUFFCO_BALL); run(100);
    for (int i = 0; i < 4; i++) {
        CHECK(cmd() == PEAK_CMD_SAVE && C.profile == i && C.parts == PEAK_SAVE_BOOST && C.boost_time == 60 && peak_waiting(g_ps) == 0 && has(S->texts[5], "Saving"), "all, %d: profile %d", i, C.profile);
        ED(W.profiles[i].boost_temp = C.boost_temp; W.profiles[i].boost_time = C.boost_time); ANSWER(true);
    }
    CHECK(cmd() == PEAK_CMD_NONE && has(S->texts[5], "Saved") && g_more[0].p.boost_time == 60, "all done: \"%s\", %.0f", S->texts[5], g_more[0].p.boost_time);
    press(EV_PUFFCO_BPROF | PHONE_EV_LEFT); press(EV_PUFFCO_BPROF | PHONE_EV_LEFT); run(100); CHECK(g_bo.i == 4 && has(S->texts[5], "on the PS5"), "past the empty ones: %d \"%s\"", g_bo.i, S->texts[5]);
    press(EV_PUFFCO_BTIME | PHONE_EV_LEFT); press(EV_PUFFCO_BSAVE); run(100); CHECK(cmd() == PEAK_CMD_NONE && g_more[0].p.boost_time == 55 && has(S->texts[5], "Saved on the PS5"), "on the PS5: \"%s\"", S->texts[5]);
    press(EV_PUFFCO_BPROF); run(100); CHECK(g_bo.i == 0, "round to the first: %d", g_bo.i);
    press(EV_PUFFCO_BTIME | PHONE_EV_LEFT); ED(W.state = PEAK_STATE_ACTIVE); press(EV_PUFFCO_BSAVE); run(100); CHECK(cmd() == PEAK_CMD_NONE && has(S->texts[5], "Heat Cycle"), "heating: \"%s\"", S->texts[5]);
    ED(W.state = PEAK_STATE_IDLE); press(EV_PUFFCO_BSAVE); run(100); CHECK(cmd() == PEAK_CMD_SAVE, "save"); ANSWER(false); CHECK(has(S->texts[5], "Didn't Save"), "failed: \"%s\"", S->texts[5]);
    page(PG_PROFILES); run(400); CHECK(S->row_focus == BACK_BOOST && !g_bo.open, "back from it: focus %d", S->row_focus);
    ED(for (int i = 0; i < 4; i++) { W.profiles[i].has_boost = false; W.profiles[i].no_boost = false; }); press(EV_PUFFCO_BOPEN); run(100);
    CHECK(has(S->texts[5], "Reading") && !strcmp(S->texts[1], "--"), "not read yet: \"%s\"", S->texts[5]);
    ED(for (int i = 0; i < 4; i++) W.profiles[i].has_boost = true); run(200); CHECK(!strcmp(S->texts[4], "+1:00") && has(S->texts[5], "No Changes"), "read while it was open: \"%s\" \"%s\"", S->texts[4], S->texts[5]);
    ED(for (int i = 0; i < 4; i++) { W.profiles[i].has_boost = false; W.profiles[i].no_boost = true; }); press(EV_PUFFCO_BPROF); run(100);
    press(EV_PUFFCO_BTIME); press(EV_PUFFCO_BSAVE); run(100); CHECK(has(S->texts[5], "Has No Boost Settings") && !strcmp(S->texts[1], "--") && cmd() == PEAK_CMD_NONE, "a Puffco without: \"%s\"", S->texts[5]);
    ED(for (int i = 0; i < 4; i++) { W.profiles[i].has_boost = true; W.profiles[i].no_boost = false; });

    // ---- the cleaning reminder (Stats)
    page(PG_STATS); npop = ntoast = 0; run(3000);
    CHECK(g_cl.known && g_clean_every == 20, "counted from here on: base %d", g_cl.base);
    press(EV_PUFFCO_CLEANED); run(200); CHECK(!strcmp(S->rows[ROW_CARE].title, "20 Dabs") && !strcmp(S->rows[ROW_CARE].subtitle, "20 Dabs Left"), "cleaned: \"%s\" \"%s\"", S->rows[ROW_CARE].title, S->rows[ROW_CARE].subtitle);
    ED(W.dabs += 19); run(3000); CHECK(!strcmp(S->rows[ROW_CARE].subtitle, "1 Dab Left") && !ntoast, "one to go: \"%s\"", S->rows[ROW_CARE].subtitle);
    ED(W.dabs += 1; W.state = PEAK_STATE_ACTIVE); run(3000); CHECK(!strcmp(S->rows[ROW_CARE].subtitle, "Due Now"), "due: \"%s\"", S->rows[ROW_CARE].subtitle);
    for (int i = 0; i < ntoast; i++) CHECK(!has(toasts[i].text, "Clean"), "in the middle of a dab");
    ED(W.state = PEAK_STATE_IDLE); run(6000); CHECK(ntoast && has(toasts[ntoast - 1].text, "Time to Clean Your Puffco: 20 Dabs"), "the reminder: \"%s\"", ntoast ? toasts[ntoast - 1].text : "none");
    { int n = ntoast; ED(W.link = PEAK_LINK_IDLE); run(300); g_cl.known = false; ED(W.link = PEAK_LINK_ONLINE; W.dabs += 1); run(5000); CHECK(ntoast == n, "said twice, also by the next run: %d", ntoast - n);
      ED(W.dabs += 19); run(3000); CHECK(ntoast == n + 1 && has(toasts[ntoast - 1].text, "40 Dabs"), "and again after as many: \"%s\"", toasts[ntoast - 1].text);
      press(EV_PUFFCO_CEVERY | PHONE_EV_LEFT); run(3000); CHECK(!strcmp(S->rows[ROW_CARE].title, "15 Dabs") && ntoast == n + 1, "a shorter step says nothing: \"%s\"", S->rows[ROW_CARE].title);
      for (int i = 0; i < 3; i++) press(EV_PUFFCO_CEVERY | PHONE_EV_LEFT);
      run(100); CHECK(!strcmp(S->rows[ROW_CARE].title, "100 Dabs"), "round: \"%s\"", S->rows[ROW_CARE].title);
      press(EV_PUFFCO_CEVERY); run(100); CHECK(!strcmp(S->rows[ROW_CARE].title, "Off") && !strcmp(S->rows[ROW_CARE].subtitle, "40 Dabs Ago"), "off: \"%s\" \"%s\"", S->rows[ROW_CARE].title, S->rows[ROW_CARE].subtitle);
      ED(W.dabs += 200); run(3000); CHECK(ntoast == n + 1, "off, and said"); ED(W.dabs = 1246); run(100); }
    g_clean_every = 20;
    // ---- fully charged, once a charge
    npop = ntoast = 0; ED(W.charge = 2; W.battery = 100); run(3000); CHECK(!ntoast, "full when it was found: \"%s\"", ntoast ? toasts[0].text : "");
    ED(W.charge = 0; W.battery = 60); run(500); ED(W.charge = 1; W.battery = 97); run(500); ED(W.charge = 2; W.battery = 100); run(3000);
    CHECK(ntoast == 1 && !strcmp(toasts[0].text, "Fully Charged"), "full: %d", ntoast);
    ED(W.charge = 1; W.battery = 99); run(500); ED(W.charge = 2); run(3000); CHECK(ntoast == 1, "topped up: said again");
    ED(W.charge = 0; W.battery = 60); run(500); ED(W.charge = 4; W.battery = 70); run(3000); CHECK(ntoast == 1, "unplugged at 70%%: said");
    ED(W.charge = 0; W.battery = 60); run(500); ED(W.charge = 4; W.battery = 100); run(3000); CHECK(ntoast == 2, "done: not said");
    // with a limit it stops there, and may only say it stopped
    ED(W.have |= PEAK_HAVE_CHARGE_LIMIT; W.charge_limit = 80; W.charge = 0; W.battery = 60); run(500); ED(W.charge = 3; W.battery = 70); run(3000); CHECK(ntoast == 2, "stopped at 70%%: said");
    ED(W.battery = 80); run(3000); CHECK(ntoast == 3 && !strcmp(toasts[2].text, "Charged to 80%"), "at its limit: %d \"%s\"", ntoast, toasts[ntoast - 1].text);
    // the charge limit: written once it is left alone, in steps of 5, 50 at least
    page(PG_STATS); CHECK(!strcmp(S->rows[ROW_SET].title, "80%"), "limit: \"%s\"", S->rows[ROW_SET].title);
    press(EV_PUFFCO_CLIMIT); press(EV_PUFFCO_CLIMIT); CHECK(cmd() == PEAK_CMD_NONE && !strcmp(S->rows[ROW_SET].title, "85%"), "turned: \"%s\"", S->rows[ROW_SET].title);
    run(1200); CHECK(!strcmp(S->rows[ROW_SET].title, "90%") && cmd() == PEAK_CMD_CHARGE_LIMIT && C.percent == 90 && peak_waiting(g_ps) == 0, "sent: %.0f", C.percent);
    ED(W.charge_limit = 90); run(300); CHECK(!g_limit.on, "taken");
    for (int i = 0; i < 12; i++) press(EV_PUFFCO_CLIMIT | PHONE_EV_LEFT);
    run(100); CHECK(!strcmp(S->rows[ROW_SET].title, "50%"), "the least: \"%s\"", S->rows[ROW_SET].title); run(1200); cmd();
    ED(W.have &= ~(unsigned)PEAK_HAVE_CHARGE_LIMIT); run(300); press(EV_PUFFCO_CLIMIT); run(1500); CHECK(!strcmp(S->rows[ROW_SET].title, "--") && cmd() == PEAK_CMD_NONE, "a Puffco without one");
    // Ready Mode: heats by itself, so only the profile it stays on is written
    page(PG_PROFILES); run(100); CHECK(!strcmp(S->rows[ROW_SET].subtitle, "--"), "not known"); ED(W.have |= PEAK_HAVE_READY_MODE; W.ready_mode = -1); run(200);
    CHECK(!strcmp(S->rows[ROW_SET].subtitle, "Off"), "ready mode: \"%s\"", S->rows[ROW_SET].subtitle);
    press(EV_PUFFCO_READY); press(EV_PUFFCO_READY); press(EV_PUFFCO_READY); CHECK(cmd() == PEAK_CMD_NONE, "written on the way");
    run(1200); CHECK(cmd() == PEAK_CMD_READY_MODE && C.profile == 2 && peak_waiting(g_ps) == 0 && has(S->rows[ROW_SET].subtitle, "3: "), "ready: %d \"%s\"", C.profile, S->rows[ROW_SET].subtitle);
    ED(W.ready_mode = 2); run(200); for (int i = 0; i < 3; i++) press(EV_PUFFCO_READY | PHONE_EV_LEFT); run(1500);
    CHECK(cmd() == PEAK_CMD_READY_MODE && C.profile == PEAK_READY_OFF, "off: %d", C.profile); ED(W.ready_mode = -1); run(200);
    press(EV_PUFFCO_READY); press(EV_PUFFCO_READY | PHONE_EV_LEFT); run(1500); CHECK(cmd() == PEAK_CMD_NONE, "there and back");
    press(EV_PUFFCO_READY); ED(W.link = PEAK_LINK_IDLE); run(1500); ED(W.link = PEAK_LINK_ONLINE); run(1500); CHECK(cmd() == PEAK_CMD_NONE && !g_ready.on, "kept for the next connection");
    ED(W.charge = 3; W.battery = 81; W.profile = 1); run(300);

    // ---- Lights
    page(PG_LIGHTS);
    CHECK(S->ints[0] == 0 && !strcmp(S->texts[6], "White") && !strcmp(S->texts[1], "80%"), "lights: %d \"%s\" \"%s\"", S->ints[0], S->texts[6], S->texts[1]);
    press(EV_PUFFCO_LTIME | PHONE_EV_LEFT); run(1500); CHECK(!strcmp(S->rows[ROW_LIVE].subtitle, "1 Hour") && cmd() == PEAK_CMD_NONE, "the timer: \"%s\"", S->rows[ROW_LIVE].subtitle);
    press(EV_PUFFCO_LANTERN); CHECK(cmd() == PEAK_CMD_LANTERN && C.time == 3600, "lantern: %.0f s", C.time);
    ED(W.lantern = 1; W.lantern_left = 3590; snprintf(W.status, sizeof W.status, "Lantern on.")); run(3500); CHECK(!strcmp(S->texts[5], "Lantern Turns Off in 1 Hour"), "goes out: \"%s\"", S->texts[5]);
    press(EV_PUFFCO_LTIME | PHONE_EV_LEFT); press(EV_PUFFCO_LTIME | PHONE_EV_LEFT); run(1500); CHECK(cmd() == PEAK_CMD_LANTERN_TIME && C.time == 900 && peak_waiting(g_ps) == 0, "timer sent: %.0f s", C.time);
    ED(W.lantern = 0; W.lantern_left = 0; snprintf(W.status, sizeof W.status, "Connected")); run(100);
    press(EV_PUFFCO_XBRIGHT); CHECK(cmd() == PEAK_CMD_EXTRA_BRIGHT, "extra bright");
    ED(snprintf(W.status, sizeof W.status, "Changing every light...")); press(EV_PUFFCO_XBRIGHT); CHECK(cmd() == PEAK_CMD_NONE, "a second press while it works");
    ED(W.extra_bright = true; snprintf(W.status, sizeof W.status, "Extra Bright on.")); run(200); CHECK(S->ints[0] == 4, "its switch: %d", S->ints[0]);
    ED(W.extra_bright = false); run(100);
    ED(W.lantern = 1; W.stealth = 1); run(200); CHECK(S->ints[0] == 3, "switches: %d", S->ints[0]);
    press(EV_PUFFCO_BRT | PHONE_EV_LEFT); CHECK(cmd() == PEAK_CMD_DIMMER, "brightness down");
    press(EV_PUFFCO_BRT); CHECK(cmd() == PEAK_CMD_BRIGHTER, "brightness up");
    press(EV_PUFFCO_LCOLOR); run(300);
    CHECK(S->page == PG_COLOR && !strcmp(S->texts[1], "Lantern") && !strcmp(S->texts[0], "Red"), "lantern palette, from White: page %d \"%s\" \"%s\"", S->page, S->texts[1], S->texts[0]);
    desktop_event(EV_PUFFCO_PFOFF); run(100); CHECK(!strcmp(S->texts[0], "White") && !strcmp(S->texts[7], "0%"), "the white it had, below: \"%s\"", S->texts[0]);
    desktop_event(EV_PUFFCO_PF0);
    press(EV_PUFFCO_PC0); run(200);
    CHECK(cmd() == PEAK_CMD_LANTERN_LIGHT && C.colour.r == 255 && C.colour.g == 0 && C.colour.b == 0 && C.mood == PEAK_MOOD_OFF && S->page == PG_LIGHTS,
          "lantern colour: #%02X%02X%02X, mood %d, page %d", C.colour.r, C.colour.g, C.colour.b, C.mood, S->page);
    lit(PEAK_LIGHT_LANTERN, PEAK_MOOD_OFF, 255, 0, 0); run(200);
    press(EV_PUFFCO_LCOLOR); run(300); press(EV_PUFFCO_CCANCEL); run(200);
    CHECK(cmd() == PEAK_CMD_NONE && S->page == PG_LIGHTS, "Cancel: page %d", S->page);
    // the lantern's mood: the one the row rests on is written, a second after the last press
    CHECK(!strcmp(S->texts[7], "Off") && !strcmp(S->texts[6], "Red"), "lantern mood at first: \"%s\" \"%s\"", S->texts[7], S->texts[6]);
    press(EV_PUFFCO_LMOOD); run(100); CHECK(!strcmp(S->texts[7], "Breathe") && cmd() == PEAK_CMD_NONE, "a step: \"%s\"", S->texts[7]);
    press(EV_PUFFCO_LMOOD | PHONE_EV_LEFT); run(1500); CHECK(!strcmp(S->texts[7], "Off") && cmd() == PEAK_CMD_NONE && g_lm.mood < 0, "and back: nothing written (\"%s\")", S->texts[7]);
    press(EV_PUFFCO_LMOOD); press(EV_PUFFCO_LMOOD); press(EV_PUFFCO_LMOOD); run(100);
    CHECK(!strcmp(S->texts[7], "Duo") && cmd() == PEAK_CMD_NONE, "three steps: \"%s\"", S->texts[7]);
    run(1200);
    CHECK(cmd() == PEAK_CMD_LANTERN_LIGHT && C.mood == PEAK_MOOD_DUO && C.colour.r == 255 && C.colour.g == 0 && peak_waiting(g_ps) == 0, "written once: mood %d", C.mood);
    CHECK(!strcmp(S->texts[7], "Duo"), "shown while it is written: \"%s\"", S->texts[7]);
    lit(PEAK_LIGHT_LANTERN, PEAK_MOOD_DUO, 255, 0, 0); run(200);
    CHECK(!strcmp(S->texts[7], "Duo") && !strcmp(S->texts[6], "Red") && g_lm.mood < 0, "read back: \"%s\" \"%s\"", S->texts[7], S->texts[6]);
    press(EV_PUFFCO_LCOLOR); run(300); press(EV_PUFFCO_PP0); press(EV_PUFFCO_PC0); run(200);
    CHECK(cmd() == PEAK_CMD_LANTERN_LIGHT && C.mood == PEAK_MOOD_DUO && C.colour.r == 255 && C.colour.g == 80, "Duo in another colour: mood %d #%02X%02X%02X", C.mood, C.colour.r, C.colour.g, C.colour.b);
    lit(PEAK_LIGHT_LANTERN, PEAK_MOOD_RAINBOW, 0, 0, 0); run(200);
    CHECK(!strcmp(S->texts[7], "Rainbow") && !strcmp(S->texts[6], "Mood Light"), "Rainbow: \"%s\" \"%s\"", S->texts[7], S->texts[6]);
    press(EV_PUFFCO_LCOLOR); run(300); press(EV_PUFFCO_PP0); press(EV_PUFFCO_PC0); run(200);
    CHECK(cmd() == PEAK_CMD_LANTERN_LIGHT && C.mood == PEAK_MOOD_OFF, "a colour over Rainbow: mood %d", C.mood);
    ED(W.lights[PEAK_LIGHT_LANTERN].played = 0; W.lights[PEAK_LIGHT_LANTERN].steady = true); run(9000);
    press(EV_PUFFCO_LMOOD); run(1500);
    CHECK(cmd() == PEAK_CMD_NONE && has(S->texts[5], "Keeps to One Color") && !strcmp(S->texts[7], "Off"), "a lantern with no run: \"%s\" \"%s\"", S->texts[5], S->texts[7]);
    // the lantern's tempo: written once, a moment after the last press
    CHECK(!strcmp(S->texts[8], "40"), "the lantern's tempo: \"%s\"", S->texts[8]);
    press(EV_PUFFCO_LTEMPO); run(100); CHECK(!strcmp(S->texts[8], "44") && cmd() == PEAK_CMD_NONE, "a step: \"%s\"", S->texts[8]);
    press(EV_PUFFCO_LTEMPO | PHONE_EV_LEFT); run(1500); CHECK(!strcmp(S->texts[8], "40") && cmd() == PEAK_CMD_NONE && g_ltp.tempo < 0, "and back: nothing written (\"%s\")", S->texts[8]);
    press(EV_PUFFCO_LTEMPO); press(EV_PUFFCO_LTEMPO); run(100);
    CHECK(cmd() == PEAK_CMD_NONE && !strcmp(S->texts[8], "48"), "two steps, not written yet: \"%s\"", S->texts[8]);
    run(1500);
    CHECK(cmd() == PEAK_CMD_LANTERN_TEMPO && C.tempo == 48 && peak_waiting(g_ps) == 0, "written once: tempo %d", C.tempo);
    ED(W.lights[PEAK_LIGHT_LANTERN].tempo = 48); run(200); CHECK(!strcmp(S->texts[8], "48") && g_ltp.tempo < 0, "read back: \"%s\"", S->texts[8]);
    ED(W.lights[PEAK_LIGHT_LANTERN].has_tempo = false); run(200); press(EV_PUFFCO_LTEMPO); run(1500);
    CHECK(cmd() == PEAK_CMD_NONE && !strcmp(S->texts[8], "--") && has(S->texts[5], "No Tempo"), "a lantern with none: \"%s\" \"%s\"", S->texts[8], S->texts[5]);

    // ---- emoji in a name: its text without them, and which they are
    {
        char t[48]; uint16_t e[8] = { 0 };
        #define DROPS "\xF0\x9F\x92\xA6"
        #define VOLCANO "\xF0\x9F\x8C\x8B"
        CHECK(emoji_split("BIG " DROPS DROPS " ONE " VOLCANO, t, sizeof t, e, EMOJI_SHOWN) == 3 && !strcmp(t, "BIG ONE") && e[0] == e[1] && e[2] != e[0], "split: \"%s\"", t);
        CHECK(emoji_split("\xE2\x9D\xA4\xEF\xB8\x8F", t, sizeof t, e, EMOJI_SHOWN) == 1 && !t[0], "a heart and its selector: \"%s\"", t);
        CHECK(emoji_split("\xF0\x9F\x87\xBA\xF0\x9F\x87\xB8 x", t, sizeof t, e, EMOJI_SHOWN) == 1 && !strcmp(t, "x"), "a flag: \"%s\"", t);
        CHECK(emoji_split("\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7", t, sizeof t, e, EMOJI_SHOWN) == 1 && !t[0], "a family is one");
        CHECK(emoji_split("\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD ok", t, sizeof t, e, EMOJI_SHOWN) == 1 && !strcmp(t, "ok"), "a skin tone: \"%s\"", t);
        CHECK(emoji_split("Caf\xC3\xA9 \xE2\x9C\x93 5", t, sizeof t, e, EMOJI_SHOWN) == 0 && !strcmp(t, "Caf\xC3\xA9 \xE2\x9C\x93 5"), "text stays: \"%s\"", t);
        CHECK(emoji_split(DROPS DROPS DROPS DROPS DROPS DROPS, t, sizeof t, e, EMOJI_SHOWN) == EMOJI_SHOWN && e[4] == 0, "no more than fit");
        CHECK(emoji_split("a " DROPS, t, sizeof t, NULL, 0) == 0 && !strcmp(t, "a"), "none wanted: \"%s\"", t);
        // Home: the name's text, how many emoji, and their picture
        char was[sizeof W.name]; snprintf(was, sizeof was, "%s", W.name);
        page(PG_HOME);
        ED(snprintf(W.name, sizeof W.name, "PEAK " DROPS DROPS)); run(300);
        CHECK(!strcmp(S->texts[2], "PEAK") && S->rows[ROW_STATUS].value == 2 && g_nm.painted && g_nm.k == 2 && S->pictures[PIC_ART0 + 3].size == TILE_BC7,
              "a name with emoji: \"%s\", %d", S->texts[2], (int)S->rows[ROW_STATUS].value);
        ED(snprintf(W.name, sizeof W.name, "PEAK")); run(300);
        CHECK(!strcmp(S->texts[2], "PEAK") && S->rows[ROW_STATUS].value == 0, "and without: %d", (int)S->rows[ROW_STATUS].value);
        ED(snprintf(W.name, sizeof W.name, "%s", was)); run(200);
    }
    // ---- the list of Puffcos
    page(PG_HOME);
    press(EV_PUFFCO_SWITCH); run(200);
    CHECK(S->page == PG_CHOOSE && cmd() == PEAK_CMD_OFFER && S->row_count == 1 && !strcmp(S->rows[0].title, "Scanning..."), "scan: page %d, %d rows", S->page, S->row_count);
    ED(W.link = PEAK_LINK_IDLE; W.found_count = 2; W.offer++;
         snprintf(W.found[0].name, sizeof W.found[0].name, "Peak One"); W.found[0].remembered = true; W.found[0].rssi = -50;
         snprintf(W.found[1].name, sizeof W.found[1].name, "Peak Two " VOLCANO); W.found[1].rssi = -80);
    run(300);
    CHECK(S->row_count == 3 && !strcmp(S->rows[1].title, "Peak Two") && has(S->rows[1].subtitle, "New, Weak Signal"), "list: %d rows, \"%s\" \"%s\"",
          S->row_count, S->rows[1].title, S->rows[1].subtitle);
    CHECK(S->rows[0].icon == 0 && S->rows[1].icon == 2 && g_dots_stale, "the rows' emoji: icons %d %d", S->rows[0].icon, S->rows[1].icon);
    press(PHONE_EV_ROW(1)); run(200);
    CHECK(cmd() == PEAK_CMD_PICK && !strcmp(C.pick.name, "Peak Two " VOLCANO) && S->page == PG_HOME, "pick: \"%s\", page %d", C.pick.name, S->page);
    CHECK(!g_dots_stale, "the dots were not painted again after the list");
    CHECK(S->row_count == LIST_ROWS && !strcmp(S->rows[2].title, "Profile 3"), "the rows after the list: %d \"%s\"", S->row_count, S->rows[2].title);
    CHECK(g_h.mode == HERO_OFFLINE, "hero mode %d", g_h.mode);
    press(EV_PUFFCO_START); run(200); CHECK(g_h.mode == HERO_SEARCH && cmd() == PEAK_CMD_OFFER, "the radar while it scans: mode %d", g_h.mode);
    page(PG_HOME); CHECK(cmd() == PEAK_CMD_RESUME, "leaving the list");

    // ---- another app has Bluetooth: Home's status and the list say which, and the scan goes on by itself
    ED(snprintf(W.in_use_by, sizeof W.in_use_by, "Other App"); snprintf(W.status, sizeof W.status, "Bluetooth is in use by Other App.")); run(300);
    CHECK(!strcmp(S->rows[ROW_STATUS].title, "Bluetooth Is in Use by Other App"), "in use, Home: \"%s\"", S->rows[ROW_STATUS].title);
    press(EV_PUFFCO_START); run(200);
    CHECK(cmd() == PEAK_CMD_OFFER && S->row_count == 1 && !strcmp(S->rows[0].title, "Bluetooth Is in Use") && has(S->rows[0].subtitle, "Used by Other App."),
          "in use, the list: \"%s\" \"%s\"", S->rows[0].title, S->rows[0].subtitle);
    ED(W.in_use_by[0] = 0; W.link = PEAK_LINK_BUSY); run(200);
    CHECK(S->row_count == 1 && !strcmp(S->rows[0].title, "Scanning..."), "free again: \"%s\"", S->rows[0].title);
    page(PG_HOME); CHECK(cmd() == PEAK_CMD_RESUME, "leaving the list that waited");
    ED(snprintf(W.status, sizeof W.status, "Connected"));
    {   // the claim itself (host_take_chip, on the worker's thread in the app)
        char who[64] = "";
        CHECK(host_take_chip(NULL, who, sizeof who) == 0 && chip_ours && chip_claims == 1, "claim: %d", chip_claims);
        host_give_chip(NULL); CHECK(!chip_ours, "not released");
        chip_errors = 1; CHECK(host_take_chip(NULL, who, sizeof who) == 0 && chip_claims == 3, "one error is tried again: %d", chip_claims);
        chip_errors = 2; CHECK(host_take_chip(NULL, who, sizeof who) == -1, "two are an error"); host_give_chip(NULL);
        snprintf(chip_user, sizeof chip_user, "Other App");
        CHECK(host_take_chip(NULL, who, sizeof who) == 1 && !strcmp(who, "Other App") && chip_claims == 5, "held: \"%s\", %d claims", who, chip_claims);
        snprintf(chip_user, sizeof chip_user, "%s", APP_NAME);
        CHECK(host_take_chip(NULL, who, sizeof who) == 1 && !strcmp(who, "an older FruitDabs"), "held by the run before: \"%s\"", who);
        chip_user[0] = 0;
    }

    // ---- Rename This Puffco: the keyboard with its name in it, then the command; nothing when backed out of or unchanged
    ED(W.link = PEAK_LINK_ONLINE; W.state = PEAK_STATE_IDLE; snprintf(W.name, sizeof W.name, "Test Peak")); run(300);
    press(EV_PUFFCO_RENAME); CHECK(desktop_keyboard() != NULL, "the keyboard didn't open for the Puffco's name");
    desktop_keyboard_finish(PHONE_TEXT_OK, "  New~Name "); run(100);
    CHECK(cmd() == PEAK_CMD_RENAME && !strcmp(C.name, "New Name"), "rename: \"%s\"", C.name);
    press(EV_PUFFCO_RENAME); desktop_keyboard_finish(PHONE_TEXT_CANCELLED, "Other"); run(100); CHECK(cmd() == PEAK_CMD_NONE, "renamed though backed out");
    press(EV_PUFFCO_RENAME); desktop_keyboard_finish(PHONE_TEXT_OK, "Test Peak"); run(100); CHECK(cmd() == PEAK_CMD_NONE, "renamed to the same name");
    press(EV_PUFFCO_RENAME); ED(W.link = PEAK_LINK_IDLE); desktop_keyboard_finish(PHONE_TEXT_OK, "Late"); run(100); CHECK(cmd() == PEAK_CMD_NONE, "renamed with no Puffco there");
    press(EV_PUFFCO_RENAME); CHECK(desktop_keyboard() == NULL, "the keyboard opened with no Puffco");

    // ---- a pairing that failed says why, beside Scan, until the next try
    ED(W.pair_failed = true); run(200); CHECK(has(S->texts[8], "Pairing Failed") && has(S->texts[8], "Is it in Pairing Mode?"), "pairing failed: \"%s\"", S->texts[8]);
    ED(W.link = PEAK_LINK_BUSY); run(200); CHECK(has(S->texts[8], "Connecting"), "trying again: \"%s\"", S->texts[8]);
    ED(W.link = PEAK_LINK_IDLE; W.pair_failed = false); run(200); CHECK(has(S->texts[8], "Find Your Puffco"), "the question stayed: \"%s\"", S->texts[8]);

    // ---- the phone sends the list's row again with each Cross after a pick: Scan and Start work all the same
    press(PHONE_EV_ROW(0)); desktop_event(EV_PUFFCO_START); run(200);
    CHECK(cmd() == PEAK_CMD_OFFER && S->page == PG_CHOOSE, "Scan with a stray row: page %d", S->page);
    page(PG_HOME); CHECK(cmd() == PEAK_CMD_RESUME, "leaving the list again");
    ED(W.link = PEAK_LINK_ONLINE); run(2000);
    press(PHONE_EV_ROW(0)); desktop_event(EV_PUFFCO_START); run(600);
    CHECK(cmd() == PEAK_CMD_START, "Start with a stray row was not sent");
    press(EV_PUFFCO_START); desktop_event(PHONE_EV_ROW(0)); run(600);
    CHECK(cmd() == PEAK_CMD_START, "Start with a stray row after it was not sent");
    // but a pick in the list never lets a Start that comes with it through
    press(EV_PUFFCO_SWITCH); run(200); cmd();
    ED(W.link = PEAK_LINK_IDLE; W.found_count = 2; W.offer++); run(300);
    press(PHONE_EV_ROW(0)); desktop_event(EV_PUFFCO_START); run(2500);
    CHECK(cmd() == PEAK_CMD_PICK && cmd() == PEAK_CMD_NONE, "a Start came through with a pick");
    ED(W.link = PEAK_LINK_IDLE); run(200);

    // ---- nothing runs over its place: every text of every page, against the widths layout.py gives them
    for (int i = 0; i < PHONE_TEXTS; i++) CHECK(strlen(S->texts[i]) < 120, "text %d is long: \"%s\"", i, S->texts[i]);
    CHECK(cmd() == PEAK_CMD_NONE, "a command was left over");
    printf(fails ? "%d checks failed\n" : "all page tests passed\n", fails);
    peak_session_end(g_ps);
    remove("history.txt"); remove("profiles.txt");
    return fails != 0;
}
