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

#define RAIN_ANALOG_PIN  33
#define RAIN_DIGITAL_PIN 34

#define SERVO_SCAN_PIN 4
#define SERVO_PAN_PIN 16
#define SERVO_TILT_PIN 17

#define DHT_PIN_SOLAR 15
#define DHT_PIN_BATTERY 5
#define DHT_TYPE DHT11

#define TRIG_PIN 18
#define ECHO_PIN 19
#define ACS_PIN 35


// ================= ĐỐI TƯỢNG =================
SSD1306Wire display(0x3c, SDA_PIN, SCL_PIN);
BH1750 LightMeter;
Servo ServoScan, ServoPan, ServoTilt;
DHT dhtSolar(DHT_PIN_SOLAR, DHT_TYPE);
DHT dhtBattery(DHT_PIN_BATTERY, DHT_TYPE);

// Cấu hình NTP 
const char* ntpServer = "pool.ntp.org";
const long  gmtOffset_sec = 7 * 3600;
const int   daylightOffset_sec = 0;
//Cấu trúc của bộ góc sáng 
struct BestAngles {
    int first;
    int second;
};

// ================= BIẾN TOÀN CỤC =================
const char* ssid = "Hieu Uyen Tang 4";
const char* pass = "0978118473";

int fanOverride = -1;
int ledOverride = -1;
float currentLux = 0;
float humidity = 0;
long ultraDist = 0;
bool scanning = false;

float current_A = 0;
float power_W = 0;
float vZero = 1860;
float tempBattery = 0;
float tempSolar = 0;

float rainDigital = 1;
float rainAnalog = 0;
//Các biến quản lý trạng thái 
bool warnOverheat = false;
bool warnIntrusion = false;

unsigned long lastDisplayUpdate = 0;

// ================= HÀM XỬ LÝ I2C =================
void recoveryI2C() {
    Wire.beginTransmission(0x3c);
    if (Wire.endTransmission() != 0) {
        Serial.println("I2C Bus Frozen! Recovering...");
        Wire.begin(SDA_PIN, SCL_PIN);
        display.init();
        display.flipScreenVertically();
        LightMeter.begin(BH1750::CONTINUOUS_HIGH_RES_MODE);
    }
}

// ================= HÀM HIỂN THỊ =================
void updateDisplay(String statusMsg = "READY") {
    recoveryI2C();
    display.clear();

    // 1. Đồng hồ thời gian thực
    struct tm timeinfo;
    char timeStr[10] = "--:--";
    if(getLocalTime(&timeinfo)){
        sprintf(timeStr, "%02d:%02d", timeinfo.tm_hour, timeinfo.tm_min);
    }
    display.setFont(ArialMT_Plain_10);
    display.setTextAlignment(TEXT_ALIGN_RIGHT);
    display.drawString(128, 0, String(timeStr));

    // 2. Trạng thái hệ thống & ICON CẢNH BÁO
    display.setTextAlignment(TEXT_ALIGN_LEFT);

    // Nếu quá nhiệt hoặc có vật thể lạ, hiển thị nội dung cảnh báo thay cho STATUS
    if (warnOverheat || warnIntrusion) {
        String alertText = "ALRT: ";
        if (warnOverheat) alertText += "HOT! ";
        if (warnIntrusion) alertText += "OBJ! ";
        display.drawString(0, 0, alertText);

        // Vẽ Icon Cảnh báo (Tam giác có dấu !) ở góc phải
        display.drawTriangle(105, 10, 115, 0, 125, 10);
        display.fillRect(114, 3, 2, 4); // Thân dấu !
        display.fillRect(114, 8, 2, 1); // Chấm dấu !
    } else {
        display.drawString(0, 0, "STAT: " + statusMsg);
    }

    display.drawHorizontalLine(0, 11, 128);

    // 3. Thông số Solar & Pin
    display.drawString(0, 14, "Solar:" + String(tempSolar, 1) + "C  Pin:" + String(tempBattery, 1) + "C");
    display.drawString(0, 24, "Lux:" + String(currentLux, 0) + "  P:" + String(power_W, 2) + "W");

    // Cảnh báo vật thể lạ ngay dòng khoảng cách
    String rainStatus = (rainDigital == 0) ? "RAIN!" : "DRY";
    if (warnIntrusion) {
        display.drawString(0, 34, "!! OBJ DETECT !! | " + rainStatus);
    } else {
        display.drawString(0, 34, "Dist:" + String(ultraDist) + "cm | " + rainStatus);
    }

    // 4. Thanh tiến trình công suất
    int pBar = (power_W / 1.5) * 100;
    display.drawProgressBar(0, 46, 120, 6, (pBar > 100 ? 100 : pBar));

    String fStat = (digitalRead(FAN_SW) == LOW) ? "ON" : "OFF";
    display.drawString(0, 54, "Fan:" + fStat + " | I:" + String(current_A, 2) + "A");
    display.display();
}

