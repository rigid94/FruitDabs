/*
 * What the tests of the Lorax client and the link share: a world with
 * simulated Peak Pros in it, and a link driven straight from the test.
 */
#ifndef PEAKKIT_H
#define PEAKKIT_H

#include "fixture.h"
#include "peak_internal.h"
#include "sim_peak.h"

#define OP_START_ENCRYPTION 0x2019
#define OP_CREATE_CONNECTION 0x200D
#define OP_SCAN_ENABLE 0x200C
#define OP_READ_RSSI 0x1405

struct bench {
    sim *s;
    bt_transport tp;
    bt_host *h;
    peak_log log;
    peak_store store;
    peak_link link;
    peak_snapshot snap;
    sim_peak *d[8];
    int n;
    int steps[8]; /* how often each progress step was reported */
};

static inline void bench_line(void *arg, bool to_host, const char *text)
{
    (void)to_host;
    fx_log(arg, text);
}

static inline void bench_step(void *arg, peak_step step)
{
    struct bench *b = arg;

    b->steps[step]++;
}

static inline void bench_begin(struct bench *b, uint32_t seed)
{
    memset(b, 0, sizeof *b);
    b->s = sim_new(seed);
    sim_set_time_limit(b->s, 60ull * 60 * 1000);
    if (getenv("TEST_TRACE"))
        sim_set_trace(b->s, fx_trace, NULL);
    b->tp = sim_transport(b->s);
    b->h = bt_host_new(&b->tp, fx_log, NULL);
    b->log = (peak_log){NULL, bench_line};
    peak_link_init(&b->link, b->h, &b->log, &b->store);
    b->link.arg = b;
    b->link.step = bench_step;
}

static inline void bench_address(uint8_t out[6], int n)
{
    static const uint8_t base[6] = {0x01, 0x55, 0x44, 0x33, 0x22, 0xC1};

    memcpy(out, base, 6);
    out[0] = (uint8_t)(n + 1);
}

/* Another Peak Pro. The first is on average the strongest. */
static inline sim_peak *bench_add(struct bench *b, const char *name, sim_peak_form form,
                                  const sim_peak_config *more)
{
    sim_peak_config c;

    memset(&c, 0, sizeof c);
    if (more)
        c = *more;
    bench_address(c.addr, b->n);
    c.addr_type = 1;
    c.name = name;
    c.form = form;
    if (!c.rssi)
        c.rssi = (int8_t)(-45 - 10 * b->n);
    return b->d[b->n++] = sim_peak_new(b->s, &c);
}

static inline sim_periph *bench_periph(struct bench *b, int n)
{
    return sim_peak_periph(b->d[n]);
}

static inline void bench_end(struct bench *b)
{
    fx_check_host(b->s);
    bt_host_free(b->h);
    for (int i = 0; i < b->n; i++) {
        const sim_peak_stats *st = sim_peak_get_stats(b->d[i]);

        CHECK_EQ(st->oversize, 0);
        CHECK_EQ(st->locked, 0);
        CHECK_EQ(sim_periph_get_stats(bench_periph(b, i))->att_timeouts, 0);
    }
    sim_free(b->s);
    for (int i = 0; i < b->n; i++)
        sim_peak_free(b->d[i]);
}

#define CHECK_OUTCOME(call, want)                                                          \
    do {                                                                                   \
        peak_outcome tk_o = (call);                                                        \
        tk_checks++;                                                                       \
        if (tk_o != (want)) {                                                              \
            tk_failed++;                                                                   \
            printf("  FAIL %s:%d: %s is \"%s\", expected \"%s\"\n", __FILE__, __LINE__,    \
                   #call, peak_outcome_name(tk_o), peak_outcome_name(want));               \
        }                                                                                  \
    } while (0)

/* One Peak Pro, paired, connected and unlocked. */
static inline sim_peak *bench_connected(struct bench *b, uint32_t seed, sim_peak_form form,
                                        const sim_peak_config *more)
{
    bench_begin(b, seed);
    bench_add(b, "Old Peaky", form, more);
    CHECK_OUTCOME(peak_link_connect(&b->link), PEAK_CONNECTED);
    return b->d[0];
}

/* The whole of what the session's full poll reads. */
static inline int bench_poll(struct bench *b)
{
    int rc = peak_read_state(&b->link.lorax, &b->snap);

    return peak_link_lost(rc) ? rc : peak_poll_full_rest(&b->link.lorax, &b->snap);
}

static inline bool bench_paired_once(struct bench *b, int n)
{
    return sim_periph_get_stats(bench_periph(b, n))->pairing_requests == 1;
}

#endif
