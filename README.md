# Gaggia Guru

ESP32-WROOM-32U control system for a converted Gaggia Classic Pro espresso machine.
PlatformIO / Arduino firmware with:

- **Wi-Fi manager** – joins a saved network; if none or it fails, starts a setup AP
  (`GaggiaGuru-Setup-XXXXXX`) with a captive portal so you can enter credentials from a phone.
  Credentials are kept in NVS and survive firmware updates.
- **OTA updates, two ways**
  - **ArduinoOTA / espota** – `pio run -e esp32-ota -t upload` from your PC.
  - **Browser upload** – Update tab on the dashboard, or the always-available
    fallback page at `/update` (works even if the filesystem is empty).
- **Async web server** serving a dashboard from LittleFS (`data/`) with live status
  over WebSocket (uptime, heap, RSSI, flash/FS usage, boot partition…).
- **mDNS** – `http://gaggia-guru.local`

> The **-32U** has no PCB antenna — connect an external 2.4 GHz antenna to the u.FL
> connector before powering up Wi-Fi.

## Layout

```
IO_design.md          pin assignments, wiring and signal conditioning (hardware reference)
docs/design_guide.md  dashboard color & design guide (live: follow it for every UI change, keep it updated)
PCB/                  KiCad 10 carrier-board schematic, project symbols and ESP32U footprint
PCB/RelayBoard/       KiCad 10 relay board (lamp relays + valve SSR), shares the PCB/ libraries
platformio.ini        build envs: esp32-serial (USB), esp32-ota (Wi-Fi), native (tests)
partitions.csv        4MB: 2 × 1.5MB OTA app slots, 896KB LittleFS, coredump
include/secrets.h     passwords, optional Wi-Fi creds (git-ignored; copy from secrets.example.h)  ← edit first
include/config.h      hostname, AP name, ports, timings
include/machine_config.h  setpoint/PID defaults, safety limits, control timing
include/io_pins.h     every GPIO: '#define PIN_X n // Name | Type | notes'
scripts/gen_io_pins.py  pre-build: io_pins.h comments → include/io_pins_table.gen.h
scripts/ota_auth.py   esp32-ota upload: takes the OTA password from secrets.h
src/main.cpp          setup/loop; loads forced OFF first, machine control started before Wi-Fi
src/machine.*         control task (own FreeRTOS task + watchdog): pin I/O, logging, status publishing
src/machine_logic.*   state machine, heater/pump PID, safety faults (hardware-free, unit-tested)
src/sensors.*         MAX31855K thermocouple, XDB401 pressure sensor via ADS1115 (pin / I2C I/O)
src/sensor_math.*     MAX31855 frame decoding, voltage -> bar (hardware-free, unit-tested)
src/pump.*            RobotDyn dimmer: zero-cross ISR, full-cycle pulse-skip modulation
src/settings.*        user settings (setpoints, PID gains) in NVS
src/settings_schema.* settings field table, defaults, range checks (hardware-free, unit-tested)
src/pressure_profile.* pressure profiles: data, validation, step runner (hardware-free, unit-tested)
src/profiles_store.*  pressure profiles in NVS + JSON for the web API
src/pid.h             PID controller
src/wifi_manager.*    STA connect, fallback AP, captive DNS, scan, NVS creds
src/ota.*             ArduinoOTA
src/web_server.*      HTTP routes, JSON API, WebSocket, browser OTA
src/io_status.*       read-only pin sampling for /api/io
src/cpu_load.*        per-core CPU load estimate (idle-task loop counting) for the Device status card
test/                 PC unit tests (pio test -e native), see test/README.md
data/                 web UI → LittleFS: index.html (dashboard), settings.html, wifi.html, test.html,
                      update.html, io.html, profile.html (profile editor), shared style.css + app.js, fonts/Inter.woff2,
                      favicon.svg + icon-180.png (tab / home-screen icon)
                      (styled per docs/design_guide.md)
```

## First flash (USB)

1. Create your secrets file and set real passwords in it (`OTA_PASSWORD`, `ADMIN_PASSWORD`,
   `AP_PASSWORD`, optionally `DEFAULT_WIFI_SSID` / `DEFAULT_WIFI_PASS`):
   ```sh
   cp include/secrets.example.h include/secrets.h
   ```
   `include/secrets.h` is git-ignored; the build stops with an error if it is missing.
   The Wi-Fi upload reads `OTA_PASSWORD` from it, so there is nothing to keep in sync.
