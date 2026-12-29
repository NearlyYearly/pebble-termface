# termface

A Linux-terminal styled watchface for the **Pebble Time 2** (`emery`, 200×228, 64 colours).

![page 1](screenshots/emery_page1.png)

Monospace throughout (DejaVu Sans Mono — the font most Linux terminals ship as
their default), dotted leaders between label and value, dashed rules as
separators, and terminal output at the bottom. The text fonts carry the full
Latin-1 range, so a `Besprechung mit Müller` renders as itself rather than
with boxes.

```
 ▭ 78%   ●○○             ✉ 3       status bar: battery, page dots,
 18:00                             notifications, link
 thu 24 sep                        179×47px clock, bright green; weekday + date
 ------------------------------
 steps ............... 8421
 hr ..................... 62
 temp ................ 19°C
 ------------------------------
 up 4 days, 7:12                   time off the charger, as `uptime` prints it
 14:00 Team Standup                the next appointment
```

Up to 1.2.0 the bottom block was a shell prompt: `~$ alarm 06:30` when an
alarm was due, then `~$ _`, or the track and artist playing on the phone.
Up to 1.3.0 a bell in the status bar marked an alarm within the day.
termface no longer shows alarms or what is playing.

## Colours

| Element | Colour |
|---|---|
| Clock | green |
| Date, labels | tiffany blue |
| Values | white |
| Leader dots | dark grey |
| Rules | dark green |
| Current page dot | green |
| Notification badge | yellow |
| Battery at or below the warn / alert threshold | yellow / red |
| Weather older than the stale limit | dark grey |
| Sun and weather from a remembered position | dark grey |

Everything is defined as `COL_*` macros at the top of `src/c/main.c`.

## Build

Everything runs in a container; nothing is installed on the host.

```bash
docker compose build                             # one-off: Pebble SDK image
docker compose run --rm sdk pebble build         # -> build/project.pbw
```

The image is fully pinned in `docker/Dockerfile`: the Debian base and the uv
image by digest, `pebble-tool` and the SDK by version (`PEBBLE_TOOL_VERSION`,
`PEBBLE_SDK_VERSION` build args). Those are the versions this face was last
built and checked with. To move, change the pin, `docker compose build`, and
re-run the emulator screenshots; `latest` is deliberately not used anywhere.

The compose file mounts the host's `/etc/localtime` read-only, so the emulator's
clock and the phone-side sunrise/sunset come out in your time zone.

Try it in the emulator (headless, screenshot to a file):

```bash
docker compose run --rm sdk bash -c \
  'pebble install --emulator emery && sleep 8 && \
   pebble screenshot --emulator emery screenshots/out.png'
```

The emulator's phone side (pypkjs 3.1, shipped with pebble-tool 5.3) hosts the
Pebble app's built-in plugin sources, so the face's real `subscribeToSource`
path runs there. With nothing set, it serves pypkjs's own sample data (two
notifications, a `Design review` event, Palo Alto weather). `emu/plugins.json`
holds this README's sample data instead; point `PYPKJS_PLUGIN_FIXTURES` at it.
The file is watched, so editing it while the emulator runs updates the face —
an empty `"notifications/notification": []` removes the badge. The health
values have their own `emu-*` commands, and taking the emulated watch off the
charger starts the uptime:

```bash
docker compose run --rm -e PYPKJS_PLUGIN_FIXTURES=emu/plugins.json sdk bash -c '
  E="--emulator emery"
  pebble install $E && sleep 12
  pebble emu-battery $E --percent 80 --charging; pebble emu-battery $E --percent 78
  sleep 20                                       # see below
  pebble emu-steps $E 8421; pebble emu-sleep $E 440 --restful 180
  pebble emu-set-timeline-quick-view $E on       # overlay, see below
  pebble emu-tap $E                              # next stat page
  pebble screenshot --no-open $E screenshots/out.png'
```

The order matters. Health values sent in the first seconds after the charger
comes off are dropped, hence the pause, and a charger event wipes injected
sleep whenever it comes, so page 3 shows `sleep --` in any run that touches
the charger. `screenshots/emery_page3.png` comes from a run without one.

To bypass the phone side entirely, `pebble send-app-message` writes the
message keys directly. It wants the numeric key ids from `build/appinfo.json`
(`appKeys`), not the names:

