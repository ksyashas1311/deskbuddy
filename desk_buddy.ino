/*
  DESK BUDDY — ESP32 DevKitV1 + MPU6050(clone)/MPU6500 + 0.96" SSD1306 OLED
  ---------------------------------------------------------------------
*/

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <math.h>
#include "time.h"

// ---------------- USER CONFIG ----------------
const char* WIFI_SSID     = "";
const char* WIFI_PASSWORD = "";
const char* OWM_API_KEY   = "";
const char* CITY_NAME     = "Bengaluru";
const unsigned long WEATHER_UPDATE_INTERVAL_MS = 10UL * 60UL * 1000UL; // 10 min
const long GMT_OFFSET_SEC = 19800; // IST = UTC+5:30. Change if you're elsewhere.
const int DAYLIGHT_OFFSET_SEC = 0;

// ---------------- HARDWARE CONFIG ----------------
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_RESET -1
#define OLED_ADDR 0x3C

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

// ---------------- EYE PHYSICS ----------------

struct Eye {
  float x, y, w, h;
  float targetX, targetY, targetW, targetH;
  float velX = 0, velY = 0, velW = 0, velH = 0;
  float pupilX = 0, pupilY = 0, targetPupilX = 0, targetPupilY = 0;
  float pVelX = 0, pVelY = 0;
  const float k = 0.15, d = 0.65, pk = 0.25, pd = 0.55;
  bool blinking = false;
  unsigned long lastBlink = 0, nextBlinkTime = 0;

  void init(float _x, float _y, float _w, float _h) {
    x = targetX = _x; y = targetY = _y;
    w = targetW = _w; h = targetH = _h;
    nextBlinkTime = millis() + random(1000, 4000);
  }

  void update() {
    velX = (velX + (targetX - x) * k) * d; x += velX;
    velY = (velY + (targetY - y) * k) * d; y += velY;
    velW = (velW + (targetW - w) * k) * d; w += velW;
    velH = (velH + (targetH - h) * k) * d; h += velH;
    pVelX = (pVelX + (targetPupilX - pupilX) * pk) * pd; pupilX += pVelX;
    pVelY = (pVelY + (targetPupilY - pupilY) * pk) * pd; pupilY += pVelY;
  }
};

Eye leftEye, rightEye;
const float EYE_BASE_X_L = 32, EYE_BASE_X_R = 84, EYE_BASE_Y = 24;
const float EYE_BASE_W = 30, EYE_BASE_H = 30;

// ---------------- MPU (raw register access, MPU6500-clone friendly) ----------------
#define MPU_ADDR 0x68
#define REG_PWR_MGMT_1   0x6B
#define REG_ACCEL_CONFIG 0x1C
#define REG_ACCEL_XOUT_H 0x3B

bool mpuAvailable = false;
const float ACCEL_SCALE = 16384.0; // LSB per g, +/-2g range

bool mpuWriteReg(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

bool mpuInit() {
  if (!mpuWriteReg(REG_PWR_MGMT_1, 0x00)) return false; // wake up
  delay(50);
  if (!mpuWriteReg(REG_ACCEL_CONFIG, 0x00)) return false; // +/-2g
  return true;
}

bool mpuReadAccelRaw(float &ax, float &ay, float &az) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(REG_ACCEL_XOUT_H);
  if (Wire.endTransmission(false) != 0) return false;
  Wire.requestFrom(MPU_ADDR, 6);
  if (Wire.available() < 6) return false;
  int16_t rawX = (Wire.read() << 8) | Wire.read();
  int16_t rawY = (Wire.read() << 8) | Wire.read();
  int16_t rawZ = (Wire.read() << 8) | Wire.read();
  ax = rawX / ACCEL_SCALE; // in g
  ay = rawY / ACCEL_SCALE;
  az = rawZ / ACCEL_SCALE;
  return true;
}

// ---------------- MOTION STATE ----------------
float calibRoll = 0, calibPitch = 0;
float smoothRoll = 0, smoothPitch = 0;
float lastAx = 0, lastAy = 0, lastAz = 0;
bool motionCalibrated = false;

const float SHAKE_TRIGGER = 0.55;   // frame-to-frame accel delta sum (in g) that counts as a shake
const unsigned long DIZZY_DURATION_MS = 1400;
const unsigned long ANGRY_DURATION_MS = 2000;

bool isDizzy = false;
bool isAngry = false;
unsigned long dizzyEndTime = 0;
unsigned long angryEndTime = 0;
unsigned long dizzyStartTime = 0;

