/*
  I2C SCANNER — run this BEFORE the desk buddy sketch.
  It checks every I2C address and reports what it finds.
  Expected results for this project:
    0x3C  -> OLED (or 0x3D on some modules)
    0x68  -> MPU6050 (or 0x69 if AD0 is tied high)

  If nothing shows up at all, it's a wiring/power problem, not a code problem.
*/

#include <Wire.h>

void setup() {
  Serial.begin(115200);
  delay(1000);
  Wire.begin(21, 22); // SDA, SCL
  Serial.println("\nI2C Scanner starting...");
}

void loop() {
  byte count = 0;
  Serial.println("Scanning...");

  for (byte address = 1; address < 127; address++) {
    Wire.beginTransmission(address);
    byte error = Wire.endTransmission();

    if (error == 0) {
      Serial.print("Found device at address 0x");
      if (address < 16) Serial.print("0");
      Serial.println(address, HEX);
      count++;
    }
  }

  if (count == 0) {
    Serial.println("No I2C devices found. Check wiring/power.");
  } else {
    Serial.print("Done. Found ");
    Serial.print(count);
    Serial.println(" device(s).");
  }

  delay(3000);
}