// ================= LOGIC GIỜ VÀNG & BẢO VỆ =================
void checkHealthAndSchedule() {
    struct tm timeinfo;
    if(!getLocalTime(&timeinfo)) return;

    int h = timeinfo.tm_hour;
    int m = timeinfo.tm_min;
    int s = timeinfo.tm_sec;

    // --- 1. BIẾN TRẠNG THÁI CẢNH BÁO ---
    bool overTempBattery = (tempBattery > 40.0);
    bool overTempSolar = (tempSolar > 45.0);
    bool objectDetected = (ultraDist < 20 && ultraDist > 0);

    // Cập nhật biến toàn cục để hiển thị Icon lên OLED
    warnOverheat = (overTempBattery || overTempSolar);
    warnIntrusion = objectDetected;

    // --- 2. LOGIC ĐIỀU KHIỂN CÒI BÁO (BUZZER) ---
    // Còi kêu khi: Quá nhiệt Pin HOẶC có vật thể lạ lại gần
    if (overTempBattery || objectDetected) {
        digitalWrite(BUZZER_PIN, HIGH);
        // Gửi thông báo khẩn cấp về điện thoại qua ERa (chỉ gửi 1 lần mỗi phút để tránh spam)
        static uint32_t lastNotify = 0;
    } else {
        digitalWrite(BUZZER_PIN, LOW);
    }

    // --- 3. LOGIC ĐIỀU KHIỂN QUẠT (FAN) ---
    // Ưu tiên 1: Tự động bật quạt nếu Solar quá nóng (>30°C) và đang ở chế độ Auto
    if (fanOverride == -1) {
        if (tempSolar > 30.0) {
            digitalWrite(FAN_SW, LOW); // Bật quạt
        } else if (tempSolar < 28.0) {
            digitalWrite(FAN_SW, HIGH); // Tắt quạt
        }
    }
    // Ưu tiên 2: Nếu nhiệt độ Solar đạt mức nguy hiểm (>45°C), cưỡng bức bật quạt bất kể Override
    if (tempSolar > 45.0) {
        digitalWrite(FAN_SW, LOW);
    }

    // --- 4. ĐỒNG BỘ TRẠNG THÁI LÊN APP ERA ---
    ERa.virtualWrite(V20, warnOverheat ? 1 : 0);   // Đèn báo quá nhiệt trên App
    ERa.virtualWrite(V21, warnIntrusion ? 1 : 0);  // Đèn báo vật thể lạ trên App

    // --- 5. LẬP LỊCH GIỜ VÀNG (GOLDEN HOUR) ---
    // Tự động kích hoạt quét hoa hướng dương vào các mốc cố định
    // 9h00 sáng, 12h00 trưa, 15h00 chiều
    if ((h == 9 || h == 12 || h == 15) && m == 0 && s < 5) {
        if (!scanning) {
            Serial.println("Hệ thống: Bắt đầu quét Giờ Vàng...");
            scanning = true; // Biến này sẽ kích hoạt hàm runTracking() trong loop()
        }
    }

    // --- 6. LOGIC BẢO VỆ KHI TRỜI TỐI ---
    // Nếu sau 18h mà Lux quá thấp, đưa tấm pin về vị trí an toàn (nằm ngang)
    if (h >= 18 && currentLux < 10) {
        ServoTilt.write(90); // Vị trí nghỉ
    }
}

// ================= ĐIỀU HƯỚNG HOA HƯỚNG DƯƠNG =================
BestAngles findTwoBestAngles() {
    float max1 = -1.0;
    int angle1 = 90;
    for (int i = 0; i <= 180; i += 20) {
        ERa.run();
        ServoScan.write(i);
        for(int d=0; d<5; d++) { delay(100); ERa.run(); }
        float lux = LightMeter.readLightLevel();
        if (lux > max1) { max1 = lux; angle1 = i; }
    }
    return {angle1, angle1};
}

void runTracking() {
    updateDisplay("SCANNING");
    BestAngles res = findTwoBestAngles();
    ServoPan.write(res.first);
    delay(500);
    ServoTilt.write(res.first / 2); // Ví dụ logic quay trục 2
    scanning = false;
}

