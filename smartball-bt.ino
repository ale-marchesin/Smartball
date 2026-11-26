#include <Wire.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include "ICM_20948.h"

// Serial debug: set to 0 to suppress per-sample output (throw events always print)
#define SERIAL_DEBUG 0
// State debug: prints transitions and mag when not IDLE (helps tune thresholds)
#define STATE_DEBUG 1

// Throw detection thresholds (in g)
#define LAUNCH_THRESH    2.5f   // accel spike to start tracking
#define FREEFALL_THRESH  0.5f   // near-weightlessness
#define IMPACT_THRESH    3.0f   // deceleration on catch/ground
#define QUIET_THRESH     1.2f   // settled/motionless
#define LAUNCH_TIMEOUT   2000   // ms, false trigger
#define FLIGHT_TIMEOUT   5000   // ms, ball lost
#define IMPACT_DEBOUNCE  100    // ms, settle after catch

// BLE UUIDs (128-bit)
#define SERVICE_UUID        "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
#define CHARACTERISTIC_UUID "beb5483e-36e1-4688-b7f5-ea07361b26a8"
#define EVENT_CHAR_UUID     "e7a5c3d0-1fb5-459e-8fcc-c5c9c331914c"

// ICM-20948 via I2C with AD0=0 (address 0x68)
ICM_20948_I2C myICM;

BLECharacteristic *pEventCharacteristic = NULL;
BLEServer *pServer = NULL;
BLECharacteristic *pCharacteristic = NULL;
bool deviceConnected = false;
bool oldDeviceConnected = false;

// Raw data packet: 18 bytes
// [0-3]   uint32 timestamp_ms (LE)
// [4-5]   int16 accel_x (LSB=2mg)
// [6-7]   int16 accel_y
// [8-9]   int16 accel_z
// [10-11] int16 gyro_x  (LSB=62.5m°/s)
// [12-13] int16 gyro_y
// [14-15] int16 gyro_z
// [16]    uint8 accel_range_code (3 = ±16g)
// [17]    uint8 gyro_range_code  (3 = ±2000°/s)
uint8_t packet[18];

// Throw detection state machine
enum ThrowState { IDLE, LAUNCH, FREE_FALL, IMPACT };
ThrowState throwState = IDLE;
unsigned long launchTime = 0;
unsigned long impactStartTime = 0;
unsigned long impactTime = 0;
float peakLaunchAccel = 0;
float peakImpactAccel = 0;
float spinAccum = 0;
int spinCount = 0;
// Rest detection calibration
float G_down[3] = {0, 0, 0};
bool calibrated = false;
unsigned long restStartTime = 0;
unsigned long freeFallStartTime = 0;

// EMA smoothing for state machine stability
float smoothedMag = 0;
bool firstSmooth = true;

// Event packet: 11 bytes
// [0]    uint8  event_type (0x01 = throw_complete)
// [1-2]  uint16 duration_ms
// [3-4]  int16  peak_launch_accel_raw (LSB=2mg)
// [5-6]  int16  peak_impact_accel_raw (LSB=2mg)
// [7-8]  uint16 avg_spin_dps
// [9]    uint8  height_dm (0-255 dm = 0-25.5m)
// [10]   uint8  flags (bit 0 = valid_spin, bit 1 = valid_height)
uint8_t eventPacket[11];


class MyServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer* pServer) {
    deviceConnected = true;
    Serial.println("BLE connected");
  }
  void onDisconnect(BLEServer* pServer) {
    deviceConnected = false;
    Serial.println("BLE disconnected");
    pServer->startAdvertising();
  }
};