bool shakePending = false;
unsigned long shakePendingSince = 0;
unsigned long lastShakeEventTime = 0;
unsigned long shakeDebounceUntil = 0;
const unsigned long SHAKE_DEBOUNCE_MS = 250;
const unsigned long DOUBLE_SHAKE_WINDOW_MS = 500;

bool showClock = false;

// ---------------- MOOD ----------------
enum Mood { MOOD_NORMAL, MOOD_HAPPY, MOOD_SAD, MOOD_SURPRISED, MOOD_SLEEPY, MOOD_ANGRY, MOOD_DIZZY };
Mood weatherMood = MOOD_NORMAL;   // ambient baseline, set by weather
Mood currentMood = MOOD_NORMAL;   // what's actually being displayed right now

// ---------------- WEATHER ----------------
enum WeatherIcon { W_UNKNOWN, W_CLEAR, W_CLOUDS, W_RAIN, W_STORM, W_SNOW };
WeatherIcon weatherIcon = W_UNKNOWN;
float weatherTempC = 0;
unsigned long lastWeatherFetch = 0;

// ---------------- SETUP ----------------

void connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 10000) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();
}

void fetchWeather() {
  if (WiFi.status() != WL_CONNECTED) {
    connectWiFi();
    if (WiFi.status() != WL_CONNECTED) return;
  }
  HTTPClient http;
  String url = "http://api.openweathermap.org/data/2.5/weather?q=" + String(CITY_NAME) +
               "&appid=" + String(OWM_API_KEY) + "&units=metric";
  http.begin(url);
  int code = http.GET();
  if (code == 200) {
    String payload = http.getString();
    JsonDocument doc;
    if (!deserializeJson(doc, payload)) {
      String main = doc["weather"][0]["main"].as<String>();
      weatherTempC = doc["main"]["temp"].as<float>();

      if (main == "Clear")                        { weatherIcon = W_CLEAR;  weatherMood = MOOD_HAPPY; }
      else if (main == "Clouds")                   { weatherIcon = W_CLOUDS; weatherMood = MOOD_NORMAL; }
      else if (main == "Rain" || main == "Drizzle"){ weatherIcon = W_RAIN;   weatherMood = MOOD_SAD; }
      else if (main == "Thunderstorm")              { weatherIcon = W_STORM;  weatherMood = MOOD_SURPRISED; }
      else if (main == "Snow")                      { weatherIcon = W_SNOW;   weatherMood = MOOD_SLEEPY; }
      else                                           { weatherIcon = W_CLOUDS; weatherMood = MOOD_NORMAL; }

      Serial.print("[+] Weather: "); Serial.print(main);
      Serial.print(", "); Serial.print(weatherTempC); Serial.println(" C");
    } else {
      Serial.println("[-] Weather JSON parse failed.");
    }
  } else {
    Serial.print("[-] Weather HTTP failed, code: "); Serial.println(code);
  }
  http.end();
  lastWeatherFetch = millis();
}

void calibrateMotion() {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(10, 24);
  display.println("Calibrating...");
  display.setCursor(4, 38);
  display.println("Keep me still a sec");
  display.display();

  float sumRoll = 0, sumPitch = 0;
  int samples = 0;
  for (int i = 0; i < 40; i++) {
    float ax, ay, az;
    if (mpuReadAccelRaw(ax, ay, az)) {
      float roll  = atan2(ay, az) * 180.0 / PI;
      float pitch = atan2(-ax, sqrt(ay * ay + az * az)) * 180.0 / PI;
      sumRoll += roll;
      sumPitch += pitch;
      samples++;
    }
    delay(15);
  }
  if (samples > 0) {
    calibRoll = sumRoll / samples;
    calibPitch = sumPitch / samples;
  }
  motionCalibrated = true;
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=== DESK BUDDY (motion-only) STARTING ===");
  randomSeed(analogRead(34));

  Wire.begin(21, 22);
  Wire.setClock(100000);

  bool oledOk = display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR);
  if (!oledOk) oledOk = display.begin(SSD1306_SWITCHCAPVCC, 0x3D);
  if (oledOk) {
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(0, 0);
    display.println("Desk Buddy Booting...");
    display.display();
  }
  Serial.println(oledOk ? "[+] OLED initialized!" : "[-] OLED not found!");

  delay(300); // let power rail settle after OLED charge-pump startup

  mpuAvailable = mpuInit();
  Serial.println(mpuAvailable ? "[+] Motion sensor initialized!" : "[-] Motion sensor not responding!");

  if (mpuAvailable && oledOk) {
    calibrateMotion();
  }

  leftEye.init(EYE_BASE_X_L, EYE_BASE_Y, EYE_BASE_W, EYE_BASE_H);
  rightEye.init(EYE_BASE_X_R, EYE_BASE_Y, EYE_BASE_W, EYE_BASE_H);

  if (oledOk) {
    display.clearDisplay();
    display.setCursor(10, 28);
    display.println("Connecting WiFi...");
    display.display();
  }
  Serial.print("[*] Connecting to WiFi");
  connectWiFi();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("[+] WiFi connected! Fetching weather...");
    fetchWeather();
    configTime(GMT_OFFSET_SEC, DAYLIGHT_OFFSET_SEC, "pool.ntp.org");
    Serial.println("[*] NTP time sync requested.");
  } else {
    Serial.println("[-] WiFi timed out. Will retry in background.");
  }

  currentMood = weatherMood;
  Serial.println("=== INITIALIZATION COMPLETE ===\n");
}

