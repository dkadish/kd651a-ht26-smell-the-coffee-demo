#include <Arduino.h>
#include <ArduinoBLE.h>
#include <Arduino_HS300x.h>
#include <utility/ATT.h>
#include <string.h>
#include "breath_detector.h"

// ---- Knobs ----------------------------------------------------------
const unsigned long NO_DATA_WARNING = 15000;  // warn after 15 seconds without frames
const bool ENABLE_BRIAN = false;  // true = also connect to BRIAN over BLE and print its data
const unsigned long BREATH_SAMPLE_INTERVAL = 500;  // sensor readings in milliseconds
const BreathSettings BREATH_SETTINGS = {
  0.9f,   // humidity rise (% RH per second) that counts as a breath
  0.4f,   // rise below this allows the detector to reset
  1000,   // milliseconds of slower rise before another breath can count
  2000,   // discard comparisons across longer sampling gaps (milliseconds)
  10000,  // milliseconds without a breath before the after state
  30000   // milliseconds in the after state before background
};
// ---------------------------------------------------------------------

const char GAS_UUID[] = "9f4c8f2b-5e0a-4b8e-9f0d-6d9a1c2e7b34";
const char ENV_UUID[] = "c2d7a8e1-7f34-4d6b-9a02-1b5e8c4f6d70";
const char *const GAS_NAMES[] = {
  "HCHO", "CH4", "VOC", "Odor", "EtOH", "H2S",
  "NO2", "NH3", "CO", "Smoke", "H2", "unused"
};
const char *const ENV_NAMES[] = {
  "Temperature (C)", "Pressure (hPa)", "Humidity (%)",
  "Gas resistance (ohms)", "Altitude (m)"
};

BLEDevice brian;
unsigned long lastFrame = 0;
bool warnedNoData = false;
bool breathSensorReady = false;
unsigned long lastBreathSample = 0;
BreathDetector breathDetector(BREATH_SETTINGS);

void printBreathState(BreathState state) {
  switch (state) {
    case BreathState::Background: Serial.println("Breath state: background"); break;
    case BreathState::Active: Serial.println("Breath state: active"); break;
    case BreathState::After: Serial.println("Breath state: after"); break;
  }
}

uint16_t readU16(const uint8_t *bytes) {
  return static_cast<uint16_t>(bytes[0]) |
         (static_cast<uint16_t>(bytes[1]) << 8);
}

uint32_t readU32(const uint8_t *bytes) {
  return static_cast<uint32_t>(bytes[0]) |
         (static_cast<uint32_t>(bytes[1]) << 8) |
         (static_cast<uint32_t>(bytes[2]) << 16) |
         (static_cast<uint32_t>(bytes[3]) << 24);
}

void printFrame(BLEDevice, BLECharacteristic characteristic) {
  const bool gas = strcmp(characteristic.uuid(), GAS_UUID) == 0;
  const int expectedLength = gas ? 58 : 29;
  const uint8_t *frame = characteristic.value();
  if (characteristic.valueLength() != expectedLength || frame == nullptr) {
    Serial.print("Invalid frame length: ");
    Serial.println(characteristic.valueLength());
    return;
  }
  if (frame[0] != 1) {
    Serial.print("Unsupported BRIAN frame version: ");
    Serial.println(frame[0]);
    return;
  }

  lastFrame = millis();
  warnedNoData = false;
  Serial.print(gas ? "Gas" : "Environment");
  Serial.print(" cycle ");
  Serial.print(readU16(frame + 2));
  Serial.print((frame[1] & 1) ? ", Unix seconds " : ", uptime seconds ");
  Serial.println(readU32(frame + 4));

  const uint16_t mask = gas ? readU16(frame + 8) : frame[8];
  const int count = gas ? 12 : 5;
  const int offset = gas ? 10 : 9;
  for (int i = 0; i < count; ++i) {
    Serial.print("  ");
    Serial.print(gas ? GAS_NAMES[i] : ENV_NAMES[i]);
    Serial.print(": ");
    if (mask & (1u << i)) {
      uint32_t bits = readU32(frame + offset + i * 4);
      float value;
      memcpy(&value, &bits, sizeof(value));
      Serial.println(value, 3);
    } else {
      Serial.println("not present");
    }
  }
}

