#include <Arduino.h>
#define ERA_DEBUG
#define DEFAULT_MQTT_HOST "mqtt1.eoh.io"
#define ERA_AUTH_TOKEN "7bb53492-e72f-4bdb-b7d0-7ad17fab2818"

#include <WiFi.h>
#include <Wire.h>
#include <BH1750.h>
#include <ERa.hpp>
#include <ESP32Servo.h>
#include <DHT.h>
#include "SSD1306Wire.h"
#include <time.h>

// ================= CẤU HÌNH PIN =================
#define SDA_PIN 21
#define SCL_PIN 22

#define LED_SW 26
#define FAN_SW 27

#define BUZZER_PIN 2
#define  34
#define SERVO_SCAN_PIN 4
#define SERVO_PAN_PIN 16
#define SERVO_TILT_PIN 17
#define DHT_PIN_SOLAR 15
#define DHT_PIN_BATTERY 5
#define DHT_TYPE DHT11
#define TRIG_PIN 18
#define ECHO_PIN 19
#define ACS_PIN 35
#define MOTOR_ENA 13
#define MOTOR_IN1 12
#define MOTOR_IN2 14

// ================= ĐỐI TƯỢNG =================
SSD1306Wire display(0x3c, SDA_PIN, SCL_PIN);
BH1750 LightMeter;
Servo ServoScan, ServoPan, ServoTilt;
DHT dhtSolar(DHT_PIN_SOLAR, DHT_TYPE);
DHT dhtBattery(DHT_PIN_BATTERY, DHT_TYPE);

// Cấu hình NTP 
const char* ntpServer = "pool.ntp.org";
const long gmtOffset_sec = 7 * 3600;
const int daylightOffset_sec = 0;

struct BestAngles { int first; int second; };

// ================= BIẾN TOÀN CỤC =================
const char* ssid = "HDIPhone";
const char* pass = "cundocnnnn";

int fanOverride = -1;
float currentLux = 0, humidity = 0, tempBattery = 0, tempSolar = 0;
float current_A = 0, power_W = 0, vZero = 1860;
long ultraDist = 0;
bool scanning = false, warnOverheat = false, warnIntrusion = false;
const int ROOF_SPEED = 200;

// ================= HÀM XỬ LÝ I2C (FIXED) =================
void recoveryI2C() {
    Wire.beginTransmission(0x3c);
    if (Wire.endTransmission() != 0) {
        Serial.println("I2C Error! Re-initializing...");
        Wire.begin(SDA_PIN, SCL_PIN);
        display.init();
        display.flipScreenVertically();
        LightMeter.begin(BH1750::CONTINUOUS_HIGH_RES_MODE);
    }
}

// ================= HÀM HIỂN THỊ =================
void updateDisplay(String statusMsg = "READY") {
    display.clear();
    struct tm timeinfo;
    char timeStr[10] = "--:--";
    if(getLocalTime(&timeinfo)) sprintf(timeStr, "%02d:%02d", timeinfo.tm_hour, timeinfo.tm_min);

    display.setFont(ArialMT_Plain_10);
    display.setTextAlignment(TEXT_ALIGN_RIGHT);
    display.drawString(128, 0, String(timeStr));

    display.setTextAlignment(TEXT_ALIGN_LEFT);
    if (warnOverheat || warnIntrusion) {
        display.drawString(0, 0, "ALRT: " + String(warnOverheat ? "HOT " : "") + String(warnIntrusion ? "OBJ" : ""));
        display.drawTriangle(105, 10, 115, 0, 125, 10);
    } else {
        display.drawString(0, 0, "STAT: " + statusMsg);
    }

    display.drawHorizontalLine(0, 11, 128);
    display.drawString(0, 14, "Sol:" + String(tempSolar, 1) + "C Pin:" + String(tempBattery, 1) + "C");
    display.drawString(0, 24, "Lux:" + String(currentLux, 0) + " P:" + String(power_W, 2) + "W");

    String rainStatus = (digitalRead(RAIN_DIGITAL_PIN) == LOW) ? "RAIN!" : "DRY";
    display.drawString(0, 34, "Dist:" + String(ultraDist) + "cm | " + rainStatus);

    int pBar = (power_W / 1.5) * 100;
    display.drawProgressBar(0, 46, 120, 6, (pBar > 100 ? 100 : pBar));
    display.drawString(0, 54, "Fan:" + String(digitalRead(FAN_SW)==LOW?"ON":"OFF") + " | " + String(current_A,2) + "A");
    display.display();
}

// ================= ĐIỀU KHIỂN MÁI CHE =================
void manualStop() {
    digitalWrite(MOTOR_IN1, LOW); digitalWrite(MOTOR_IN2, LOW);
    analogWrite(MOTOR_ENA, 0);
}

void manualOpen() {
    if (digitalRead(RAIN_DIGITAL_PIN) == LOW) return;
    digitalWrite(MOTOR_IN1, HIGH); digitalWrite(MOTOR_IN2, LOW);
    analogWrite(MOTOR_ENA, ROOF_SPEED);
}

void manualClose() {
    digitalWrite(MOTOR_IN1, LOW); digitalWrite(MOTOR_IN2, HIGH);
    analogWrite(MOTOR_ENA, ROOF_SPEED);
}