// ---------------- MOTION UPDATE ----------------

void updateMotion() {
  if (!mpuAvailable || !motionCalibrated) return;

  float ax, ay, az;
  if (!mpuReadAccelRaw(ax, ay, az)) return;

  // --- gaze: tilt of the whole device maps to where the eyes look ---
  float roll  = atan2(ay, az) * 180.0 / PI;
  float pitch = atan2(-ax, sqrt(ay * ay + az * az)) * 180.0 / PI;
  smoothRoll  = smoothRoll * 0.75 + (roll - calibRoll) * 0.25;
  smoothPitch = smoothPitch * 0.75 + (pitch - calibPitch) * 0.25;

  if (!isDizzy && !isAngry) {
    float px = constrain(smoothRoll / 3.0, -10, 10);
    float py = constrain(smoothPitch / 3.0, -8, 8);
    leftEye.targetPupilX = rightEye.targetPupilX = px;
    leftEye.targetPupilY = rightEye.targetPupilY = py;
    leftEye.targetX  = EYE_BASE_X_L + smoothRoll / 10.0;
    rightEye.targetX = EYE_BASE_X_R + smoothRoll / 10.0;
    leftEye.targetY  = rightEye.targetY = EYE_BASE_Y + smoothPitch / 10.0;
  }

  // --- shake detection: how fast the raw reading is changing frame to frame ---
  float delta = fabs(ax - lastAx) + fabs(ay - lastAy) + fabs(az - lastAz);
  lastAx = ax; lastAy = ay; lastAz = az;

  unsigned long now = millis();

  if (delta > SHAKE_TRIGGER && now > shakeDebounceUntil && !isDizzy && !isAngry) {
    shakeDebounceUntil = now + SHAKE_DEBOUNCE_MS;

    if (shakePending && (now - lastShakeEventTime) < DOUBLE_SHAKE_WINDOW_MS) {
      // second shake arrived in time -> it's a "toggle page" gesture, not a mood one
      showClock = !showClock;
      shakePending = false;
      Serial.println(showClock ? "[*] Double shake -> showing clock" : "[*] Double shake -> back to face");
    } else {
      // first shake -- wait briefly to see if a second one follows
      shakePending = true;
      shakePendingSince = now;
      lastShakeEventTime = now;
    }
  }

  // no second shake arrived in time -> treat the pending one as a real single shake
  if (shakePending && now - shakePendingSince > DOUBLE_SHAKE_WINDOW_MS) {
    shakePending = false;
    if (!isDizzy && !isAngry) {
      isDizzy = true;
      dizzyStartTime = now;
      dizzyEndTime = now + DIZZY_DURATION_MS;
      currentMood = MOOD_DIZZY;
      Serial.println("[*] Single shake -> dizzy");
    }
  }

  if (isDizzy && now >= dizzyEndTime) {
    isDizzy = false;
    isAngry = true;
    angryEndTime = now + ANGRY_DURATION_MS;
    currentMood = MOOD_ANGRY;
    Serial.println("[*] -> angry");
  }

  if (isAngry && now >= angryEndTime) {
    isAngry = false;
    currentMood = weatherMood;
    Serial.println("[*] -> back to baseline mood");
  }
}

// ---------------- EYE + FACE DRAWING ----------------

