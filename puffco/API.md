# The backend, for whoever connects the pages to it

One header, `puffco/peak.h`, holds everything the pages use. It includes only `stdbool.h`, `stddef.h` and `stdint.h`,
and works from C and C++. Every name begins with `peak_` or `PEAK_`.

Contents: 1 in short, 2 files to build, 3 starting, 4 the host's hooks, 5 threads, 6 the snapshot, 7 commands,
8 what comes back after a command, 9 statuses, 10 helpers and constants, 11 tests without a worker, 12 running against
the simulator.

---

## 1. In short

```c
#include "peak.h"

static peak_session *session;
static peak_snapshot snap;

void app_init(void)
{
    peak_host host = {NULL, my_log, my_clock, phone_dir(), "FruitDabs 2.1"};

    session = peak_session_new(&host);
    if (session && peak_session_start_console(session) != 0)
        /* no worker: show that, and go on without a backend */;
}

void app_tick(void)                          /* the pages' thread */
{
    if (peak_change(session) != snap.change) {
        peak_read(session, &snap);
        redraw();
    }
}

void on_start_pressed(void)
{
    if (snap.link == PEAK_LINK_ONLINE && !peak_post_kind(session, PEAK_CMD_START))
        /* the queue is full: nothing was sent */;
}
```

The backend starts no heat cycle on its own and never sends a start, a boost or a power-off twice. A start happens only
because `PEAK_CMD_START` was posted while the device was online.

## 2. Files to build

| Build | Sources | Include paths | Libraries |
|---|---|---|---|
| PS5 | `bt/bt_core.c` `bt/bt_gap.c` `bt/bt_att.c` `bt/bt_smp.c` `bt/bt_crypto.c` `bt/bt_usb.c` `bt/bt_usb_ps5.c`, `puffco/sha256.c` `puffco/peak_values.c` `puffco/peak_mood.c` `puffco/peak_lorax.c` `puffco/peak_device.c` `puffco/peak_light.c` `puffco/peak_store.c` `puffco/peak_link.c` `puffco/peak_session.c` `puffco/peak_console.c` | `bt`, `puffco` | `-lpthread` (no `-lm`: the SDK has none, and none is needed) |
| PC, pages without a worker | the same without `bt/bt_usb_ps5.c` and `puffco/peak_console.c` | `bt`, `puffco` | `-lpthread -lm` |
| PC, with the simulated Peak Pro | the line above and `sim/sim_core.c` `sim/sim_periph.c` `sim/sim_peak.c` | `bt`, `puffco`, `sim` | `-lpthread -lm` |

- The pages' own files need only `puffco` on their include path. `bt` is for compiling the backend's files.
- Language: `-std=gnu11`. Clean under `-Wall -Wextra` with gcc 13 and the SDK's clang.
- `peak_session_start_console` exists only in `puffco/peak_console.c`. Code shared with a PC build must leave the call
  out there (`#ifdef`, or a file of its own).

## 3. Starting

| Call | What it does |
|---|---|
| `peak_session *peak_session_new(const peak_host *host)` | Makes the session. Opens nothing, reads no file, starts no thread. `host` may be NULL; it is copied, its strings too. NULL comes back only when memory is out. |
| `int peak_session_start_console(peak_session *ps)` | Opens the logs, loads the remembered devices and starts the worker on the console's Bluetooth chip. 0, or -1 when the thread could not be started; the session can still be read and posted to then, but nobody takes the commands. Returns at once: the chip is opened by the worker, and only when there is something to do. |
| `int peak_session_start(peak_session *ps, const struct bt_transport *tp)` | The same on another transport, the simulator's. Call one of the two, once. |
| `void peak_session_end(peak_session *ps)` | Closes the link properly, ends the worker, frees the session. **It waits for the worker's present step, up to half a minute in the worst case.** For tests and for an orderly exit, not for the pages' thread. An app that must go at once posts `PEAK_CMD_DISCONNECT` and waits a moment for the link to leave `PEAK_LINK_ONLINE`. One that was killed leaves its link up in the controller, and the Puffco silent: `link.txt` holds the handle while a link is up, and the next start closes that link first. |

After starting, the worker goes back to the device in use if there is one. With none it leaves the chip alone and says
"No Puffco in use. Scan to find yours."

## 4. The host's hooks

