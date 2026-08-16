# deskbuddy
A desk-bot which reacts through eyes with the help of ESP32 DEVKITV1, MPU-6050 sensor and an OLED display. 

  ## No touch sensor. Every interaction comes from motion:

    - TILT the device  -> eyes naturally look in that direction (gaze tracking)
    - SHAKE it          -> dizzy (spinning pupils) for a moment, then angry
    - Left alone         -> ambient mood follows current weather
    - Physics-based eyes -> spring-smoothed size/position, natural random blinking

  ## Libraries needed (Install via Library Manager):
   ```
    - Adafruit GFX Library
    - Adafruit SSD1306
    - ArduinoJson (v6 or v7)
   ```
  <mark>(No MPU library needed -- talks to the chip directly over I2C, since this
   board identifies as WHO_AM_I 0x70, an MPU6500 clone that the strict
   Adafruit_MPU6050 library rejects. Register map is compatible enough for
   what we need here: accelerometer output.) </mark>

  ## Wiring:
    ```
    MPU    VCC -> 3V3   GND -> GND   SCL -> GPIO22   SDA -> GPIO21   (AD0 unconnected)
    OLED   VDD -> 3V3   GND -> GND   SCL -> GPIO22   SDA -> GPIO21
    ```
   *Refer for the circuit diagram for easier understanding of wiring*

   ## I2C Scanner:
      Identifies if MPU 6050 and any other Inter-Integrated circuit is working or not. Use the .ino file of i2c scanner to avoid any other confusions.

  ## MPU WHOAMI CHECK:
      Many of us don't check the register of whoami, normally `0x68` are well supported MPU 6050 boards. If it turns out to be any other version like `0x70`, please change the version accordingly in the code.

  ## API Key:
    For the weather API - I have used [Open weather](https://openweathermap.org/0) API key. Do check it out.


 <mark> I have attached all the files. I hope you liked the project. Check out my [LinkedIn]() for the video of the prototype. If you found this project interesting and would love to support my project by designing a 3D printed model for it. I am happy to invest my time for you.</mark>