void setup() {
  Serial.begin(115200);
  Wire.begin(7, 6);

  delay(500);
  Serial.println("\n========================================");
  Serial.println("  ICM-20948 + BLE — SmartBall v2");
  Serial.println("========================================\n");

  // --- Sensor init via SparkFun library ---
  Wire.setClock(400000);

  bool initialized = false;
  while (!initialized) {
    myICM.begin(Wire, false);  // AD0=0 → address 0x68
    Serial.print("ICM-20948 init: ");
    Serial.println(myICM.statusString());
    if (myICM.status != ICM_20948_Stat_Ok) {
      Serial.println("Retrying...");
      delay(500);
    } else {
      initialized = true;
    }
  }

  // Full software reset to known state
  myICM.swReset();
  delay(250);
  myICM.sleep(false);
  myICM.lowPower(false);

  // Continuous sampling for accel + gyro
  myICM.setSampleMode(
    (ICM_20948_Internal_Acc | ICM_20948_Internal_Gyr),
    ICM_20948_Sample_Mode_Continuous
  );

  // Full-scale: ±16g accel, ±2000°/s gyro
  ICM_20948_fss_t fss;
  fss.a = gpm16;
  fss.g = dps2000;
  myICM.setFullScale((ICM_20948_Internal_Acc | ICM_20948_Internal_Gyr), fss);

  // DLPF: 50Hz bandwidth (matches ~50Hz sampling)
  ICM_20948_dlpcfg_t dlp;
  dlp.a = acc_d50bw4_n68bw8;
  dlp.g = gyr_d51bw2_n73bw3;
  myICM.setDLPFcfg((ICM_20948_Internal_Acc | ICM_20948_Internal_Gyr), dlp);
  myICM.enableDLPF((ICM_20948_Internal_Acc | ICM_20948_Internal_Gyr), true);

  Serial.print("Accel FS: ");
  Serial.println(fss.a == 3 ? "±16g" : "?");
  Serial.print("Gyro FS:  ");
  Serial.println(fss.g == 3 ? "±2000°/s" : "?");

  // --- BLE Setup ---
  BLEDevice::init("SmartBall");
  pServer = BLEDevice::createServer();
  pServer->setCallbacks(new MyServerCallbacks());

  BLEService *pService = pServer->createService(SERVICE_UUID);

  pCharacteristic = pService->createCharacteristic(
    CHARACTERISTIC_UUID,
    BLECharacteristic::PROPERTY_NOTIFY |
    BLECharacteristic::PROPERTY_READ
  );

  pCharacteristic->addDescriptor(new BLE2902());
  pCharacteristic->setValue("Ready");

  pEventCharacteristic = pService->createCharacteristic(
    EVENT_CHAR_UUID,
    BLECharacteristic::PROPERTY_NOTIFY |
    BLECharacteristic::PROPERTY_READ
  );
  pEventCharacteristic->addDescriptor(new BLE2902());
  pEventCharacteristic->setValue("No throws yet");

  pService->start();

  // Advertising
  BLEAdvertising *pAdvertising = BLEDevice::getAdvertising();
  pAdvertising->addServiceUUID(SERVICE_UUID);
  pAdvertising->setScanResponse(true);
  pAdvertising->setMinPreferred(0x06);
  pAdvertising->setMaxPreferred(0x12);
  BLEDevice::startAdvertising();

  Serial.println("BLE advertising: SmartBall");
  Serial.println("Service: " + String(SERVICE_UUID));
  Serial.println("Waiting for connection...\n");
}


