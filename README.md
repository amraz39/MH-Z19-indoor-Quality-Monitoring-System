## Autonomous CO2 health monitor (current firmware)

Firmware **6.20.0** captures MH-Z19 PWM edges in the background without blocking the Blynk loop; the ESP8266 input pull-up gives the pin a defined level if disconnected. It retains the existing median/rate filters and adaptive health detector. Cold power-on, external-reset, deep-sleep and unknown boots use a conservative three-minute CO2 warm-up; temperature, humidity, connectivity and heartbeat continue. Hardware/software watchdog boots retain the existing recent-checkpoint restore path. Sensor-only resets retain the existing warm-up and now continue publishing temperature, humidity and the firmware-reported ABC state. Cold startup also continues those readings and the heartbeat.

During warm-up or invalid CO2 acquisition, V12 is not refreshed and V3 reports `[COLD_WARMUP]`, `[OFFSET_RECOVERY]` or `[CO2_STALE]`; a server may still retain the previous V12 value. An invalid UART read publishes `N/A` on V13 and `[UART_STALE]`; invalid/stale DHT readings are indicated by `[DHT_STALE]`. Updated dashboards mark retained values and avoid treating stale CO2 as a live graph sample. ABC on V21 is the firmware's reported/commanded state, not independent sensor verification. The inactive legacy ABC-disturbance detector was removed; the 20–28-hour widened rate limit is now applied only while firmware assumes ABC is enabled. No automatic calibration or new high-CO2 reset rule was added.

The active sketch requires `pwm_capture.h` and `sensor_freshness.h` in addition to its existing headers. `backup/SensorValue6-refactor.ino` contains the function-only reference. For PWM or warm-up issues, observe raw UART/PWM and the V3 status after uploading; host simulations cannot establish real sensor timing.


Firmware 6.19.0 reorganizes the sensor cycle into named helpers while retaining the existing processing order, thresholds, watchdog rules, and Blynk pins.

The device evaluates raw MH-Z19 UART and PWM once per minute using the fixed-size `co2_health.h` module. No additional Arduino library or manual ventilation indication is required. Firmware 6.18.0 publishes watchdog operation breadcrumbs on V25 and restart diagnostics on V24 for the updated Windows dashboard; the detector itself does not depend on V24. PWM and UART are two outputs from the same sensor; their agreement verifies communication paths, not the true CO2 level. The existing display and Blynk virtual pins remain in use.

Firmware 6.16.0 adds a **lower-concentration advisory**, separate from automatic recovery. When the latest five valid one-minute UART samples average 1,000 to below 1,500 ppm, it observes the past 30 minutes. If the range and trend remain small for another 30 minutes, it reports `A:SUSPECT`. It can notice small oscillations and does not require an initial jump. This is a conservative observation threshold, not a diagnosis: a genuine, stable indoor concentration can produce the same advisory. The advisory never resets the sensor, changes readings or advances the existing high-tier reset. A reading below 970 ppm clears tracking; invalid/missing or strongly disagreeing UART/PWM data clears it immediately. Monitoring begins at 1,000 ppm, so stable 450, 600 and 750 ppm readings do not trigger it. A clear continuing rise or fall interrupts the quiet period. Temperature and absolute humidity changes in either direction are optional context only; neither proves a window is open or closed.

A high CO2 value alone never triggers a reset. Automatic offset suspicion and recovery require the most recent five one-minute UART samples to average at least 1,500 ppm; values below this floor cannot initiate or trigger this recovery. The detector first learns the short-term variation, then watches for an upward step of at least 250 ppm over approximately 15 minutes. A candidate must remain at least 200 ppm above its pre-step baseline, and its recent 30-minute range and trend must remain small. Normally it requires 120 minutes since the step and 90 minutes of sustained low movement. A significant change in temperature or calculated absolute humidity in either direction provides optional supporting context and reduces those minimums to 90 and 60 minutes respectively. These thresholds are initial settings in `co2_health.h`, not verified fault probabilities. A substantial fall, ongoing rise, invalid/missing or strongly disagreeing UART/PWM data inhibits recovery; a data gap clears the candidate. The floor applies to automatic CO2-sensor soft resets only; manual sensor reset, the existing ESP8266 watchdog and the nightly restart are separate.

After sufficient evidence the ESP8266 sends one MH-Z19 soft-reset command. Automatic recovery requires a valid NTP time and writable RTC memory. The firmware stores the last soft-reset time in RTC user words 112-115 and enforces 12 hours between automatic attempts, including across software restarts. A full power loss can erase RTC memory. Manual V22 reset remains available and also starts the cooldown when time is available. The routine 02:01 ESP8266 reboot was removed in firmware 6.17.0. A network disconnect alone does not request a reboot. If no reading is accepted for five minutes, including after the startup grace period, a guarded ESP8266 recovery restart can be requested once; further such restarts stay blocked until 30 minutes of continuously accepted readings and successful RTC guard storage. A failed RTC guard or event-journal write inhibits the requested restart. A physical power cycle, external reset, chip crash or hardware watchdog can still restart the device independently.

The Windows dashboard explains whether an event is a hardware watchdog, the firmware's five-minute recovery, or a CO2 sensor reset command. For a hardware watchdog it cannot identify the stalled function: the ESP8266 records the reset category, not the underlying cause. The hover and engineering log show the last locally logged reading within 30 seconds before a timestamped event when available; Blynk telemetry may have been cached, and the device timestamp is approximate. Hardware watchdog resets are separate from the CO2 health detector.

