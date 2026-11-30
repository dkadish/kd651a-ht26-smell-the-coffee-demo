// =====================================================================
//  Tiny Rituals - Board check
//
//  Which Nano 33 BLE Sense do you have, Rev1 or Rev2?
//  Upload this with env:boardcheck, then open the Serial Monitor.
//  The orange light on the board blinks so you can see it is running.
//
//  How it works: the two revisions use different motion sensors, and each
//  sensor answers at its own "address" on the board's internal wires
//  (the internal I2C bus, called Wire1). We simply ask who is there.
// =====================================================================

#include <Arduino.h>
#include <Wire.h>

const uint8_t REV1_MOTION_SENSOR = 0x6B;  // LSM9DS1, only on Rev1 boards
const uint8_t REV2_MOTION_SENSOR = 0x68;  // BMI270, only on Rev2 boards

unsigned long lastBlink = 0;   // when the light last changed
unsigned long lastReport = 0;  // when we last printed a message
bool lightOn = false;

// Returns true if a sensor answers at this address on the internal bus.
bool sensorAnswers(uint8_t address) {
  Wire1.beginTransmission(address);
  return Wire1.endTransmission() == 0;  // 0 means "yes, I'm here"
}

void report() {
  bool rev1 = sensorAnswers(REV1_MOTION_SENSOR);
  bool rev2 = sensorAnswers(REV2_MOTION_SENSOR);

  Serial.println();
  if (rev1 && !rev2) {
    Serial.println("You have a Rev1 board. Choose env:brian to run the BLE receiver.");
  } else if (rev2 && !rev1) {
    Serial.println("You have a Rev2 board. Choose env:brian to run the BLE receiver.");
  } else if (rev1 && rev2) {
    Serial.println("Strange: both motion sensors answered. Ask a teacher to have a look.");
  } else {
    Serial.println("No motion sensor found. Ask a teacher to have a look.");
  }

  // A line for teachers: every address that answered on the internal bus.
  Serial.print("(Internal I2C devices found at:");
  for (uint8_t address = 0x08; address < 0x78; address++) {
    if (sensorAnswers(address)) {
      Serial.print(" 0x");
      Serial.print(address, HEX);
    }
  }
  Serial.println(")");
}

void setup() {
  Serial.begin(115200);
  pinMode(LED_BUILTIN, OUTPUT);
  Wire1.begin();  // start the internal I2C bus where the sensors live
}

void loop() {
  unsigned long now = millis();

  // Blink the orange light twice a second: "I'm alive!"
  if (now - lastBlink >= 250) {
    lastBlink = now;
    lightOn = !lightOn;
    digitalWrite(LED_BUILTIN, lightOn ? HIGH : LOW);
  }

  // Print the result every two seconds.
  if (now - lastReport >= 2000) {
    lastReport = now;
    report();
  }
}
