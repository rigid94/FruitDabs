# FruitDabs

<img src="icon.png" width="96" alt="FruitDabs icon">

Control a **Puffco Peak Pro** from the in-game phone in GTA VI on a jailbroken PS5, over the PS5's own Bluetooth.
No dongle and no real phone in between. A [FruitBasket](https://github.com/hadobedo/FruitBasket) app.

**2.0 is an entire rewrite.** It has a superior new Bluetooth engine that fixes all the known connection and disconnection
issues of 1.x, new pages, and moving pictures. **2.1** makes its notifications show up everywhere in the game, the TV and
first-person inspect view included.

<img src="screenshot.jpg" alt="FruitDabs on the phone in GTA VI: Home with the Puffco, its profile, battery and bowl">

Not affiliated with Puffco, Rockstar Games, Take-Two or Sony. "Puffco" and "Peak Pro" are named only to say what
the app works with.

## Installing

Send `install-fruitdabs.elf` from the [latest release](https://github.com/rigid94/FruitDabs/releases/latest) to the
console's ELF loader (port 9021) with FruitBasket 0.3.0 or newer running. It takes one of FruitBasket's app slots.

Do not run it next to another PS5 Bluetooth payload (GhostTooth, HearBridge, BlueV...). Only one program can drive the Bluetooth controller the app uses.

## First pairing (once)

1. Turn off Bluetooth on your real phone, or close Puffco's own app, so the Peak Pro advertises.
2. Put the Peak Pro in pairing mode: hold its button about 6 seconds, until it pulses blue.
3. On the in-game phone: **FruitDabs > Scan**, then pick your Puffco from **Puffcos in Range**.

The console keeps the Puffco's key. From then on the app reconnects by itself when it starts and whenever the
Puffco comes back in range.

## Using it

| Tab | What's there |
|---|---|
| **Home** | A moving picture of a Peak Pro inside a ring of light. The ring, the band along the device's foot and its glass take the color of the profile in use; a mood light's colors go round the ring. Under it the name, what the Puffco is doing, the profile in use with **Start** (**Scan** while no Puffco is connected), **Boost** and **Stop Heating** side by side, the battery and the bowl's temperature. Then the connection: Rename, Switch Puffco, Disconnect, Forget, Power Off |
| **Profiles** | The four profiles on the Puffco, each with a dot in its light's color, its temperature and time, and a ring round the one in use: choose one to switch to it. **Edit Profiles** |
| **Lights** | Lantern on / off, its color, its mood light and the mood's tempo, brightness, stealth mode |
| **Stats** | Lifetime dabs, dabs a day, a chart of the last 14 days, today, streaks, this session. Firmware and chamber. **°F / °C**, **Shortcuts on / off** |

- **The heat screen:** while the Puffco heats up, Home's picture becomes a dial that fills as the temperature
  climbs, with the temperature over it. At temperature it turns to vapor and counts the time down, and a cycle that
  runs to its end finishes with a burst. **Cheers!** shows as it comes up to temperature, **Enjoy!** at the end. While the app looks for a Puffco it shows a radar.
- **Behind the ring,** across the whole screen: slow ribbons of light at rest, fire and embers that climb with the
  temperature while it heats, and at temperature clouds and waves coming off the ring, all in the light's colors.
- **Start** goes out only when it is pressed alone, with Home on screen: a press that comes within a third of a
  second of another one is dropped, and the status says so. It isn't taken in the first second and a half after a Puffco connects either, when the
  press may have been meant for **Scan**. The page opens with the selector on the picture, where
  Cross does nothing.
- When the Puffco reaches temperature the game shows a **Ready to Dab** notification and 3 seconds later **Cheers!**,
  with the phone open or put away.
- A battery at 15% or less gets one **Time to charge it** notification per discharge.
- While the game hides its own display (watching the TV, or first-person inspect view), it would hold notifications back
  and play them all afterwards. They come as the PS5's own popup then, and also if FruitBasket's game notifications are off.
- **Scan** opens **Puffcos in Range** at once: it says it is scanning, then lists the Puffcos it heard,
  the strongest signal first, with a row to scan again. Back out without picking and the app returns to the Puffco
  in use.
- **Emoji in a Puffco's name** are drawn by the app, on Home and in **Puffcos in Range**: the game's fonts have
  none (they come out as boxes). A name shows its text, then up to four of its emoji after it, in the order they
  were typed. Profile names show their text only.
- **Rename This Puffco** opens the PS5's keyboard and saves the name on the Puffco itself, up to 29 characters (fewer
  with emoji or accents). Not while it heats.
- **Switch Puffco** does the same while connected. The app remembers up to four Puffcos it has paired with (the
  list says **Paired**), so going back to one needs no pairing mode. **Forget This Puffco** drops only the one in
  use, and asks for a second press within 3 seconds. So does **Power Off**.
- **Edit Profiles** (Profiles): step through the four profiles with Left / Right, change the temperature
  (400-620 °F, in steps of 5 °F or 2 °C) and the time (0:15-2:00, in steps of 5 s) the same way, and rename one
  with the PS5 keyboard. **Mood Light** steps through the moods, **Tempo** sets how fast a mood plays, and
  **Color** opens the color wheel. Nothing is written until **Save to the Puffco**, and leaving the page drops what wasn't saved. A save waits for a running
  heat cycle to end.
- **The color wheel:** Hue, Saturation and Brightness with Left / Right (hold for bigger steps of hue), ten
  presets, **Save** and **Cancel**. A marker on the wheel follows what you pick. For a profile, Save takes the
  color back to the editor; for the lantern it writes it.
- **Mood Lights** (a profile's in the editor, the lantern's on Lights): Left / Right on **Mood Light** steps
  through **Off** (one color), **Breathe**, **Shift** and **Duo**, which are made from the light's own color, and
  **Rainbow**, **Sunset**, **Ocean**, **Aurora**, **Ember** and **Candy**, which bring their own colors. In the
  editor the profile's dot plays the mood you are on. The lantern's mood is written a second after your last
  press, so stepping past a few writes only the one you stop on. Picking a color keeps Breathe, Shift and Duo
  going in the new color and turns the others off.
- A mood light from Puffco's app that is none of these shows as **Custom** and stays as it is until you choose another. FruitDabs
  writes a mood as a run of colors, as many as the Puffco says the light plays. A Puffco that keeps a light as a
  single color with no run (the newer lamp programs do, until a mood light is set on it in Puffco's app) says so
  instead of taking a mood.
- **Tempo** (under Mood light, in the editor and on Lights) is the number the Puffco keeps with each light for
  how fast its mood plays, in steps of 4 from 8 to 96. Puffco's own moods use 26 to 65. FruitDabs shows the
  number as the Puffco has it and changes that one byte and nothing else. Only a Puffco that keeps its lights in
  color tables has it where FruitDabs can set it; on another the row shows "--".
- **Dabs a day** are counted on the console: the Peak Pro only keeps a total, so a day's dabs are what the total
  went up by while the app saw it. What it went up by while the app was away is shared out over the days since.
  The history is `history.txt` in the app's folder.
- **Shortcuts** (Stats, off until you turn them on), for when the phone is put away: press the left stick in and
  hold one more button, nothing else, for a second. L3 + Square starts a heat cycle, L3 + Circle stops it and
  L3 + Cross boosts. The row shows the three buttons as shapes while the shortcuts are on. They need a game version
  FruitBasket's address table covers.
- **Time left** is an estimate. The Peak Pro doesn't report it, so the app counts down the profile's time from when
  the cycle reaches "Ready to dab".

## If something's off

| Status | Meaning / fix |
|---|---|
| *Bluetooth is busy. Trying again in 2 s...* | Something else holds the PS5's Bluetooth controller, often an older copy of the app on its way out. It is tried for half a minute |
| *Bluetooth could not be opened. See bt.log.* | It stayed busy. Stop any other Bluetooth payload, then Scan |
| *Bluetooth was lost. Opening it again...* | The controller went away (seen after the console sat idle). The app opens it again by itself |
| *No Puffco among N devices. Wake it and scan again.* | Press its button so it's awake (pairing mode the first time), then scan again |
| *Needs pairing: hold its button 6 s until it pulses blue.* | The Puffco wants a pairing: pairing mode, then Scan. The card beside Scan asks *Is it in Pairing Mode?* |
| *Still in pairing mode. Press its button, then Start.* | In pairing mode a Peak Pro accepts Start and doesn't heat. The app takes it out of pairing mode after pairing and before each Start; this one stayed in it |
| *The Puffco did not start heating. Try again.* | It accepted Start, and four seconds later it still wasn't heating |
| *Puffco out of reach or asleep. Trying again soon.* | The app keeps trying every 15 seconds |
| *That device does not answer like a Peak Pro.* | It connected to something that isn't a Peak Pro. **Forget This Puffco** and scan again |
| *The Puffco refused the unlock.* | Its firmware may use another unlock key; `bt.log` says more |

Logs, over FTP: `/data/fruitbasket/apps/fruitdabs/fruitdabs.log` (the app), `bt.log` beside it (every Bluetooth
step and every device each scan heard) and `/data/fruitbasket/phoned/phoned.log` (FruitBasket).

The pairing keys are kept in `puffcos.txt` in the app's folder, in plain text, readable by anything on the console.

## What's new in 2.1.3

- Rebuilt on FruitBasket 0.3.4.

## What's new in 2.1.2

- **Puffcos in Range** opens with the selector on its first row, so the D-pad works at once.

## What's new in 2.1.1

- Rebuilt on FruitBasket 0.3.3.

## What's new in 2.1

- Notifications now show while you watch the in-game TV or look at something in first-person inspect view. The game hides
  its own notifications there, so FruitDabs uses the PS5's popup for as long as that lasts.
- Fixed old notifications playing one after another when you left the TV.
- **Cheers!** comes 3 seconds after **Ready to Dab**, so each gets its own notification.
- The L3 + Square shortcut says **Heating Up** instead of Starting.

## What's new in 2.0

### Bluetooth and connection

- A new Bluetooth engine, Puffco link and simulator, all written for 2.0.
- Fixed a Puffco hanging up about 30 seconds after it connected, sometimes in the middle of a heat cycle. FruitDabs now
  gives it the Bluetooth timing it asks for, also when the request itself gets lost.
- Fixed a Puffco showing as out of reach after FruitDabs was updated or restarted. It reconnects right away.
- Fixed the first Start after pairing doing nothing. The Puffco was still in pairing mode, where it accepts Start and
  doesn't heat.
- When the PS5's Bluetooth is busy, it tries again every 2 seconds instead of every 5.
- A pairing that fails asks "Is it in Pairing Mode?" beside the Scan button.

### Home

- A moving picture of a Peak Pro in a ring of light that takes the color, or the mood light, of the profile in use.
- While it heats, a dial that fills with the temperature over it, and at temperature a countdown. A moving background
  across the whole screen changes with it.
- **Cheers!** when it's ready, also as a notification, and **Enjoy!** at the end.
- **Scan** takes the place of **Start** when nothing is connected, and opens the list of Puffcos at once. **Boost** and
  **Stop Heating** are buttons of their own.
- **Rename This Puffco** saves a new name on the Puffco. Emoji in names show up.
- **Heating Up** shows only when the Puffco really heats, and Boost says so when there's nothing to boost.
- **Start** has to be pressed alone, so it can't go out by accident. **Forget This Puffco** asks twice.

### Profiles, lights and stats

- Mood lights for the four profiles and the lantern: Breathe, Shift, Duo, Rainbow, Sunset, Ocean, Aurora, Ember and
  Candy, with their tempo.
- A color wheel with hue, saturation, brightness and presets, for the profiles and the lantern.
- Each profile has a dot in its light's color.
- A Stats tab with lifetime dabs, dabs a day, a 14-day chart and streaks.
- The L3 shortcuts show their buttons as shapes.

### Looks

- A new home icon and a new drawing of the Peak Pro.
- Labels are in Proper Case, and text that was cut off fits.

### Fixed while testing 2.0

These came up in the 2.0 test builds, before this release:

- Scan and Start were ignored after a Puffco was picked from the list.
- Scan didn't open **Puffcos in Range** after a Puffco was forgotten or disconnected.
- The Bluetooth timing fix missed requests that got lost on the way. FruitDabs now sets the timing itself when it
  hears none within 2 seconds.
- Start could go out when the press was meant for Scan, just as a Puffco connected.
- Home said Heating Up while the Puffco was still in pairing mode and not heating.
- A pairing that failed didn't say why.
- Boost said it had boosted with nothing heating.
- Home's picture and the light ring stood still and ignored the profile's color.
- Home's pictures were choppy. They now draw at about 20 frames a second.
- Another app's picture showed for a moment as FruitDabs opened.
- The Battery and Bowl cards were cut off at the bottom.
- The card for no Puffco had its text cut off and an empty spot for its icon.
- The Lantern and Stealth switches couldn't be selected.
- Emoji in a Puffco's name came out as boxes.
- The L3 shortcuts' buttons didn't show at all.
- The separate Scan & Connect row is gone, since the Scan button does the same.

**Coming from 1.x:** each Puffco has to be paired once more, because the pairings are kept in a new file.

## What it does

- Finds a Puffco by its Bluetooth company id, whatever its owner named it.
- Several Puffcos: a list of the ones in range, up to four remembered pairings, switching between them.
- The Profiles tab: all four profiles with name, temperature and time, switching, and an editor for temperature,
  time, name and light color.
- Lights: lantern color, mood lights for the lantern and the profiles with their tempo, brightness as one
  Left / Right row.
- Notifications: ready to dab, low battery, and what a shortcut did.
- Shortcuts for when the phone is put away, °F / °C, this session's dab count, firmware shown as letters.
- Recovers when the Bluetooth controller can't be opened or its handle goes stale.
- Its own home icon, which the game also shows on the app's notifications.
- Pictures drawn on the console as they are shown: the Puffco on Home with its lights and the ring of light, the heat
  screen, the radar, the color wheel, the chart of dabs a day, the profiles' color dots.
- A history of dabs a day, with streaks.
- Any color for a light, not only presets.

## How it works

```
GTA VI phone -- FruitBasket (phoned) --UDP-- FruitDabs --USB--> PS5 Bluetooth chip, controller 0 --BLE--> Peak Pro
                                             app.c, puffco/ (Lorax), bt/ (HCI, SMP, GATT)
```

- **Bluetooth:** the PS5's wireless chip is one USB device with two controllers. Controller 1 is the DualSense and
  is never touched. The app talks raw HCI to controller 0, the layout GhostTooth documented. It never sends HCI
  Reset and never detaches the kernel driver, which keeps polling the same pipes and takes some packets; the app
  keeps reads queued and retries every step, and it checks the USB descriptor shows exactly that two-controller
  chip before sending anything.
- **Pairing:** LE legacy "Just Works" with bonding. The long-term key is kept in the app's folder, so reconnects
  only re-encrypt.
- **Puffco control:** the Lorax protocol, with the unlock, paths and units taken from
  [PuffcoBLE](https://github.com/Fr0st3h/PuffcoBLE)'s working client.

## What is tested

- On a PC (`make test`): the Bluetooth host, the Lorax client, the link and the thread that keeps it, against a simulated
  PS5 controller and simulated Peak Pros: packets the kernel takes (up to 35 % lost), a lost connection, a stale
  link, a forgotten pairing, a controller that is taken away, and both forms a Peak Pro keeps its lights in. AES-128,
  the pairing math and SHA-256 match the published test vectors.
- On a PC (`make ui-test`): every page against FruitBasket's desktop phone, with the test in the backend's place: the
  Start rules, a heat cycle, the editor, the color wheel, the lights, the history and the list of Puffcos. It also
  draws every state of the moving pictures and checks their BC7 against FruitBasket's decoder.
- On a PS5 (GTA VI 01.002.001, FruitBasket 0.3.1), with two Peak Pros: scanning, pairing, switching between the two,
  reconnecting, heat cycles that run to their end and ones that are stopped. With the one that keeps its lights in color
  tables also: boost, the L3 shortcuts, saving a profile's name, temperature, time, mood and tempo, the lantern, brightness,
  stealth mode, renaming, °F / °C, power off, and the notifications.
- Not tried on a console: a Bluetooth controller that goes away, as it can in rest mode, and setting a color on a Peak Pro
  that keeps its lights as lamp programs. Both have run in the simulator.

## Building

Needs FruitBasket's source (v0.3.4) next to this folder as `../FruitBasket`, or `FRUITBASKET` set to it, the
[PS5 payload SDK](https://github.com/ps5-payload-dev/sdk) v0.50, clang/lld 18, and Python 3 with numpy and Pillow.
The emoji are drawn at build time from the Noto Color Emoji font on the build machine (Debian / Ubuntu:
`fonts-noto-color-emoji` and `unicode-data`).

```
make            build/fruitdabs.elf
make release    build/install-fruitdabs.elf   (the installer: send this one)
make test       the Bluetooth tests
make ui-test    the pages' tests, and build/hero/sheet.png
```

On Windows, in WSL: `sh wsl-build.sh release` (it looks for the SDK in `/opt/ps5-payload-sdk` and FruitBasket in
`../fruitbasket-v0.3.4-official`). `build.ps1` runs the same targets in Docker.

## What is in here

| | |
| --- | --- |
| `app.c`, `layout.py` | the phone's pages, the notifications, the shortcuts and the history of dabs |
| `hero.c` | the moving pictures, drawn in C, and the BC7 encoder that sends them |
| `emoji.c`, `tools/emoji.py` | the emoji in a name: which they are, and their pictures (made at build time) |
| `puffco/` | everything about the Puffco: the Lorax protocol, its profiles and lights, scanning and pairing, the thread that keeps the link. `API.md`: what the pages use of it |
| `bt/` | the Bluetooth LE host on the PS5's controller: USB, HCI, pairing, GATT. `NOTES.md`: how to use it |
| `sim/` | the simulated controller and Peak Pro for the PC tests |
| `tests/`, `backend.mk` | the tests; `test_ui.c`: the pages |
| `tools/make_icon.py` | `icon.png` and `hero.png` from `hero.c`'s drawing of the device (`make art`); the drawing is our own |
| `tools/preview.sh` | FruitBasket's preview of every page, as HTML |

## Credits

- **FruitBasket** and its SDK: [hadobedo / Nicks_Works](https://github.com/hadobedo/FruitBasket), GPLv3.
- **Lorax protocol** details: [PuffcoBLE](https://github.com/Fr0st3h/PuffcoBLE) by
  Fr0st3h, and puffco-peak-control by magikh0e. Battery and target paths cross-checked against
  [puff-studio](https://github.com/SoyMilkIsOk/puff-studio) and [puffco-py](https://github.com/SoyMilkIsOk/puffco-py)
  by SoyMilkIsOk.
- **PS5 Bluetooth controller layout:** GhostTooth's published notes.
- **PS5 payload SDK:** [ps5-payload-dev/sdk](https://github.com/ps5-payload-dev/sdk).
- **Emoji:** [Noto Color Emoji](https://github.com/googlefonts/noto-emoji) by Google, SIL Open Font License 1.1.
  The build draws them from the font; no font file is in this repository.

## License

GPL-3.0, the same as FruitBasket (see [LICENSE](LICENSE)).
