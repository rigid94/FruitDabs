/*
 * A simulated Peak Pro on the generic peripheral: how it advertises, its
 * GATT service, a Lorax server with a store of values by path, a heat cycle
 * on virtual time, and both ways a real one keeps its lights.
 *
 * Like everything in the simulator, these functions take the world's lock
 * and may be called while another thread runs the stack.
 */
#ifndef SIM_PEAK_H
#define SIM_PEAK_H

#include "sim.h"

typedef struct sim_peak sim_peak;

typedef enum {
    SIM_PEAK_TABLE,  /* lights of 8 bytes that name one of five colour arrays */
    SIM_PEAK_PROGRAM /* lights that are CBOR maps with the colours in them    */
} sim_peak_form;

typedef struct sim_peak_config {
    uint8_t addr[6];
    uint8_t addr_type;
    const char *name;
    int8_t rssi;          /* 0: -50 */
    sim_peak_form form;
    bool by_uuid;         /* advertises the service UUID and no company id; off:
                           * the company id in one report, the name in another */
    uint16_t mtu;         /* 0: 185 */
    uint16_t max_payload; /* 0: 125 */
    unsigned handle_gap;  /* unused handles ahead of the Lorax service */
} sim_peak_config;

/* Powered, in range, in pairing mode, idle. */
sim_peak *sim_peak_new(sim *s, const sim_peak_config *c);
void sim_peak_free(sim_peak *d); /* after sim_free */
sim_periph *sim_peak_periph(sim_peak *d);

/* ---- its values ----------------------------------------------------------- */

/* Read a value as the device has it now; its length, or -1 for no such path. */
int sim_peak_get(sim_peak *d, const char *path, uint8_t *out, size_t cap);
float sim_peak_get_float(sim_peak *d, const char *path);
int sim_peak_get_byte(sim_peak *d, const char *path); /* the first byte, or -1 */
/* Change a value behind the app's back, as Puffco's own app would. Makes
 * the path if there is none. */
void sim_peak_set(sim_peak *d, const char *path, const void *data, size_t len);
void sim_peak_set_float(sim_peak *d, const char *path, float v);
void sim_peak_set_byte(sim_peak *d, const char *path, uint8_t v);
void sim_peak_remove(sim_peak *d, const char *path);
/* Any command on this path is answered with this status; 0 ends it. */
void sim_peak_fail(sim_peak *d, const char *path, uint8_t status);
uint32_t sim_peak_reads(sim_peak *d, const char *path);  /* first parts only */
uint32_t sim_peak_writes(sim_peak *d, const char *path);

/* ---- its heat cycle --------------------------------------------------------- */

/* The state while no cycle runs; 5, idle, until told otherwise. */
void sim_peak_rest_state(sim_peak *d, uint8_t state);
/* Told to go idle, it stays in pairing mode (state 13) all the same. */
void sim_peak_ignore_idle(sim_peak *d, bool on);
/* Somebody presses the button on the device itself. */
void sim_peak_start_cycle(sim_peak *d);
void sim_peak_set_preheat(sim_peak *d, uint32_t ms); /* default 6000 */
int sim_peak_state(sim_peak *d);

/* ---- what can go wrong in its Lorax server ------------------------------------ */

void sim_peak_refuse_unlock(sim_peak *d, bool on); /* as if it wanted another key */
void sim_peak_set_limits_reply(sim_peak *d, bool on); /* off: GetLimits is an unknown opcode */
/* Let skip through, then lose count of them. */
void sim_peak_lose_commands(sim_peak *d, unsigned skip, unsigned count);
void sim_peak_lose_replies(sim_peak *d, unsigned skip, unsigned count);
/* The next count replies come this much late. */
void sim_peak_delay_replies(sim_peak *d, uint32_t ms, unsigned count);
/* Answers nothing at all until switched off again. */
void sim_peak_set_silent(sim_peak *d, bool on);
/* Called ahead of every command, with the lock held. path is "" for a
 * command that has none. */
typedef void (*sim_peak_hook)(void *ctx, sim_peak *d, uint8_t opcode, const char *path);
void sim_peak_set_hook(sim_peak *d, sim_peak_hook fn, void *ctx);

/* ---- what it has seen ------------------------------------------------------------ */

typedef struct sim_peak_stats {
    uint32_t commands;       /* frames that arrived, lost ones not counted     */
    uint32_t by_opcode[256];
    uint32_t oversize;       /* host error: over the payload or malformed      */
    uint32_t locked;         /* commands before the unlock                     */
    uint32_t unlocks;
    uint32_t bad_unlocks;
    uint32_t starts, boosts, stops, offs;
    uint32_t mode_commands;
    uint32_t profile_writes; /* name, temperature, duration of stored profiles */
    uint32_t light_writes;   /* lights and colour arrays, parts not counted    */
    uint32_t opens, closes;
    uint32_t writes;         /* of any value */
    uint16_t last_seq;
    uint16_t first_seq;      /* of this connection */
    uint32_t seq_jumps;      /* the number did not go up by one */
} sim_peak_stats;

const sim_peak_stats *sim_peak_get_stats(sim_peak *d);

#endif
