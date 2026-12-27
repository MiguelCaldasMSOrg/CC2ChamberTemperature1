# Touchscreen UX

The firmware uses LVGL 9.3.0 with the Waveshare ST7796 display in landscape
orientation (480x320). The previews below are vector mockups of the current
firmware layout, not captures from the target display.
Displayed sample values and states are illustrative rather than live telemetry.

## Main screen

![Main touchscreen preview](ux-main.svg)

The main screen keeps current temperature and setpoint prominent. The setpoint
buttons adjust by 1°C within the configured 20–90°C range. The duty bar and state
label show controller demand, while the large action button invokes the same
guarded start, stop, or reset path as the other control transports. A USB-only
warning is shown when appropriate; SD availability and BLE pairing status are
secondary.

## History

![Recent history touchscreen preview](ux-history.svg)

The History screen shows up to the latest eight points from a 12-point
in-memory ring, sampled every 10s since boot. Each row displays monotonic
uptime, temperature, setpoint and output; a missing or invalid temperature is
shown as `--.-`. Samples are not retained across restart and are not the SD
log.

## Settings

![Control settings touchscreen preview](ux-settings.svg)

Settings shows the setpoint, PID proportional/integral gains, power source,
sensor readiness, UTC validity and save status. The setpoint buttons use the
same queued, guarded action as the Home screen. Gain controls are accepted only
while heating is stopped and the load is off; accepted changes are persisted
by the control loop when safe. Kp is adjusted in 0.5 increments within
0.5–16.0, and Ki in 0.005 increments within 0.005–0.1.

## Wi-Fi and credentials

![Wi-Fi and credentials preview](ux-wifi.svg)

Tap **Wi-Fi** to reveal local setup AP credentials, or the HTTPS bearer token
and server public-key pin after provisioning. Secrets are displayed only in
this panel and the panel closes after 30 seconds or when **CLOSE** is tapped.
The preview uses illustrative placeholders, not generated device credentials.

After provisioning, the same panel shows the bearer token and TLS public-key
pin instead of the setup SSID and password:

![Provisioned HTTPS credentials preview](ux-credentials.svg)

The passkey for the local BLE pairing window is shown on the main screen.

The sketch owns LVGL and touch input on a core-1 UI worker. It reads immutable
controller/history snapshots and enqueues bounded UI actions for the control
loop, which alone applies guarded changes. Shared I2C operations use the same
mutex. The firmware and host-side history tests do not verify physical task
scheduling, touch alignment, display rendering, readability, or alarm
audibility; the SVGs are illustrative previews, not hardware captures.
