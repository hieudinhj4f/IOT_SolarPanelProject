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

// ================= CẤU HÌNH PIN =================
#define SDA_PIN 21
#define SCL_PIN 22
#define LED_SW 26
#define FAN_SW 27
#define BUZZER_PIN 2

#define RAIN_ANALOG_PIN  33
#define RAIN_DIGITAL_PIN 34

#define SERVO_SCAN_PIN 4
#define SERVO_PAN_PIN 16
#define SERVO_TILT_PIN 17

#define DHT_PIN 15
#define DHT_TYPE DHT11
#define TRIG_PIN 18
#define ECHO_PIN 19

// ================= ĐỐI TƯỢNG =================
SSD1306Wire display(0x3c, SDA_PIN, SCL_PIN);
BH1750 LightMeter;
Servo ServoScan, ServoPan, ServoTilt;
DHT dht(DHT_PIN, DHT_TYPE);

struct BestAngles {
    int first;
    int second;
};

// ================= BIẾN TOÀN CỤC =================
const char* ssid = "HDIPhone";
const char* pass = "cundocnnnn";

int fanOverride = -1;
int ledOverride = -1;
float currentLux = 0;
float temperature = 0;
float humidity = 0;
int rainAnalog = 0;
int rainDigital = 1;
long ultraDist = 0;
bool scanning = false;

// ================= HÀM XỬ LÝ I2C (CHỐNG TREO) =================

void recoveryI2C() {
    Wire.beginTransmission(0x3c); // Kiểm tra địa chỉ màn hình
    if (Wire.endTransmission() != 0) {
        Serial.println("I2C Bus Frozen! Recovering...");
        Wire.begin(SDA_PIN, SCL_PIN);
        Wire.setClock(100000);
        display.init();
        display.flipScreenVertically();
        LightMeter.begin(BH1750::CONTINUOUS_HIGH_RES_MODE);
    }
}

long getDistance() {
    digitalWrite(TRIG_PIN, LOW);
    delayMicroseconds(2);
    digitalWrite(TRIG_PIN, HIGH);
    delayMicroseconds(10);
    digitalWrite(TRIG_PIN, LOW);
    // Timeout 20ms tránh treo loop
    long duration = pulseIn(ECHO_PIN, HIGH, 20000);
    if (duration == 0) return 400;
    long dist = duration * 0.034 / 2;
    return (dist <= 0 || dist > 400) ? 400 : dist;
}

void updateDisplay(String statusMsg = "READY") {
    display.clear();
    display.setFont(ArialMT_Plain_10);
    display.setTextAlignment(TEXT_ALIGN_LEFT);
    display.drawString(0, 0, "STATUS: " + statusMsg);
    display.drawHorizontalLine(0, 11, 128);

    display.drawString(0, 14, "T:" + String(temperature, 1) + " L:" + String(currentLux, 0));
    String rainStatus = (rainDigital == 0) ? "RAIN!" : "DRY";
    display.drawString(0, 26, "D:" + String(ultraDist) + "cm | " + rainStatus);

    display.drawProgressBar(0, 40, 120, 8, (int)humidity);

    String fStat = (digitalRead(FAN_SW) == LOW) ? "ON" : "OFF";
    String lStat = (digitalRead(LED_SW) == LOW) ? "ON" : "OFF";
    display.drawString(0, 52, "F:" + fStat + " | L:" + lStat + " | B:" + (digitalRead(BUZZER_PIN) ? "AL" : "OK"));
    display.display();
}

// ================= THUẬT TOÁN QUÉT ÁNH SÁNG =================

BestAngles findTwoBestAngles() {
    float max1 = -1.0, max2 = -1.0;
    int angle1 = 90, angle2 = 90;

    for (int i = 0; i <= 180; i += 20) {
        ERa.run();
        ServoScan.write(i);
        // Delay chia nhỏ để ERa không mất kết nối
        for(int d=0; d<5; d++) { delay(100); ERa.run(); }

        float lux = LightMeter.readLightLevel();
        if (lux < 0) lux = 0;

        if (lux > max1) {
            max2 = max1; angle2 = angle1;
            max1 = lux;  angle1 = i;
        } else if (lux > max2) {
            max2 = lux;  angle2 = i;
        }
    }
    return {angle1, angle2};
}