```c
typedef struct peak_host {
    void *arg;                                  /* handed to all of them */
    void (*log)(void *arg, const char *line);   /* the app's log, one line without a line break */
    double (*clock)(void *arg);                 /* the clock the pages' tick receives, in seconds */
    int (*take_chip)(void *arg, char *who, size_t cap);  /* may we have the Bluetooth chip? */
    void (*give_chip)(void *arg);               /* it is closed, others may have it */
    const char *folder;                         /* the app's folder */
    const char *app;                            /* name and version, for bt.log */
} peak_host;
```

- **All of them are called from the worker's thread.** The host's log call is safe for that. Give `clock` only a
  function that is safe there too.
- `clock` is used for one thing, `cycle_start`, so that the pages can subtract it from their own time. It must be the
  same clock as the tick's. Without it `cycle_start` is on the transport's clock, which is no use to the pages.
- In `folder` the backend keeps `puffcos.txt` (`PEAK_STORE_FILE`: the remembered devices with their keys, mode 0600) and
  `bt.log` (`PEAK_LOG_FILE`: every Bluetooth step; moved to `bt.old.log` at a start when over 2 MB). For a moment there
  is a temporary file while the first is being replaced. It touches nothing else there, reads no setting, and migrates
  nothing. Without a folder nothing is kept and each start begins with no remembered device.
- `take_chip` and `give_chip` share the chip with other apps. The worker asks before it opens the chip: 0, it is ours; 1,
  another app has it, whose name goes to `who`; negative, nobody can say, and the chip is used all the same and never given
  back. While it is someone else's the worker opens nothing and asks again every 2 s without end. It closes the chip and
  gives it back when nothing needs it: not connected, no try due within 5 s, and no list waiting for a choice (60 s at
  most); and at the session's end. Both NULL: the chip is always ours and stays open once opened.
- Any pointer may be NULL.

## 5. Threads

- These may be called from the pages' thread at any time. Each takes a lock for microseconds and none waits for
  Bluetooth: `peak_post`, `peak_post_kind`, `peak_change`, `peak_read`, `peak_set_on_screen`, `peak_on_screen`,
  `peak_waiting`.
- The helpers of section 10 keep no state and may be called from any thread.
- `peak_session_new`, the start calls and `peak_session_end` belong to one thread, with nobody else using the session.
- `peak_take` and `peak_publish` are for tests without a worker. With a worker running they take its commands away and
  are overwritten by it.
- The worker calls nothing of the host's except the hooks of section 4.

## 6. The snapshot

`peak_read(ps, &snap)` copies all of it at once, consistent in itself (about 1.2 KB). `peak_change(ps)` returns the change counter for nothing but a lock; the counter moves only when something in
the snapshot differs.