// ================= CẢM BIẾN & TIMER =================
long getDistance() {
    digitalWrite(TRIG_PIN, LOW); delayMicroseconds(2);
    digitalWrite(TRIG_PIN, HIGH); delayMicroseconds(10);
    digitalWrite(TRIG_PIN, LOW);
    long duration = pulseIn(ECHO_PIN, HIGH, 20000);
    return (duration == 0) ? 400 : (duration * 0.034 / 2);
}

void timerEvent() {
    if (scanning) return;

    currentLux = LightMeter.readLightLevel();
    tempSolar = dhtSolar.readTemperature();   // DHT chân 15
    tempBattery = dhtBattery.readTemperature(); // DHT chân 5
    humidity = dhtSolar.readHumidity();
    rainDigital = digitalRead(RAIN_DIGITAL_PIN);
    ultraDist = getDistance();

    // Đọc ACS712
    long sumADC = 0;
    for(int i=0; i<30; i++) sumADC += analogRead(ACS_PIN);
    float voltage = (sumADC / 30.0) * (3300.0 / 4095.0);
    current_A = (voltage - vZero) / 185.0;
    if (abs(current_A) < 0.06) current_A = 0;
    power_W = abs(current_A * 3.0);

    checkHealthAndSchedule();
    updateDisplay();

    ERa.virtualWrite(V1, tempSolar);
    ERa.virtualWrite(V2, humidity);
    ERa.virtualWrite(V3, currentLux);
    ERa.virtualWrite(V4, ultraDist);
    ERa.virtualWrite(V5, rainAnalog );
    ERa.virtualWrite(V6, tempBattery);

    ERa.virtualWrite(V15, current_A);
    ERa.virtualWrite(V16, power_W);

}

// Thêm biến quản lý thời gian ghi đè ở đầu code
unsigned long fanManualTime = 0;
unsigned long ledManualTime = 0;
const long OVERRIDE_DURATION = 1800000; // 30 phút (ms)

// --- ĐIỀU KHIỂN QUẠT (V8) ---
ERA_WRITE(V8) {
        int value = param.getInt();

        // Chỉ thực hiện nếu giá trị truyền xuống khác với trạng thái thực tại của chân Pin
        // Điều này ngăn việc Server gửi lại giá trị cũ làm nháy nút
        if (value != (digitalRead(FAN_SW) == LOW ? 1 : 0)) {
            fanOverride = value;
            digitalWrite(FAN_SW, (value == 1) ? LOW : HIGH);
            Serial.print("Fan Manual Change: "); Serial.println(value);
        }
}

// --- ĐIỀU KHIỂN ĐÈN (V9) ---
ERA_WRITE(V9) {
        int value = param.getInt();
        if (value != (digitalRead(LED_SW) == LOW ? 1 : 0)) {
            ledOverride = value;
            digitalWrite(LED_SW, (value == 1) ? LOW : HIGH);
            Serial.print("LED Manual Change: "); Serial.println(value);
        }
}
//-- Điều khiển hướng mặt trời
ERA_WRITE(V10) { if (param.getInt() == 1) scanning = true; }

void setup() {
    Serial.begin(115200);

    pinMode(LED_SW, OUTPUT); pinMode(FAN_SW, OUTPUT); pinMode(BUZZER_PIN, OUTPUT);
    pinMode(TRIG_PIN, OUTPUT); pinMode(ECHO_PIN, INPUT); pinMode(RAIN_DIGITAL_PIN, INPUT);
    digitalWrite(LED_SW, LOW); digitalWrite(FAN_SW, LOW);

    ESP32PWM::allocateTimer(2);
    ESP32PWM::allocateTimer(3);
    ServoScan.attach(SERVO_SCAN_PIN, 500, 2400);
    ServoPan.attach(SERVO_PAN_PIN, 500, 2400);
    ServoTilt.attach(SERVO_TILT_PIN, 500, 2400);

    // Khởi tạo ERa & NTP
    ERa.begin(ssid, pass);
    configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);

    Wire.begin(SDA_PIN, SCL_PIN);
    display.init();
    display.flipScreenVertically();
    LightMeter.begin(BH1750::CONTINUOUS_HIGH_RES_MODE);
    dhtSolar.begin(); dhtBattery.begin();

    ERa.addInterval(2000L, timerEvent);
}

void loop() {
    ERa.run();
    if (scanning) runTracking();
}