```bash
pebble send-app-message $E \
  --string "10006=Team Standup" "10008=14:00" \
  --int 10001=3
```

The ids follow the order of `messageKeys`, so they shift whenever a key is
added or removed; check `appKeys` after such a change.

After adding a message key to `package.json`, run `pebble clean` once; the
generated `message_keys.auto.h` is otherwise left as it was.

## Install on the watch

The build product is **`build/project.pbw`**. It targets `emery` only, so it
installs on a Pebble Time 2 and nothing else.

### Sideload (simplest)

Copy `build/project.pbw` to the phone by any means — USB, KDE Connect,
Syncthing, mailing it to yourself — and open the file on the phone. Android
offers the Pebble app; it adds the face to your locker and pushes it to the
watch.

### LAN developer connection (best while iterating)

Skips the phone-side file handling entirely; `pebble install` pushes straight to
the watch over the LAN.

In the Pebble app: **Settings -> Connectivity -> "Use LAN developer
connection"**, and toggle it on.

There is no separate "Developer Mode" toggle in the current app — that was the
old one. The app does not show you an IP either; use the phone's own Wi-Fi
address (Android: Settings -> About phone -> Status -> IP address). A connected
watch shows a small developer-board icon on its card while the connection is
live.

```bash
docker compose run --rm sdk pebble install --phone 192.168.1.x
```

The phone listens on **port 9000** (a plain WebSocket, no authentication — which
is why the app itself warns to use it only on networks you trust). If you are
not sure of the phone's address, scan for the open port once the toggle is on:

```bash
for i in $(seq 1 254); do
  (timeout 0.3 bash -c "</dev/tcp/192.168.1.$i/9000" 2>/dev/null \
     && echo "phone at 192.168.1.$i") &
done; wait
```

The container reaches the LAN through Docker's default bridge, so no special
networking is needed as long as the phone is on the same network as this
machine.

### App icon and preview picture

The pbw carries a **menu icon** (`resources/images/menu-icon.png`, a terminal
prompt glyph) declared with `"menuIcon": true`. The build wires it into the app
binary header — `icon_resource_id = 1` — which is the field the Pebble app reads
out of a sideloaded pbw, and it is what the watch shows in its app list.

Note the limit: **25x25 is the hard maximum.** The build refuses anything
larger with

```
menuIcon resource 'IMAGE_MENU_ICON' exceeds the maximum allowed dimensions of (25, 25)
```

(despite the SDK header describing the field as "a 32x32 icon" — that comment is
stale).

**The large preview tile in the phone app is a different thing, and a sideloaded
pbw cannot supply it.** In the app, a watchface tile renders
`screenshotImageUrl`, which is only ever populated from an app store listing;
for a sideloaded app it is null and the tile stays blank. Getting a picture
there means publishing:

```bash
docker compose run --rm sdk pebble login
docker compose run --rm sdk pebble publish
```

The assets are ready in `store/` — `screenshot_emery.png` (a real 200x228
emulator capture) and `icon_48x48.png` / `icon_80x80.png` / `icon_144x144.png`.

### After installing

- Pick it on the watch: long-press the current face, or set it from the Pebble
  app's watchface list.