// ================= BẢO VỆ & LẬP LỊCH =================
void checkHealthAndSchedule() {
    struct tm timeinfo;
    if(!getLocalTime(&timeinfo)) return;

    warnOverheat = (tempBattery > 40.0 || tempSolar > 45.0 );
    warnIntrusion = (ultraDist < 20 && ultraDist > 0);

    digitalWrite(BUZZER_PIN, (tempBattery > 40.0 || warnIntrusion || RAIN_DIGITAL_PIN = 0 || ) ? HIGH : LOW);

    // Tự động quạt
    if (fanOverride == -1) {
        //Cap 1: Nhiet do > 35 thi gui thong bao ( Xu ly Era ) 
        //Cap 2: Nhiet do > 40 
        if (tempSolar > 40.0) digitalWrite(FAN_SW, HIGH);
        //Cap 3: Nhiet do > 45
        if ( warnOverheat){
            digitalWrite(FAN_SW, HIGH);
            digital(BUZZER_PIN,HIGH);
        }
    }

    ERa.virtualWrite(V20, warnOverheat ? 1 : 0);
    ERa.virtualWrite(V21, warnIntrusion ? 1 : 0);

    // Giờ vàng quét nắng
    if ((timeinfo.tm_hour == 9 || timeinfo.tm_hour == 12 || timeinfo.tm_hour == 15) && timeinfo.tm_min == 0 && timeinfo.tm_sec < 2) {
        scanning = true;
    }
}

// ================= CẢM BIẾN =================
long getDistance() {
    digitalWrite(TRIG_PIN, LOW); delayMicroseconds(2);
    digitalWrite(TRIG_PIN, HIGH); delayMicroseconds(10);
    digitalWrite(TRIG_PIN, LOW);
    long duration = pulseIn(ECHO_PIN, HIGH, 25000);
    return (duration == 0) ? 400 : (duration * 0.034 / 2);
}

void timerEvent() {
    if (scanning) return;

    // Đọc I2C BH1750
    currentLux = LightMeter.readLightLevel();
    delay(5);

    // Đọc DHT & Sensor khác
    tempSolar = dhtSolar.readTemperature();
    tempBattery = dhtBattery.readTemperature();
    humidity = dhtSolar.readHumidity();
    ultraDist = getDistance();

    // ACS712
    float avgADC = 0;
    for(int i=0; i<10; i++) avgADC += analogRead(ACS_PIN);
    float voltage = (avgADC / 10.0) * (3300.0 / 4095.0);
    current_A = (voltage - vZero) / 185.0;
    if (abs(current_A) < 0.05) current_A = 0;
    power_W = abs(current_A * 3.3);

    checkHealthAndSchedule();
    recoveryI2C(); // Kiểm tra bus trước khi vẽ OLED
    updateDisplay();

    // Đẩy data
    ERa.virtualWrite(V1, tempSolar);
    ERa.virtualWrite(V3, currentLux);
    ERa.virtualWrite(V4, ultraDist);
    ERa.virtualWrite(V6, tempBattery);
    ERa.virtualWrite(V15, current_A);
    ERa.virtualWrite(V16, power_W);
}

// ================= TRUY TÌM ÁNH SÁNG =================
void runTracking() {
    updateDisplay("SCANNING");
    float maxLux = -1;
    int bestAngle = 90;

    for (int i = 0; i <= 180; i += 20) {
        ServoScan.write(i);
        delay(300);
        float lux = LightMeter.readLightLevel();
        if (lux > maxLux) { maxLux = lux; bestAngle = i; }
        ERa.run();
    }

    ServoPan.write(bestAngle);
    delay(500);
    ServoTilt.write(bestAngle / 2);
    scanning = false;
    updateDisplay("READY");
}

// ================= ERA CALLBACKS =================
ERA_WRITE(V8) { fanOverride = param.getInt(); digitalWrite(FAN_SW, (fanOverride == 1) ? LOW : HIGH); }
ERA_WRITE(V9) { digitalWrite(LED_SW, (param.getInt() == 1) ? LOW : HIGH); }
ERA_WRITE(V10) { if (param.getInt() == 1) scanning = true; }
ERA_WRITE(V12) { if (param.getInt() == 1) { manualOpen(); ERa.virtualWrite(V12, 0); } }
ERA_WRITE(V13) { if (param.getInt() == 1) { manualClose(); ERa.virtualWrite(V13, 0); } }
ERA_WRITE(V14) { if (param.getInt() == 1) { manualStop(); ERa.virtualWrite(V14, 0); } }

// ================= SETUP & LOOP =================
void setup() {
    Serial.begin(115200);
    pinMode(LED_SW, OUTPUT); pinMode(FAN_SW, OUTPUT); pinMode(BUZZER_PIN, OUTPUT);
    pinMode(TRIG_PIN, OUTPUT); pinMode(ECHO_PIN, INPUT); pinMode(RAIN_DIGITAL_PIN, INPUT);

    // Tắt các thiết bị lúc đầu (Logic Relay thường là LOW = ON, nên để HIGH)
    digitalWrite(FAN_SW, HIGH); digitalWrite(LED_SW, HIGH);

    ESP32PWM::allocateTimer(0);
    ESP32PWM::allocateTimer(1);
    ServoScan.attach(SERVO_SCAN_PIN);
    ServoPan.attach(SERVO_PAN_PIN);
    ServoTilt.attach(SERVO_TILT_PIN);

    Wire.begin(SDA_PIN, SCL_PIN);
    display.init();
    display.flipScreenVertically();
    LightMeter.begin(BH1750::CONTINUOUS_HIGH_RES_MODE);
    dhtSolar.begin(); dhtBattery.begin();

    ERa.begin(ssid, pass);
    configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);
    ERa.addInterval(2000L, timerEvent);
}

void loop() {
    ERa.run();
    if (scanning) runTracking();
}