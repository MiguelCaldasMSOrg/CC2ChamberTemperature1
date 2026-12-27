# Chamber Heater Controller

Temperature controller design for the Elegoo Centauri Carbon 2 chamber
(3.5" screen), using the Waveshare ESP32-S3-Touch-LCD-3.5 display.

**Status:** The firmware compiles but has not been bench-tested. This
mains-voltage design needs qualified review and remediation before energising.

## Repository

- `docs\`: complete design document.
- `firmware\ChamberHeater\`: Arduino sketch.
- `hardware\schematic\`: schematic drawing and netlist verification scripts.
- `hardware\bom\`: bill of materials. The priced-lines subtotal is €114.78
  including 23% VAT; USB power-path parts are currently unpriced and require
  supplier, availability and VAT-inclusive price verification.

## Schematic

The schematic is generated with the Matplotlib renderer in
`hardware\schematic\matplotlib_schematic_engine.py`. Running
`chamber_heater.py` with the isolated schematic Python environment rendered
the current drawings and completed netlist verification with zero reported
issues. This validates the source-level drawing/connectivity checks, not
electrical behavior, USB power switching, or safety.

![Draft controller schematic](hardware/schematic/chamber_heater.svg)

*Draft source rendering; not an electrical review or a safety/operation
validation. See the [USB power-path detail](hardware/schematic/usb_power_path.svg).*

## Firmware

This is the one supported full-feature firmware build: Wi-Fi, BLE and the
complete guarded command set are always compiled. Reproducible build steps
use `firmware\ChamberHeater\ChamberHeater.ino`; the folder name and `.ino`
base name are intentionally identical.

### Windows prerequisites

* PowerShell 7 for the verified PowerShell route. Windows PowerShell 5.1 is
  not the tested shell for the copy-pastable block below.
* Arduino CLI 1.6.1. This is the tested CLI version; it was obtained from the
  [Arduino CLI 1.6.1 release](https://github.com/arduino/arduino-cli/releases/tag/v1.6.1).
  Installation instructions and later releases are documented at
  <https://arduino.github.io/arduino-cli/latest/installation/>. The exact
  CLI version check is `arduino-cli version`; the copy-pastable setup below
  rejects a different reported 1.6.1 version.
* PowerShell `curl.exe`, `git` or a ZIP download mechanism and an internet
  connection for the first setup.
* A C++ compiler and ESP tools are supplied by the selected ESP32 core.

Run the following commands from the repository root. They use temporary
directories under `%TEMP%` and do not modify `C:\Projects\Arduino\Support`.
The configuration is isolated and the build cache is discarded separately
from an uploaded firmware.

```powershell
Set-Location C:\Projects\CC2ChamberTemperature1

$Esp32Index = "https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json"
$Name = "ChamberHeater-Arduino-" + (Get-Date -Format "yyyyMMddHHmmssfff") + "-" + ([guid]::NewGuid().ToString("N").Substring(0,8))
$Repro = Join-Path $env:TEMP $Name
if (Test-Path -LiteralPath $Repro) {
  throw "Refusing to reuse existing isolated directory: $Repro"
}
New-Item -ItemType Directory -Force -Path $Repro | Out-Null

$CliVersion = arduino-cli version
Write-Host $CliVersion
if ($CliVersion -notmatch '1\.6\.1') {
  throw "This procedure was tested with Arduino CLI 1.6.1; install that version and rerun."
}

function Invoke-Checked {
  param([string]$Label, [scriptblock]$Action)
  & $Action
  if ($LASTEXITCODE -ne 0) {
    throw "$Label failed with exit code $LASTEXITCODE"
  }
}

$env:ARDUINO_DIRECTORIES_DATA = Join-Path $Repro "data"
$env:ARDUINO_DIRECTORIES_DOWNLOADS = Join-Path $Repro "downloads"
$env:ARDUINO_DIRECTORIES_USER = Join-Path $Repro "sketchbook"
$env:ARDUINO_BUILD_CACHE_PATH = Join-Path $Repro "build-cache"
$env:ARDUINO_BOARD_MANAGER_ADDITIONAL_URLS = $Esp32Index

Invoke-Checked "ESP32 board index update" { arduino-cli core update-index }
Invoke-Checked "ESP32 core 3.3.12 install" { arduino-cli core install esp32:esp32@3.3.12 }
Invoke-Checked "GFX 1.7.0 and LVGL 9.3.0 install" {
  arduino-cli lib install "GFX Library for Arduino@1.7.0" "lvgl@9.3.0"
}

$Build = Join-Path $Repro "build"
Invoke-Checked "full-feature firmware compile" {
  arduino-cli compile `
    --build-path $Build `
    --fqbn "esp32:esp32:esp32s3:FlashSize=16M,FlashMode=qio,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB,USBMode=hwcdc,CDCOnBoot=cdc" `
    --verbose `
    "firmware\ChamberHeater"
}
```

The FQBN is the complete tested board configuration:

| Setting | Value |
|---|---|
| Board | ESP32S3 Dev Module (`esp32:esp32:esp32s3`) |
| Flash size | 16MB (`FlashSize=16M`) |
| Flash mode | QIO 80MHz (`FlashMode=qio`) |
| PSRAM | OPI (`PSRAM=opi`) |
| Partition | 16M Flash, 3MB APP/9.9MB FATFS (`PartitionScheme=app3M_fat9M_16MB`) |
| USB mode | Hardware CDC and JTAG (`USBMode=hwcdc`) |
| USB CDC at boot | Enabled (`CDCOnBoot=cdc`) |
| Arduino loop core | Default/Arduino loop configuration; the sketch pins core workers explicitly |
| Waveshare board variant | Rev2 default; pass `WAVESHARE_BOARD_REVISION=1` only for a Rev1 board |

The default POSIX timezone is `WET0WEST,M3.5.0/1,M10.5.0` in `CHAMBER_TIMEZONE`;
override it only with a build macro if needed. The build does not require
Wi-Fi/BLE feature switches or a variant matrix.

The final broad-C/C++-formatted result was 1,869,558B of program storage (59% of 3,145,728B) and
177,384B of global variables (54% of 327,680B), leaving 150,296B for local
variables. These are compiler/linker totals, not runtime RAM or hardware
measurement. The linker also reported the GCC GNU-stack deprecation warning
about `_floatdidf.o`; it did not prevent linking.

### Exact dependency resolution

* Arduino CLI 1.6.1.
* ESP32 Arduino core `esp32:esp32@3.3.12`.
* GFX Library for Arduino `1.7.0`, resolved by the exact library install command
  as `GFX Library for Arduino@1.7.0`.
* LVGL `9.3.0`, resolved by the exact library install command as `lvgl@9.3.0`.
* ESP32 core libraries used from the core package include SPI 3.3.12,
  Wire 3.3.12, FS 3.3.12 and WiFi 3.3.12.
* No additional firmware shim or locally patched library is required.

The fresh build included `-IC:\Projects\CC2ChamberTemperature1\firmware\ChamberHeater`
in library detection and compilation commands, proving that the sketch
directory is an include root. LVGL was selected as
`C:\Temp\<unique-repro>\sketchbook\libraries\lvgl` and compiled with
`lvgl/src` on the include path. `lv_conf.h` is therefore discoverable beside
the `.ino` by LVGL's normal sketch-header lookup; the file sets 16-bit color
and `LV_USE_OS LV_OS_NONE`. The core supplies the ESP32 APIs used by the
sketch, including FreeRTOS, Wi-Fi, ESP-NimBLE, HTTPS/MBEDTLS, SD_MMC,
Preferences, timers, I2C/SPI and USB CDC/JTAG.

Pinning GFX/LVGL with the exact CLI library commands is important. Do not
install a duplicate copy in the normal Arduino library directory and rely on
precedence. For a completely clean reinstall:

```powershell
Invoke-Checked "GFX 1.7.0 reinstall" {
  arduino-cli lib uninstall "GFX Library for Arduino"
  arduino-cli lib install "GFX Library for Arduino@1.7.0"
}
Invoke-Checked "LVGL 9.3.0 reinstall" {
  arduino-cli lib uninstall "lvgl"
  arduino-cli lib install "lvgl@9.3.0"
}
if (Test-Path -LiteralPath $Build) {
  Remove-Item -LiteralPath $Build -Recurse -Force
}
```

For verbose dependency diagnosis:

```powershell
arduino-cli compile --build-path $Build --fqbn "esp32:esp32:esp32s3:FlashSize=16M,FlashMode=qio,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB,USBMode=hwcdc,CDCOnBoot=cdc" --verbose "firmware\ChamberHeater"
arduino-cli lib list
```

The first command proves library resolution and shows selected headers. The
second verifies exact installed library versions. Use `--verbose` output to
compare the selected GFX/LVGL paths, platform header paths, compiler flags,
and preprocessed dependencies. Missing headers can come from an absent or
wrong library copy; duplicate libraries can make Arduino CLI select a
different precedence; missing constructors or unresolved symbols can come
from a mismatched GFX/LVGL/API or omitted core/platform source; board-option
or macro differences can select an incompatible variant or omit a required
definition. These are diagnoses to distinguish by the verbose evidence, not
assumptions. Do not add ad-hoc shim headers or replace inherited ESP32 flags.
For a clean retry, remove only the named build directory, leaving the
isolated core/library directories intact.

### CMD Arduino CLI route

From the same repository root, open `cmd.exe` and run this complete block.
It creates its own uniquely named TEMP data, download, sketch-library and build
cache directories, checks every external command, and does not change
`C:\Projects\Arduino\Support`.

The first setup downloads Arduino CLI 1.6.1 from the pinned release. Install
it by adding `arduino-cli.exe` to `PATH`, or run the downloaded binary by its
full path. The verified download/setup route is
<https://github.com/arduino/arduino-cli/releases/tag/v1.6.1>.

```bat
cd /d C:\Projects\CC2ChamberTemperature1
if errorlevel 1 exit /b %errorlevel%

arduino-cli version
if errorlevel 1 exit /b %errorlevel%
arduino-cli version | findstr "1.6.1" >nul
if errorlevel 1 (
  echo This procedure requires Arduino CLI 1.6.1.
  exit /b 1
)

for /f "delims=" %I in ('powershell -NoProfile -Command "[guid]::NewGuid().ToString('N')"') do set "CHAMBER_REPRO=%TEMP%\ChamberHeater-Arduino-CMD-%RANDOM%-%I"
mkdir "%CHAMBER_REPRO%"
if errorlevel 1 exit /b %errorlevel%

set "ARDUINO_DIRECTORIES_DATA=%CHAMBER_REPRO%\data"
set "ARDUINO_DIRECTORIES_DOWNLOADS=%CHAMBER_REPRO%\downloads"
set "ARDUINO_DIRECTORIES_USER=%CHAMBER_REPRO%\sketchbook"
set "ARDUINO_BUILD_CACHE_PATH=%CHAMBER_REPRO%\build-cache"
set "ARDUINO_BOARD_MANAGER_ADDITIONAL_URLS=https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json"

arduino-cli core update-index
if errorlevel 1 exit /b %errorlevel%
arduino-cli core install esp32:esp32@3.3.12
if errorlevel 1 exit /b %errorlevel%
arduino-cli lib install "GFX Library for Arduino@1.7.0" "lvgl@9.3.0"
if errorlevel 1 exit /b %errorlevel%

arduino-cli compile --build-path "%CHAMBER_REPRO%\build" --fqbn "esp32:esp32:esp32s3:FlashSize=16M,FlashMode=qio,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB,USBMode=hwcdc,CDCOnBoot=cdc" --verbose "firmware\ChamberHeater"
if errorlevel 1 exit /b %errorlevel%

arduino-cli lib list
if errorlevel 1 exit /b %errorlevel%
```

In a `.bat` file, replace the interactive `for /f "delims=" %I` form with
`%%I`. The CMD route was executed as the equivalent environment-variable
route during reproducibility work, but the exact interactive block above
has not been run as a separate IDE/host automation session.

### Arduino IDE route

An Arduino IDE procedure is supported after installing Arduino IDE and the same
library/core versions. The IDE route uses an IDE-managed sketchbook; it was
not used for the measured compile. Official IDE downloads and setup are at
<https://docs.arduino.cc/software/ide/>.

1. Install an Arduino IDE release with ESP32 support, then open
   **File > Preferences**.
2. Add
   `https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json`
   to **Additional boards manager URLs**.
3. Open **Tools > Board > Boards Manager**, install `esp32 by Espressif Systems`
   3.3.12, and wait for board-package installation to finish.
4. Open **Sketch > Include Library > Manage Libraries**, install
   `GFX Library for Arduino` 1.7.0 and `lvgl` 9.3.0. Remove duplicate GFX or
   LVGL copies from the IDE's sketchbook library directory before compiling.
5. Open
`firmware\ChamberHeater\ChamberHeater.ino` in the IDE, install/verify
`lv_conf.h` beside the `.ino` and keep `LV_COLOR_DEPTH 16` plus
`LV_USE_OS LV_OS_NONE` unchanged.
6. Select **Tools > Board > esp32 > ESP32S3 Dev Module**, then set:

* ESP32S3 Dev Module
* 16MB flash
* QIO flash mode
* OPI PSRAM
* 16M Flash (3MB APP/9.9MB FATFS)
* Hardware CDC and JTAG USB mode
* USB CDC On Boot enabled

Keep the Arduino core/PSRAM/USB/partition selections as listed; do not add
feature-switch variants. Use **Sketch > Verify** first. The IDE route may
resolve libraries from its own sketchbook rather than the CLI temp directory,
so use **Verbose compile output** to verify GFX 1.7.0 and LVGL 9.3.0 paths
and that `firmware\ChamberHeater\lv_conf.h` is visible to the compiler.

The IDE route was not separately used for the measured compile; the CLI
procedure above is the verified reproducible route.

ESP32/Arduino components, GFX, LVGL and NimBLE retain their respective upstream
licenses and notices. Keep third-party license files when redistributing
binary libraries or source archives.

### Battery-free power

No battery will be fitted. At startup the firmware identifies the AXP2101 and
disables the main-cell charger, backup-cell charger and fuel gauge, then selects
the TS pin as a non-battery input with its current source off. It reads back
both settings and reports failures on USB without changing the heater guards.
The existing watchdog bit and regulator voltages are preserved. Battery
detection, power-key settings, VINDPM and input-current-limit settings remain
under board configuration.
No RTC backup supply is fitted, so time is not retained through complete
power loss.

The [AXP2101 datasheet](https://files.waveshare.com/wiki/common/X-power-AXP2101_SWcharge_V1.0.pdf)
describes VBUS-only supply but board-specific eFuse startup settings are not
established. Its default VINDPM is 4.36V (±3%) and default input limit is
1500mA. VINDPM reduces charge current, not necessarily system current; with
charging disabled it cannot provide battery supplementation. The
[IRM-05-5](https://www.meanwell.com/Upload/PDF/IRM-05/IRM-05-SPEC.PDF)
is rated 5V/1A ±2.5%, shared with the relay. A TPS2121 mux prioritizes the PSU
input and selects USB input when PSU power is absent. Source ratings and
datasheet limits do not establish the actual board load, voltage margin,
hot-plug behavior or uninterrupted operation.

### USB and PSU power

The enclosure design uses a panel USB-C sink for an ordinary USB cable. The
PSU and host cable are intended to be connectable at the same time, in either
order. The panel port's VBUS passes through a TPS2553D current-limited switch
to TPS2121 IN2; the PSU's raw +5V goes to IN1. A divider from raw PSU +5V on
PR1 gives IN1 priority while the PSU is present, independent of which source
has the higher voltage. TPS2121 OUT supplies the Waveshare shared VBUS through
J7.1. The board's native USB-C port receives D+/D-/GND through an internal
link with VBUS omitted; the mux output is the only board-VBUS feed. The host
ground is common with controller ground, so this is not galvanic isolation.
Do not plug a host directly into the board's native connector, which would
bypass the external power path. J7.1 must map to Waveshare J8-2 on Rev1 and
J8-1 on Rev2.

TI's TPS2553 current-limit equations give 387.3–491.2mA for R24=60.4kΩ, 1%,
using resistor tolerance and the datasheet's min/max curves. The TPS2121
RILM=80kΩ setting has a 1–2A datasheet range. Its ST output is high for IN1
(PSU) and low for IN2 (USB), with a 4.7kΩ pull-up to 3V3 feeding GPIO47.
An independent 100kΩ/120kΩ divider senses raw PSU +5V on GPIO48; it produces
about 2.73V nominal and the pin's internal pulldown makes a missing sense
connection fail closed as USB-only. It detects PSU presence, not brownout.
These are component-source calculations, not circuit measurements. The
TPS2121 is relied on for reverse-current blocking; no measured host-side
transient or absolute zero-backfeed guarantee is claimed.

USB-only operation is an explicit prototype assumption, not a USB-IF
pre-enumeration compliance claim: the design assumes a host supplies the
default USB 2.0 current at connection and does not cut off a sink solely for
exceeding 100mA before enumeration. A host enforcing 100mA may fail to power
the board until the PSU is connected. The Waveshare board's published 500mA
requirement is treated as a worst-case rating and actual USB-only current is
assumed lower; neither assumption is measured. The 60.4kΩ setting is chosen
to keep the maximum switch limit below 500mA, but its minimum is about 387mA,
so startup/current demand above that value can prevent USB-only operation.

GPIO47 reports the mux source and GPIO48 reports PSU presence (Rev1 J8-27,
Rev2 J8-24); the 12-wire lid lead carries both signals. In USB-only mode the firmware dims the
backlight, rejects START, forces the load outputs off, and keeps Wi-Fi
inactive; if PSU power is removed at runtime it stops HTTPS and BLE
advertising and disconnects a BLE client. The NimBLE controller remains
initialized during that runtime transition, so its idle current is not
claimed to be zero. The relay/opto supply remains on the PSU rail, not the
USB-fed board rail. Actual USB current, inrush, source switching, backfeed,
reset behavior and idle-radio current have not been measured. This prototype
is not certified or qualified to energize mains.

### Audible fault alarm

A latched controller fault plays a low-volume 1kHz tone for 120ms each second
through the board's ES8311 codec and speaker connector. Playback runs in a
core-1 priority-1 worker, not in the controller loop; USB-only mode halves the
PCM amplitude. The board vendor's published example identifies codec address
0x18 and I2S MCLK/BCLK/LRCK/data-out pins GPIO12/13/15/16. Connect a compatible
speaker to the board's speaker connector. Codec initialization and firmware
compilation are source-level evidence only; sound level and speaker output
have not been measured.

### Touchscreen UX

The 480x320 landscape touchscreen uses LVGL 9.3.0. The core-1 UI worker owns
display and touch processing; it consumes controller/history snapshots and
sends bounded actions to `loop()`, which uses the common guarded command path.
The interface includes Home, recent History, Control Settings and
Wi-Fi/credentials views. History is a 12-point RAM ring sampled every 10s.
PID gains can be adjusted only while stopped and load-off. The **Wi-Fi** panel
displays local setup credentials or, after provisioning, the HTTPS bearer token
and TLS public-key pin. These secrets are shown only on-screen and the panel
clears them when closed or after 30s.

See [touchscreen UX and previews](docs/ux-design.md). The SVG previews are
illustrations, not hardware captures; compilation and host tests do not verify
physical display/touch behavior, task timing or alarm output.

### Time and SD logging

The CSV columns are `ms,utc,tempC,set,duty,load,fault`. `ms` is monotonic
uptime, not wall-clock time. The UTC field is empty until a successful SNTP
reply and becomes empty after 24h without another successful sync, if the
clock changes unexpectedly by more than 2s, or if the time worker stalls.
An accepted synchronization may step the clock forwards or backwards;
the uptime column remains monotonic. SNTP is unauthenticated and is not a
trusted security time source. With no battery, the RTC is not used to
recover time across resets.

The core-1 time worker queries `pool.ntp.org` and `time.cloudflare.com` only
while Wi-Fi is connected. The default POSIX display timezone is
`WET0WEST,M3.5.0/1,M10.5.0`; override `CHAMBER_TIMEZONE` at build time.
Logged times are UTC regardless of timezone. The USB CSV line and the `utc`
field in wireless `STATUS` use the same validity rule.

SD writes are queued to a core-1 worker, with queue-full and write errors
reported on USB. Rows go to `chamber-v2.csv`; the header is written only to an
empty file. Logging
does not control heating. The default `WAVESHARE_BOARD_REVISION=2` ignores
card detect and attempts an SD_MMC 1-bit mount. For Rev1, build with
`WAVESHARE_BOARD_REVISION=1`; setup drives EXIO3/SD_CS high before mounting.
The core-0 network stack remains shared with other supporting tasks. These
are source and software-test observations, not a hardware timing guarantee.

### USB serial console

The enclosure's panel USB-C port supports firmware flashing, telemetry and
diagnostic commands at 115200baud using a regular host cable. With the
documented mux path, USB and PSU power may be connected simultaneously in
either order. Do not bypass the mux by using the Waveshare board's native
USB-C receptacle as the host-facing port.

Commands are line-oriented: `HELP`, `STATUS`, `GET SET`, `SET <temperature>`,
`START`, `STOP`, and `RESET`. Temperatures are in °C; `SET` accepts 20–90°C.
`STATUS` includes `power=USB_ONLY` or `power=PSU`; `HELP` notes the USB-only
heating/radio behavior.
`START` and `RESET` use the same safety checks as the touchscreen; `RESET`
leaves heating disabled and a separate `START` is required. Commands other
than `STOP` are limited to one every 250ms. Setpoint changes are saved when
the controller is idle; removing power before that loses the change. The
existing CSV telemetry remains available. The console has not been tested on
hardware.

### Wi-Fi HTTPS control

Wi-Fi is included in the single supported firmware build. With complete
credentials, the HTTPS server on port 443 serves a same-origin browser console
at `/`, the legacy `POST /command` route, and a JSON API. The console polls
status once per second and sends commands to the API; it does not persist the
bearer token in browser storage. Every API request, including `STATUS`, requires
`Authorization: Bearer <token>`; missing or incorrect credentials are rejected
and repeated failures cause a 30s lockout. These are HTTP requests, not a
Windows virtual COM port. `SET`, `START`, `STOP` and `RESET` use the same
guards as the touch and USB controls. A lost connection does not itself change
heating state; a request may already have executed if its reply is lost.
`ERR RESULT UNKNOWN` also means the command may have executed; check status
before retrying. The complete guarded command set is always compiled for
wireless transports.

The API routes are `GET /api/status` (state, temperature, setpoint, output,
faults, remote-enabled, uptime, time-valid and UTC) and `POST /api/setpoint`,
`/api/start`, `/api/stop`, and `/api/reset`. Setpoint takes
`{"value":45.0}`; the action routes need no body. No CORS headers or
cross-origin access are enabled. The root console is static; all data and
actions still require bearer authentication.

Provision locally over USB using the panel port described above. Disable local
terminal echo and keep secrets out of shell history, URLs, source files and logs.
For each item, send `PROVISION <name> <byte-length>`, wait for `READY HEX`,
then send the lowercase or uppercase hexadecimal encoding of the exact item
bytes followed by a newline. Wait for `OK PROVISION` before the next item:

| Name | Item bytes |
|---|---|
| `SSID` | Wi-Fi network name, 1–32 bytes |
| `PASSWORD` | Wi-Fi password, 8–63 printable ASCII bytes |

After SSID and password are present, the device generates and stores a
self-signed P-256 TLS certificate, private key and 256-bit bearer token.
The token and TLS public-key pin are available only on the touchscreen's
**WIFI** view, which closes after 30s; neither is printed over USB or logged.
The certificate SAN includes `chamber-heater.local` and `192.168.4.1`. The
plain-HTTP `/.well-known/server-cert.pem` bootstrap route exposes only the
public certificate; compare its public-key pin with the value on the
touchscreen before trusting it. No private key or bearer token is sent by this
route. Never disable certificate verification for API requests. No client
certificate is used. Encryption at rest for Preferences/NVS is not established
by this project. On first boot without saved network credentials, the controller starts a
WPA2-protected setup access point. Its generated SSID and password are shown
only on the **WIFI** touchscreen view. Connect locally and open
`http://192.168.4.1`; submit the network name and password there. The setup
network closes after accepting the form, then the controller joins the
requested network and enables HTTPS. If it cannot connect, it returns to the
local setup access point. Network credentials are never echoed in the page
response or logged. USB `PROVISION` remains available as a recovery route.

To rotate the token and certificate or replace network credentials, send
`ERASE WIFI` and wait for confirmation; the controller then opens local setup
again. `ERR` responses indicate failure. The HTTPS service stays unavailable
until network credentials are valid and a connection is established.

Download the public certificate, verify its public-key pin against the
touchscreen, then trust that exact certificate. For example:

```sh
curl --output chamber-heater.pem \
  http://chamber-heater.local/.well-known/server-cert.pem
openssl x509 -in chamber-heater.pem -pubkey -noout |
  openssl pkey -pubin -outform DER |
  openssl dgst -sha256 -binary | openssl base64 -A
read -rs CHAMBER_TOKEN
curl --cacert chamber-heater.pem \
  --pinnedpubkey 'sha256//<base64-pin-from-screen>' \
  -H "Authorization: Bearer $CHAMBER_TOKEN" \
  https://<certificate-hostname>/api/status
curl --cacert chamber-heater.pem \
  --pinnedpubkey 'sha256//<base64-pin-from-screen>' \
  -H "Authorization: Bearer $CHAMBER_TOKEN" \
  -H 'Content-Type: application/json' \
  --data '{"value":45.0}' https://<certificate-hostname>/api/setpoint
unset CHAMBER_TOKEN
```

The token is read without terminal echo; do not put it directly in a command
line, URL or shell history. Keep certificate verification enabled; a public-key
pin does not replace CA/server-certificate and hostname verification.

The HTTPS server has one external session, bounded request sizes, per-read and
per-write timeouts and a configured handshake timeout. These are not an
absolute per-client deadline: a slow or stalled peer can occupy server
capacity and delay other clients or credential changes. TLS/network processing
is in a core-1 worker at the same priority as the Arduino loop, separate from
the heartbeat; this does not guarantee loop progress or eliminate contention
from other tasks. Compilation and host tests do not
establish a successful target TLS handshake or physical safety.

### Bluetooth LE control

BLE is included in the single supported firmware build. It provides a Nordic
UART Service: service UUID
`6e400001-b5a3-f393-e0a9-e50e24dcca9e`, write RX characteristic
`6e400002-b5a3-f393-e0a9-e50e24dcca9e`, and notify TX characteristic
`6e400003-b5a3-f393-e0a9-e50e24dcca9e`. Subscribe to TX and send one console
command followed by a newline to RX. Responses are newline-terminated and may
span notifications. Send only one command at a time and wait for its response.
Both transports use the same controller guards and 250ms non-STOP command limit.
STOP may be rejected while another command occupies the BLE slot. A reply can
be lost after a command executes; losing the link does not itself change heat.

Tap **PAIR** on the controller to open a 60s pairing window, then connect and
enter the six-digit passkey shown on the touchscreen in the client. Pairing
requires LE Secure Connections with MITM protection, encryption and bonding;
connections without LE Secure Connections, encryption and MITM protection
cannot issue commands. Bonded clients
can reconnect without reopening the window. To remove all BLE bonds, use the local USB command `ERASE BLE`, wait for
`OK ERASE BLE`, and remove the saved pairing on the client before pairing
again.
This disconnects the current BLE client. Commands are rejected while erasure is
pending; `ERR ERASE BLE` reports a failure. BLE pairing, radio operation and
notification behavior have not been verified on the device.

Radio initialization targets core 1 for the Wi-Fi driver, Bluetooth
controller and NimBLE host. Task affinity is reported when a
task is found; an existing Wi-Fi initialization can retain a different core.
The timer and priority-3 I/O task remain on core 0, as do the lwIP TCP/IP and
default event tasks. This is not a measured timing or mains-safety guarantee.

The supervised timer targets a 500Hz heartbeat and drops its outputs when
main-loop progress is 500ms old or I/O progress is 20ms old. If a timeout is
observed while heating is demanded, a SYSTEM fault latches and prevents an
automatic restart when progress resumes. These are design settings, not
guaranteed physical shutdown times. MAX31865 diagnostics assume a
PT1000, a nominal 4.3kΩ reference, correct three-wire wiring and an external
input-filter time constant no greater than 1ms. They use 15ms bias settling,
two 10ms manual fault-cycle stages, and a 75ms conversion wait. Thresholds
correspond to the existing −20°C to 150°C plausibility range; the 95°C
software overtemperature trip is separate. Diagnostics cannot detect every
incorrect reading or wiring fault. A reported MAX31865 fault or diagnostic
timeout latches a sensor fault immediately; three invalid temperature readings
without a reported hardware fault are required to latch the same fault.
