# SmartBall

An **ESP32-C3 PICO + ICM-20948** inertial sensor embedded inside a foam basketball that tracks throw statistics in real time over Bluetooth Low Energy (BLE) and displays them in a zero-dependency Web Bluetooth dashboard.

## Demo

Watch the demo video: [demo/smartball-finale.mp4](demo/smartball-finale.mp4)

## Features

- **On-device throw detection** via a 4-state machine (`IDLE → LAUNCH → FREE_FALL → IMPACT → IDLE`) with EMA smoothing and debounced impact detection.
- **Per-throw metrics**:
  - Throw counter & history table (most recent 50 throws)
  - Flight duration (`s`)
  - Peak launch & impact acceleration (`g`, up to ±16g)
  - Average spin rate during free fall (`°/s`, up to ±2000°/s)
  - Estimated throw height (`m`, parabolic free-fall model)
- **Rest-detection calibration** for gravity vector reference when stationary.
- **Dual BLE characteristics**: compact 11-byte throw event packets + 50 Hz raw accelerometer/gyroscope stream for live collapsible debug charts.
- **Single-file web dashboard**: pure vanilla HTML/CSS/JS with Canvas 2D charts — no server, bundler, or npm packages required.

## Architecture

```text
ESP32-C3 Firmware (Arduino)           Web Dashboard (Chrome / Edge + Web Bluetooth)
┌──────────────────────────┐          ┌───────────────────────────────────────────┐
│ ICM-20948 @ 50Hz         │   BLE    │ Raw data characteristic                   │
│   → raw sensor stream ───┼─────────▶│ (collapsible live accel & gyro charts)    │
│                          │          │                                           │
│ Throw state machine      │   BLE    │ Throw event characteristic                │
│   → 11-byte event ───────┼─────────▶│ (counter, last throw card, history table) │
│   → spin & height est.   │          │                                           │
│   → rest calibration     │          │                                           │
└──────────────────────────┘          └───────────────────────────────────────────┘
```

## Requirements

> **Note:** This project uses **Arduino/ESP32 (C++)** and **vanilla HTML/JS** (no Python or Node.js dependencies), so a `requirements.txt` is not needed.

### Hardware
- **ESP32-C3 PICO** (RISC-V microcontroller with BLE)
- **ICM-20948** 9-DoF IMU connected via I2C (`SDA = GPIO 7`, `SCL = GPIO 6`, `AD0 = 0` / address `0x68`)
- LiPo battery (for untethered use inside the foam basketball)

### Firmware Software
- **Arduino IDE** (v2.x recommended) with:
  - Board package: `esp32` by Espressif (`v2.x+`) — select **ESP32C3 Dev Module**
  - Library: **SparkFun ICM-20948 Arduino Library** (`^1.2`)
  - Built-in ESP32 BLE library
- *(Optional alternative)* **PlatformIO** with `platform = espressif32`

### Web Dashboard
- A browser supporting the **Web Bluetooth API** (**Google Chrome** or **Microsoft Edge** on desktop or Android).

## Project Structure

```text
smartball/
├── prototype/
│   ├── smartball-bt/
│   │   └── smartball-bt.ino      # ESP32-C3 Arduino firmware
│   ├── smartball-dashboard.html  # Main Web Bluetooth throw tracker dashboard
│   └── smartball-bt.html         # Legacy single-characteristic debug viewer
├── demo/
│   └── smartball-finale.mp4      # Prototype demo video
├── PLAN.md                       # Phased implementation plan & notes
├── AGENTS.md                     # Technical reference & BLE protocol spec
├── .gitignore
└── README.md
```

## Setup & Usage

### 1. Flash the Firmware (Arduino IDE)

1. Install the **esp32** board package by Espressif in Arduino IDE.
2. Install **SparkFun ICM-20948 Arduino Library** from the Library Manager.
3. Open `prototype/smartball-bt/smartball-bt.ino`.
4. Configure the board settings:
   - **Board:** `ESP32C3 Dev Module`
   - **USB CDC On Boot:** `Enabled`
   - **Flash Size:** `4MB`
5. Connect the ESP32-C3 via USB and upload.

*(For PlatformIO configuration, see [AGENTS.md](AGENTS.md).)*

### 2. Open the Web Dashboard

1. Open `prototype/smartball-dashboard.html` directly in **Chrome** or **Edge** (or host this repository on **GitHub Pages** to access it over HTTPS from any device).
2. Click **Connect** and select the `SmartBall` BLE device.
3. Throw the ball to see live throw counts, duration, peak acceleration, spin rate, and height estimates. Expand **Show Raw Graph** to view live accelerometer and gyroscope waveforms.

## Documentation

- [PLAN.md](PLAN.md) — Implementation phases, state machine tuning notes, and design decisions.
- [AGENTS.md](AGENTS.md) — Full BLE GATT UUIDs, binary packet layouts, scaling factors, and firmware conventions.