Firmware 6.18 adds a small, separately checked RTC breadcrumb in three formerly unused bytes of the CO2 checkpoint. It records selected operations, not the exact faulting instruction. It does not write flash and does not change the 180 samples. On hardware/software watchdog boots, V25 publishes `WD1,<boot-event-id>,<stage>`; zero means unavailable. The dashboard accepts a stage only when it matches the fresh V24 boot event and logs it in the ignored local `watchdog_events.csv`. A loss of RTC power, reset during an RTC write, or untraced operation can make it unavailable or misleading. ESP8266 serial prints the maximum measured RTC breadcrumb transition time once per minute; actual performance must be measured on the device. V25 must be reserved for this diagnostic.

### Learning across an ESP8266 restart

The most recent 180 valid raw UART CO2 samples and learned noise are checkpointed in ESP8266 RTC user memory once per valid one-minute sample; this uses RTC RAM, not flash writes. After a software, exception or watchdog restart, the firmware can restore the history if the checksum is valid, the clock is synchronized, the checkpoint is no more than 120 seconds old, no later CO2 sensor reset invalidated it, and fresh UART/PWM readings agree and remain plausible. It waits briefly for NTP while normal sensor/network processing continues. If these conditions cannot be verified it safely learns again instead of treating stale data as fresh. RTC memory may be lost after power removal, and external resets or flashing deliberately start fresh. Temperature/humidity history is not restored and must accumulate again. An active high-tier candidate can continue, but its confirmation and quiet timers restart; reboot time is never counted as confirmation evidence.

### Restart diagnostics and graph markers

The ESP8266 records up to its latest three startup/restart and CO2 sensor-reset-command events in RTC user memory and publishes them on V24 using `RJ1`. The journal includes an event ID, ESP reset-reason code or sensor-command type, and device UTC time when known. A requested watchdog restart and its confirmation update the same ID, producing **one** graph line. An inhibited request is logged but not drawn as a restart. The boot reason is also printed in the serial monitor; codes can identify a power-on, hardware or software watchdog, processor exception, software restart, or external reset, but do not always identify the underlying physical cause. V23 now publishes elapsed uptime seconds derived from `millis()`, rather than the number of timer callbacks; it wraps after about 49.7 days.

The updated Windows dashboard reads V24 when the ESP8266 has a fresh heartbeat, keeps a local `restart_events.csv` for seven days, writes event and connection-change summaries to `engineering_log.txt`, and displays vertical lines for timestamped events on the CO2 graph. Hover near a line for its time, reason, and nearest recorded CO2 value when a sample is within 30 seconds. For older CSV records, a nearby transition to the firmware initialization message can be marked as a previously observed boot, with the time explicitly labeled as first observation and its cause unknown. A journal event near that observation suppresses the inferred marker so one boot is not drawn twice. Sensor-reset lines represent commands sent, not proof the sensor accepted them. Boot times are derived from the device's NTP clock and uptime, so they are approximate. Events without a trustworthy time are logged as unknown and are not given a fabricated graph position; they are updated if a time later becomes available. The journal holds only three events and RTC data can be lost when power is removed, so multiple restarts during a long disconnection or power loss cannot always be reconstructed. It cannot retroactively identify the cause of the earlier unrecorded restart. `restart_events.csv` is ignored by Git because it contains local activity timestamps.

After a sensor reset, CO2 publishing pauses for a provisional 3-minute warm-up; the existing dashboard can show a cached value during that interval. A five-minute post-reset UART average is logged against the pre-reset value when enough readings are available. A drop after reset is not proof of which value was correct. Raw UART/PWM comparison cannot replace an independent reference sensor.

Historical reference: in a recorded July 2, 2026 event, UART was about 871 ppm at 21:54:58 and 1,795 ppm at 21:55:58. It then oscillated roughly between 1,770 and 1,860 ppm through 22:30. The saved CSV resumes the next morning after a long gap, so it does not establish when or why the value fell. The regression test includes recorded one-minute UART samples followed by a clearly identified synthetic continuation; it is not proof that the original high reading was faulty.

Offline simulations are in `tests/test_co2_health.c` and execute the same detector header used by the sketch. With a C99 compiler they can be built with `cc -std=c99 tests/test_co2_health.c -lm -o test_co2_health` and run as `./test_co2_health`. They cover rises, plateaus, a step followed by low variation, recovery, missing data, channel disagreement, both temperature directions, timer wrap and the cooldown function. The historical replay used smoothed data as a substitute for raw UART/PWM, so it is only an approximation.

Serial output beginning `[HEALTH]` shows state, baseline, step, estimated noise, 30-minute range, automatic reset floor, supporting environmental change, detector execution time in microseconds and free heap. `OFFSET_SUSPECT` in the existing message means an offset-like sequence is being observed. `FLATLINE_SUSPECT` is advisory; it does not reject readings or by itself cause a watchdog restart. Wi-Fi/Blynk reconnection retries no longer block sensor processing for seconds on every cycle.