| Field | Type, unit | Until it is known |
|---|---|---|
| `change` | change counter | |
| `link` | `PEAK_LINK_IDLE`, `PEAK_LINK_BUSY` (scanning or connecting), `PEAK_LINK_ONLINE` | idle |
| `status` | text, up to 63 bytes | `""`: show a starting text |
| `in_use_by` | the app that has the chip while the worker waits for it, up to 31 bytes, cleaned | `""`: not waiting |
| `name` | UTF-8, up to 47 bytes, cleaned | `""`: no Puffco yet |
| `firmware` | up to 15 bytes, such as `AR` | `""` |
| `address` | 6 bytes, least significant first | valid while `name` is set |
| `battery` | percent, 0 to 100 | `PEAK_HAVE_BATTERY` |
| `charge` | `PEAK_CHARGE_` number | `PEAK_HAVE_CHARGE` |
| `state` | `PEAK_STATE_` number | `PEAK_HAVE_STATE` |
| `heater` | degrees Celsius | `PEAK_HAVE_HEATER` |
| `target` | degrees Celsius; below 1: none | `PEAK_HAVE_TARGET` |
| `profile` | 0 to 3; higher: one of Puffco's own | `PEAK_HAVE_PROFILE` |
| `profile_temp`, `profile_time`, `profile_name` | °C, seconds, text; of the profile in use, as the device would heat now | `PEAK_HAVE_PROFILE_TEMP`, `_TIME`, `_NAME` |
| `stealth` | 0 or 1 | `PEAK_HAVE_STEALTH` |
| `brightness[4]` | base, mid, glass, logo; 0 to 255 | `PEAK_HAVE_BRIGHTNESS` |
| `chamber` | `PEAK_CHAMBER_` number | `PEAK_HAVE_CHAMBER` |
| `dabs` | lifetime total | `PEAK_HAVE_DABS` |
| `dabs_base` | this session's dabs are `dabs - dabs_base` | `dabs_base_valid` |
| `lantern` | on or off | false |
| `cycle_start` | host clock, seconds: when "at temperature" began | 0: no cycle at temperature |
| `cycle_length` | seconds, with whatever was added | 0: unknown |
| `cycle_told` | both are the device's own count; else an estimate: the profile's time from the moment it was seen at temperature, plus the time added here | false |
| `dabs_left` | on this charge, the device's own guess | `PEAK_HAVE_DABS_LEFT` |
| `to_full` | seconds until it is charged; 0: not charging, or it does not say | `PEAK_HAVE_TO_FULL` |
| `charge_limit` | percent at which charging stops | `PEAK_HAVE_CHARGE_LIMIT` |
| `ready_mode` | 0 to 3: the profile that starts by itself when the device is lifted off its Power Dock; -1: off | `PEAK_HAVE_READY_MODE` |
| `lantern_left` | seconds until the lantern goes out by itself | 0: it does not say |
| `extra_bright` | the lights were given paler colours; `lights[]` has the ones chosen | false |
| `profiles[4]` | `name`, `temp` (°C), `time` (s) | `.valid` |
| `profiles[4]` | `boost_temp` (°C added), `boost_time` (s added) | `.has_boost`; `.no_boost`: the device has no such setting |
| `lights[5]` | profiles 0 to 3, then `PEAK_LIGHT_LANTERN`; see below | `.readable` |
| `pair_failed` | true while the last attempt is one that failed as it does when the device is not in pairing mode; cleared by the next attempt | false |
| `offer`, `found_count`, `found[6]` | counter; the last scan's list, strongest first | count 0 |
| `save`, `save_ok` | counter; the last save's result | |
| `ready`, `low_battery` | counters, see "Notifications" | |

- Ask for the `PEAK_HAVE_` bits with `peak_has(&snap, PEAK_HAVE_BATTERY | PEAK_HAVE_CHARGE)`, true when all are there.
  The bits, `profiles[].valid`, `lights[].readable` and the two cycle fields start afresh with every connection and after
  a forget.
- **After a drop the last values stay in the snapshot.** Hide them by `link`.
- The profiles, then the lights, then the boost settings are read one at a time after the connection, so they arrive over the first seconds. Each one
  moves the change counter.

**A light:** `colour` (the first colour it plays), `steady` (all the same), `played` (1 to 32 colours; 0: it holds no run
and takes one plain colour only), `run[]` (the first `played` entries), `has_tempo`, `tempo`.

- `peak_light_mood(&l)`: 0 to 9, or `PEAK_MOOD_CUSTOM` for a run this app did not make.
- `peak_light_takes_mood(&l)`: whether a mood can be set. Grey the moods out when false, and the tempo when
  `has_tempo` is false.

**A found device:** `name` ("Puffco" when it was heard without one), `rssi` in dBm, `remembered`, `address`: the two bytes
to show are `address[1]` and `address[0]`.

**Notifications.** `ready` goes up once when a cycle is seen to come to temperature (not for one that was already there
when the link came up); check that `state` still is `PEAK_STATE_ACTIVE` before showing it. `low_battery` goes up at 15 % or
less on battery, and again only after a charge or 20 %. Remember the counters you have handled and compare. To run the
rules on snapshots of your own, use `peak_watch_step` with a zeroed `peak_watch`; it returns `PEAK_EVENT_READY` and
`PEAK_EVENT_LOW_BATTERY` bits. Use one way or the other, not both.

## 7. Commands

`peak_post_kind(ps, kind)` for those without parameters, `peak_post(ps, &cmd)` for the others. Zero the command first. Both
return false, and drop it, when 16 are waiting or the kind is not one of these.