void loop() {
  static unsigned long last = 0;

  // Reconnect if needed
  if (deviceConnected != oldDeviceConnected) {
    if (deviceConnected) {
      pServer->startAdvertising();
      Serial.println("Started advertising after connect");
    }
    oldDeviceConnected = deviceConnected;
  }

  // Read sensor at ~50Hz
  if (millis() - last >= 1000 / 50) {
    last = millis();

    myICM.getAGMT();

    // accX() returns milli-g; convert to g for the state machine
    float ax = myICM.accX() / 1000.0f;
    float ay = myICM.accY() / 1000.0f;
    float az = myICM.accZ() / 1000.0f;
    float mag = sqrt(ax*ax + ay*ay + az*az);
    // EMA smoothing (α = 0.3) for state machine stability
    if (firstSmooth) {
      smoothedMag = mag;
      firstSmooth = false;
    } else {
      smoothedMag = 0.3f * mag + 0.7f * smoothedMag;
    }


    // gyrX() returns °/s — ready to use
    float gx = myICM.gyrX();
    float gy = myICM.gyrY();
    float gz = myICM.gyrZ();

    // --- Throw detection state machine ---
    switch (throwState) {
      case IDLE:
        if (mag > LAUNCH_THRESH) {
          throwState = LAUNCH;
          launchTime = millis();
          peakLaunchAccel = mag;
          peakImpactAccel = 0;
          spinAccum = 0;
          spinCount = 0;
        }
        break;

      case LAUNCH:
        if (mag > peakLaunchAccel) peakLaunchAccel = mag;
        if (smoothedMag < FREEFALL_THRESH) {
          throwState = FREE_FALL;
          freeFallStartTime = millis();
        } else if (millis() - launchTime > LAUNCH_TIMEOUT && smoothedMag < QUIET_THRESH) {
          throwState = IDLE;  // false trigger timeout
        }
        break;

      case FREE_FALL:
        // Accumulate gyro magnitude during free fall for spin estimation
        {
          float gyroMag = sqrt(gx*gx + gy*gy + gz*gz);
          spinAccum += gyroMag;
          spinCount++;
        }
        if (mag > peakImpactAccel) peakImpactAccel = mag;
        if (smoothedMag > IMPACT_THRESH) {
          throwState = IMPACT;
          impactStartTime = millis();
          impactTime = millis();
        } else if (millis() - launchTime > FLIGHT_TIMEOUT) {
          throwState = IDLE;  // ball lost timeout
        }
        break;

      case IMPACT:
        if (mag > peakImpactAccel) peakImpactAccel = mag;
        if (smoothedMag < QUIET_THRESH) {
          if (millis() - impactTime > IMPACT_DEBOUNCE) {
            // Throw complete — build and send event packet
            uint16_t duration = (uint16_t)(impactStartTime - launchTime);

            // Height estimate from free-fall duration: h ≈ ½ · 9.81 · (t/2)²
            uint32_t freeFallMs = impactStartTime - freeFallStartTime;
            float freeFallSec = freeFallMs / 1000.0f;
            float halfTime = freeFallSec / 2.0f;
            float heightM = 0.5f * 9.81f * halfTime * halfTime;
            uint8_t heightDm = (heightM > 0 && heightM < 25.5f) ? (uint8_t)(heightM * 10.0f) : 0;

            eventPacket[0] = 0x01;  // throw_complete
            eventPacket[1] = duration & 0xFF;
            eventPacket[2] = (duration >> 8) & 0xFF;

            // Convert g → LSB at 2mg/LSB: g / 0.002 = g * 500
            int16_t launchRaw = (int16_t)(peakLaunchAccel * 500.0f);
            eventPacket[3] = launchRaw & 0xFF;
            eventPacket[4] = (launchRaw >> 8) & 0xFF;

            int16_t impactRaw = (int16_t)(peakImpactAccel * 500.0f);
            eventPacket[5] = impactRaw & 0xFF;
            eventPacket[6] = (impactRaw >> 8) & 0xFF;

            // Compute average spin from free-fall accumulation
            uint16_t avgSpinDps = 0;
            if (spinCount > 0) {
              avgSpinDps = (uint16_t)(spinAccum / spinCount);
            }
            eventPacket[7] = avgSpinDps & 0xFF;
            eventPacket[8] = (avgSpinDps >> 8) & 0xFF;
            eventPacket[9] = heightDm;  // height in decimeters
            eventPacket[10] = (spinCount > 0 ? 0x01 : 0x00) | (heightDm > 0 ? 0x02 : 0x00);

            if (deviceConnected && pEventCharacteristic) {
              pEventCharacteristic->setValue(eventPacket, 11);
              pEventCharacteristic->notify();
            }

            Serial.print("THROW: duration=");
            Serial.print(duration);
            Serial.print("ms launch=");
            Serial.print(peakLaunchAccel, 2);
            Serial.print("g impact=");
            Serial.print(peakImpactAccel, 2);
            Serial.print("g spin=");
            Serial.print(avgSpinDps);
            Serial.print("dps height=");
            Serial.print(heightDm / 10.0f, 1);
            Serial.println("m");

            throwState = IDLE;
          }
        } else {
          impactTime = millis();  // reset quiet-period debounce
        }
        break;
    }

    // Rest-detection calibration (accel within 5% of 1g for >2s while idle)
    if (throwState == IDLE && !calibrated) {
      if (smoothedMag > 0.95f && smoothedMag < 1.05f) {
        if (restStartTime == 0) {
          restStartTime = millis();
        } else if (millis() - restStartTime > 2000) {
          G_down[0] = ax;
          G_down[1] = ay;
          G_down[2] = az;
          calibrated = true;
          Serial.print("[CALIB] Gravity vector: ");
          Serial.print(G_down[0], 2);
          Serial.print(", ");
          Serial.print(G_down[1], 2);
          Serial.print(", ");
          Serial.println(G_down[2], 2);
        }
      } else {
        restStartTime = 0;
      }
    } else {
      restStartTime = 0;
    }

#if STATE_DEBUG
    static ThrowState prevState = IDLE;
    static unsigned long lastHeartbeat = 0;
    if (throwState != prevState) {
      const char* names[] = {"IDLE", "LAUNCH", "FREE_FALL", "IMPACT"};
      Serial.print("[STATE] ");
      Serial.print(names[prevState]);
      Serial.print(" -> ");
      Serial.print(names[throwState]);
      Serial.print("  mag=");
      Serial.print(smoothedMag, 2);
      Serial.println("g");
      prevState = throwState;
    } else if (throwState != IDLE && millis() - lastHeartbeat > 500) {
      const char* names[] = {"IDLE", "LAUNCH", "FREE_FALL", "IMPACT"};
      Serial.print("[STATE] ");
      Serial.print(names[throwState]);
      Serial.print("  mag=");
      Serial.print(smoothedMag, 2);
      Serial.print("g  elapsed=");
      Serial.print(millis() - launchTime);
      Serial.println("ms");
      lastHeartbeat = millis();
    }
#endif

    // Build raw data packet (matching existing HTML format)
    uint32_t t = millis();
    packet[0]  = (t >> 0) & 0xFF;
    packet[1]  = (t >> 8) & 0xFF;
    packet[2]  = (t >> 16) & 0xFF;
    packet[3]  = (t >> 24) & 0xFF;

    // Accel: g → LSB at 2mg/LSB (g / 0.002 = g * 500)
    int16_t ax_raw = (int16_t)(ax * 500.0f);
    int16_t ay_raw = (int16_t)(ay * 500.0f);
    int16_t az_raw = (int16_t)(az * 500.0f);
    packet[4]  = (ax_raw >> 0) & 0xFF;
    packet[5]  = (ax_raw >> 8) & 0xFF;
    packet[6]  = (ay_raw >> 0) & 0xFF;
    packet[7]  = (ay_raw >> 8) & 0xFF;
    packet[8]  = (az_raw >> 0) & 0xFF;
    packet[9]  = (az_raw >> 8) & 0xFF;

    // Gyro: °/s → LSB at 62.5m°/s/LSB (°/s / 0.0625 = °/s * 16)
    int16_t gx_raw = (int16_t)(gx * 16.0f);
    int16_t gy_raw = (int16_t)(gy * 16.0f);
    int16_t gz_raw = (int16_t)(gz * 16.0f);
    packet[10] = (gx_raw >> 0) & 0xFF;
    packet[11] = (gx_raw >> 8) & 0xFF;
    packet[12] = (gy_raw >> 0) & 0xFF;
    packet[13] = (gy_raw >> 8) & 0xFF;
    packet[14] = (gz_raw >> 0) & 0xFF;
    packet[15] = (gz_raw >> 8) & 0xFF;

    packet[16] = 3; // accel range: ±16g
    packet[17] = 3; // gyro range:  ±2000°/s

    if (deviceConnected) {
      pCharacteristic->setValue(packet, 18);
      pCharacteristic->notify();
    }

#if SERIAL_DEBUG
    Serial.print(millis());
    Serial.print("\t");
    Serial.print(ax, 3); Serial.print(",");
    Serial.print(ay, 3); Serial.print(",");
    Serial.print(az, 3);
    Serial.print("\tmag=");
    Serial.print(mag, 3);
    Serial.print("\tBLE=");
    Serial.println(deviceConnected ? "ON" : "OFF");
#endif
  }
}
