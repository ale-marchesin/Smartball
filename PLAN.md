# SmartBall Prototype 2 — Implementation Plan

## Goal
Place the ESP32-C3 PICO + ICM-20948 inside a foam basketball and track throw statistics (throws only). No hardware changes. Each phase delivers independently testable, incremental value.

## Architecture
```
ESP32 firmware                          Web dashboard (Chrome + Web Bluetooth)
┌──────────────────────┐                ┌──────────────────────────────┐
│  ICM-20948 @50Hz     │                │                              │
│       │              │   BLE notify   │  Raw data characteristic     │
│  Raw sensor data ────┼───────────────▶│  (debug graph, collapsible)  │
│       │              │                │                              │
│  Throw detector      │   BLE notify   │  Throw event characteristic  │
│  (state machine) ────┼───────────────▶│  (dashboard, history table)  │
│       │              │                │                              │
│  Spin estimator      │                │  Throw counter, stats,       │
│  Calibration         │                │  height estimate, spin rate  │
└──────────────────────┘                └──────────────────────────────┘
```

Two BLE characteristics on the same service:
- **Raw data** (existing, `beb5483e-...`): 18-byte packets at ~50Hz — accel + gyro + range codes
- **Throw events** (new): compact packets emitted once per completed throw

---

## Phase 1 — Dual-mode BLE + on-device throw detection ✅ DONE

**Scope:** Firmware only. No web changes.

### What was built
- Second BLE characteristic (`e7a5c3d0-...`) for throw events — 10-byte packets with duration, peak launch/impact accel
- Throw detection state machine: IDLE→LAUNCH→FREE_FALL→IMPACT→IDLE with debounced impact detection
- Thresholds: launch >2.5g, free-fall <0.5g, impact >3.0g, quiet <1.2g
- State debug flag (`STATE_DEBUG`) for transition logging and threshold tuning
- Per-sample serial spam gated behind `SERIAL_DEBUG` flag
- Switched to **SparkFun ICM-20948 library** — handles all bank switching, register layout, and scaling correctly
- Sensor confirmed at ±16g accel, ±2000°/s gyro via library configuration
---

## Phase 2 — Throw statistics dashboard ✅ DONE

**Scope:** Web only. No firmware changes.

### What was built
- New file `prototype/smartball-dashboard.html` — separate from the original debug tool
- Dual BLE connection: subscribes to both raw data and throw event characteristics on the same service
- Throw counter (persists across disconnects within session) + last-throw panel (duration, peak launch, peak impact)
- Throw history table: most recent 50 throws, newest at top, tabular-nums formatting
- Raw graph toggle: collapsed by default, chart only draws when visible; subscription stays active
- Connect/Disconnect toggle button: manual disconnect via `gatt.disconnect()`, clean reset on BLE disconnect
- Forward-compatible packet parsing: 10-byte (Phases 1/3) and 11-byte (Phase 4) with spin/height/fields parsed by length
### Changes to `prototype/smartball-bt.html` → new file `prototype/smartball-dashboard.html`

#### 2.1 Connect to both characteristics
- Connect to `SmartBall` device as before
- Get both the raw characteristic and the throw event characteristic
- Subscribe to notifications on both

#### 2.2 Dashboard layout
```
┌─────────────────────────────────────────┐
│  SmartBall Throw Tracker                │
│                                         │
│  ┌──────────┐  ┌────────────────────┐   │
│  │ Throws   │  │ Last Throw         │   │
│  │   42     │  │ Duration: 0.82s    │   │
│  │          │  │ Peak Launch: 5.2g  │   │
│  └──────────┘  │ Peak Impact: 8.1g  │   │
│                └────────────────────┘   │
│                                         │
│  Throw History                          │
│  #  │ Duration │ Launch │ Impact │ ...  │
│  ───┼──────────┼────────┼────────┼───   │
│  42 │ 0.82s    │ 5.2g   │ 8.1g   │      │
│  41 │ 0.65s    │ 4.8g   │ 7.3g   │      │
│  ...│          │        │        │      │
│                                         │
│  [Show Raw Graph]  (collapsed by default)  │
│  ┌ Accelerometer (g) ──────────────────┐   │
│  │ X: red  Y: green  Z: blue (line)    │   │
│  └─────────────────────────────────────┘   │
│  ┌ Gyroscope (°/s) ────────────────────┐   │
│  │ Gx: orange  Gy: lime  Gz: blue      │   │
│  └─────────────────────────────────────┘   │
```

#### 2.3 State management
- Throw counter (persists across BLE disconnects within the session)
- Array of throw objects: `{ id, duration_ms, peakLaunch, peakImpact, avgSpin, heightDm, flags }`
- History table: most recent 50 throws, newest at top
- Last-throw panel updates instantly on each event