| Kind | Fields | Effect |
|---|---|---|
| `PEAK_CMD_OFFER` | | Disconnect, scan, list. Takes 4 to 15 s. Ends by moving `offer`. |
| `PEAK_CMD_PICK` | `pick` = an entry of `found[]` | Connect to it; it becomes the device in use when that works. |
| `PEAK_CMD_RESUME` | | The list was left: back to the device in use, if any. Harmless when online. |
| `PEAK_CMD_CONNECT` | | The device in use, else scan and take it if there is exactly one, offer if there are more. When online it reconnects. |
| `PEAK_CMD_DISCONNECT` | | And stay disconnected. |
| `PEAK_CMD_FORGET` | | Forget the device in use and its key. Ask twice before. |
| `PEAK_CMD_START` `_BOOST` `_STOP` | | The heat cycle. A boost adds the heat and time the profile in use says, only at temperature; on a device without those settings, or that refuses them, it is the button's own boost. |
| `PEAK_CMD_ADD_HEAT` | `temp`, °C | Onto the cycle that runs, only at temperature, to `PEAK_HOTTEST_C` at most. Sent once, never again if the answer is lost. |
| `PEAK_CMD_ADD_TIME` | `time`, seconds | The same. |
| `PEAK_CMD_SELECT` | `profile` 0 to 3 | Make it the profile in use. |
| `PEAK_CMD_STEALTH` | | Toggle, from the last value read. |
| `PEAK_CMD_BRIGHTER` `_DIMMER` | | Up or down by 51, between 13 and 255, all four lights. |
| `PEAK_CMD_LANTERN` | `time`, seconds, or 0 | Toggle. On: it goes out after `time`; 0 leaves that to the device. |
| `PEAK_CMD_LANTERN_TIME` | `time`, seconds from now | For a lantern that is on; else nothing happens. |
| `PEAK_CMD_CHARGE_LIMIT` | `percent`, `PEAK_LIMIT_MIN` to 100 | |
| `PEAK_CMD_READY_MODE` | `profile` 0 to 3, or `PEAK_READY_OFF` | The device then heats **by itself** when it is lifted off its Power Dock. |
| `PEAK_CMD_EXTRA_BRIGHT` | | Toggle. Rewrites all five lights, a few seconds; not while it heats. The colours chosen are kept in `bright.txt`, and come back when it is switched off. |
| `PEAK_CMD_POWER_OFF` | | Ask twice before. No reconnecting afterwards. |
| `PEAK_CMD_SAVE` | `profile`, `parts`, and what they name | Below. |
| `PEAK_CMD_LANTERN_LIGHT` | `colour`, `mood` 0 to 9 | Mood 0: one plain colour. |
| `PEAK_CMD_LANTERN_TEMPO` | `tempo` | |
| `PEAK_CMD_RENAME` | `name` | The device's own name, cut to 29 bytes. Not while it heats. `name` in the snapshot follows. |

- Everything from `PEAK_CMD_START` down needs the device. Posted while offline, or for a connection that has ended
  since, **it is dropped**: a press never takes effect minutes later on another connection.
- A pick, resume, offer, connect, disconnect or forget is done in the order posted; a later one replaces what is still
  waiting to be retried. One posted during a scan or a connect attempt waits for that to end.
- `peak_set_on_screen(ps, true)` when the app comes to the front, false when it leaves: every second and every 10 s
  instead of every 5 s and every 30 s. Off at the start. During preheat it is every second either way.

**A save:**

```c
peak_command c;

memset(&c, 0, sizeof c);
c.kind = PEAK_CMD_SAVE;
c.profile = 2;
c.parts = PEAK_SAVE_NAME | PEAK_SAVE_TEMP | PEAK_SAVE_LIGHT;     /* exactly what differs */
snprintf(c.name, sizeof c.name, "%s", name);
c.temp = 251.5f;                                                 /* Celsius; PEAK_SAVE_TIME: c.time, seconds */
c.colour = colour;
c.mood = PEAK_MOOD_BREATHE;                                      /* never PEAK_MOOD_CUSTOM */
peak_post(session, &c);                                          /* PEAK_SAVE_TEMPO: c.tempo */
```

Two more parts: `PEAK_SAVE_BOOST` writes `c.boost_temp` and `c.boost_time` (brought into `PEAK_BOOST_TEMP_MIN_C` to `_MAX_C`
and `PEAK_BOOST_TIME_MIN_S` to `_MAX_S`), and `PEAK_SAVE_RUN` puts a light back colour by colour from `c.run[]` and
`c.run_count` (1 to 32, stretched to what the light plays), for a run this app did not make. Use it in place of
`PEAK_SAVE_LIGHT`, not with it.