The existing V3 message now includes a compact example such as `{H:NORMAL A:WATCH n:120 aq:12 ar:18 ad:-3 ae:0 hs:0 hn:2 hq:0 hg:1}`. `H` is the high-tier state (`LEARN`, `NORMAL`, `SUSPECT`, `CONFIRMED`); `A` is the advisory (`LEARN`, `IDLE`, `WATCH`, `SUSPECT`); and `n` is the number of retained one-minute samples. Advisory fields `aq`, `ar`, `ad`, `ae` are quiet minutes, 30-minute range, 30-minute mean change, and optional environmental context. High-tier fields `hs`, `hn`, `hq`, `hg` are candidate step size, estimated noise, quiet minutes, and whether clock/RTC/cooldown allow a reset. Ranges, changes, step and noise are in ppm; durations are in minutes; environmental flags and the guard are 0 or 1. To respect Blynk 0.6.1's 128-byte send buffer, an unusually long status uses a shorter `{H:... A:...}` summary; detailed output remains available on serial. Hover over the Windows dashboard Info message to see a live table explaining each available field, value, and state. If firmware sends a shorter summary, fields not included are marked unavailable. The serial `[HEALTH]` record contains the detailed values as well. The Windows dashboard already records V3 in `co2_log.csv` and `engineering_log.txt` while it runs; those logs normally retain seven days. The local Blynk server's separate history retention depends on its configuration. V3 and its logs contain diagnostic and sensor data, so keep private logs out of public Git history.

An approximate replay of the December 21 event using the dashboard's *smoothed* CSV CO2 value as a stand-in for both raw channels entered the advisory during the earlier plateau and cleared it during the subsequent fall. The actual raw UART/PWM readings were not available in that CSV, so this is not proof of the detector's real-device behavior or that the sensor was faulty. Legitimate high plateaus can also generate advisories.

This approach has an unavoidable ambiguity: a real abrupt CO2 rise followed by a sufficiently stable high plateau can look identical to an offset and can eventually lead to a reset. A slowly drifting fault without a qualifying step can be missed. Thresholds should be revisited against real device logs. Review the simulation results and device serial output before relying on autonomous recovery. Older sections below document historical versions and may describe superseded behavior.

# MH-Z19 Engineering Air Quality Monitoring System

A complete engineering-grade CO2 monitoring system based on:

* ESP8266 (NodeMCU)
* MH-Z19 CO2 sensor
* DHT22 temperature/humidity sensor
* Local Blynk server
* Windows Python dashboard
* Native Android dashboard

The system provides:

* Real-time CO2 monitoring
* Temperature and humidity monitoring
* Historical graphing
* CSV data logging (including engineering messages)
* Engineering diagnostics
* Recovery logic for unstable measurements
* Automatic reconnect handling
* Dark-theme Windows and Android dashboards
* WiFi RSSI monitoring (WiFi signal strength and quality)

---

# System Architecture

```text
MH-Z19 + DHT22
       │
       ▼
ESP8266 / NodeMCU
       │
       ▼
Local Blynk Server (Raspberry Pi 5)
       │
       ▼
Windows Python Dashboard  /  Android Dashboard
```

<p align="left">
  <img src="arduino-board.jpg" alt="ESP-8266 Board with pins used and labeled" width="300"/>
</p>

<p align="left">
  <img src="CO2-sensor1.jpg" alt="MH-Z19 CO2 sensor with UART and PWM outputs" width="500"/>
</p>

<p align="left">
  <img src="CO2-sensor2.jpg" alt="MH-Z19 CO2 sensor with UART and PWM outputs" width="500"/>
</p>

<p align="left">
  <img src="temp-hum-sensor.jpg" alt="DHT22 temperature/humidity sensor with 3-pin header" width="500"/>
</p>

---

# Components

## Hardware

### Main Controller

* ESP8266 NodeMCU

### Sensors

* MH-Z19 CO2 sensor
* DHT22 temperature/humidity sensor

### Indicators

* Green LED
* Orange LED
* Red LED

### Optional Recommended Components

* 100nF ceramic capacitor near MH-Z19 VCC/GND
* 47–220uF electrolytic capacitor near sensor supply
* Additional capacitor near fan supply

### UART Cross-Check Wiring (v8)

The MH-Z19 simultaneously outputs both PWM and UART from its onboard processor.
No existing wires need to be changed. Two additional wires enable UART cross-check
and remote calibration control:

| MH-Z19 Pin | ESP8266 Pin   | Direction                | Purpose                  |
| ---------- | ------------- | ------------------------ | ------------------------ |
| TX         | GPIO0  (D3)   | MH-Z19 → ESP8266 → Blynk | UART data to firmware    |
| RX         | GPIO15 (D8)   | ESP8266 → MH-Z19         | Commands to sensor       |

> **Note:** GPIO15 has a 10k pull-down on the NodeMCU board. This is correct —
> it holds the pin LOW during boot (required boot mode) and does not interfere
> with SoftwareSerial TX after boot.
>
> The firmware works normally without these wires. If unconnected, all UART
> features are silently disabled and the dashboard calibration buttons remain
> gray automatically with no code change needed.

---

# ESP8266 Firmware

File:

```text
sensorValue6.ino
```

## Features

### Sensor Monitoring

* CO2 via MH-Z19 PWM output (primary)
* CO2 via MH-Z19 UART output (cross-check, v8)
* Temperature via DHT22
* Humidity via DHT22

### Calibration Control (v8)

* Zero-point calibration triggered remotely via Blynk V20
* ABC (Automatic Baseline Calibration) enable/disable via Blynk V21
* ABC state reported to dashboard every cycle so button stays in sync after restart

