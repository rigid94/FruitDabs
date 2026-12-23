/*
 * The Peak Pro backend, as the pages see it. This is the only header the
 * pages need.
 *
 * The session owns the Bluetooth controller on a thread of its own. The
 * pages post commands and copy a snapshot; neither ever waits for
 * Bluetooth. See API.md for the rules and for examples.
 */
#ifndef PEAK_H
#define PEAK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct bt_transport; /* bt/bt_transport.h: the console's chip or the simulator */

/* ---- sizes ------------------------------------------------------------- */

#define PEAK_PROFILES 4          /* stored heat profiles, numbered 0 to 3     */
#define PEAK_LIGHTS 5            /* the profiles' lights, then the lantern's  */
#define PEAK_LIGHT_LANTERN 4     /* the lantern's index among the five        */
#define PEAK_PROFILE_NAME_MAX 31 /* bytes of UTF-8, without the end mark      */
#define PEAK_DEVICE_NAME_MAX 47
#define PEAK_RENAME_MAX 29 /* bytes a new device name may have */
#define PEAK_FIRMWARE_MAX 15
#define PEAK_STATUS_MAX 63
#define PEAK_USER_MAX 31 /* the name of another app that has the chip */
#define PEAK_RUN_MAX 32          /* the most colours a light plays            */
#define PEAK_FOUND_MAX 6         /* the most Puffcos one scan lists           */
#define PEAK_REMEMBERED_MAX 4
#define PEAK_QUEUE_MAX 16        /* commands waiting for the worker           */

/* What the device accepts; a save is brought into these ranges. */
#define PEAK_TEMP_MIN_C 204.44f  /* 400 F */
#define PEAK_TEMP_MAX_C 326.67f  /* 620 F */
#define PEAK_TIME_MIN_S 15.0f
#define PEAK_TIME_MAX_S 120.0f
#define PEAK_BOOST_TEMP_MIN_C 0.5555556f /* 1 F  */
#define PEAK_BOOST_TEMP_MAX_C 20.0f      /* 36 F */
#define PEAK_BOOST_TIME_MIN_S 1.0f
#define PEAK_BOOST_TIME_MAX_S 60.0f
/* What the pages offer for a tempo. */
#define PEAK_TEMPO_MIN 8
#define PEAK_TEMPO_MAX 96
#define PEAK_TEMPO_STEP 4

/* ---- the device's own numbers ------------------------------------------ */

/* Operating state. Other values: connected, state unnamed. */
enum {
    PEAK_STATE_OFF = 3,
    PEAK_STATE_SLEEP = 4,
    PEAK_STATE_IDLE = 5,
    PEAK_STATE_TEMP_SELECT = 6,
    PEAK_STATE_PREHEAT = 7,
    PEAK_STATE_ACTIVE = 8, /* at temperature */
    PEAK_STATE_FADE = 9,
    PEAK_STATE_SHOW_VERSION = 10,
    PEAK_STATE_SHOW_BATTERY = 11,
    PEAK_STATE_PAIRING = 13
};

/* Charge state. 0 and 1 are charging, 2 full on the charger, 3 and above
 * running on battery. */
enum {
    PEAK_CHARGE_BULK = 0,
    PEAK_CHARGE_TOPPING_UP = 1,
    PEAK_CHARGE_FULL = 2,
    PEAK_CHARGE_STOPPED = 3,
    PEAK_CHARGE_DONE = 4
};

/* Chamber type. */
enum {
    PEAK_CHAMBER_NONE = 0,
    PEAK_CHAMBER_STANDARD = 1,
    PEAK_CHAMBER_3D_XL = 2,
    PEAK_CHAMBER_3D = 3
};

static inline float peak_fahrenheit(float celsius) { return celsius * 1.8f + 32.0f; }

/* A heat cycle is running: no profile, light or tempo is written now. */
static inline bool peak_is_heating(int state)
{
    return state >= PEAK_STATE_PREHEAT && state <= PEAK_STATE_FADE;
}