- **Settings**: Pebble app -> Apps -> termface -> Settings (clock and date
  size, page timeout, weather unit, refresh and stale limits, battery colour
  thresholds) — see [Settings](#settings).
- **Permissions**: the Pebble app asks once for the ones the face declares —
  see [Permissions](#permissions). Declining one only empties its row.

## Where the data comes from

| Field | Source | Works offline | iOS |
|---|---|---|---|
| Time, weekday, date | `localtime` + `TickTimerService` | yes | yes |
| Steps | `HealthService` (`HealthMetricStepCount`) | yes | yes |
| Heart rate | `HealthService` (`HealthMetricHeartRateBPM`) | yes | yes |
| Battery, charging | `BatteryStateService` | yes | yes |
| Bluetooth `!bt` warning | `ConnectionService` | yes | yes |
| Uptime (time off the charger) | `BatteryStateService`, unplug time in persistent storage | yes | yes |
| Temperature, sky | phone plugin `weather/location`, else Open-Meteo | no | yes |
| Sunrise / sunset | computed on the phone from its location | no network | yes |
| Next calendar event | phone plugin `calendar/event` | no | yes |
| Notification count | phone plugin `notifications/notification` | no | **no** |

### Heart rate cannot be verified in the emulator

`boards/qemu_emery/defconfig` sets `CONFIG_HRM_STUB=y`, so the emulator has no
heart-rate sensor and the `hr` row always reads `--` there. Real hardware
(`boards/obelix/defconfig`) has `CONFIG_HRM_GH3X2X=y` — a Goodix GH3x2x PPG
sensor — so it should read on a watch, but that is untested here.

`pebble emu-heart-rate` exists, but the emulator firmware in SDK 4.33.1 had
the stub and ignored it. PebbleOS turned the stub into a QEMU driver on
2026-10-06, yet with SDK 4.44, which this face is built with, the row still
reads `--` a minute after an injected reading. The face takes the value from
`health_service_peek_current_value()`, which may only change while the
firmware is sampling the sensor, so that is not conclusive either way.

Note the developer hardware-information page lists "Heart Rate Monitor: No" for
Pebble Time 2. The firmware disagrees: `board_obelix.c` includes
`<pbl/drivers/hrm/gh3x2x.h>` and wires up a real `HRMDevice`.

One more thing the emulator cannot show: `pebble emu-bt-connection --connected
no` does not reach the app's connection handler (still true with SDK 4.44), so
the `!bt` warning stays unverified there. Everything else in this README was
captured from the emulator.

### The important caveat

**PebbleOS does not expose the notification count to watchfaces.** There is no
C API for it — see
[PebbleOS issue #2121](https://github.com/coredevices/PebbleOS/issues/2121),
still open. Anything that displays it gets it from the phone.

`src/pkjs/index.js` tries two sources, in order:

1. **Pebble app plugins** (see [Permissions](#permissions)). The app ships
   built-in `weather/location`, `calendar/event` and, on Android,
   `notifications/notification` sources that a watchface can
   subscribe to from its PKJS. Through the plugins, the temperature *and* the
   sky row (high/low, condition) come from the app's own weather, and nothing
   on this face talks to any service at all.
2. **Open-Meteo**, for temperature and sky only, when no weather plugin has
   answered for two refresh intervals. No API key, no account. The only thing
   that leaves the phone is a coarse (2-decimal) latitude/longitude. Celsius or
   Fahrenheit is a setting; the plugin's unit, by contrast, follows the Pebble
   app's own imperial/metric setting.

Sunrise and sunset need neither: they are computed on the phone from the same
coarse location with the standard sunrise equation (good to a minute or two).

**When the phone has no position.** Every successful fix is remembered on the
phone, rounded to two decimals, in the face's own `localStorage`. If a later
request fails — no network positioning, no GPS fix indoors — the sun and
Open-Meteo are computed for that remembered position instead, and the rows
filled that way are drawn grey, because after travelling they describe the
place you left. How long a remembered position may be used is a setting
(7 days by default; "never" switches it off). The next real fix restores the
normal colours. Some companion apps keep a cache of their own, but Rockpool's,
for one, is lost whenever its background service restarts.

Whatever is unavailable is never sent, and the watch collapses the
corresponding row — the notification badge disappears, temperature shows
`--`.

### Phone to watch

All of it travels over one AppMessage queue in `src/pkjs/index.js`:

- **Strings are clipped on the phone** to the watch's buffer sizes (event
  title 31 bytes, sky 19, and so on), on a character boundary, so a long
  meeting title can never overflow the inbox and be dropped. The watch
  clips the same way on receipt, so a cut never splits a multi-byte character.
  Emoji are stripped outright: the watch fonts have no glyphs for them.
- **Only changed values are sent**, and a failed send backs off from 1 s to a
  minute, so a watch out of range costs one retry a minute rather than one a
  second.
- **The watch drives the clock.** It sends `READY=1` every *refresh interval*
  minutes (a setting) and `READY=2` once after it starts; the latter makes the
  phone resend everything it has, so a watch reboot does not leave `--` in the
  rows until the next change. The watch also persists temperature, sky and
  sun, with a timestamp, so they survive a restart without the phone.
- **Stale weather is dimmed.** Once no temperature or sky update has arrived
  for the *stale after* setting, both rows turn grey rather than passing off
  yesterday's reading as current.

### The plugin sources

Up to Pebble app 1.18 the plugins were experimental and had to be switched on
under **Settings → Debug → Use experimental plugins**. Since **2.0** they are
on for everyone and there is no toggle.

`notifications/notification` is an **Android-only** built-in. On iOS the badge
will simply never appear; weather, sun and the event still work.

### Permissions

From Pebble app **1.16.0.4** on, only a pbw with `"manifestVersion": 2` may
subscribe to plugin sources. An older (legacy) pbw is refused with *Using
plugins needs "manifestVersion": 2 in appinfo.json*, and every plugin-fed row
stays empty; Open-Meteo still fills the temperature. termface is version 2
since 1.2.0, and the pinned SDK 4.44 carries the field into the pbw as is.

A version 2 app gets only what `usesPermissions` in `package.json` declares,
and the app asks you to approve each one once:

| Permission | For |
|---|---|
| `Location` | sunrise/sunset, Open-Meteo, the weather plugin |
| `Internet`, `api.open-meteo.com` only | the Open-Meteo fallback |
| `Calendar` | the next event |
| `Notifications` | the badge (the app always asks for this one) |

Any other host is refused by the phone, so
adding a web request means adding its domain here too; `pebble logs` warns
in the emulator about any request the phone would refuse.

**Health.** Since app 2.0 the watch can also refuse an app the health data
(steps, heart rate, distance, calories, active minutes, sleep). That is
enforced for apps whose binary carries SDK version 5.113 or later; termface's
says 5.110 (SDK 4.44), so its `health` capability keeps it working
unless you switch on the app's permission enforcement for older apps, in
which case it gets a health toggle. An SDK new enough to stamp 5.113 refuses
to build an app that uses health without `"Health"` in `usesPermissions`, so
that entry goes in with the SDK bump that needs it.

### About Gadgetbridge

Gadgetbridge **cannot run alongside the official Pebble app** — only one app can
hold the watch's Bluetooth connection at a time, so Gadgetbridge is a
replacement for the Pebble app rather than an addition to it.

You don't need it here: the official app is what provides the plugin sources
this watchface reads. Gadgetbridge does implement
PebbleKit, so a companion-app route would be possible there too, but it is not
what this face is built against.

## Stat pages

The stat block has three pages. A **tap or wrist flick** cycles forward, and
the face returns to page 1 by itself after 15 seconds, so a glance always shows
the default. Three dots in the status bar show which page is up. They sit
in the middle of the bar; when the right-hand side is wide (`!bt` next to 10+
notifications) they centre in the space that is left, and shrink if that is
still too narrow.

| Page 1 - now | Page 2 - context | Page 3 - the day |
|---|---|---|
| `(typical)` + today's steps | `w39` + next event time | `dist` (km or miles) |
| `hr` | next event title, full width | `kcal` (active calories) |
| `temp` | condition + high/low | `active` (active minutes) |
| footer: `up` + next event | `sun` (sunrise/sunset) | `sleep` |

![page 1](screenshots/emery_page1.png) ![page 2](screenshots/emery_page2.png) ![page 3](screenshots/emery_page3.png)

**Page 1 keeps the footer; pages 2 and 3 drop it** and spend the freed
~48px on four taller rows in the 20px face (page 1 stays at 18px). Their row
height is computed at runtime to fill whatever the clock and date leave
(`rows4_h`, clamped to 17-30px), so a larger clock shrinks the rows rather than
pushing them off the screen.

### The footer

Page 1 ends with two lines of terminal output. The first is how long the watch
has been off the charger, printed the way procps `uptime` prints it: `12 min`,
`7:12`, `1 day, 12 min`, `4 days, 7:12`. The face notes the moment the charger
comes off and keeps it in persistent storage, so the count survives a restart
of the face. It reads `--` while the watch is on the charger. The firmware does not
tell an app when it was last charged, so after a fresh install the count starts
when the face first runs and is exact from the next charge on. If the charger comes off while another
app is open, the count starts when the face comes back.

The second line is the next appointment, start time first (`14:00 Team
Standup`, or `all day Quarterl…` for a long all-day title), or `--` when there
is none. It is the same event page 2 shows.

### The step row

Page 1's step row carries its own context: the label is the **typical** step
count for this point in the day
(`health_service_sum_averaged(..., HealthServiceTimeScopeDaily)`), the value is
today's actual - `(7200) .... 8421`, 11 of 16 columns at 18px. Until Pebble
Health has built up history the label falls back to plain `steps`, which is
what the emulator shows;
`screenshots/variants/page1_with_average.png` shows the populated form.

### The width budget

Text size on those pages is limited by the **longest row**, not by vertical
space. Measured on the watch (logged at startup as `adv:`):

| Font | Advance | Columns |
|---|---|---|
| 16 | 10px | 18 |
| 18 | 11px | 16 |
| **20** (pages 2-3) | **12px** | **15** |

Page 2 is laid out around those 15 columns:

| Row | Renders as | Columns used |
|---|---|---|
| 1 | `w39 ....... 14:00` | 3 + 5, room to spare |
| 2 | `Team Standup` - no label, full width | 15, then ellipsis |
| 3 | `clear ... 21/14` - the condition is the label | 5 + 5 |
| 4 | `sun 07:24/19:21` | 3 + 11, exactly full |

Two consequences worth knowing:

- **Every weather condition fits.** The longest words are `drizzle` and
  `showers` (7). The high/low reaches 7 characters at double-negative temps, so
  the worst case is exactly 15 - which is why **the sky row carries no degree
  sign**: with `°` the worst case was 16 and would have ellipsised.
  `screenshots/variants/page2_worstcase.png` shows `drizzle -10/-15` rendering
  complete.
- **The event title gets 14 characters** plus an ellipsis, against 8 when it
  shared a row with the time. `Quarterly Planning Review` becomes
  `Quarterly Plan...`.

Notes on the individual rows:

- **The event** comes from the Pebble app's built-in `calendar/event` source,
  which needs the `Calendar` permission (declared in `package.json`). The
  title and the start time travel as separate
  message keys (`CAL_TEXT`, `CAL_TIME`) rather than one string, because a
  locale's start time can itself contain a space ("2:00 PM"). All-day events
  send `all day` as the time.
- **The sky row** comes from the weather plugin when it answers - its `high`,
  `low` and `condition_code` properties, the last collapsed to the same
  vocabulary the Open-Meteo path uses (`sun` -> `clear`, `partly_cloudy` ->
  `fair`, `light_rain` -> `drizzle`, `heavy_rain` -> `rain`, `rain_and_snow`
  -> `sleet`, ...). Without a plugin, Open-Meteo's WMO codes collapse to one
  short word (`clear`, `fair`, `cloudy`, `fog`, `drizzle`, `rain`, `snow`,
  `showers`, `storm`).
- **Sunrise and sunset** are computed on the phone from the coarse location
  (no request, no permission beyond the location already used) and travel as
  minutes after local midnight rather than as text, because PKJS cannot see
  the watch's 12/24h setting: the watch renders `07:24/19:21` or `7:24a/7:21p`
  to match `clock_is_24h_style()`. In polar day or night nothing is sent and
  the row shows `--`.
- **`sleep`** is `HealthMetricSleepSeconds` for today, as `7h 20m`.

### Why paging costs no battery

`accel_tap_service_subscribe()` does not configure hardware. It calls
`accel_session_shake_subscribe()`, which increments a refcount
(`s_shake_subscribers_count`) that the kernel already holds for the motion
backlight, and that Pebble Health's sampling already keeps alive.

On the PT2's LSM6DSO the firmware uses ultra-low-power mode always
("enabled once at init ... and never toggled afterwards") with shake detection
at 12.5 Hz. Datasheet accelerometer current in ULP is 4.4 uA at 1.6 Hz and
9.5 uA at 52 Hz, so ~5.5 uA at 12.5 Hz against 3 uA powered down: a worst case
of +2.5 uA if nothing else were using the sensor, and zero in practice.

Against a ~190 mAh battery (derived from the PMIC config's
`chg_current_ma = 190` commented "190mA = 1C") and the firmware's
`battery_capacity_hours = 400`, that worst case is **0.53%** - about two hours
off a two-week charge.

## Settings

The watchface has a settings page (Pebble app -> Apps -> termface -> Settings),
built with [Clay](https://github.com/pebble/clay).

| Setting | Options | Default |
|---|---|---|
| Clock size | 48 / 56 / 60 / 62 / 64 px | 62 |
| Date size | 18 / 20 / 22 / 24 / 26 / 28 px | 26 |
| Back to page 1 after | 5 / 10 / 15 / 30 / 60 s | 15 s |
| Fahrenheit (Open-Meteo only) | on / off | off (Celsius) |
| Precise location (GPS) | on / off | off |
| Use the last known location for | never / 1 / 7 / 30 days / no limit | 7 days |
| Weather refresh every | 15 / 30 / 60 / 120 min | 30 min |
| Dim weather older than | 1 / 2 / 3 / 6 / 12 h | 3 h |
| Battery yellow at or below | 20 / 30 / 40 / 50 % | 30 % |
| Battery red at or below | 5 / 10 / 15 / 20 % | 15 % |

Every threshold, rate and timeout the face uses is on this page; the
`*_DEFAULT` macros at the top of `src/c/main.c` are only what applies until
the page has been saved once. All values are stored on the watch and survive a
restart and a phone disconnect. The watch range-checks each one, so an
unexpected value is ignored rather than applied.

**Changing a size reflows the whole face.** Nothing below the clock is at a
fixed pixel position: the clock and date are measured at runtime and every row
beneath them is laid out from those measurements; the footer sits in
whatever is left, and the four rows of pages 2 and 3 grow or shrink to fill it.

`screenshots/variants/` has the two extremes side by side.

## Tweaking

- **12/24h** — follows the watch's own setting (`clock_is_24h_style()`).
- **Colours** — the `COL_*` macros at the top of `src/c/main.c`.
- **Adding a size** — add the font resource to `package.json`, then extend
  `time_font_resource()` / `valid_time_size()` (or the date equivalents) in
  `src/c/main.c` and the option list in `src/pkjs/config.js`. The layout needs
  no changes; it measures whatever font it is handed.
- **Spacing** — the `GAP_*` and `H_*` macros in `src/c/main.c`. The stat rows
  lay themselves out from the measured monospace advance width, so the dotted
  leaders re-flow automatically.
- **Adding a tunable** — add a `CFG_*` message key to `package.json`, a select
  to `src/pkjs/config.js`, and a `static int` with a `valid_*()` bound, a
  `PERSIST_*` slot and an `apply_int_setting()` line in `src/c/main.c`.
  Nothing is hardcoded beyond its default.

## Platform support

Built for `emery` (Pebble Time 2) only, since the layout is tuned to 200×228.
To add another platform, add it to `targetPlatforms` in `package.json`, add a
second set of font resources at smaller sizes scoped with `targetPlatforms`, and
scale the `Y_*` constants.

## Layout verification

Measured from emulator screenshots at the default 62/26:

| Element | y | height |
|---|---|---|
| Status bar | 3–15 | 13px (16px digits, icons drawn to match) |
| Clock digits | 26–72 | 47px (179px wide) |
| Date | 82–101 | 20px |
| Stat rows | 115–175 | 3 × 22px |
| Footer, `up` line | 187–201 | 15px |
| Footer, event line | 204–218 | 15px |

Nothing clips at any setting. The footer is always two 17px lines, and it
sets the size limits: the last lit row is 218 of 227 at the default and 222
at 64/28, the tallest setting. The clock stops at 64 for width: `00:00` at 66px touches
both screen edges, and at 68px it wraps.

### Timeline Quick View

The layout is computed against the **unobstructed** height
(`layer_get_unobstructed_bounds()`), and recomputed from the
`UnobstructedAreaService` when Timeline Quick View slides in or out. While the
overlay is up, the stat rows tighten if they must and the second rule and the
footer drop out rather than drawing underneath it; pages 2 and 3 shrink
their four rows to fit. `screenshots/variants/quickview.png` shows page 1 with
the overlay (the emulator draws it as a plain block).

## License

MIT — see [`LICENSE`](LICENSE).

The bundled DejaVu Sans Mono fonts (`resources/fonts/`, version 2.37) are under
their own licence, the Bitstream Vera licence with DejaVu's changes in the
public domain; its text is in
[`resources/fonts/LICENSE`](resources/fonts/LICENSE) and travels with them.
