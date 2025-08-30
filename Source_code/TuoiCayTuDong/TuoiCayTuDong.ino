#define BLYNK_TEMPLATE_ID "TMPL6hd7VIsIi"
#define BLYNK_TEMPLATE_NAME "Tưới cây tự động"
#define BLYNK_AUTH_TOKEN "wsTvW8issw0pmkLsnu5T2SfFFJFcN8b6"

#include <WiFi.h>
#include <BlynkSimpleEsp32.h>
#include "DHT.h"

// ===== WiFi =====
char ssid[] = "Chu Tro Phan Hoa";
char pass[] = "88889999";

// ===== DHT11 =====
#define DHTPIN   4
#define DHTTYPE  DHT11
DHT dht(DHTPIN, DHTTYPE);

// ===== Cảm biến =====
#define LIGHT_AO 34
#define SOIL_AO  35
#define RAIN_AO  32

// ===== Relay / Pump =====
#define PUMP_PIN 23   // Relay IN nối GPIO23

// ===== Biến chia sẻ =====
float t = 0, h = 0;
int   soilAO = 0;
int   lightAO = 0;
int   rainAO = 0;

bool  pumpState = false;
bool  modeAuto  = true;
unsigned long pumpStartTime = 0;
const unsigned long MAX_PUMP_TIME = 30000; // 30s khi do nhiệt độ cao

// ===== Ngưỡng =====
const int SOIL_DRY_TH  = 3000;
const int LIGHT_HOT_TH = 3000;
const int RAIN_WET_TH  = 3000;  // Mưa = giá trị THẤP hơn ngưỡng

// ===== Semaphore =====
SemaphoreHandle_t xSensorSemaphore;
SemaphoreHandle_t xCtrlSemaphore;

// ===== Task Handles =====
TaskHandle_t TaskSensorHandle;
TaskHandle_t TaskControlHandle;
TaskHandle_t TaskBlynkHandle;

// ====== Blynk ======
BLYNK_CONNECTED() {
  Blynk.virtualWrite(V7, modeAuto ? 1 : 0);
  Blynk.virtualWrite(V5, pumpState ? 1 : 0);
  Blynk.virtualWrite(V6, pumpState ? 1 : 0);
}

BLYNK_WRITE(V7) { // Auto/Manual
  int value = param.asInt();
  if (xCtrlSemaphore && xSemaphoreTake(xCtrlSemaphore, portMAX_DELAY) == pdTRUE) {
    modeAuto = (value == 1);
    xSemaphoreGive(xCtrlSemaphore);
  }
  Serial.println(modeAuto ? "🔄 Chuyển sang TỰ ĐỘNG" : "🖐 Chuyển sang THỦ CÔNG");
}

BLYNK_WRITE(V5) { // Điều khiển bơm thủ công
  int value = param.asInt();
  if (xCtrlSemaphore && xSemaphoreTake(xCtrlSemaphore, portMAX_DELAY) == pdTRUE) {
    if (!modeAuto) {
      pumpState = (value == 1);
      digitalWrite(PUMP_PIN, pumpState ? HIGH : LOW);
    }
    xSemaphoreGive(xCtrlSemaphore);
  }
}

// ===== Task đọc cảm biến =====
void TaskSensor(void *pvParameters) {
  for (;;) {
    float ht = dht.readHumidity();
    float tt = dht.readTemperature();
    int   l  = analogRead(LIGHT_AO);
    l = 4095 - l;  // đảo ngược ánh sáng
    int   s  = analogRead(SOIL_AO);
    int   r  = analogRead(RAIN_AO);

    if (xSemaphoreTake(xSensorSemaphore, portMAX_DELAY) == pdTRUE) {
      h = ht; t = tt; lightAO = l; soilAO = s; rainAO = r;
      xSemaphoreGive(xSensorSemaphore);
    }

    // In thông số ra Serial
    String lightStatus;
    if (l < 1500) lightStatus = "🌑 Tối";
    else if (l < 3000) lightStatus = "🌤 Trung bình";
    else lightStatus = "☀️ Nắng gắt";

    String soilStatus;
    if (s < 1500) soilStatus = "💧 Đất ẩm";
    else if (s < 3000) soilStatus = "😐 Đất hơi khô";
    else soilStatus = "🌵 Đất khô";

    String rainStatus = (r < RAIN_WET_TH) ? "🌧 Có mưa" : "☀️ Không mưa";

    Serial.println("===================================");
    Serial.printf("🌡 Nhiệt độ: %.1f °C | 💧 %.1f %%\n", tt, ht);
    Serial.printf("🌱 Độ ẩm đất: %d --> %s\n", s, soilStatus.c_str());
    Serial.printf("🔆 Ánh sáng : %d --> %s\n", l, lightStatus.c_str());
    Serial.printf("🌧 Mưa      : %d --> %s\n", r, rainStatus.c_str());
    Serial.println("===================================");

    vTaskDelay(2000 / portTICK_PERIOD_MS);
  }
}

