# SmartBall — Project Context for Coding Agents

ESP32-C3 PICO + ICM-20948 inertial sensor inside a foam basketball. Tracks throw statistics via BLE to a Chrome Web Bluetooth dashboard.

## Architecture

```
ESP32 firmware (Arduino)              Web dashboard (vanilla HTML/JS)
┌──────────────────────────┐          ┌──────────────────────────────┐
│ ICM-20948 @50Hz          │  BLE     │ Raw data characteristic      │
│   → raw sensor data ─────┼─────────▶│ (debug graph, collapsible)   │
│                          │          │                              │
│ Throw state machine      │  BLE     │ Throw event characteristic   │
│   → event packets ───────┼─────────▶│ (dashboard, history table)   │
│                          │          │                              │
│ Spin estimation          │          │ Throw counter, stats,        │
│ Height estimation        │          │ height, spin rate            │
│ Calibration              │          │                              │
└──────────────────────────┘          └──────────────────────────────┘
```

- **Firmware:** `prototype/smartball-bt/smartball-bt.ino` — Arduino sketch for ESP32-C3
- **Dashboard:** `prototype/smartball-dashboard.html` — single-file vanilla HTML/JS, no build step
- **Debug tool:** `prototype/smartball-bt.html` — older single-characteristic debug viewer
- **Planning:** `PLAN.md` — phased implementation record (all 4 phases complete)

## Build & Flash (Firmware)

Board: **ESP32-C3 PICO** (RISC-V)
Framework: Arduino
Libraries: SparkFun ICM-20948 (Arduino library manager), ESP32 BLE (built-in)

### Via Arduino IDE
1. Install ESP32 board support (esp32 by Espressif, v2.x+)
2. Select board: "ESP32C3 Dev Module"
3. Install library: "SparkFun ICM-20948 Arduino Library"
4. Configure: USB CDC On Boot = Enabled, Flash Size = 4MB
5. I2C pins: SDA=7, SCL=6 (defined in `Wire.begin(7, 6)`)

### Via PlatformIO (alternative)
```ini
[env:esp32-c3-devkitm-1]
platform = espressif32
board = esp32-c3-devkitm-1
framework = arduino
monitor_speed = 115200
lib_deps = sparkfun/SparkFun ICM-20948 Arduino Library@^1.2
build_flags = -DARDUINO_USB_CDC_ON_BOOT=1
```

## Web Dashboard

Open `prototype/smartball-dashboard.html` directly in Chrome (no server needed).
Requires Web Bluetooth API — only works in Chrome/Edge on desktop or Android.

## BLE Protocol

Service UUID: `4fafc201-1fb5-459e-8fcc-c5c9c331914b`

### Characteristic 1: Raw Data (`beb5483e-36e1-4688-b7f5-ea07361b26a8`)
18-byte packets at ~50Hz (NOTIFY + READ):
| Offset | Type   | Field              |
|--------|--------|--------------------|
| 0-3    | uint32 | timestamp_ms (LE)  |
| 4-5    | int16  | accel_x (LSB=2mg)  |
| 6-7    | int16  | accel_y (LSB=2mg)  |
| 8-9    | int16  | accel_z (LSB=2mg)  |
| 10-11  | int16  | gyro_x (LSB=62.5m°/s) |
| 12-13  | int16  | gyro_y (LSB=62.5m°/s) |
| 14-15  | int16  | gyro_z (LSB=62.5m°/s) |
| 16     | uint8  | accel_range_code (3=±16g) |
| 17     | uint8  | gyro_range_code  (3=±2000°/s) |

### Characteristic 2: Throw Events (`e7a5c3d0-1fb5-459e-8fcc-c5c9c331914c`)
11-byte packet per completed throw (NOTIFY + READ):
| Offset | Type   | Field              |
|--------|--------|--------------------|
| 0      | uint8  | event_type (0x01=throw_complete) |
| 1-2    | uint16 | duration_ms        |
| 3-4    | int16  | peak_launch_accel (LSB=2mg) |
| 5-6    | int16  | peak_impact_accel (LSB=2mg) |
| 7-8    | uint16 | avg_spin_dps       |
| 9      | uint8  | height_dm (0-255 dm = 0-25.5m) |
| 10     | uint8  | flags (bit0=valid_spin, bit1=valid_height) |

The dashboard parser handles 10-byte packets (Phase 1 format, flags at byte 9) for backward compat.

## Throw Detection State Machine

```
IDLE ──[mag > LAUNCH_THRESH]──▶ LAUNCH
                                  │
                   [timeout 2s]   │  [smoothedMag < FREEFALL_THRESH]
                     IDLE ◀───────┼────────────────▶ FREE_FALL
                                                   │
                            [timeout 5s]            │  [smoothedMag > IMPACT_THRESH]
                              IDLE ◀───────────────┼────────────▶ IMPACT
                                                                   │
                                                   [debounce 100ms + quiet]
                                                         IDLE ◀───┘
```

Thresholds (all in g):
- `LAUNCH_THRESH`: 2.5g
- `FREEFALL_THRESH`: 0.5g
- `IMPACT_THRESH`: 3.0g
- `QUIET_THRESH`: 1.2g

IDLE→LAUNCH uses raw magnitude. All other transitions use EMA-smoothed magnitude (α=0.3).

## Key Conventions

- **Accel scaling:** ICM-20948 returns milli-g via library; divided by 1000 for g in code.
  Packet encoding: g * 500 → int16 (LSB = 2mg).
- **Gyro scaling:** ICM-20948 returns °/s directly via library.
  Packet encoding: °/s * 16 → int16 (LSB = 62.5m°/s).
- **Debug flags:** `SERIAL_DEBUG` (per-sample output, off), `STATE_DEBUG` (state transitions + mag, on).
- **Height formula:** h = ½ · 9.81 · (t_freefall / 2)², parabolic model.
- **No build step for web:** HTML files are opened directly. No npm, no bundler.
- **Forward-compatible parsing:** Dashboard uses `bytes.length` to determine which fields are valid.
- **Single-file architecture:** Each HTML file is self-contained (CSS + JS inline).
- **Color scheme:** Dark theme (#1a1a2e bg, #00d4ff accent).

## Editing Guidance

### When modifying firmware
- The `.ino` file uses the SparkFun library (`ICM_20948_I2C`, `ICM_20948.h`). All sensor access goes through `myICM.accX()`, `.gyrX()`, etc.
- I2C on pins 7 (SDA), 6 (SCL) at 400kHz.
- BLE callbacks (`MyServerCallbacks`) handle connect/disconnect with auto re-advertising.
- Any new sensor configuration must go through the SparkFun library's API, not raw register writes.

### When modifying the dashboard
- Pure vanilla JS — no frameworks, no modules, no polyfills needed.
- `navigator.bluetooth` API is the only browser API beyond standard DOM.
- Chart drawing uses Canvas 2D API — no Chart.js or other libs.
- `handleThrowEvent` is the central dispatch for new throw data.
- `updateDashboard` rebuilds the history table DOM from the `throws[]` array.
- Graph data accumulation and drawing are in `handleRawData` / `drawChart`.

### Common tasks
- **Tuning thresholds:** Change `#define` values in `.ino`; reflash; watch `STATE_DEBUG` serial output.
- **Adding a BLE characteristic:** Pattern from existing `pCharacteristic` + `pEventCharacteristic`.
- **Extending the event packet:** Append bytes at end; increment packet size; add parse logic in `handleThrowEvent`.
- **Adding dashboard panel:** Follow card grid pattern; add field to `entry` object + `updateDashboard`.
