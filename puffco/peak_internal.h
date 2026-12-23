/*
 * Shared between the backend's own source files and its tests: logging,
 * text, the Lorax client, the device's values, its lights, the remembered
 * devices and the link. The pages include peak.h only.
 *
 * Return codes: 0 done; negative a BT_ERR_ code (bt.h) or a PEAK_ERR_ code
 * below; positive the status the device answered a Lorax command with.
 */
#ifndef PEAK_INTERNAL_H
#define PEAK_INTERNAL_H

#include <stdarg.h>

#include "bt.h"
#include "peak.h"

#define PEAK_ERR_VALUE (-101)   /* the value read makes no sense                  */
#define PEAK_ERR_FORM (-102)    /* a light kept in a form we do not know          */
#define PEAK_ERR_CHANGED (-103) /* a light is no longer what was read last        */
#define PEAK_ERR_NO_RUN (-104)  /* this light takes one colour, not a mood        */
#define PEAK_ERR_LENGTH (-105)  /* not as many colours as the light plays         */

const char *peak_err_text(int rc, char out[40]);

/* The link, or the controller, is gone: nothing more to try on it. */
static inline bool peak_link_lost(int rc)
{
    return rc == BT_ERR_LINK_DOWN || rc == BT_ERR_GONE || rc == BT_ERR_CLOSED;
}

/* ---- logging -------------------------------------------------------------- */

/* Two logs: bt.log for every Bluetooth step, the host's for what a user
 * would call an event. What goes to the host's log goes to bt.log too. */
typedef struct peak_log {
    void *arg;
    void (*line)(void *arg, bool to_host, const char *text);
} peak_log;