Temperature and duration are brought into 204.44 to 326.67 °C and 15 to 120 s. The name is cut at a whole character. It
stops at the first part that fails. If it is the profile in use it is selected again so that the device heats by it.

## 8. What comes back after a command

- **A save** always moves `save`, with `save_ok`: also when it was refused, failed, or was dropped for want of a connection.
  The one exception is `peak_post` returning false: then nothing was queued and nothing will come. Remember `snap.save`
  when posting and wait for it to differ.
- A light written by a save, or by a lantern command, is read back and published in `lights[]` before that (also when the
  write was refused because the light had been changed by another app). The profile is read back too.
- **A lantern command** has no counter: compare `lights[PEAK_LIGHT_LANTERN]` with what was asked for. It may equal what
  was there before (a refusal while heating changes nothing but the status), so keep the time limit the pages have.
- **An offer** always moves `offer` once, with a count of 0 when nothing was found or the scan could not be made. While the
  chip is still being waited for (up to 30 s, or for as long as `in_use_by` names another app) it does not move yet.
- A start is followed by a reading of the state at once, so the pages see the preheat within a fraction of a second.
- Everything else shows in its field and in `status`.

## 9. Statuses

Shown as they are. They are whole sentences in English, at most 63 bytes, without line breaks.

| When | Text |
|---|---|
| Nothing to do | `No Puffco in use. Scan to find yours.` |
| On the way | `Starting Bluetooth...` `Bluetooth was lost. Opening it again...` `Scanning... Wake the Puffco with its button.` `Connecting...` `Connected. Securing the link...` `Pairing...` `Opening the Puffco's service...` `Unlocking the Puffco...` |
| Online | `Connected` and `Connected, but not paired for good: it gave no key` |
| Scan done | `1 Puffco found ...` / `N Puffcos found ...`, `No Puffco among N devices. Wake it and scan again.`, `No Bluetooth device heard at all. Scan again.` |
| Attempt failed | `Puffco out of reach or asleep. Trying again soon.` (or without the second sentence when it is not retried), `Needs pairing: hold its button 6 s until it pulses blue.`, `That device does not answer like a Peak Pro.`, `The Puffco refused the unlock.`, `Bluetooth is in use by NAME.`, `Bluetooth is busy. Trying again in 2 s...`, `Bluetooth could not be opened. See bt.log.` |
| Link ended | `Connection lost. Reconnecting in 5 s...` `Powered off.` `Disconnected.` `Puffco forgotten. Scan to pair it again.` |
| Commands | `Starting...`, then `Heating up.` once its state says so, or `The Puffco did not start heating. Try again.` or `Still in pairing mode. Press its button, then Start.` (`start_failed` goes up by one); `Boosted.` `Stopped.` `Profile N selected.` `Profile N saved.` `Stealth mode on.` `Lantern on.` and so on; failures begin with `Could not`, or say `not saved` or `not set` with the reason |

Do not compare texts in code: every decision can be made from the fields.

What the worker does about a failure by itself: a dropped link is tried again after 5 s; a device in use that does not
answer, every 15 s without end; a chip that cannot be opened, every 5 s six times. After everything else it waits for the
user. "Needs pairing" is not retried: the user must press something on the device first, then post `PEAK_CMD_RESUME` or
`PEAK_CMD_CONNECT`.

## 10. Helpers and constants