### Engineering Protection Layers

The firmware implements a multi-layer protection architecture:

| Layer | Name                          | Purpose                                          |
| ----- | ----------------------------- | ------------------------------------------------ |
| 1     | PWM synchronization           | Prevent partial pulse reads                      |
| 2     | Full-cycle validation         | Detect corrupted timing                          |
| 3     | Rate-of-change rejection      | Reject impossible ppm jumps                      |
| 4     | WiFi coexistence protection   | Avoid WiFi timing corruption                     |
| 5     | ABC recovery logic            | Handle MH-Z19 recalibration disturbances         |
| 6     | Daily baseline validation     | Detect implausible baseline drift                |
| 7     | Rolling median rejection      | Immune to single/double corrupted readings       |
| 8     | Stuck sensor detection        | Detect frozen PWM output (hardware fault)        |
| 9     | Fault latching                | Prevent rapid OK/FAULT state oscillation         |
| 10    | Adaptive plausibility limits  | Context-aware rate and smoothing thresholds      |
| 11    | Software watchdog restart     | Auto-restart after 5 min with no valid reading   |
| 12    | Adaptive CO2 health monitor  | Guarded soft reset after persistent offset-like pattern |

---

# Diagnostic States

The firmware appends diagnostic states to Slovak status messages.

## Stable States

| State            | Meaning                   |
| ---------------- | ------------------------- |
| `[OK]`           | Normal stable operation   |
| `[OK_RECOVERED]` | Recovery from instability |
| `[BOOT]`         | Startup stabilization     |

## Error / Recovery States

| State               | Meaning                                           |
| ------------------- | ------------------------------------------------- |
| `[PWM_INVALID]`     | Invalid PWM timing                                |
| `[HIGH_TIMEOUT]`    | HIGH pulse timeout                                |
| `[LOW_TIMEOUT]`     | LOW pulse timeout                                 |
| `[PPM_RANGE]`       | Impossible ppm value                              |
| `[RATE_REJECT]`     | Impossible ppm jump rejected                      |
| `[RATE_RECOVERY]`   | Automatic deadlock recovery                       |
| `[ABC_RECOVERY]`    | MH-Z19 ABC disturbance suppression                |
| `[SENSOR_RECOVERY]` | Temporary fallback stabilization                  |
| `[FLATLINE_SUSPECT]` | Identical PWM value for 30 minutes; advisory only |
| `[FAULT_LATCHED]`   | Fault latch active — requires good reads to clear |
| `[WATCHDOG]`        | No valid reading for 5 min — restart imminent     |
| `[UART_CAL]`        | Zero calibration command just sent via UART       |
| `[WIFI_LOST]`       | WiFi disconnected                                 |
| `[BLYNK_LOST]`      | Blynk disconnected                                |
| `[WIFI_RECONNECT]`  | Reconnection in progress                          |
| `[OFFSET_FAULT]`    | Offset added to measured value sensed in data     |
| `[OFFSET_RECOVERY]` | Offset recovery from fault                        |

---

# Blynk Virtual Pins

| Virtual Pin | Direction      | Purpose                                                    |
| ----------- | -------------- | ---------------------------------------------------------- |
| V3          | Write          | Engineering message (Slovak + diagnostic state)            |
| V10         | Write          | Temperature (smoothed)                                     |
| V11         | Write          | Humidity (smoothed)                                        |
| V12         | Write          | CO2 ppm (PWM smoothed, primary)                            |
| V13         | Write          | CO2 ppm (UART raw, cross-check) — written only on success  |
| V20         | Read (handler) | Zero calibration trigger — write 1 to trigger              |
| V21         | Read+Write     | ABC state — written each cycle; write 1=enable / 0=disable |
| V22         | Write          | Manual sensor soft-reset trigger; write 1 (momentary) |

> **V13 absence detection:** If the UART wires are not connected, V13 is never
> written. The dashboard reads `None` for V13 and keeps calibration buttons
> gray/disabled automatically.

---

# Local Blynk Server

The project uses an older local Blynk server version running on Raspberry Pi 5.

Example configuration:

```cpp
char server[] = "192.168.xxx.xxx";
#define MY_BLYNK_PORT 8084
```

---

## Windows graph: local and server history

Dashboard 2.18 downloads available Blynk V12 history in a background thread when the app opens and whenever the selected 1, 3, 24, 48 or 168-hour range changes. The existing **Download Server History** button still exports server history. Triple-click the middle mouse button over the graph to request a fresh download without changing the range or zoom, including after the PC wakes. No periodic history downloads occur.

Use the mouse wheel over the graph to zoom around the pointer; double-click the graph with the left mouse button or select a different history range to reset zoom. The inspected view remains in place during live updates.

The graph retains local readings as **CO2 real-time [ppm]** (cyan), fills local gaps with actual Blynk **CO2 server saved [ppm]** (purple), and marks periods with no usable reading as **CO2 missing** (amber bands). Server points are approximately minute averages, not interpolated measurements. If any valid real-time sample exists in a server minute, that minute’s server point is omitted so the sources do not overlap. Historical temperature and humidity are not invented. Local log entries are never overwritten by the automatic fill; downloaded graph history remains in memory and slides out of the selected time window as it ages. Sensor warm-up and explicitly stale status are excluded where status history is available. If the server is unreachable, the graph uses local readings and shows missing intervals.