void updateEyePhysics() {
  unsigned long now = millis();
  int blinkMin = (isDizzy || isAngry) ? 400 : 2200;
  int blinkMax = (isDizzy || isAngry) ? 900 : 6000;
  int blinkHoldMs = (isDizzy || isAngry) ? 70 : 130;

  if (now > leftEye.nextBlinkTime) {
    leftEye.blinking = rightEye.blinking = true;
    leftEye.lastBlink = now;
    leftEye.nextBlinkTime = now + random(blinkMin, blinkMax);
  }
  if (leftEye.blinking) {
    leftEye.targetH = rightEye.targetH = 3;
    if (now - leftEye.lastBlink > blinkHoldMs) {
      leftEye.blinking = rightEye.blinking = false;
      leftEye.targetH = rightEye.targetH = EYE_BASE_H;
    }
  }
  leftEye.update();
  rightEye.update();
}

void drawWeatherIcon() {
  int x = 108, y = 2;
  switch (weatherIcon) {
    case W_CLEAR:  display.drawCircle(x + 6, y + 6, 5, SSD1306_WHITE); break;
    case W_CLOUDS:
      display.drawCircle(x + 3, y + 8, 4, SSD1306_WHITE);
      display.drawCircle(x + 8, y + 6, 5, SSD1306_WHITE);
      break;
    case W_RAIN:
      display.drawCircle(x + 5, y + 4, 4, SSD1306_WHITE);
      display.drawLine(x + 2, y + 10, x + 1, y + 13, SSD1306_WHITE);
      display.drawLine(x + 8, y + 10, x + 7, y + 13, SSD1306_WHITE);
      break;
    case W_STORM:
      display.drawCircle(x + 5, y + 4, 4, SSD1306_WHITE);
      display.drawLine(x + 5, y + 8, x + 3, y + 12, SSD1306_WHITE);
      display.drawLine(x + 3, y + 12, x + 7, y + 12, SSD1306_WHITE);
      display.drawLine(x + 7, y + 12, x + 5, y + 16, SSD1306_WHITE);
      break;
    case W_SNOW:
      display.drawLine(x + 5, y + 2, x + 5, y + 12, SSD1306_WHITE);
      display.drawLine(x, y + 7, x + 10, y + 7, SSD1306_WHITE);
      break;
    default: break;
  }
}

// Normal rounded-rect eye with a rounded-rect pupil that slides inside it --
// used for every mood except dizzy/angry, which get their own eye look.
void drawNormalEye(Eye &e) {
  int ix = (int)e.x, iy = (int)e.y, iw = (int)e.w, ih = (int)e.h;
  int r = (ih < 8) ? 2 : 8;
  display.fillRoundRect(ix, iy, iw, ih, r, SSD1306_WHITE);

  if (ih > 10) { // don't draw a pupil mid-blink, looks broken when squished thin
    int cx = ix + iw / 2, cy = iy + ih / 2;
    int pw = iw / 2, ph = ih / 2;
    int px = constrain(cx + (int)e.pupilX - pw / 2, ix, ix + iw - pw);
    int py = constrain(cy + (int)e.pupilY - ph / 2, iy, iy + ih - ph);
    display.fillRoundRect(px, py, pw, ph, r / 2, SSD1306_BLACK);
    display.fillCircle(px + pw - 3, py + 3, 2, SSD1306_WHITE); // catchlight, gives it life
  }

  // mood-specific eyelid shaping drawn as black masks over the top of the base shape
  if (currentMood == MOOD_HAPPY) {
    display.fillRect(ix - 2, iy + ih - 10, iw + 4, 12, SSD1306_BLACK);
  } else if (currentMood == MOOD_SLEEPY) {
    display.fillRect(ix - 2, iy - 2, iw + 4, ih / 2, SSD1306_BLACK);
  } else if (currentMood == MOOD_SAD) {
    bool isLeft = (ix < SCREEN_WIDTH / 2);
    for (int i = 0; i < ih; i++) {
      int cut = isLeft ? (ih - i) / 4 : i / 4;
      display.drawFastHLine(ix - 2, iy + i, cut, SSD1306_BLACK);
      display.drawFastHLine(ix + iw + 2 - cut, iy + i, cut, SSD1306_BLACK);
    }
  }
}

void drawDizzyEye(Eye &e) {
  int cx = (int)(e.x + e.w / 2), cy = (int)(e.y + e.h / 2);
  int r = (int)(e.w / 2);
  display.fillCircle(cx, cy, r, SSD1306_WHITE);

  unsigned long t = millis() - dizzyStartTime;
  float angle = t * 0.02;
  int radius = r / 2;
  int px1 = cx + cos(angle) * radius, py1 = cy + sin(angle) * radius;
  int px2 = cx - cos(angle) * radius, py2 = cy - sin(angle) * radius;
  display.fillCircle(px1, py1, 3, SSD1306_BLACK);
  display.fillCircle(px2, py2, 2, SSD1306_BLACK);
}