2. Flash firmware and the dashboard filesystem:
   ```sh
   pio run -e esp32-serial -t upload
   pio run -e esp32-serial -t uploadfs
   pio device monitor
   ```
3. If no Wi-Fi is configured, join `GaggiaGuru-Setup-XXXXXX` (password `AP_PASSWORD`),
   browse to `http://192.168.4.1`, open **Wi-Fi**, pick a network, Save. The device reboots
   onto your network.

## Unit tests (PC, no hardware)

```sh
pio test -e native
```
Runs on the PC with the host compiler (g++ or clang). Covers the control logic and every
software safety fault, sensor decoding, settings validation and the PID. See
[test/README.md](test/README.md). Run it after changing anything in `machine_logic`,
`sensor_math`, `settings_schema` or `pid.h`.

## Updating over Wi-Fi

```sh
pio run -e esp32-ota -t upload      # firmware
pio run -e esp32-ota -t uploadfs    # dashboard files
```
If `gaggia-guru.local` doesn't resolve, set `upload_port` in `platformio.ini` to the IP.
The OTA password comes from `OTA_PASSWORD` in `include/secrets.h`; the environment variable
`GAGGIA_OTA_PASS` overrides it (e.g. when the device still has an older password).

If a filesystem upload fails part-way, the device mounts LittleFS again. If the partition was
already partly overwritten, `/` serves the built-in Wi-Fi setup page instead of the dashboard;
use its **Firmware update** link (or `uploadfs`) to upload `littlefs.bin` again.

Or from the browser: **Update** tab → choose `.pio/build/esp32-serial/firmware.bin`
(or `littlefs.bin` from `pio run -t buildfs`) → Upload. Login is `ADMIN_USER` / `ADMIN_PASSWORD`.

Bump `-DFW_VERSION` in `platformio.ini` to see the new version on the dashboard.

## HTTP API