# Android Dashboard

The native Android dashboard connects securely to the same Blynk server as the Windows dashboard. The current development APK targets Android 17 and supports Android 8 (API 26) and newer. It is a test build, not a Google Play release; compatibility and layout should be checked on the actual phone or tablet.

<p align="center">
  <img src="Android_app_screenshot.jpg" alt="Android dashboard showing temperature, humidity, CO2 and history graph" width="320"/>
</p>

## Features

* Live temperature, humidity, CO2, sensor message and connection status, with a layout that adapts to phone orientation and larger screens.
* A CO2 graph that loads available server history on startup and adds live readings while the app is open. Cyan denotes server history and green denotes live readings; after a history refresh, readings supplied by the server appear as server history.
* Temperature overlaid as a light dotted line with a separate °C scale. Server history is shown when available; otherwise the graph begins with live readings collected while the app is open. Live-only temperature history is not retained after the app is fully closed.
* UART comparison beside the CO2 reading. An orange warning and the absolute difference in ppm appear when the PWM and UART readings differ by 50 ppm or more.
* Server, ESP8266 and Wi-Fi status, plus sensor reset, zero-calibration and ABC controls. The Android ABC preference is stored separately from Windows and is not automatically synchronized or enforced by the Android app.

History is available only if the local Blynk server has recorded it. In this setup, CO2 V12 is assigned to the Blynk SuperChart; temperature V10 and humidity V11 are live display values, so older temperature data may not be available from the server. **Refresh server history** downloads the available history again.

## Install or update

1. Copy the [current Android test APK](APK/MH-Z19-Dashboard-0.4.0.apk) to the phone or tablet and open it to install. Android may ask for permission to install apps from the chosen source or show a warning for a development-signed APK.
2. To update an existing installation, install the new APK over it without uninstalling. Updates require the same application ID and signing key. Existing imported settings should remain. A fresh install also works, but requires configuration import again.
3. Ensure the configured TLS hostname is reachable on the phone. On Android 17, allow the app's local-network permission when prompted. If it was denied, use **Network permission** or the app's system settings.

## Import `secrets.h`

