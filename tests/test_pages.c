/*
 * The session the way the pages' own tests use it: no worker, no transport.
 * The test publishes what a worker would, and takes what the pages post.
 * Includes peak.h alone, as the pages do.
 */
#include "peak.h"
#include "testkit.h"

static void at_the_start(void)
{
    peak_session *ps = peak_session_new(NULL);
    peak_snapshot s;
    peak_command c;

    CHECK(ps != NULL);
    memset(&s, 0xAA, sizeof s);
    CHECK_EQ(peak_read(ps, &s), peak_change(ps));
    CHECK_EQ(s.link, PEAK_LINK_IDLE);
    CHECK(s.status[0] == 0 && s.name[0] == 0 && s.have == 0);
    CHECK_EQ(s.offer, 0);
    CHECK_EQ(s.save, 0);
    CHECK(!s.lights[0].readable && !s.profiles[0].valid);
    CHECK_EQ(peak_waiting(ps), 0);
    CHECK(!peak_take(ps, &c));
    CHECK(!peak_on_screen(ps));
    peak_set_on_screen(ps, true);
    CHECK(peak_on_screen(ps));
    peak_session_end(ps);
    peak_session_end(NULL);
}

static void publishing(void)
{
    peak_session *ps = peak_session_new(NULL);
    peak_snapshot s, back;
    uint32_t before;

    memset(&s, 0, sizeof s);
    s.link = PEAK_LINK_ONLINE;
    strcpy(s.name, "Peaky");
    s.have = PEAK_HAVE_BATTERY | PEAK_HAVE_STATE;
    s.battery = 80.0f;
    s.state = PEAK_STATE_IDLE;
    s.offer = 3;
    s.change = 4711; /* not the caller's to set */
    before = peak_change(ps);
    peak_publish(ps, &s);
    CHECK_EQ(peak_change(ps), before + 1);
    CHECK_EQ(peak_read(ps, &back), before + 1);
    CHECK_EQ(back.change, before + 1);
    CHECK(back.link == PEAK_LINK_ONLINE && strcmp(back.name, "Peaky") == 0);
    CHECK(back.battery == 80.0f && back.offer == 3);
    CHECK(peak_has(&back, PEAK_HAVE_BATTERY) && !peak_has(&back, PEAK_HAVE_CHARGE));
    peak_publish(ps, &s); /* the same again still counts as news */
    CHECK_EQ(peak_change(ps), before + 2);
    peak_session_end(ps);
}

static void posting(void)
{
    peak_session *ps = peak_session_new(NULL);
    peak_command c, out;

    /* offline or online, everything posted arrives, in order and whole */
    CHECK(peak_post_kind(ps, PEAK_CMD_OFFER));
    memset(&c, 0, sizeof c);
    c.kind = PEAK_CMD_SAVE;
    c.profile = 2;
    c.parts = PEAK_SAVE_NAME | PEAK_SAVE_LIGHT | PEAK_SAVE_TEMPO;
    c.mood = PEAK_MOOD_DUO;
    c.tempo = 44;
    c.colour = (peak_rgb){1, 2, 3};
    c.temp = 250.0f;
    memset(c.name, 'n', sizeof c.name); /* not ended: ended for the worker */
    CHECK(peak_post(ps, &c));
    CHECK_EQ(peak_waiting(ps), 2);
    CHECK(peak_take(ps, &out));
    CHECK_EQ(out.kind, PEAK_CMD_OFFER);
    CHECK(peak_take(ps, &out));
    CHECK(out.kind == PEAK_CMD_SAVE && out.profile == 2 && out.mood == PEAK_MOOD_DUO);
    CHECK(out.parts == (PEAK_SAVE_NAME | PEAK_SAVE_LIGHT | PEAK_SAVE_TEMPO) && out.tempo == 44);
    CHECK(out.temp == 250.0f && peak_rgb_same(out.colour, c.colour));
    CHECK_EQ(strlen(out.name), PEAK_PROFILE_NAME_MAX);
    CHECK(!peak_take(ps, &out));

    for (int round = 0; round < 3; round++) { /* round the ring */
        for (int i = 0; i < PEAK_QUEUE_MAX; i++) {
            memset(&c, 0, sizeof c);
            c.kind = PEAK_CMD_SELECT;
            c.profile = (uint8_t)i;
            CHECK(peak_post(ps, &c));
        }
        CHECK(!peak_post(ps, &c));
        for (int i = 0; i < PEAK_QUEUE_MAX - round; i++) {
            CHECK(peak_take(ps, &out));
            CHECK_EQ(out.profile, i);
        }
        while (peak_take(ps, &out))
            ;
    }
    peak_session_end(ps);
}

int main(void)
{
    RUN(at_the_start);
    RUN(publishing);
    RUN(posting);
    return tk_finish("pages");
}