void peak_note(const peak_log *lg, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void peak_tell(const peak_log *lg, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* "what: AA BB CC", at most 48 bytes shown. */
void peak_note_bytes(const peak_log *lg, const char *what, const uint8_t *data, size_t n);

/* ---- text and numbers from the device ---------------------------------------- */

/* Bytes to text for the phone: up to the first zero byte; bytes under 0x20
 * and '~' become spaces; trailing spaces go; cut to cap - 1 bytes and never
 * inside a UTF-8 character. Returns the length. */
size_t peak_text_clean(char *out, size_t cap, const uint8_t *in, size_t n);
/* How many of the first `most` bytes to keep so that no character is cut. */
size_t peak_text_fit(const uint8_t *in, size_t n, size_t most);

static inline uint16_t peak_rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static inline void peak_wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
uint32_t peak_rd32(const uint8_t *p);
float peak_rd_float(const uint8_t *p);
void peak_wr_float(uint8_t *p, float v);
/* Neither infinite nor NaN. (The console SDK's isfinite() does not compile
 * without warnings.) */
static inline bool peak_finite(double v) { return v - v == 0.0; }

/* capacity: the value comes from the capacity path, where a number in the
 * thousands is milliampere hours and not hundredths of a percent. */
bool peak_decode_battery(const uint8_t *v, size_t n, bool capacity, float *percent);
bool peak_decode_dabs(const uint8_t *v, size_t n, uint32_t *total);
/* Firmware as letters or as text; "" for nothing. Returns out. */
char *peak_decode_firmware(const uint8_t *v, size_t n, char *out, size_t cap);

/* ---- Lorax ---------------------------------------------------------------------- */

#define PEAK_LORAX_WAIT_MS 1500
#define PEAK_LORAX_SENDS 4
#define PEAK_LORAX_PAYLOAD 125      /* until the device says otherwise      */
#define PEAK_LORAX_VALUE_MAX 1024   /* the longest value read               */
#define PEAK_LORAX_PATH_MAX 120
#define PEAK_LORAX_TRUNCATE 0x04    /* the value ends where the data ends   */

typedef struct peak_lorax {
    bt_host *bt;
    const peak_log *log;
    uint16_t command; /* value handles */
    uint16_t reply;
    uint16_t seq;     /* of the next command */
    uint16_t payload; /* the most bytes of opcode and body in one command, and
                       * of data in one reply                              */
    struct {
        uint32_t commands, resends, unanswered, late, refused;
    } count;
} peak_lorax;

/* A new connection: sequence numbers start at 0, the limit at its default. */
void peak_lorax_begin(peak_lorax *lx, bt_host *bt, const peak_log *log, uint16_t command,
                      uint16_t reply);
/* Seed, unlock, limits. */
int peak_lorax_unlock(peak_lorax *lx);
void peak_lorax_answer(const uint8_t seed[16], uint8_t answer[16]);
/* Opcode and body may take this much, given the limit and the MTU. */
size_t peak_lorax_room(const peak_lorax *lx);

/* Read a value from its start, in parts where one reply does not hold it.
 * A value longer than cap is cut to cap. */
int peak_lorax_read(peak_lorax *lx, const char *path, uint8_t *buf, size_t cap, size_t *len);
/* One part only: for values known to be short. */
int peak_lorax_read_short(peak_lorax *lx, const char *path, uint8_t *buf, size_t cap, size_t *len);
/* Write a whole value: in one command if it fits, else open, write, close. */
int peak_lorax_write(peak_lorax *lx, const char *path, uint8_t flags, const uint8_t *data,
                     size_t len);
/* One small value in one command, sent exactly once. */
int peak_lorax_write_once(peak_lorax *lx, const char *path, const uint8_t *data, size_t len);

int peak_lorax_read_byte(peak_lorax *lx, const char *path, uint8_t *v);
int peak_lorax_read_float(peak_lorax *lx, const char *path, float *v);
int peak_lorax_write_byte(peak_lorax *lx, const char *path, uint8_t v);

/* ---- the device's values ------------------------------------------------------------ */

#define PEAK_MODE_OFF 0
#define PEAK_MODE_IDLE 2
#define PEAK_MODE_START 7
#define PEAK_MODE_ABORT 8
#define PEAK_MODE_BOOST 9

/* Read what the pages show into the snapshot, field by field. A read that
 * fails leaves its field alone; only a lost link ends a poll early (and is
 * the result). The state is read first. */
int peak_read_state(peak_lorax *lx, peak_snapshot *s);
int peak_poll_fast_rest(peak_lorax *lx, peak_snapshot *s); /* all but the state */
int peak_poll_full_rest(peak_lorax *lx, peak_snapshot *s); /* all but the state */
int peak_read_selected(peak_lorax *lx, peak_snapshot *s);
int peak_read_stealth(peak_lorax *lx, peak_snapshot *s);
int peak_read_brightness(peak_lorax *lx, peak_snapshot *s);
int peak_read_lantern(peak_lorax *lx, uint8_t *on);

int peak_read_name(peak_lorax *lx, char *out, size_t cap);
/* BT_ERR_PARAM for an empty one; a long one is cut between characters. */
int peak_write_name(peak_lorax *lx, const char *name);
int peak_read_firmware(peak_lorax *lx, char *out, size_t cap);

/* Start, boost and power off go out once; abort and idle may be repeated. */
int peak_mode_command(peak_lorax *lx, uint8_t mode);
int peak_select_profile(peak_lorax *lx, int n);
int peak_write_stealth(peak_lorax *lx, bool on);
int peak_write_lantern(peak_lorax *lx, bool on);
int peak_write_brightness(peak_lorax *lx, const uint8_t v[4]);

/* How long the present state has lasted, and how long it will in all, in seconds. */
int peak_read_cycle(peak_lorax *lx, float *elapsed, float *total);
/* Onto the cycle that runs. They add up, so each goes out once. */
int peak_add_heat(peak_lorax *lx, float celsius);
int peak_add_time(peak_lorax *lx, float seconds);
int peak_read_lantern_left(peak_lorax *lx, float *seconds);
int peak_write_lantern_time(peak_lorax *lx, float seconds);
int peak_read_charge_limit(peak_lorax *lx, peak_snapshot *s);
int peak_write_charge_limit(peak_lorax *lx, float percent);
int peak_read_ready_mode(peak_lorax *lx, peak_snapshot *s);
int peak_write_ready_mode(peak_lorax *lx, int n); /* -1: off */

int peak_read_profile(peak_lorax *lx, int n, peak_profile *out);
/* BT_ERR_PARAM for a profile outside 0 to 3, an empty name, a NaN. */
int peak_write_profile_name(peak_lorax *lx, int n, const char *name);
int peak_write_profile_temp(peak_lorax *lx, int n, float celsius);
int peak_write_profile_time(peak_lorax *lx, int n, float seconds);
/* What a boost adds to profile n. Into p's boost fields only; a refusal by
 * the device is an answer too: 0, with no_boost set. */
int peak_read_boost(peak_lorax *lx, int n, peak_profile *p);
int peak_write_boost(peak_lorax *lx, int n, float celsius, float seconds);

/* ---- lights ----------------------------------------------------------------------------- */

/* How and where the device keeps a light's colours, as last read. */
typedef struct peak_light_map {
    bool known;
    bool table;        /* table form; else program form                       */
    uint8_t head[8];   /* table form: the light value itself                  */
    uint16_t length;   /* of the value that holds the colours                 */
    uint16_t at;       /* where they start in it                              */
    uint8_t each;      /* bytes per colour: 4 or 3                            */
    uint16_t entries;  /* colours there                                       */
    uint16_t plain;    /* how many of them a plain colour is written to       */
    uint8_t played;    /* 0: holds no run                                     */
} peak_light_map;

/* slot 0 to 3: a profile's light; 4: the lantern's. */
int peak_light_read(peak_lorax *lx, int slot, peak_light *out, peak_light_map *map);
/* Each reads the value again first and writes nothing if it is no longer
 * what map says (PEAK_ERR_CHANGED). */
int peak_light_write_colour(peak_lorax *lx, int slot, const peak_light_map *map, peak_rgb c);
int peak_light_write_run(peak_lorax *lx, int slot, const peak_light_map *map, const peak_rgb *run,
                         int n);
int peak_light_write_tempo(peak_lorax *lx, int slot, const peak_light_map *map, uint8_t tempo);

/* Find the colours in a program-form light. Exposed for the tests. */
bool peak_light_find_program(const uint8_t *v, size_t n, size_t *at, size_t *len, bool *single);

/* ---- remembered devices ------------------------------------------------------------------- */

typedef struct peak_handles {
    uint16_t command, reply, event, version, reply_cccd, event_cccd;
} peak_handles;

typedef struct peak_remembered {
    uint8_t address[6];
    uint8_t address_type;
    bool has_key;
    uint8_t key[16];
    uint16_t ediv;
    uint8_t rand[8];
    uint8_t key_size;
    peak_handles handles; /* command 0: none stored */
} peak_remembered;

/* By last use, the latest first. The device in use, if any, is the first. */
typedef struct peak_store {
    int count;
    bool in_use;
    peak_remembered device[PEAK_REMEMBERED_MAX];
} peak_store;

int peak_store_find(const peak_store *st, const uint8_t address[6], uint8_t address_type);
/* Put a device in front and in use. Returns whether anything changed. */
bool peak_store_commit(peak_store *st, const peak_remembered *d);
/* Remove the device in use. */
void peak_store_forget(peak_store *st);
/* Anything wrong with the file reads as nothing remembered: false. */
bool peak_store_load(peak_store *st, const char *path);
bool peak_store_save(const peak_store *st, const char *path);

/* ---- the link ------------------------------------------------------------------------------- */

typedef enum peak_outcome {
    PEAK_CONNECTED,
    PEAK_NO_CONTROLLER,
    PEAK_NOTHING_HEARD,   /* no device of any kind              */
    PEAK_NO_PUFFCO,       /* devices, but no Puffco among them  */
    PEAK_CHOICE,          /* a list for the user to choose from */
    PEAK_UNREACHABLE,
    PEAK_NEEDS_PAIRING,
    PEAK_NO_SERVICE,
    PEAK_UNLOCK_REJECTED
} peak_outcome;

const char *peak_outcome_name(peak_outcome o);

typedef enum peak_step {
    PEAK_STEP_OPENING,
    PEAK_STEP_REOPENING,
    PEAK_STEP_SCANNING,
    PEAK_STEP_CONNECTING,
    PEAK_STEP_ENCRYPTING,
    PEAK_STEP_PAIRING,
    PEAK_STEP_SERVICE,
    PEAK_STEP_UNLOCKING
} peak_step;

typedef struct peak_link {
    bt_host *bt;
    const peak_log *log;
    void *arg;
    void (*step)(void *arg, peak_step step); /* may be NULL */
    peak_store *store;

    /* the result of the last scan */
    peak_found found[PEAK_FOUND_MAX];
    int found_count;
    int heard; /* distinct devices, Puffco or not */

    /* the connected device */
    peak_lorax lorax;
    peak_found peer;
    char name[PEAK_DEVICE_NAME_MAX + 1];
    char firmware[PEAK_FIRMWARE_MAX + 1];
    bool bonded;        /* it can be reached again without pairing     */
    bool store_changed; /* the last connect changed what is remembered */
    int left_handle;    /* of a link an earlier run left up; -1: none, or seen to */
} peak_link;

void peak_link_init(peak_link *l, bt_host *bt, const peak_log *log, peak_store *store);
/* Scan and list: PEAK_CHOICE, or why not. Closes a link that is up. */
peak_outcome peak_link_offer(peak_link *l);
/* Connect to a device the user chose; no scan. */
peak_outcome peak_link_pick(peak_link *l, const peak_found *pick);
/* The device in use; without one, scan: a single Puffco is taken, several
 * are PEAK_CHOICE. */
peak_outcome peak_link_connect(peak_link *l);
void peak_link_close(peak_link *l);

/* ---- Extra Bright: peak_bright.c ------------------------------------------------ */

#define PEAK_BRIGHT_DEVICES 8

typedef struct peak_bright_device {
    uint8_t address[6];
    bool on;
    struct {
        uint8_t n; /* 0: nothing kept */
        peak_rgb run[PEAK_RUN_MAX];
    } was[PEAK_LIGHTS]; /* the colours chosen, for lights that were given paler ones */
} peak_bright_device;

typedef struct peak_bright {
    int count;
    peak_bright_device device[PEAK_BRIGHT_DEVICES];
} peak_bright;

peak_rgb peak_brighter(peak_rgb c);
/* NULL: none, and make was false. */
peak_bright_device *peak_bright_of(peak_bright *b, const uint8_t address[6], bool make);
void peak_bright_load(peak_bright *b, const char *path); /* no file, or a bad one: empty */
bool peak_bright_save(const peak_bright *b, const char *path);

/* ---- the session -------------------------------------------------------------------------------- */

/* A line for bt.log alone; a bt_log_fn whose argument is the session. */
void peak_session_bt_line(void *session, const char *line);

#endif