1. Prepare a separate `secrets.h` using the example in the [secrets.h section](#secretsh). Set `BLYNK_AUTH`, `BLYNK_SERVER`, `BLYNK_PORT`, `BLYNK_TLS_HOST`, `BLYNK_TLS_PORT` and `UPDATE_INTERVAL_MS`. `BLYNK_TLS_HOST` must match the trusted server certificate; its DNS name must be reachable on the phone. The app does not import the ESP8266 Wi-Fi credentials.
2. Transfer the file to the phone securely. Open the dashboard, tap **Import secrets.h**, and choose the file in Android's file picker.
3. After upgrading from a pre-TLS version, import the updated file once to add the TLS hostname. The app stores the imported settings in its private storage and remembers them after it closes. Uninstalling the app or clearing its storage removes them; import the file again after a fresh installation. Re-import it after changing the Blynk token or server settings.

> Keep `secrets.h` and authentication tokens out of Git and other public locations. Windows dashboard 2.13 and Android 0.4.0 use certificate-verified HTTPS and have no HTTP fallback. The ESP8266 and the legacy Blynk phone app retain their existing connections.

---

# Windows Dashboard

File:

```text
dashboard.py
```
or included Windows executable 
```text
dashboard.exe
```
Note: The executable is a packaged version of the Python script. Both files require `secrets.h` to be in the same directory.

## Features

### Live Dashboard

* Temperature display
* Humidity display
* CO2 ppm display with colour coding by air quality level
* Engineering diagnostic messages
* Live connection status indicator (`CONNECTED` / `OFFLINE`)
* Last successful update timestamp
* All 5 HTTP calls run in a background thread, the UI stays responsive
* Check WiFi signal strength and quality
* Save last 7 days of data in TXT and CSV files
* Download all data from the server (contain data even if app is not run)

### Calibration Controls (v8)

Three buttons are available in the bottom bar next to the history selector:

| Button                  | Behaviour                                                                    |
| ----------------------- | ---------------------------------------------------------------------------- |
| Download Server History | Downloads historical data stored on the Blynk server                         |
| Zero Calibration        | Shows confirmation dialog, then sends zero-cal command via V20               |
| ABC                     | Toggles ABC on/off via V21. Colour indicates current state (see table below) |

**ABC button states:**

| Colour | Label     | Meaning                                           |
| ------ | --------- | ------------------------------------------------- |
| Gray   | `ABC: ?`  | UART wires not connected or state not yet queried |
| Green  | `ABC: ON` | ABC currently enabled                             |
| Red    | `ABC: OFF`| ABC currently disabled                            |

The Zero Calibration and ABC buttons are **automatically disabled (gray)** until
the firmware begins writing V13 (UART CO2). This detects whether the two UART
wires have been physically connected without any manual configuration.

### UART CO2 Cross-Check Display (v8)

A small label below the main CO2 value shows the UART reading each cycle:

| Display                         | Meaning                                  |
| ------------------------------- | ---------------------------------------- |
| `UART: N/A`                     | V13 not available (wires not connected)  |
| `UART: not wired`               | UART confirmed absent                    |
| `UART: 847.3 ppm ✓`             | Within 50 ppm threshold — agreement      |
| `UART: 902.1 ppm  ⚠ Δ+55`      | Significant difference — warning shown   |

### Historical Graph

Supported ranges:

* 1 hour
* 3 hours
* 24 hours
* 48 hours
* 7 days

### Logging

Two log files are generated from real-time sensor data pulled from the Blynk server:

| File                  | Purpose                        |
| --------------------- | ------------------------------ |
| `co2_log.csv`         | Historical sensor values       |
| `engineering_log.txt` | Diagnostic and connection logs |

### Historical Data Output from Blynk Server

Two historical CO2 sensor data files generated from the historical data (binary format) pulled from the Blynk server:
UPDATE: latest version saves also messages (text data) which are saved in:
`opt/blynk/data/user-email/history_1234567891_0_v3_text.txt`

| File  (example file name)                       | Purpose                                               |
| ----------------------------------------------- | ----------------------------------------------------- |
| `blynk_history_co2_20260528_202749.txt`         | Historical CO2 data from Blynk server in TXT format   |
| `blynk_history_export_20260528_202749.csv`      | Historical CO2 data from Blynk server in CSV format   |

### Dark Theme

* Engineering-style dark UI
* Dark matplotlib graph
* White axis labels and ticks
* High-contrast visibility

---

# Required Python Packages

Install dependencies:

```bash
pip install requests pandas matplotlib customtkinter numpy
```
or
```bash
pip install -r requirements.txt
```

---

# Project Structure

```text
project_folder/
│
├── dashboard.py
├── dashboard.exe
├── restart_events.py
├── APK/
├── Android_app_screenshot.jpg
├── abc_preference.txt
├── sensorValue6.ino
├── co2_health.h
├── co2_checkpoint.h
├── restart_journal.h
├── watchdog_policy.h
├── secrets.h
├── co2_log.csv
├── requirements.txt
└── README.md
```

> Generated at runtime: `engineering_log.txt`, `blynk_history_*.txt`, `blynk_history_export_*.csv`
> Needs to exist at runtime:  `abc_preference.txt`

---

# secrets.h

Create a file named:

```text
secrets.h
```

Example:

```cpp
#pragma once

#define WIFI_SSID    "YourWiFi"
#define WIFI_PASS    "YourPassword"
#define BLYNK_AUTH   "YourAuthToken"
#define BLYNK_SERVER "xxx.xxx.xxx.xxx"
#define BLYNK_PORT   "8084"
#define BLYNK_TLS_HOST "your-certificate-hostname.example"
#define BLYNK_TLS_PORT "9443"
#define UPDATE_INTERVAL_MS "5000"
```

---

# Running the Dashboard

Start the dashboard:

```bash
python dashboard.py
```
or
```bash
dashboard.exe
```


<p align="center">
  <img src="dashboard_screenshot.jpg" alt="Dashboard Screenshot" width="900"/>
</p>


---

# Dashboard Features

## Live CO2 Graph

The dashboard automatically:

* logs measurements every cycle
* updates graph in real time
* supports selectable history ranges
* dynamically formats timestamps
* displays sparse data correctly

---

# CSV Logging Format

Example:

```csv
timestamp,temperature,humidity,co2,message
2026-05-26 17:29:04,27.61,42.81,810.0,"Vzduch sa zhorsuje. [OK]"
```

---

# Engineering TXT Log

Example:

```text
[example timestamp] HTTPS request: status 200
[2026-05-26 17:29:04] PIN V12 RAW RESPONSE: ["810.000"]
[2026-05-26 17:29:04] Graph updated for 24h range
```

---

# CO2 Quality Thresholds

| CO2 ppm     | Quality              | Dashboard Colour | LED    |
| ----------- | -------------------- | ---------------- | ------ |
| < 800       | Good                 | Green            | Green  |
| 800 – 1000  | Moderate             | Yellow           | Green  |
| 1000 – 1500 | Poor — ventilate     | Orange           | Orange |
| > 1500      | Critical             | Red              | Red    |

A dashed red reference line is drawn at 1000 ppm on the dashboard graph.

---

# LED Indicators

| LED    | Condition            |
| ------ | -------------------- |
| Green  | Good air             |
| Orange | Poor. Ventilate      |
| Red    | Critical air quality |

---

# Automatic Recovery Features

The firmware includes advanced recovery systems:

## Rate-Reject Recovery

Prevents permanent lockup after false spikes.

## ABC Recovery

Suppresses unstable MH-Z19 recalibration events.

## WiFi Recovery

Automatically reconnects WiFi and Blynk.

## Sensor Recovery

Maintains stable output during temporary invalid reads.

---

# Recommended Hardware Improvements

For maximum stability:

* add local decoupling capacitors
* avoid GPIO16 for PWM input
* separate fan airflow from direct sensor intake
* use stable 5V power supply
* avoid noisy USB power sources

---

# Known Engineering Notes

## MH-Z19 Startup Delay

The sensor may require several PWM cycles before reflecting environmental changes.

## WiFi Timing Interference

ESP8266 WiFi activity can disturb pulse timing measurements.

## ABC Recalibration

MH-Z19 automatic baseline calibration can temporarily produce unstable values around 24h uptime.

The firmware includes mitigation logic for these behaviors.

## Sensor Drift and Zero Calibration

The MH-Z19 PWM output can drift upward slowly over weeks. The root cause is typically
ABC operating without a clean outdoor-air baseline reference.

To recalibrate:

1. Place the sensor in fresh outdoor air
2. Leave running for at least 20 minutes
3. Click **Zero Calibration** in the dashboard and confirm the dialog
4. The firmware sends the UART zero-cal command and sets `[UART_CAL]` state

> This requires the two UART wires (GPIO13/GPIO15) to be physically connected.

## ABC Auto-Calibration Behaviour

ABC assumes the lowest CO2 reading seen in any 24-hour window is ~400 ppm (fresh air).
If the sensor is always in an occupied room without ventilation, ABC has no clean reference
and the baseline can drift upward over time. In this case, consider disabling ABC via the
dashboard button and performing periodic manual zero calibration instead.

## UART State After Power Cycle

`abcEnabled` resets to `true` on every power cycle (factory default). If ABC was
previously disabled via the dashboard, it must be disabled again after restart.
The dashboard ABC button will show the actual state reported by the firmware via V21.

---


### Advanced Dashboard Features

The current dashboard implementation additionally includes:

* Live connection status indicator (`CONNECTED` / `OFFLINE`)
* Last successful update timestamp
* Clickable graph inspection for historical sensor values
* CO2 threshold reference line at 1000 ppm
* Automatic min/max CO2 annotations for visible graph range
* Dynamic CO2 colour coding by air quality level
* Smart adaptive timestamp formatting
* Exactly 6 evenly spaced graph time ticks
* Automatic dark-theme reapplication after graph redraw
* Historical data export directly from the Blynk server
* Automatic gzip decompression support for old Blynk history responses
* Human-readable TXT exports from binary Blynk history storage
* CSV export of downloaded Blynk history
* Startup diagnostics and connectivity testing
* Detailed engineering TXT logging for HTTP requests and parsing operations
* Button to perform CO2 sensor's zero calibration (in fresh air)
* Button to perform CO2 sensor's reset
* Button to enable/disablle ABC (automatic calibration every 24 hours) - persistent with check

### Graph Interaction

The dashboard graph supports direct mouse interaction.

Clicking any point on the graph displays:

* Timestamp
* Temperature
* Humidity
* CO2 ppm value

The dashboard automatically finds the nearest logged data point to the click position.

### Historical Export Files

The dashboard can download historical sensor data stored internally on the Blynk server even if the dashboard was not running at the time.

Additional generated files may include:

| File Example | Purpose |
| --- | --- |
| `blynk_history_temperature_YYYYMMDD_HHMMSS.txt` | Human-readable temperature history |
| `blynk_history_humidity_YYYYMMDD_HHMMSS.txt` | Human-readable humidity history |
| `blynk_history_co2_YYYYMMDD_HHMMSS.txt` | Human-readable CO2 history |
| `blynk_history_export_YYYYMMDD_HHMMSS.csv` | Combined CSV export for all sensors |

### Dashboard Connection Diagnostics

The dashboard logs:

* HTTP request status codes
* Raw Blynk virtual pin responses
* Graph update cycles
* Parsing failures
* Connection failures
* Sensor download failures
* Startup diagnostics
* Historical export operations


# Industrial Protection Logic

The firmware implements additional industrial-style protection and validation systems designed to improve long-term stability of the MH-Z19 sensor under noisy real-world operating conditions.

These systems are intended to reduce:

* false ppm spikes
* corrupted PWM timing reads
* WiFi-induced measurement instability
* automatic baseline calibration disturbances
* deadlocked recovery states
* unstable startup behaviour
* graph corruption caused by invalid sensor values

## PWM Synchronization Protection

The firmware synchronizes to complete PWM cycles before calculating ppm values.

This prevents:

* partial pulse reads
* corrupted timing windows
* invalid duty-cycle calculations

## Full-Cycle Timing Validation

Every PWM measurement cycle is validated for:

* HIGH pulse timeout
* LOW pulse timeout
* impossible cycle duration
* corrupted pulse structure

Invalid cycles are rejected before ppm conversion.

## Rate-of-Change Rejection Logic

The firmware rejects physically impossible ppm jumps between consecutive readings.

Examples:

* sudden spikes caused by WiFi interrupts
* corrupted pulse timing
* transient electrical noise

This protection prevents graph corruption and unstable dashboard behaviour.

## Automatic Recovery State Machine

The firmware includes automatic multi-stage recovery handling.

Recovery modes include:

| Recovery Mode | Purpose |
| --- | --- |
| `RATE_RECOVERY` | Recover from repeated rejected spikes |
| `ABC_RECOVERY` | Stabilize after MH-Z19 automatic baseline recalibration |
| `SENSOR_RECOVERY` | Temporary fallback handling during unstable reads |
| `OK_RECOVERED` | Return-to-normal stabilization confirmation |

## WiFi Coexistence Protection

ESP8266 WiFi activity can interfere with precise PWM timing measurements.

The firmware includes timing mitigation logic to reduce:

* PWM jitter
* invalid pulse reads
* corrupted ppm calculations during RF activity

## Baseline Drift Validation

The firmware monitors long-term baseline behaviour to detect:

* unrealistic daily baseline shifts
* unstable recalibration events
* abnormal sensor drift

## Startup Stabilization Logic

During boot, the firmware enters a controlled stabilization phase before reporting normal operational status.

This avoids:

* invalid startup ppm values
* unstable warm-up measurements
* false alarms immediately after power-on

## Rolling Median Outlier Rejection (Layer 7)

A circular buffer of 5 raw samples is maintained. The median is computed each cycle
and used as the primary input to the smoother instead of the single raw reading.

Benefits:

* immune to single or double corrupted readings (WiFi spikes, ABC glitches)
* a real sustained CO2 change is reflected after 3 consecutive cycles at the new level
* consensus override allows large genuine changes to pass after 3 consecutive median agreements
* prevents permanent blocking of real ventilation events by the rate limiter

## Stuck Sensor Detection (Layer 8)

An identical raw PWM value above the existing low-CO2 guard for 30 minutes is flagged as a possible flatline. A flatline is diagnostic only: a stable real environment can also produce repeated integer readings. See the current health monitor update above.

## Fault Latching (Layer 9)

Prevents rapid OK/FAULT state oscillation during intermittent noise bursts.

* fault latches after 5 consecutive bad readings
* latch clears only after 3 consecutive fully valid readings
* while latched, smoothing alpha is reduced to 0.05 to prevent stray readings corrupting the display

## Adaptive Plausibility Thresholds (Layer 10)

The rate-of-change limit is context-aware rather than fixed:

| Context                    | Limit  | Reason                          |
| -------------------------- | ------ | ------------------------------- |
| Boot / not yet stable      | 700    | sensor warming up               |
| ABC time window (20–28 h)  | 800    | known ABC jumps                 |
| Strong downward trend      | 700    | active ventilation              |
| After fault recovery       | 400    | be conservative                 |
| Normal operation           | 500    | nominal                         |

The smoothing alpha is also adaptive based on the confirmed delta:

| Delta        | Alpha | Behaviour          |
| ------------ | ----- | ------------------ |
| > 200 ppm    | 0.75  | Fast tracking      |
| > 50 ppm     | 0.55  | Medium             |
| > 20 ppm     | 0.40  | Moderate           |
| ≤ 20 ppm     | 0.25  | Heavy smoothing    |

## Software Watchdog Restart (Layer 11)

If no valid reading is accepted within 5 minutes the device logs the event and calls
`ESP.restart()`. This recovers from:

* PWM signal loss (cable fault, sensor power loss)
* sustained WiFi interference causing all readings to fail
* any software deadlock in the protection logic

The watchdog resets on every accepted measurement and does not fire during normal operation.

## UART Cross-Check and Calibration (v8)

The firmware reads CO2 via SoftwareSerial UART in parallel with the PWM path.

| Feature             | Description                                                          |
| ------------------- | -------------------------------------------------------------------- |
| Cross-check         | UART reading compared to PWM each cycle, delta logged to serial      |
| V13 reporting       | UART ppm written to Blynk only on valid read                         |
| Zero calibration    | Triggered remotely via V20; sends 9-byte UART command to sensor      |
| ABC control         | Enabled/disabled remotely via V21; state persisted across sessions   |
| Reset               | Triggered remotely via V22; sends 9-byte UART command to sensor      |
| Auto-detection      | Dashboard detects UART absent (V13 = None) and disables buttons      |

## Industrial Logging Philosophy

The system was designed using engineering-style diagnostics where failures are explicitly logged rather than silently ignored.

Diagnostic logging includes:

* sensor timing failures
* recovery state transitions
* WiFi reconnect attempts
* Blynk reconnect events
* parsing failures
* graph update diagnostics
* historical export diagnostics

## Serial Diagnostic Fields

The firmware prints a diagnostic block every 5 seconds over USB serial (115200 baud):

| Field  | Shows                                                           |
| ------ | --------------------------------------------------------------- |
| TEMP   | Smoothed temperature (°C)                                       |
| HUM    | Smoothed humidity (%)                                           |
| RAW    | Last accepted raw ppm (ppm5)                                    |
| SMTH   | Smoothed CO2 ppm                                                |
| LAST   | lastValidPPM — fallback anchor value                            |
| DMIN   | Daily minimum ppm                                               |
| ABC    | ABC recovery mode active (0/1)                                  |
| DIAG   | Current diagnostic state string                                 |
| ALPH   | Current adaptive smoothing alpha                                |
| RLIM   | Current adaptive rate-of-change limit (ppm)                     |
| MEDY   | Median buffer ready (0/1)                                       |
| MEDN   | Last computed median value                                      |
| MEDC   | Median consensus counter                                        |
| STCK   | Stuck counter / OK or STUCK                                     |
| FLTC   | Consecutive faults / OK or LATCHED                              |
| TFLT   | Lifetime total fault count                                      |
| TMRJ   | Lifetime median-rejected spike count                            |
| WDGT   | Seconds since last valid reading / 300s limit                   |
| RATE   | Rate-reject consecutive counter                                 |
| UART   | Last UART CO2 reading (ppm), delta vs PWM; or -1 if not wired  |
| UABC   | ABC enable state: ON or OFF                                     |


# Version

Dashboard (Windows EXE file):

```text
v2.8
```

SensorValue6.ino (firmware for Arduino IDE):

```text
6.17.0
```

The firmware prints its version at boot and in each serial diagnostic block. The version confirms the flashed firmware; changing this file does not update the board until it is uploaded.

---

# License

Personal engineering / educational use.

This project is provided for educational and experimental purposes only and is supplied "as is" without warranty of any kind. Use at your own risk. The author assumes no liability for any damages, hardware failures, inaccurate measurements, data loss, or other consequences resulting from the use or misuse of this project.