bool startScan() {
  Serial.println("Scanning for BRIAN...");
  if (!BLE.scan()) {
    Serial.println("BLE scan failed. Reset the Nano to retry.");
    return false;
  }
  return true;
}

void setup() {
  Serial.begin(115200);
  while (!Serial && millis() < 3000) {}
  delay(200);  // let the sensor power rail settle
  breathSensorReady = HS300x.begin();
  if (!breathSensorReady) {
    Serial.println("Could not start the Rev2 temperature/humidity sensor. Check board revision.");
  } else {
    printBreathState(breathDetector.state());
  }
  if (!ENABLE_BRIAN) return;
  if (!BLE.begin()) {
    Serial.println("BLE failed to start. Reset the Nano to retry.");
    return;
  }
  // Use ArduinoBLE's internal ATT API to request room for BRIAN's frames.
  ATT.setMaxMtu(64);
  startScan();
}

void loop() {
  if (!breathSensorReady && millis() - lastBreathSample >= 2000) {
    lastBreathSample = millis();
    breathSensorReady = HS300x.begin();
    Serial.println(breathSensorReady ? "Temperature/humidity sensor started." : "Temperature/humidity sensor not found (HS300x.begin failed); retrying.");
  }
  if (breathSensorReady && millis() - lastBreathSample >= BREATH_SAMPLE_INTERVAL) {
    lastBreathSample = millis();
    float temperature = HS300x.readTemperature();
    float humidity = HS300x.readHumidity();
    Serial.print("Nano breath sensor: ");
    Serial.print(temperature, 2);
    Serial.print(" C, ");
    Serial.print(humidity, 2);
    Serial.println(" % RH");
    if (isfinite(humidity)) {
      BreathState before = breathDetector.state();
      if (breathDetector.sample(humidity, millis())) {
        Serial.println("Breath event: humidity rising");
      }
      if (breathDetector.state() != before) printBreathState(breathDetector.state());
    } else {
      Serial.println("Invalid humidity reading; skipping breath detection.");
    }
  }

  BreathState before = breathDetector.state();
  breathDetector.update(millis());
  if (breathDetector.state() != before) printBreathState(breathDetector.state());

  if (!ENABLE_BRIAN) return;

  if (brian) {
    if (brian.connected()) {
      BLE.poll();
      if (!warnedNoData && millis() - lastFrame >= NO_DATA_WARNING) {
        Serial.println("No frames received. Check BRIAN firmware and its Serial Monitor for MTU warnings.");
        warnedNoData = true;
      }
      return;
    }
    Serial.println("BRIAN disconnected.");
    brian = BLEDevice();
    startScan();
    return;
  }

  BLEDevice found = BLE.available();
  if (!found || !found.hasLocalName()) return;
  String name = found.localName();
  if (name != "BRIAN" && !name.startsWith("Brian-")) return;

  BLE.stopScan();
  Serial.print("Connecting to ");
  Serial.println(name);
  if (!found.connect()) {
    Serial.println("Connection failed; retrying.");
    startScan();
    return;
  }
  if (!found.discoverAttributes()) {
    Serial.println("Attribute discovery failed; retrying.");
    found.disconnect();
    startScan();
    return;
  }
  BLECharacteristic gas = found.characteristic(GAS_UUID);
  BLECharacteristic env = found.characteristic(ENV_UUID);
  if (!gas || !env || !gas.canSubscribe() || !env.canSubscribe()) {
    Serial.println("BRIAN frame characteristics not found. Check the e-nose firmware.");
    found.disconnect();
    startScan();
    return;
  }
  gas.setEventHandler(BLEUpdated, printFrame);
  env.setEventHandler(BLEUpdated, printFrame);
  if (!gas.subscribe() || !env.subscribe()) {
    Serial.println("Could not subscribe to BRIAN frames; retrying.");
    found.disconnect();
    startScan();
    return;
  }
  brian = found;
  lastFrame = millis();
  warnedNoData = false;
  Serial.println("Connected; waiting for gas and environment frames.");
}