// ================= TIMER ĐỊNH KỲ =================

void timerEvent() {
    if (scanning) return;

    recoveryI2C(); // Kiểm tra bus I2C trước mỗi lần đọc

    currentLux = LightMeter.readLightLevel();
    if (currentLux < 0) currentLux = 0;

    temperature = dht.readTemperature();
    humidity = dht.readHumidity();
    rainAnalog = analogRead(RAIN_ANALOG_PIN);
    rainDigital = digitalRead(RAIN_DIGITAL_PIN);
    ultraDist = getDistance();

    // Tự động điều khiển
    if (fanOverride == -1) digitalWrite(FAN_SW, (temperature > 30.0) ? LOW : HIGH);
    if (ledOverride == -1) digitalWrite(LED_SW, (currentLux < 50) ? LOW : HIGH);

    // Còi báo động
    if (ultraDist < 20 || temperature > 35.0) digitalWrite(BUZZER_PIN, HIGH);
    else digitalWrite(BUZZER_PIN, LOW);

    updateDisplay();

    // Gửi dữ liệu lên ERa
    ERa.virtualWrite(V1, temperature);
    ERa.virtualWrite(V2, humidity);
    ERa.virtualWrite(V3, currentLux);
    ERa.virtualWrite(V4, ultraDist);
    ERa.virtualWrite(V5, rainAnalog);
}

// ================= ĐIỀU KHIỂN TỪ APP =================

ERA_WRITE(V8) { fanOverride = (param.getInt() == 2) ? -1 : param.getInt(); }
ERA_WRITE(V9) { ledOverride = (param.getInt() == 2) ? -1 : param.getInt(); }
ERA_WRITE(V10) {
        if (param.getInt() == 1) {
            scanning = true;
            updateDisplay("SCANNING...");
            BestAngles res = findTwoBestAngles();
            ServoPan.write(res.first);
            delay(500);
            ServoTilt.write(res.second);
            scanning = false;
            ERa.virtualWrite(V10, 0);
        }
}

// ================= SETUP & LOOP =================

void setup() {
    Serial.begin(115200);

    // Khởi động các chân Switch/Buzzer trước
    pinMode(LED_SW, OUTPUT);
    pinMode(FAN_SW, OUTPUT);
    pinMode(BUZZER_PIN, OUTPUT);
    pinMode(TRIG_PIN, OUTPUT);
    pinMode(ECHO_PIN, INPUT);
    pinMode(RAIN_ANALOG_PIN, INPUT);
    pinMode(RAIN_DIGITAL_PIN, INPUT);

    digitalWrite(LED_SW, HIGH);
    digitalWrite(FAN_SW, HIGH);

    // Cấu hình Servo - Dùng Timer 2 & 3 để tránh xung đột ERa
    ESP32PWM::allocateTimer(2);
    ESP32PWM::allocateTimer(3);
    ServoScan.attach(SERVO_SCAN_PIN, 500, 2400);
    ServoPan.attach(SERVO_PAN_PIN, 500, 2400);
    ServoTilt.attach(SERVO_TILT_PIN, 500, 2400);

    // Khởi động ERa (Sẽ tự động kết nối WiFi)
    ERa.begin(ssid, pass);

    // KHỞI TẠO I2C SAU CÙNG ĐỂ TRÁNH NHIỄU WIFI LÚC STARTUP
    Wire.begin(SDA_PIN, SCL_PIN);
    Wire.setClock(100000); // Tốc độ ổn định cho I2C

    display.init();
    display.flipScreenVertically();
    LightMeter.begin(BH1750::CONTINUOUS_HIGH_RES_MODE);
    dht.begin();

    ERa.addInterval(2000L, timerEvent);
}

void loop() {
    ERa.run();
}