| Method | Path                           | Auth*  | Description                          |
|--------|--------------------------------|--------|--------------------------------------|
| GET    | `/api/status`                  | –      | Device status JSON (incl. CPU load estimate, control tick timing) |
| WS     | `/ws`                          | –      | Status JSON pushed every 2 s         |
| GET    | `/api/machine`                 | –      | Machine state, temperature, pressure, outputs, fault; `tempPid` / `pressPid` terms (`ff`, `p`, `i`, `d`, `out` in %, null while that PID isn't running) |
| WS     | `/ws` (`"type":"machine"`)     | –      | Machine JSON pushed every 0.5 s      |
| GET    | `/api/settings`                | –      | Settings values, defaults and limits |
| POST   | `/api/settings` (any of the setting keys) | admin | Validate, apply and save settings |
| POST   | `/api/settings/reset`          | admin  | Restore default settings             |
| GET    | `/api/profiles`                | –      | Pressure profiles (names, steps), selected one, limits, Flat pressure |
| POST   | `/api/profiles` `action=select&selected=0..3` / `save&id=1..3&profile=<json>` / `reset&id=1..3` | admin | Pick (refused while brewing), save or reset a pressure profile |
| GET    | `/api/io`                      | –      | Pin names/types (from io_pins.h) + live state |
| GET    | `/test.html` (or `/test`)      | admin  | Output test page (manual heater / pump / valve / lights) |
| POST   | `/api/test` (`action=start`, `update`, `stop`) | admin | Start, drive (and keep alive) or stop the output test |
| GET    | `/api/wifi/scan`               | –      | Nearby networks (async; poll)        |
| POST   | `/api/wifi` (`ssid`, `pass`)   | admin† | Save credentials and reboot          |
| POST   | `/api/wifi/forget`             | admin  | Clear credentials and reboot         |
| POST   | `/api/reboot`                  | admin  | Reboot                               |
| POST   | `/api/update?target=firmware\|fs` | admin | Multipart `.bin` upload (one file), reboots on success; `409` while another update (browser or ArduinoOTA) is running |
| GET    | `/update`                      | admin  | Minimal fallback upload page         |

\* HTTP Basic auth. † Open while in setup-AP mode so first-time provisioning works.

Every POST must also carry the header `X-Guru: 1`, or an `Origin` header equal to the
device's own address; anything else gets `403`. This stops other web pages open in the
same browser from changing settings (cross-site request forgery). The dashboard pages add the
header automatically. The address used must also be one of the device's own names: its IP
address, `gaggia-guru`, or `gaggia-guru` followed by `.local`, `.lan`, `.home`, `.home.arpa`,
`.localdomain` or `.internal`. This blocks DNS rebinding, where another website's name is
pointed at the machine. POSTs sent to any other name, including through a reverse proxy, get
`403`. From a script:

```sh
curl -u admin:PASSWORD -H 'X-Guru: 1' -d coffeeTempC=93 http://gaggia-guru.local/api/settings
```

The server sends no CORS headers, so other sites can't read the API either.

## IO pin map

`include/io_pins.h` lists every usable GPIO of the ESP32-WROOM-32U in 38-pin board order.
Each active line must be:

```c
#define PIN_RELAY_1   4   // RELAY_1 | Digital | drives K1 via Q1
```

- **Type** is one of `Analog`, `Digital`, `Communications`, `Unused`.
- Lines starting with `//` are ignored (flash pins GPIO6–11, and GPIO37/38 which the module lacks).
- `scripts/gen_io_pins.py` parses the comments on every build and fails the build with a
  clear message on a bad type, duplicate GPIO, flash pin or missing comment.
- The dashboard's **IO Status** page shows each pin's name, type, mode (IN/OUT/PERIPH/ANALOG),
  pull-up/down and level (HIGH/LOW), refreshed every second. Reading is non-invasive and the
  page never touches the ADC. Brew pressure is read by the ADS1115 over I²C, so it is shown
  on the dashboard, not here.
  ADC2 pins can't be read while Wi-Fi is on — use ADC1 (GPIO32–39) for analog inputs.

## Machine operation

| Coffee | Steam | State       | Boiler target (thermocouple) | Pump        | Valve  |
|--------|-------|-------------|------------------------------|-------------|--------|
| off    | off   | `IDLE`      | coffee + offset (93 + 7 = 100 °C) | off    | closed |
| on     | off   | `BREWING`   | coffee + offset              | PID to brew pressure (6 bar) | open |
| off    | on    | `STEAM`     | steam (145 °C)               | off         | closed |
| on     | on    | `HOT_WATER` | steam                        | 100 %       | closed |

- **Output test (`TEST`):** the admin-only **Output test** page (linked from IO Status)
  switches the heater, pump (with a duty cycle, default 100 %), valve and both lights by
  hand, and shows the switches, thermocouple, pressure and mains frequency. It starts only
  from `IDLE` with both switches off and ends on Stop, either switch turning on, a fault, a
  firmware update, or 5 s without a keep-alive from the page (it sends one every second;
  closing the page stops it at once). All safety faults stay active; the manual heater is
  held off above 150 °C (2 °C hysteresis) and the pump stops after 120 s until toggled off
  and on. Leaving the test with the Coffee switch on does not start a shot: it must be cycled.
- **Brew Temp Offset** (default 10 °C, range -10 to 20 °C): how much hotter the boiler
  thermocouple reads than the water at the portafilter. The Coffee setting (default 93 °C) is
  the water temperature; in coffee mode the heater PID aims for Coffee + offset and the
  dashboard shows thermocouple − offset, so the reading compares directly with the target.
  While brewing, the PID aims `BREW_TEMP_BIAS_C` (1 °C, machine_config.h) higher still to
  make up for the incoming cold water; the shown target and ready light don't change.
  Steam and hot water ignore the offset. Safety checks always use the thermocouple; the
  dashboard's Thermocouple row shows the raw reading and target.

- **Dashboard graph pressure line:** Settings → Dashboard graph → "Always Show Pressure in
  Graph" (default off). Off, the pressure line is drawn only while brewing, like the target line.
- **Pressure profiles** (dashboard picker under the Machine graph: Flat, Profile 1–3; saved,
  locked while brewing, used from the next shot). Flat holds the Brew pressure setting as
  before. Each profile (edited from Settings → Pressure profiles) has a name (20 characters)
  and 1–8 steps run in order from the start of the shot. A step targets its **End Bar**; with
  **Start Bar** ticked the target jumps to Start Bar and ramps linearly to End Bar over the
  step's **Time**. A step ends **at End Bar** (pressure within 0.2 bar of it, approached from
  either side) and/or **at time**, whichever ticked condition comes first; with neither it
  runs until the shot ends. After the last step its End Bar is held. The running shot keeps
  its profile even if it is edited meanwhile; the pump feed-forward and the graph's target
  line follow the profile target. Defaults: one 6 bar step, no time limit. Stored in NVS
  separately from the settings, so Settings → Reset to defaults keeps them.
