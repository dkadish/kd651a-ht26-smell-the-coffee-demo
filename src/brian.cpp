#include <Arduino.h>
#include <ArduinoBLE.h>
#include <Arduino_HS300x.h>
#include <utility/ATT.h>
#include <string.h>
#include "breath_detector.h"

// ---- Knobs ----------------------------------------------------------
const unsigned long NO_DATA_WARNING = 15000;  // warn after 15 seconds without frames
const bool ENABLE_BRIAN = true;  // connect to BRIAN over BLE
const bool PRINT_BRIAN_FRAMES = false;  // true = print every BRIAN frame in full
const float SENSOR_LOW = 0.0f;    // first gas value shown as blue
const float SENSOR_HIGH = 10.0f;  // first gas value shown as red (green is halfway)
const uint8_t LED_BRIGHTNESS = 100;  // 0-255 colour brightness of the onboard RGB LED
const uint8_t PULSE_COLOUR[3] = {255, 120, 0};  // red, green, blue of the pulse while breathing
const unsigned long PULSE_PERIOD = 2000;  // milliseconds per pulse while breathing
const float PULSE_MIN = 0.1f;  // dimmest point of the pulse (0-1)
const unsigned long SETTLE_TIME = 1500;  // milliseconds to blend from the pulse to the result colour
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
float latestSensor = NAN;  // first gas value (HCHO) from the newest BRIAN frame
uint8_t ledR = 0, ledG = 0, ledB = 0;  // result colour, latched when breathing stops
BreathState lastState = BreathState::Background;
unsigned long fadeStart = 0;
bool fading = false;
uint8_t shownR = 0, shownG = 0, shownB = 0;  // colour currently on the LED
uint8_t settleR = 0, settleG = 0, settleB = 0;  // colour the blend starts from
unsigned long settleStart = 0;

// Onboard RGB LED is active LOW, so invert the PWM value.
void showColour(uint8_t r, uint8_t g, uint8_t b) {
  shownR = r; shownG = g; shownB = b;
  analogWrite(LEDR, 255 - r);
  analogWrite(LEDG, 255 - g);
  analogWrite(LEDB, 255 - b);
}

// Map a sensor value to blue (low) -> green -> red (high).
void latchColour(float value) {
  float t = (value - SENSOR_LOW) / (SENSOR_HIGH - SENSOR_LOW);
  t = constrain(t, 0.0f, 1.0f) * 2.0f;
  float low = t < 1.0f ? 1.0f - t : 0.0f;
  float mid = t < 1.0f ? t : 2.0f - t;
  float high = t < 1.0f ? 0.0f : t - 1.0f;
  ledR = high * LED_BRIGHTNESS;
  ledG = mid * LED_BRIGHTNESS;
  ledB = low * LED_BRIGHTNESS;
}

void printBreathState(BreathState state) {
  switch (state) {
    case BreathState::Background: Serial.println("Breath state: background"); break;
    case BreathState::Active: Serial.println("Breath state: active"); break;
    case BreathState::After: Serial.println("Breath state: after"); break;
  }
}

void updateLed(BreathState state) {
  unsigned long now = millis();
  if (state != lastState) {
    if (state == BreathState::After && lastState == BreathState::Active) {
      if (isfinite(latestSensor)) {
        latchColour(latestSensor);
      } else {
        ledR = PULSE_COLOUR[0] * LED_BRIGHTNESS / 255;
        ledG = PULSE_COLOUR[1] * LED_BRIGHTNESS / 255;
        ledB = PULSE_COLOUR[2] * LED_BRIGHTNESS / 255;
        Serial.println("No BRIAN reading yet; using the pulse colour as the result.");
      }
    }
    if (state == BreathState::After) {
      settleR = shownR; settleG = shownG; settleB = shownB;
      settleStart = now;
    }
    fading = state == BreathState::Background && lastState == BreathState::After;
    fadeStart = now;
    lastState = state;
  }

  if (state == BreathState::Active) {
    float phase = 0.5f - 0.5f * cosf(2.0f * PI * (now % PULSE_PERIOD) / PULSE_PERIOD);
    float level = PULSE_MIN + (1.0f - PULSE_MIN) * phase;
    showColour(PULSE_COLOUR[0] * LED_BRIGHTNESS / 255 * level,
               PULSE_COLOUR[1] * LED_BRIGHTNESS / 255 * level,
               PULSE_COLOUR[2] * LED_BRIGHTNESS / 255 * level);
  } else if (state == BreathState::After) {
    float mix = min(1.0f, static_cast<float>(now - settleStart) / SETTLE_TIME);
    showColour(settleR + (ledR - settleR) * mix,
               settleG + (ledG - settleG) * mix,
               settleB + (ledB - settleB) * mix);
  } else if (fading && now - fadeStart < FADE_TIME) {
    float level = 1.0f - static_cast<float>(now - fadeStart) / FADE_TIME;
    showColour(ledR * level, ledG * level, ledB * level);
  } else {
    fading = false;
    showColour(0, 0, 0);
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
  if (gas && (readU16(frame + 8) & 1)) {
    uint32_t bits = readU32(frame + 10);
    memcpy(&latestSensor, &bits, sizeof(latestSensor));
    Serial.print("BRIAN first sensor (HCHO): ");
    Serial.println(latestSensor, 3);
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
  showColour(0, 0, 0);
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