/* ---- colours and moods --------------------------------------------------- */

typedef struct peak_rgb {
    uint8_t r, g, b;
} peak_rgb;

static inline bool peak_rgb_same(peak_rgb a, peak_rgb b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

#define PEAK_COLOURS 10 /* Red, Orange, Yellow, Green, Teal, Cyan, Blue, Purple, Pink, White */

const char *peak_colour_name(int index); /* "" outside 0 to 9 */
peak_rgb peak_colour_value(int index);   /* white outside 0 to 9 */
int peak_colour_find(peak_rgb c);        /* the preset of exactly this value, or -1 */
/* The preset's name, or "#RRGGBB". Returns out. */
#define PEAK_COLOUR_TEXT 8
char *peak_colour_text(peak_rgb c, char out[PEAK_COLOUR_TEXT]);

enum {
    PEAK_MOOD_OFF, /* one colour, no movement */
    PEAK_MOOD_BREATHE,
    PEAK_MOOD_SHIFT,
    PEAK_MOOD_DUO,
    PEAK_MOOD_RAINBOW,
    PEAK_MOOD_SUNSET,
    PEAK_MOOD_OCEAN,
    PEAK_MOOD_AURORA,
    PEAK_MOOD_EMBER,
    PEAK_MOOD_CANDY,
    PEAK_MOOD_CUSTOM /* a run this app did not make: shown, never generated */
};
#define PEAK_MOODS 10         /* the ones that can be chosen: 0 to 9    */
#define PEAK_MOOD_RUN_MIN 4   /* a light that plays fewer takes no mood */
#define PEAK_PREVIEW_SECONDS 8.0

const char *peak_mood_name(int mood);       /* "" outside 0 to 10 */
bool peak_mood_uses_colour(int mood);       /* Off, Breathe, Shift, Duo */
/* Make a run of n colours (1 to 32; 4 and more for a mood other than Off).
 * False, and nothing written, for a mood or a length that cannot be made. */
bool peak_mood_make(int mood, peak_rgb base, peak_rgb *run, int n);
/* The colour of a run at a moment: once round in 8 s, blending between
 * neighbours. Any time goes, negative included. */
peak_rgb peak_run_colour_at(const peak_rgb *run, int n, double seconds);

/* One of the five lights, as read from the device. */
typedef struct peak_light {
    bool readable;   /* false: not read yet, or kept in a form we do not know */
    bool steady;     /* every colour it plays is the same                     */
    bool has_tempo;  /* the tempo can be set                                  */
    uint8_t tempo;
    uint8_t played;  /* colours it plays, 1 to 32; 0: it holds no run and can
                      * take one colour only                                  */
    peak_rgb colour; /* the first one */
    peak_rgb run[PEAK_RUN_MAX];
} peak_light;

/* Which mood a light shows: 0 to 10. An unreadable light is Off. */
int peak_light_mood(const peak_light *light);
static inline bool peak_light_takes_mood(const peak_light *light)
{
    return light->readable && light->played >= PEAK_MOOD_RUN_MIN;
}

/* ---- the snapshot --------------------------------------------------------- */

typedef enum peak_link_state {
    PEAK_LINK_IDLE,   /* no link, nothing in progress         */
    PEAK_LINK_BUSY,   /* a scan or a connect attempt is running */
    PEAK_LINK_ONLINE
} peak_link_state;

/* Bits of peak_snapshot.have: which fields have been read on this
 * connection. A field without its bit holds nothing. */
enum {
    PEAK_HAVE_BATTERY = 1 << 0,
    PEAK_HAVE_CHARGE = 1 << 1,
    PEAK_HAVE_STATE = 1 << 2,
    PEAK_HAVE_HEATER = 1 << 3,
    PEAK_HAVE_TARGET = 1 << 4,
    PEAK_HAVE_PROFILE = 1 << 5,
    PEAK_HAVE_PROFILE_TEMP = 1 << 6,
    PEAK_HAVE_PROFILE_TIME = 1 << 7,
    PEAK_HAVE_PROFILE_NAME = 1 << 8,
    PEAK_HAVE_STEALTH = 1 << 9,
    PEAK_HAVE_BRIGHTNESS = 1 << 10,
    PEAK_HAVE_CHAMBER = 1 << 11,
    PEAK_HAVE_DABS = 1 << 12,
    PEAK_HAVE_DABS_LEFT = 1 << 13,
    PEAK_HAVE_TO_FULL = 1 << 14,
    PEAK_HAVE_CHARGE_LIMIT = 1 << 15,
    PEAK_HAVE_READY_MODE = 1 << 16
};

typedef struct peak_profile {
    bool valid;
    char name[PEAK_PROFILE_NAME_MAX + 1];
    float temp; /* degrees Celsius */
    float time; /* seconds         */
    /* What a boost adds. Read after the profiles and their lights; a
     * device that has no such settings refuses, and no_boost says so. With
     * neither flag they have not been read yet. */
    bool has_boost, no_boost;
    float boost_temp; /* degrees Celsius more */
    float boost_time; /* seconds more         */
} peak_profile;

/* A Puffco heard by a scan. */
typedef struct peak_found {
    uint8_t address[6]; /* least significant byte first: [1] and [0] are the last two shown */
    uint8_t address_type;
    int8_t rssi; /* dBm */
    bool remembered;
    char name[PEAK_PROFILE_NAME_MAX + 1]; /* "Puffco" when it was heard without one */
} peak_found;

typedef struct peak_snapshot {
    uint32_t change; /* goes up whenever anything below changed */

    peak_link_state link;
    char status[PEAK_STATUS_MAX + 1];
    char in_use_by[PEAK_USER_MAX + 1]; /* the app that has the Bluetooth chip while this one waits for it; "": not waiting */
    char name[PEAK_DEVICE_NAME_MAX + 1]; /* "": no Puffco yet */
    char firmware[PEAK_FIRMWARE_MAX + 1];
    uint8_t address[6]; /* of the connected device; valid while name is set */

    uint32_t have; /* PEAK_HAVE_ bits */
    float battery; /* percent, 0 to 100 */
    uint8_t charge;
    uint8_t state;
    float heater;  /* degrees Celsius, now */
    float target;  /* below 1: none */
    uint8_t profile; /* in use: 0 to 3, or one of Puffco's own */
    float profile_temp;
    float profile_time;
    char profile_name[PEAK_PROFILE_NAME_MAX + 1];
    uint8_t stealth;
    uint8_t brightness[4]; /* base, mid, glass, logo */
    uint8_t chamber;
    uint32_t dabs; /* lifetime total */

    bool dabs_base_valid;
    uint32_t dabs_base; /* this session's dabs are dabs - dabs_base */
    bool lantern;

    double cycle_start; /* host clock, when "at temperature" began; 0: none */
    float cycle_length; /* seconds; 0: unknown */
    bool cycle_told;    /* both are the device's own count, not an estimate */

    float dabs_left;    /* on this charge, the device's own guess */
    float to_full;      /* seconds; 0: not charging, or it does not say */
    float charge_limit; /* percent at which charging stops */
    int8_t ready_mode;  /* 0 to 3: the profile that starts when it is lifted off its dock; -1: off */
    float lantern_left; /* seconds until the lantern goes out by itself; 0: it does not say */
    bool extra_bright;  /* white is mixed into the lights; lights[] has the colours chosen */

    peak_profile profiles[PEAK_PROFILES];
    peak_light lights[PEAK_LIGHTS];

    bool pair_failed; /* the last attempt failed the way one does when the device is not in pairing mode */

    uint32_t offer; /* goes up once per finished scan-and-list */
    int found_count;
    peak_found found[PEAK_FOUND_MAX]; /* strongest first */

    uint32_t save; /* goes up once per finished profile save */
    bool save_ok;

    /* Moments worth a notification, as counters that go up by one. Whoever
     * shows "ready" should check that state still is PEAK_STATE_ACTIVE. */
    uint32_t ready;
    uint32_t low_battery;
    uint32_t start_failed; /* a Start was taken, and no heating came of it */
} peak_snapshot;

static inline bool peak_has(const peak_snapshot *s, uint32_t bits)
{
    return (s->have & bits) == bits;
}

/* The two notification rules, for a caller that wants to run them on
 * snapshots of its own. Zero the watch to start; step it with every
 * snapshot in turn; it returns the events that fell due. */
enum { PEAK_EVENT_READY = 1, PEAK_EVENT_LOW_BATTERY = 2 };
typedef struct peak_watch {
    bool state_known;
    uint8_t state;
    bool battery_told;
} peak_watch;
unsigned peak_watch_step(peak_watch *w, const peak_snapshot *s);

/* ---- commands --------------------------------------------------------------- */

typedef enum peak_command_kind {
    PEAK_CMD_NONE,
    /* handled in any state */
    PEAK_CMD_OFFER,      /* scan and list                                  */
    PEAK_CMD_PICK,       /* connect to .pick                               */
    PEAK_CMD_RESUME,     /* the list was left: back to the device in use   */
    PEAK_CMD_CONNECT,    /* the device in use, else scan; one found is taken */
    PEAK_CMD_DISCONNECT,
    PEAK_CMD_FORGET,     /* the device in use */
    /* ignored unless online */
    PEAK_CMD_START,
    PEAK_CMD_BOOST,
    PEAK_CMD_STOP,
    PEAK_CMD_SELECT,     /* .profile */
    PEAK_CMD_STEALTH,    /* toggle   */
    PEAK_CMD_BRIGHTER,
    PEAK_CMD_DIMMER,
    PEAK_CMD_LANTERN,    /* toggle; .time: seconds until it goes out, 0: as the device likes */
    PEAK_CMD_POWER_OFF,
    PEAK_CMD_SAVE,          /* .profile, .parts and what they name */
    PEAK_CMD_LANTERN_LIGHT, /* .colour, .mood */
    PEAK_CMD_LANTERN_TEMPO, /* .tempo */
    PEAK_CMD_RENAME,        /* .name, the device's own */
    PEAK_CMD_ADD_HEAT,      /* .temp, degrees C more, for the cycle that runs */
    PEAK_CMD_ADD_TIME,      /* .time, seconds more, the same */
    PEAK_CMD_LANTERN_TIME,  /* .time, seconds from now until the lantern goes out */
    PEAK_CMD_CHARGE_LIMIT,  /* .percent */
    PEAK_CMD_READY_MODE,    /* .profile, or PEAK_READY_OFF */
    PEAK_CMD_EXTRA_BRIGHT   /* toggle */
} peak_command_kind;

/* What a save contains. */
enum {
    PEAK_SAVE_NAME = 1,  /* .name            */
    PEAK_SAVE_TEMP = 2,  /* .temp            */
    PEAK_SAVE_TIME = 4,  /* .time            */
    PEAK_SAVE_LIGHT = 8, /* .colour and .mood */
    PEAK_SAVE_TEMPO = 16, /* .tempo          */
    PEAK_SAVE_RUN = 32,  /* .run and .run_count: the light's colours one by
                          * one, in place of PEAK_SAVE_LIGHT */
    PEAK_SAVE_BOOST = 64 /* .boost_temp and .boost_time */
};

#define PEAK_READY_OFF 0xFF
#define PEAK_LIMIT_MIN 50 /* percent */
#define PEAK_HOTTEST_C 340.0f /* 644 F, the most Puffco's own app asks for */

typedef struct peak_command {
    peak_command_kind kind;
    uint8_t profile;
    uint8_t parts;
    uint8_t mood;  /* 0 to 9 */
    uint8_t tempo;
    peak_rgb colour;
    float temp; /* degrees Celsius */
    float time; /* seconds         */
    float boost_temp, boost_time;
    float percent;
    uint8_t run_count;            /* 1 to 32; stretched to what the light plays */
    peak_rgb run[PEAK_RUN_MAX];
    char name[PEAK_PROFILE_NAME_MAX + 1];
    peak_found pick; /* address, address_type and name are used */
} peak_command;

/* ---- the session -------------------------------------------------------------- */

typedef struct peak_session peak_session;

/* What the host gives the backend. Copied; any pointer may be NULL. */
typedef struct peak_host {
    void *arg; /* handed to all of them */
    /* One line for the app's log. Called from the worker's thread. */
    void (*log)(void *arg, const char *line);
    /* The clock the pages' tick receives, in seconds. Called from the
     * worker's thread. NULL: the transport's clock. */
    double (*clock)(void *arg);
    /* The Bluetooth chip serves one app at a time. take_chip is asked before
     * the chip is opened: 0, it is ours until give_chip; 1, another app has
     * it, whose name goes to who (cap bytes); negative, nobody can say, and
     * the chip is used all the same. give_chip is called once the chip is
     * closed. Both from the worker's thread. NULL: the chip is always ours. */
    int (*take_chip)(void *arg, char *who, size_t cap);
    void (*give_chip)(void *arg);
    /* Folder for the remembered devices and bt.log. NULL: nothing is kept. */
    const char *folder;
    /* The app's name and version, the first line of each run in bt.log. */
    const char *app;
} peak_host;

#define PEAK_STORE_FILE "puffcos.txt"
#define PEAK_LOG_FILE "bt.log"
#define PEAK_BRIGHT_FILE "bright.txt" /* the colours behind Extra Bright's paler ones */
#define PEAK_LINK_FILE "link.txt" /* there while a link is up, see API.md */

/* A session without a worker: nothing is opened, read or started. NULL only
 * when there is no memory. */
peak_session *peak_session_new(const peak_host *host);
/* Start the worker on this transport (copied). 0, or -1: it could not be
 * started and the session goes on without one. Once per session. */
int peak_session_start(peak_session *ps, const struct bt_transport *transport);
/* The same on the console's own Bluetooth chip. PS5 build only. */
int peak_session_start_console(peak_session *ps);
/* Close the link, end the worker if there is one, free the session. Blocks
 * for as long as the worker's present step takes: for tests and orderly
 * exits, not for the pages' thread. */
void peak_session_end(peak_session *ps);

/* ---- for the pages' thread: none of these blocks ------------------------------- */

/* Queue a command. False: the queue is full, or the command makes no sense;
 * it was dropped. */
bool peak_post(peak_session *ps, const peak_command *cmd);
/* The same for a command without parameters. */
bool peak_post_kind(peak_session *ps, peak_command_kind kind);
/* The snapshot's change counter, to see whether a copy is worth making. */
uint32_t peak_change(peak_session *ps);
/* Copy the snapshot; returns its change counter. */
uint32_t peak_read(peak_session *ps, peak_snapshot *out);
/* Whether the app is on screen; sets the polling pace. Off at the start. */
void peak_set_on_screen(peak_session *ps, bool on);

/* ---- for the pages' tests: a session without a worker --------------------------- */

/* Put this snapshot in place of the present one. The change counter moves
 * on by itself; the one in *s is not used. */
void peak_publish(peak_session *ps, const peak_snapshot *s);
/* Take the oldest command off the queue. False when there is none. */
bool peak_take(peak_session *ps, peak_command *out);
int peak_waiting(peak_session *ps); /* commands in the queue */
bool peak_on_screen(peak_session *ps);

#ifdef __cplusplus
}
#endif

#endif