| Name | What it is |
|---|---|
| `PEAK_PROFILES` 4, `PEAK_LIGHTS` 5, `PEAK_LIGHT_LANTERN` 4 | counts and the lantern's index |
| `PEAK_PROFILE_NAME_MAX` 31, `PEAK_DEVICE_NAME_MAX` 47, `PEAK_FIRMWARE_MAX` 15, `PEAK_STATUS_MAX` 63, `PEAK_USER_MAX` 31 | bytes, without the end mark; the fields are one longer |
| `PEAK_RUN_MAX` 32, `PEAK_FOUND_MAX` 6, `PEAK_REMEMBERED_MAX` 4, `PEAK_QUEUE_MAX` 16 | the most colours in a run, found devices, remembered devices, waiting commands |
| `PEAK_TEMP_MIN_C` `PEAK_TEMP_MAX_C` `PEAK_TIME_MIN_S` `PEAK_TIME_MAX_S` | 400 and 620 °F in Celsius; 15 and 120 s |
| `PEAK_TEMPO_MIN` 8, `PEAK_TEMPO_MAX` 96, `PEAK_TEMPO_STEP` 4 | what the pages offer; any byte can be written |
| `PEAK_STATE_`, `PEAK_CHARGE_`, `PEAK_CHAMBER_` | the device's own numbers |
| `peak_is_heating(state)` | preheat, active or fade: saves and light changes are refused now |
| `peak_fahrenheit(celsius)` | |
| `peak_rgb`, `peak_rgb_same(a, b)` | a colour; equal or not |
| `PEAK_COLOURS` 10, `peak_colour_name(i)`, `peak_colour_value(i)`, `peak_colour_find(c)` | the presets: name, value, number of exactly this value or -1 |
| `peak_colour_text(c, out)` | the preset's name or `#RRGGBB`; `out` has `PEAK_COLOUR_TEXT` bytes |
| `PEAK_MOOD_OFF` ... `PEAK_MOOD_CANDY`, `PEAK_MOOD_CUSTOM`, `PEAK_MOODS` 10 | the moods; `PEAK_MOODS` counts those that can be chosen |
| `peak_mood_name(m)`, `peak_mood_uses_colour(m)` | name; whether it is made from the chosen colour |
| `PEAK_MOOD_RUN_MIN` 4 | the fewest colours a light must play to take a mood |
| `peak_mood_make(m, base, run, n)` | the run a save would write, for a preview. Use `n = light.played` |
| `peak_run_colour_at(run, n, seconds)` | the preview's colour at a moment, once round in `PEAK_PREVIEW_SECONDS` (8) |

## 11. Tests without a worker

Make a session and do not start it. Nothing is opened or read, and no thread exists. The test plays the worker:

```c
peak_session *ps = peak_session_new(NULL);
peak_snapshot s;
peak_command c;

memset(&s, 0, sizeof s);
s.link = PEAK_LINK_ONLINE;
strcpy(s.name, "Peaky");
s.have = PEAK_HAVE_BATTERY | PEAK_HAVE_CHARGE | PEAK_HAVE_STATE;
s.battery = 80.0f;
s.charge = PEAK_CHARGE_STOPPED;
s.state = PEAK_STATE_IDLE;
peak_publish(ps, &s);              /* the change counter moves by itself; s.change is not used */

... let the pages tick, press something ...

CHECK(peak_take(ps, &c));          /* the oldest command the pages posted */
CHECK(c.kind == PEAK_CMD_START);
CHECK(peak_waiting(ps) == 0);      /* and no other */
CHECK(peak_on_screen(ps));         /* what the pages said last */
peak_session_end(ps);
```

- Set the `have` bit of every field the pages should believe, `valid` on profiles and `readable` on lights.
- Give a light a mood with `peak_mood_make(mood, base, light.run, 32)`, `light.played = 32`, `light.colour = light.run[0]`,
  `light.steady = mood == PEAK_MOOD_OFF`, `light.has_tempo = true`.
- To answer a save: change the snapshot, `s.save++`, `s.save_ok = true`, publish. To answer an offer: fill `found`,
  `found_count`, `s.offer++`, publish.
- Without a worker commands are queued whatever the link state says. That the pages post nothing while offline is theirs
  to see to, and the test's to check.
- `tests/test_pages.c` is a small example.

## 12. Running the pages against the simulated Peak Pro

```c
sim *world = sim_new(1);
sim_peak_config cfg = {.addr = {1, 2, 3, 4, 5, 0xC6}, .addr_type = 1, .name = "Peaky", .form = SIM_PEAK_TABLE};
sim_peak *device = sim_peak_new(world, &cfg);
bt_transport tp = sim_transport(world);

sim_hold_clock(world, true);                 /* before the worker starts */
peak_session_start(ps, &tp);
peak_post_kind(ps, PEAK_CMD_CONNECT);
sim_run(world, 8000);                        /* eight seconds pass for the worker, at once for the test */
...
sim_hold_clock(world, false);
peak_session_end(ps);
sim_free(world);
sim_peak_free(device);
```

Headers `bt_transport.h`, `sim.h`, `sim_peak.h`. With a `clock` hook of its own the test should return `sim_now(world) /
1000.0`. For an interactive PC build, grant real time as it passes: `sim_grant(world, ms)` on every frame. `bt/NOTES.md`
section 7 has the rest; `tests/test_session.c` is the large example.