void drawAngryEye(Eye &e, bool isLeft) {
  int ix = (int)e.x, iy = (int)e.y, iw = (int)e.w, ih = (int)e.h;
  display.fillRoundRect(ix, iy, iw, ih, 6, SSD1306_WHITE);
  int cx = ix + iw / 2, cy = iy + ih / 2;
  display.fillRoundRect(cx - iw / 5, cy - ih / 5, iw * 2 / 5, ih * 2 / 5, 3, SSD1306_BLACK);
  // slanted brow cutting across the top corner, pointing inward toward the nose
  if (isLeft) {
    for (int i = -2; i < ih / 2; i++) display.drawLine(ix - 2, iy - 2 + i, ix + iw + 2, iy + ih / 3 + i, SSD1306_BLACK);
  } else {
    for (int i = -2; i < ih / 2; i++) display.drawLine(ix - 2, iy + ih / 3 + i, ix + iw + 2, iy - 2 + i, SSD1306_BLACK);
  }
}

void drawMouth() {
  int mx = 64, my = 52;
  if (currentMood == MOOD_DIZZY) {
    unsigned long now = millis();
    for (int i = -8; i <= 8; i++) {
      int y = my + (int)(sin(i * 0.8 + now * 0.02) * 3);
      display.drawPixel(mx + i, y, SSD1306_WHITE);
      display.drawPixel(mx + i, y + 1, SSD1306_WHITE);
    }
    return;
  }
  if (currentMood == MOOD_ANGRY) {
    for (int i = -6; i <= 6; i += 3) display.drawLine(mx + i, my - 3, mx + i + 2, my + 3, SSD1306_WHITE);
    return;
  }
  switch (currentMood) {
    case MOOD_HAPPY:
      for (int i = -8; i <= 8; i++) {
        int y = my - (8 * 8 - i * i) / 16 + 4;
        display.drawPixel(mx + i, y, SSD1306_WHITE);
        display.drawPixel(mx + i, y + 1, SSD1306_WHITE);
      }
      break;
    case MOOD_SAD:
      for (int i = -6; i <= 6; i++) {
        int y = my + (i * i) / 12;
        display.drawPixel(mx + i, y, SSD1306_WHITE);
      }
      break;
    case MOOD_SURPRISED:
      display.drawCircle(mx, my, 4, SSD1306_WHITE);
      break;
    case MOOD_SLEEPY:
      display.drawFastHLine(mx - 4, my, 8, SSD1306_WHITE);
      break;
    default:
      display.drawFastHLine(mx - 5, my, 10, SSD1306_WHITE);
      break;
  }
}

void drawClockPage() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo, 100)) {
    display.setTextSize(1);
    display.setCursor(28, 28);
    display.println("Syncing time...");
    return;
  }

  char timeStr[6];
  sprintf(timeStr, "%02d:%02d", timeinfo.tm_hour, timeinfo.tm_min);
  display.setTextSize(3);
  display.setCursor(14, 18);
  display.println(timeStr);

  char dateStr[24];
  strftime(dateStr, sizeof(dateStr), "%a, %b %d", &timeinfo);
  display.setTextSize(1);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds(dateStr, 0, 0, &x1, &y1, &w, &h);
  display.setCursor((SCREEN_WIDTH - w) / 2, 50);
  display.println(dateStr);
}

void drawFace() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);

  if (showClock) {
    drawClockPage();
    display.display();
    return;
  }

  updateEyePhysics();

  if (currentMood == MOOD_DIZZY) {
    drawDizzyEye(leftEye);
    drawDizzyEye(rightEye);
  } else if (currentMood == MOOD_ANGRY) {
    drawAngryEye(leftEye, true);
    drawAngryEye(rightEye, false);
  } else {
    drawNormalEye(leftEye);
    drawNormalEye(rightEye);
  }
  drawMouth();
  if (weatherIcon != W_UNKNOWN && !isDizzy && !isAngry) drawWeatherIcon();

  display.display();
}

// ---------------- MAIN LOOP ----------------

void loop() {
  unsigned long now = millis();

  if (now - lastWeatherFetch > WEATHER_UPDATE_INTERVAL_MS) {
    fetchWeather();
    if (!isDizzy && !isAngry) currentMood = weatherMood;
  }

  updateMotion();
  drawFace();

  delay(20);
}