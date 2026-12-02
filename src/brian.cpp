#include <Arduino.h>
#include <ArduinoBLE.h>
#include <Adafruit_NeoPixel.h>
#include <Arduino_HS300x.h>
#include <utility/ATT.h>
#include <string.h>
#include "breath_detector.h"

// ---- Knobs ----------------------------------------------------------
const unsigned long NO_DATA_WARNING = 15000;  // warn after 15 seconds without frames
const bool ENABLE_BRIAN = true;  // connect to BRIAN over BLE
const bool PRINT_BRIAN_FRAMES = false;  // true = print every BRIAN frame in full
const uint8_t RING_PIN = 6;  // NeoPixel ring data-in pin (D6)
const uint8_t RING_BRIGHTNESS = 50;  // 0-255, keep low
const float SENSOR_LOW = 0.0f;    // gas value shown as blue
const float SENSOR_HIGH = 1.2f;  // gas value shown as red (green is halfway)
const uint8_t PULSE_COLOUR[3] = {255, 60, 140};  // pink pulse while breathing (red, green, blue)
const unsigned long PULSE_PERIOD = 2000;  // milliseconds per pulse while breathing
const float PULSE_MIN = 0.1f;  // dimmest point of the pulse (0-1)
const unsigned long INDICATOR_PERIOD = 4000;  // milliseconds per white fade of the indicator LED
const unsigned long SETTLE_TIME = 1500;  // milliseconds to blend from the pulse to the result
const unsigned long FADE_TIME = 5000;  // milliseconds to fade out after the after state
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

const int RING_LEDS = 12;
const int INDICATOR_LED = 0;  // white indicator position; the 11 gas channels fill the LEDs after it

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
float latestGas[12];  // newest BRIAN gas values, NAN if absent
struct Rgb { float r, g, b; };
Rgb result[RING_LEDS];  // colours latched when breathing stops
Rgb settleFrom[RING_LEDS];  // colours the blend starts from
Rgb shown[RING_LEDS];  // colours currently on the ring
BreathState lastState = BreathState::Background;
unsigned long fadeStart = 0;
unsigned long settleStart = 0;
bool fading = false;
unsigned long lastRingUpdate = 0;
Adafruit_NeoPixel ring(RING_LEDS, RING_PIN, NEO_GRB + NEO_KHZ800);

// Map a sensor value to a full-brightness hue: blue (low) -> green -> red (high).
// A missing value counts as the lowest value (blue) so the LED never goes dark.
Rgb valueColour(float value) {
  if (!isfinite(value)) value = SENSOR_LOW;
  float t = constrain((value - SENSOR_LOW) / (SENSOR_HIGH - SENSOR_LOW), 0.0f, 1.0f);
  float hue = 240.0f * (1.0f - t);  // 240 degrees = blue, 0 = red
  float h = hue / 60.0f;
  float x = 1.0f - fabsf(fmodf(h, 2.0f) - 1.0f);
  float r = 0, g = 0, bl = 0;
  if (h < 1) { r = 1; g = x; }
  else if (h < 2) { r = x; g = 1; }
  else if (h < 3) { g = 1; bl = x; }
  else if (h < 4) { g = x; bl = 1; }
  else { r = x; bl = 1; }
  return {r * 255.0f, g * 255.0f, bl * 255.0f};
}

void showRing() {
  for (int i = 0; i < RING_LEDS; ++i) {
    ring.setPixelColor(i, ring.Color(shown[i].r, shown[i].g, shown[i].b));
  }
  ring.show();
}

void printBreathState(BreathState state) {
  switch (state) {
    case BreathState::Background: Serial.println("Breath state: background"); break;
    case BreathState::Active: Serial.println("Breath state: active"); break;
    case BreathState::After: Serial.println("Breath state: after"); break;
  }
}

void setAll(Rgb c) {
  for (int i = 0; i < RING_LEDS; ++i) shown[i] = c;
}

void updateLed(BreathState state) {
  unsigned long now = millis();
  if (state != lastState) {
    if (state == BreathState::After) {
      if (lastState == BreathState::Active) {
        for (int i = 0; i < 11; ++i) result[(INDICATOR_LED + 1 + i) % RING_LEDS] = valueColour(latestGas[i]);
        Serial.println(isfinite(latestGas[0]) ? "Result colours latched from BRIAN values." : "No BRIAN values yet; result LEDs use the lowest colour.");
      }
      for (int i = 0; i < RING_LEDS; ++i) settleFrom[i] = shown[i];
      settleStart = now;
    }
    fading = state == BreathState::Background && lastState == BreathState::After;
    fadeStart = now;
    lastState = state;
  }

  if (state == BreathState::Active) {
    float phase = 0.5f - 0.5f * cosf(2.0f * PI * (now % PULSE_PERIOD) / PULSE_PERIOD);
    float level = PULSE_MIN + (1.0f - PULSE_MIN) * phase;
    setAll({PULSE_COLOUR[0] * level, PULSE_COLOUR[1] * level, PULSE_COLOUR[2] * level});
  } else if (state == BreathState::After) {
    float indicator = 0.5f - 0.5f * cosf(2.0f * PI * (now % INDICATOR_PERIOD) / INDICATOR_PERIOD);
    result[INDICATOR_LED] = {255 * indicator, 255 * indicator, 255 * indicator};
    float mix = min(1.0f, static_cast<float>(now - settleStart) / SETTLE_TIME);
    for (int i = 0; i < RING_LEDS; ++i) {
      shown[i] = {settleFrom[i].r + (result[i].r - settleFrom[i].r) * mix,
                  settleFrom[i].g + (result[i].g - settleFrom[i].g) * mix,
                  settleFrom[i].b + (result[i].b - settleFrom[i].b) * mix};
    }
  } else if (fading && now - fadeStart < FADE_TIME) {
    float level = 1.0f - static_cast<float>(now - fadeStart) / FADE_TIME;
    for (int i = 0; i < RING_LEDS; ++i) {
      shown[i] = {result[i].r * level, result[i].g * level, result[i].b * level};
    }
    shown[INDICATOR_LED] = {0, 0, 0};
  } else {
    fading = false;
    setAll({0, 0, 0});
  }
  if (now - lastRingUpdate >= 20) {
    lastRingUpdate = now;
    showRing();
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
  if (gas) {
    const uint16_t gasMask = readU16(frame + 8);
    for (int i = 0; i < 12; ++i) {
      uint32_t bits = readU32(frame + 10 + i * 4);
      float value;
      memcpy(&value, &bits, sizeof(value));
      latestGas[i] = (gasMask & (1u << i)) ? value : NAN;
    }
    Serial.print("BRIAN gas values:");
    for (int i = 0; i < 11; ++i) {
      Serial.print(' ');
      Serial.print(GAS_NAMES[i]);
      Serial.print('=');
      Serial.print(latestGas[i], 3);
    }
    Serial.println();
  }
  if (!PRINT_BRIAN_FRAMES) return;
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
  for (int i = 0; i < 12; ++i) latestGas[i] = NAN;
  ring.begin();
  ring.setBrightness(RING_BRIGHTNESS);
  ring.clear();
  ring.show();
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

  updateLed(breathDetector.state());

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
