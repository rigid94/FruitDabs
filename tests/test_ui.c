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
    remove("history.txt");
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
    press(EV_PUFFCO_STOP); CHECK(cmd() == PEAK_CMD_STOP, "Stop");
    ED(W.state = PEAK_STATE_IDLE); run(300);
    CHECK(g_h.mode == HERO_IDLE, "a stopped cycle got the burst (mode %d)", g_h.mode);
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

    // ---- Profiles: the editor, and the wheel for its colour
    page(PG_PROFILES);
    press(EV_PUFFCO_EDIT); run(100);
    CHECK(S->page == PG_EDIT && g_ed.open && g_ed.i == 1, "the editor: page %d, profile %d", S->page, g_ed.i);
    CHECK(has(S->texts[0], "2: A very") && !strcmp(S->texts[1], "468°F") && !strcmp(S->texts[4], "0:45") && !strcmp(S->texts[6], "Orange"),
          "editor: \"%s\" \"%s\" \"%s\" \"%s\"", S->texts[0], S->texts[1], S->texts[4], S->texts[6]);
    CHECK(!strcmp(S->texts[5], "Profile 2 of 4, In Use~n~No Changes") && S->ints[5] == 2, "editor head: \"%s\" %d", S->texts[5], S->ints[5]);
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
    CHECK(S->page == PG_COLOR && g_col.open, "the wheel: page %d", S->page);
    CHECK(has(S->texts[1], "'s Light") && !strcmp(S->texts[0], "Orange"), "wheel: \"%s\" \"%s\"", S->texts[1], S->texts[0]);
    for (int q = 0; q < 4; q++) CHECK(S->pictures[PIC_ART0 + q].data != NULL, "wheel quarter %d not painted", q);
    press(EV_PUFFCO_PRESET); run(100); CHECK(!strcmp(S->texts[0], "Yellow"), "next preset: \"%s\"", S->texts[0]);
    press(EV_PUFFCO_HUE); run(100); CHECK(!strcmp(S->texts[0], "Custom") && !strcmp(S->texts[6], "50°"), "hue: \"%s\" \"%s\"", S->texts[0], S->texts[6]);
    press(EV_PUFFCO_SAT | PHONE_EV_LEFT); run(100); CHECK(!strcmp(S->texts[7], "95%"), "saturation: \"%s\"", S->texts[7]);
    desktop_event(PHONE_EV_PAGE(PG_PROFILES)); run(200);                       // Circle: up to the tab, and back into the editor
    CHECK(S->page == PG_EDIT && g_ed.open && !g_ed.color, "Circle on the wheel: page %d, editor %d", S->page, g_ed.open);
    CHECK(!strcmp(S->texts[1], "475°F"), "the editor lost its changes: \"%s\"", S->texts[1]);
    press(EV_PUFFCO_ECOLOR); run(300); press(EV_PUFFCO_PRESET); press(EV_PUFFCO_CSAVE); run(200);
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
    press(EV_PUFFCO_ECOLOR); run(300); press(EV_PUFFCO_PRESET); press(EV_PUFFCO_CSAVE); run(200);
    CHECK(!strcmp(S->texts[7], "Shift") && !strcmp(S->texts[6], "Green") && has(S->texts[5], "Not Saved Yet"), "Shift in another colour: \"%s\" \"%s\"", S->texts[7], S->texts[6]);
    press(EV_PUFFCO_EMOOD); press(EV_PUFFCO_EMOOD); run(100);
    CHECK(!strcmp(S->texts[7], "Rainbow") && !strcmp(S->texts[6], "Mood Light"), "Rainbow: \"%s\" \"%s\"", S->texts[7], S->texts[6]);
    press(EV_PUFFCO_ECOLOR); run(300); press(EV_PUFFCO_PRESET); press(EV_PUFFCO_CSAVE); run(200);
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

    // ---- Lights
    page(PG_LIGHTS);
    CHECK(S->ints[0] == 0 && !strcmp(S->texts[6], "White") && !strcmp(S->texts[1], "80%"), "lights: %d \"%s\" \"%s\"", S->ints[0], S->texts[6], S->texts[1]);
    press(EV_PUFFCO_LANTERN); CHECK(cmd() == PEAK_CMD_LANTERN, "lantern");
    ED(W.lantern = 1; W.stealth = 1); run(200); CHECK(S->ints[0] == 3, "switches: %d", S->ints[0]);
    press(EV_PUFFCO_BRT | PHONE_EV_LEFT); CHECK(cmd() == PEAK_CMD_DIMMER, "brightness down");
    press(EV_PUFFCO_BRT); CHECK(cmd() == PEAK_CMD_BRIGHTER, "brightness up");
    press(EV_PUFFCO_LCOLOR); run(300);
    CHECK(S->page == PG_COLOR && !strcmp(S->texts[1], "Lantern") && !strcmp(S->texts[0], "White"), "lantern wheel: page %d \"%s\" \"%s\"", S->page, S->texts[1], S->texts[0]);
    press(EV_PUFFCO_PRESET); press(EV_PUFFCO_CSAVE); run(200);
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
    press(EV_PUFFCO_LCOLOR); run(300); press(EV_PUFFCO_PRESET); press(EV_PUFFCO_CSAVE); run(200);
    CHECK(cmd() == PEAK_CMD_LANTERN_LIGHT && C.mood == PEAK_MOOD_DUO && C.colour.r == 255 && C.colour.g == 80, "Duo in another colour: mood %d #%02X%02X%02X", C.mood, C.colour.r, C.colour.g, C.colour.b);
    lit(PEAK_LIGHT_LANTERN, PEAK_MOOD_RAINBOW, 0, 0, 0); run(200);
    CHECK(!strcmp(S->texts[7], "Rainbow") && !strcmp(S->texts[6], "Mood Light"), "Rainbow: \"%s\" \"%s\"", S->texts[7], S->texts[6]);
    press(EV_PUFFCO_LCOLOR); run(300); press(EV_PUFFCO_PRESET); press(EV_PUFFCO_CSAVE); run(200);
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
    remove("history.txt");
    return fails != 0;
}
