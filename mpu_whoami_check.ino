/*
  MPU6050 WHO_AM_I CHECK
  Reads the identity register directly, bypassing the Adafruit library's
  stricter begin() check. A genuine MPU6050 should report 0x68.
  Anything else usually means a clone/knockoff chip that needs a
  different init path.
*/

#include <Wire.h>

#define MPU_ADDR 0x68
#define WHO_AM_I_REG 0x75

void setup() {
  Serial.begin(115200);
  delay(1000);
  Wire.begin(21, 22);
  Wire.setClock(100000);

  Serial.println("Reading WHO_AM_I register...");

  Wire.beginTransmission(MPU_ADDR);
  Wire.write(WHO_AM_I_REG);
  byte err = Wire.endTransmission(false);

  if (err != 0) {
    Serial.print("Transmission error: ");
    Serial.println(err);
    return;
  }

  Wire.requestFrom(MPU_ADDR, 1);
  if (Wire.available()) {
    byte whoAmI = Wire.read();
    Serial.print("WHO_AM_I = 0x");
    Serial.println(whoAmI, HEX);
    if (whoAmI == 0x68) {
      Serial.println("Genuine MPU6050 identity confirmed.");
    } else {
      Serial.println("Unexpected value -- likely a clone chip or different variant.");
    }
  } else {
    Serial.println("No response to read request.");
  }
}

void loop() {
  delay(5000);
}