// ===== Task điều khiển bơm =====
void TaskControl(void *pvParameters) {
  static bool lastPumpState = false;
  for (;;) {
    bool localModeAuto;
    if (xCtrlSemaphore && xSemaphoreTake(xCtrlSemaphore, portMAX_DELAY) == pdTRUE) {
      localModeAuto = modeAuto;
      xSemaphoreGive(xCtrlSemaphore);
    } else localModeAuto = modeAuto;

    if (localModeAuto) {  // ---- AUTO ----
      float tt; int s, l, r;
      if (xSemaphoreTake(xSensorSemaphore, portMAX_DELAY) == pdTRUE) {
        tt = t; s = soilAO; l = lightAO; r = rainAO;
        xSemaphoreGive(xSensorSemaphore);
      }

      bool isRaining    = (r < RAIN_WET_TH);   // ✅ sửa đúng: mưa = giá trị thấp
      bool isDrySoil    = (s > SOIL_DRY_TH);
      bool isVeryBright = (l > LIGHT_HOT_TH);

      if (isRaining) {
        pumpState = false;
        digitalWrite(PUMP_PIN, LOW);
        Serial.println("⛔ Dừng bơm: phát hiện mưa");
      }
      else if (isDrySoil) {
        if (!isVeryBright || s > (SOIL_DRY_TH + 500)) {
          pumpState = true; 
          digitalWrite(PUMP_PIN, HIGH);
          Serial.println("💦 Bơm CHẠY (Đất khô)");
        } else {
          pumpState = false;
          digitalWrite(PUMP_PIN, LOW);
          Serial.println("⏸ Trì hoãn tưới vì nắng gắt");
        }
      }
      else if (tt > 34) {
        if (!pumpState) pumpStartTime = millis();
        pumpState = true;
        digitalWrite(PUMP_PIN, HIGH);
        Serial.println("💦 Bơm CHẠY (Nhiệt độ cao)");

        if (millis() - pumpStartTime > MAX_PUMP_TIME) {
          pumpState = false;
          digitalWrite(PUMP_PIN, LOW);
          Serial.println("⛔ Bơm DỪNG (Hết thời gian do nhiệt độ)");
        }
      }
      else {
        pumpState = false;
        digitalWrite(PUMP_PIN, LOW);
      }
    } else { // ---- MANUAL ----
      digitalWrite(PUMP_PIN, pumpState ? HIGH : LOW);
    }

    // LogEvent khi bơm thay đổi
    if (pumpState != lastPumpState) {
      lastPumpState = pumpState;
      if (pumpState) Blynk.logEvent("pump_on",  "💦 Bơm đang chạy");
      else           Blynk.logEvent("pump_off", "⛔ Bơm đã tắt");
    }

    vTaskDelay(1000 / portTICK_PERIOD_MS);
  }
}

// ===== Task gửi dữ liệu lên Blynk =====
void TaskBlynk(void *pvParameters) {
  static bool notifiedDry = false, notifiedRain = false;
  for (;;) {
    float tt, hh; int s, l, r; bool p;
    if (xSemaphoreTake(xSensorSemaphore, portMAX_DELAY) == pdTRUE) {
      tt = t; hh = h; s = soilAO; l = lightAO; r = rainAO; 
      xSemaphoreGive(xSensorSemaphore);
    }
    if (xCtrlSemaphore && xSemaphoreTake(xCtrlSemaphore, portMAX_DELAY) == pdTRUE) {
      p = pumpState;
      xSemaphoreGive(xCtrlSemaphore);
    } else p = pumpState;

    // ---- Gửi dữ liệu số ----
    Blynk.virtualWrite(V0, tt);  // Nhiệt độ
    Blynk.virtualWrite(V1, hh);  // Độ ẩm không khí
    Blynk.virtualWrite(V2, s);   // Độ ẩm đất (ADC)
    Blynk.virtualWrite(V3, l);   // Ánh sáng (ADC)
    Blynk.virtualWrite(V4, r);   // 🌧 Radial Gauge: Mưa (ADC)
    Blynk.virtualWrite(V5, p ? 1 : 0); // Pump
    Blynk.virtualWrite(V6, p ? 1 : 0);

    // 🌧 LED báo mưa (1 = có mưa, 0 = không mưa)
    int rainDetected = (r < RAIN_WET_TH) ? 1 : 0;
    Blynk.virtualWrite(V8, rainDetected);

    // ---- Gửi dữ liệu CHỮ ----
    String lightStatus;
    if (l < 1500) lightStatus = "🌑 Tối";
    else if (l < 3000) lightStatus = "🌤 Trung bình";
    else lightStatus = "☀️ Nắng gắt";

    String soilStatus;
    if (s < 1500) soilStatus = "💧 Đất ẩm";
    else if (s < 3000) soilStatus = "😐 Đất hơi khô";
    else soilStatus = "🌵 Đất khô";

    String rainStatus = rainDetected ? "🌧 Có mưa" : "☀️ Không mưa";

    // Hiển thị chữ
    Blynk.virtualWrite(V10, lightStatus);
    Blynk.virtualWrite(V11, soilStatus);
    Blynk.virtualWrite(V12, rainStatus);

    // ---- Cảnh báo ----
    if (s > SOIL_DRY_TH && !notifiedDry) {
      Blynk.logEvent("soil_dry", "🌵 Cảnh báo: Đất khô");
      notifiedDry = true;
    }
    if (s <= SOIL_DRY_TH) notifiedDry = false;

    if (rainDetected && !notifiedRain) {
      Blynk.logEvent("rain_detected", "🌧 Cảnh báo: Có mưa");
      notifiedRain = true;
    }
    if (!rainDetected) notifiedRain = false;

    vTaskDelay(2000 / portTICK_PERIOD_MS);
  }
}

void setup() {
  Serial.begin(115200);
  dht.begin();
  pinMode(PUMP_PIN, OUTPUT);
  digitalWrite(PUMP_PIN, LOW);

  Blynk.begin(BLYNK_AUTH_TOKEN, ssid, pass);

  xSensorSemaphore = xSemaphoreCreateMutex();
  xCtrlSemaphore   = xSemaphoreCreateMutex();

  xTaskCreate(TaskSensor,  "TaskSensor",  4096, NULL, 1, &TaskSensorHandle);
  xTaskCreate(TaskControl, "TaskControl", 4096, NULL, 1, &TaskControlHandle);
  xTaskCreate(TaskBlynk,   "TaskBlynk",   4096, NULL, 1, &TaskBlynkHandle);
}

void loop() {
  Blynk.run();
}