- **Feed-forward** (Settings; defaults Brew FF 1 %, Steam FF 3 %, pump 12 % per bar): a heater power added to the boiler PID
  for its steady heat loss, **Brew FF** in coffee mode and **Steam FF** in steam / hot water
  (0–100 %), and a pump power added while brewing of **FF % per bar** × the pressure target
  (0–20 %/bar). Anti-windup: the I term is limited so that P + I + D stays within
  ±`TEMP_I_LIMIT_PCT` (boiler, 50 %) / ±`PRESS_I_LIMIT_PCT` (pressure, 50 %) in
  machine_config.h; the feed-forward isn't counted. For example with a 50 % band, P = +10
  lets I range from −60 to +40 and P = −10 from −40 to +60, so I can go negative after an
  overshoot. If P + D alone is outside the band (e.g. during warm-up) I is held at 0. The
  output is still clamped to 0–100 %.
- **Lights:** the active mode's light comes on once the temperature is within ± the **Ready
  band** of its target, then stays on (overshoot included) until it drops more than the band
  below the target (setting, default 4 °C, range 0.5 to 10 °C; one band for both lights).
  Switching from steam to coffee, the Coffee light waits for the boiler to cool into the band.
  Both blink on a fault.
- **Coffee switch arming:** if the Coffee switch is on at power-up (or after an update),
  it is ignored until turned off and on again. The pump also stops after 120 s of
  continuous running and needs the same off/on cycle.
- **Faults** (latched until power cycle, everything off): thermocouple fault, boiler
  above 155 °C, boiler not heating at full power for 120 s (high-limit tripped, fuse,
  element or loose probe), no zero-cross signal while pumping, pressure sensor out of
  range while brewing. The dashboard shows the cause.
- Firmware updates and reboots switch all loads off first.
- Settings (temperatures, pressure, PID gains) are on the dashboard **Settings** page.
  Settings → Import / export: **Export** downloads the saved settings as a JSON file
  (`{"app":"Gaggia Guru","type":"settings","version":1,"settings":{"coffeeTempC":93,…}}`);
  **Import** fills the form from such a file (unknown keys are ignored) and **Save** applies
  it, with the usual range checks. Pressure profiles and the theme aren't included.
  Each pressure profile's editor has its own Import / export card: **Export** downloads the
  saved profile (`{"app":"Gaggia Guru","type":"profile","version":1,"profile":{"name":…,
  "steps":[{"endBar","startBar","timeS","ramp","endAtBar","endAtTime"},…]}}`); **Import**
  fills the editor (name and steps) from such a file into whichever profile is open, and
  **Save** applies it.

## Adding your own features

- Machine behaviour lives in `src/machine.cpp` (`tick()` runs every 50 ms).
- Add fields to `statusJson()` in `src/web_server.cpp` and render them in `data/app.js`
  — they're pushed to the dashboard automatically.
- Add routes in `WebUi::begin()`.

## Notes

- Basic auth over plain HTTP is not encrypted; keep the device on a trusted network.
- `STATUS_LED_PIN` defaults to GPIO2 (common on dev boards); set `-1` if your board differs.
- Flash size: WROOM-32U modules come in 4/8/16MB. This project assumes 4MB; for larger
  modules, change `board_build.flash_size` and enlarge the partitions.

## Troubleshooting

- **Android Chrome can't open the dashboard (Firefox can):** newer Android versions require apps
  to have permission to reach local-network devices. Settings → Apps → Chrome → Permissions →
  **Nearby devices** (a.k.a. *Local network*) → Allow.
- **`pio run -e esp32-ota -t upload` stops at "No response from device":** the ESP32 connects
  back to the PC on a TCP host port (3233–3240, picked per upload by `scripts/espota_port.py`). Allow the range in the PC firewall, e.g.
  `sudo ufw allow from 192.168.1.0/24 to any port 3233:3240 proto tcp`.