#### 2.4 Keep debug graphs
- Collapsible section with two stacked canvas charts — accelerometer and gyroscope
- Still subscribes to raw data, only draws when visible
- Gyro chart added: 3-axis angular velocity (°/s), same line-chart style as accel

### Acceptance criteria
- Open in Chrome, connect to ESP32 running Phase 1 firmware
- Toss the board: throw counter increments, stats appear
- History table populates correctly
- Raw graph toggleable, shows live data when expanded

---

## Phase 3 — Spin rate estimation ✅ DONE

**Scope:** Firmware (minor) + web (minor).
### What was built
- Accumulate gyro magnitude (sqrt(gx²+gy²+gz²)) during FREE_FALL state each 50Hz loop iteration
- On throw complete: compute average spin over the free-fall window → `avg_spin_dps` (uint16, deg/s)
- Populate packet bytes 7-8 and set flags bit 0 (valid_spin)
- New "Avg Spin" row in last-throw panel and "Avg Spin" column in history table on dashboard
- Display in °/s format, backward-compatible with Phase 1/2 packets (shows 0°/s)

### Changes to firmware
- During FREE_FALL state: sample gyro magnitude (sqrt(gx² + gy² + gz²)) each loop iteration
- On IMPACT: compute average gyro magnitude over the free-fall window → avg_spin (deg/s)
- Populate `avg_spin_dps` field in the throw event packet
- Set `flags` bit 0 = 1 (valid_spin)

### Changes to web
- Add "Spin" column to throw history table
- Add "Avg Spin" row to last-throw panel
- Display in RPM or deg/s with 1 decimal

### Acceptance criteria
- Toss with backspin vs. no spin: spin column shows clearly different values
- Spin field present in all throw events (non-zero for actual throws)

---

## Phase 4 — Orientation calibration + throw height ✅ DONE

**Scope:** Firmware + web.

### What was built
- **Rest-detection calibration:** When smoothed accel magnitude is within 5% of 1.0g for >2s while IDLE, records gravity vector `G_down[3]` (float). Resets on motion or during throws. `[CALIB]` serial output on calibration.
bi|- **EMA smoothing (α=0.3):** Exponential moving average applied to raw accel magnitude before feeding the state machine. `smoothedMag` used for FREE_FALL, IMPACT, and QUIET transitions; IDLE→LAUNCH uses raw `mag` to avoid EMA lag on brief throw spikes. Raw `mag` still used for all peak capture. Reduces false triggers from sensor noise inside foam.
- **Height estimate:** Free-fall duration tracked from LAUNCH→FREE_FALL transition to IMPACT. Height ≈ ½·9.81·(t/2)² with parabolic model. Event packet extended to 11 bytes — `height_dm` (uint8, decimeters) at byte [9], flags at byte [10] with bit 1 = valid_height.
- **Web height display:** "Height" row in last-throw panel and "Height" column in history table. Display in meters (height_dm / 10) with 1 decimal. Forward-compatible with existing 10-byte packet parser.

### Acceptance criteria
- Ball at rest on desk: system calibrates, dashboard shows reasonable orientation
- Throw of known height (e.g., ~2m toss): height estimate within ±30%
- False triggers reduced compared to Phase 1-3
---

## Implementation notes

### Thresholds are starting points
The 3.0g / 0.6g / 4.0g thresholds assume direct hand throws of the bare board. Inside foam, acceleration will be dampened. Expect to tune after first foam test. Consider making thresholds configurable via a third BLE characteristic (writeable) for easy field tuning without reflashing.

### Launch sensitivity (post-Phase 4 tuning)
Short throws were not being detected because EMA smoothing (α=0.3) damped the brief launch spike below the 2.5g threshold before the state machine could react. The IDLE→LAUNCH transition now uses raw `mag` directly — no EMA lag. All other state transitions remain on `smoothedMag` for noise rejection. If false positives appear (e.g., from aggressive shaking), raise `LAUNCH_THRESH` or add a minimum-samples-above-threshold counter.

### Packet format evolution
The throw event packet grows from 10 to 11 bytes across phases. This is fine — the web parser uses the packet length to determine which fields are present. Backward-compatible: Phase 2 web can parse Phase 1 packets, Phase 3 web can parse Phase 1-3 packets.

### No hardware changes
All work is firmware + web. The existing wiring (I2C on pins 7/6, LiPo power) stays as-is. When you're ready to embed in foam, the board just gets placed inside — no rewiring.

### Files changed
| File | Phase 1 | Phase 2 | Phase 3 | Phase 4 |
|------|---------|---------|---------|---------|
| `prototype/smartball-bt/smartball-bt.ino` | ✓ | — | ✓ | ✓ |
| `prototype/smartball-dashboard.html` | — | ✓ (new) | ✓ | ✓ |
