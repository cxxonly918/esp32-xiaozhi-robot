/*
  ============================================================
  step10_sensor_node.ino — ESP8266 + DHT11 + 光敏电阻上报节点
  项目：小智 · ESP32 AI 语音机器人
  ============================================================

  【作用】
    ESP8266 NodeMCU（ESP-12E）每 5 秒读取一次 DHT11 和光敏电阻，
    通过 Wi-Fi 向电脑上的小智 AI 服务器 HTTP 上报：
      POST http://172.22.153.107:8766/sensor
    JSON 示例：
      {"device_id":"esp8266-dht11","temperature":24.5,
       "humidity":50.0,"light_raw":612}
    AI 服务器保存最新数据；当用户问“现在温度多少”“光线怎么样”时，
    服务器会把最新数据作为上下文交给 DeepSeek。

  【DHT11 接线】
    DHT11 VCC  -> NodeMCU 3V3
    DHT11 GND  -> NodeMCU G
    DHT11 DATA -> NodeMCU D2（GPIO4）
    如果 DHT11 是裸的 4 脚元件，请在 DATA 与 3V3 之间接 10kΩ 上拉。
    很多 3 脚 DHT11 模块已经带板上拉，不需要再加。

  【光敏电阻模块接线】
    VCC -> NodeMCU 3V3
    GND -> NodeMCU G
    AO / SIG / OUT -> NodeMCU A0
    ESP8266 只有 A0 是模拟输入，不能接 D0 等普通数字口。
    上报的 light_raw 是 0–1023 的 ADC 原始值。

  【网络】
    ESP8266 与电脑/ESP32-S3 连同一个 2.4G Wi-Fi。
    电脑 IP 变了要同时改本文件的 SENSOR_HOST 和主服务器的对应设置。
    Wi-Fi 名称和密码已在同目录 secrets.h 中。

  【开发板】
    Arduino IDE：开发板选 NodeMCU 1.0 (ESP-12E Module)，
    上传端口选 ESP8266 的 COM 口（插上 USB 后会出现新的 COM 口）。

  【预期】
    串口监视器 115200 出现 Wi-Fi 已连接、IP、每次上报的 HTTP 200。
    浏览器打开 http://172.22.153.107:8766/sensor 可看到最新温湿度、light_raw。
  ============================================================
*/

#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClient.h>
#include <DHT.h>
#include <math.h>

#include "secrets.h"

#define DHT_PIN 4          // NodeMCU D2 = GPIO4
#define DHT_TYPE DHT11
#define LIGHT_PIN A0       // 光敏电阻模拟输入

static const char *SENSOR_HOST = "172.22.153.107";
static const uint16_t SENSOR_PORT = 8766;
static const char *SENSOR_PATH = "/sensor";

static const uint32_t REPORT_INTERVAL_MS = 5000;
static const uint32_t WIFI_RETRY_MS = 10000;

DHT dht(DHT_PIN, DHT_TYPE);

static uint32_t lastReportAt = 0;
static uint32_t lastWifiAttemptAt = 0;


static int readLightRaw() {
  // 多次读取求平均，减小 Wi-Fi 和 ADC 的随机抖动。
  uint32_t sum = 0;
  for (uint8_t i = 0; i < 16; ++i) {
    sum += (uint32_t)analogRead(LIGHT_PIN);
  }
  return (int)(sum / 16);
}


static bool reportReading(float temperature, float humidity, int lightRaw) {
  if (WiFi.status() != WL_CONNECTED) return false;

  WiFiClient client;
  HTTPClient http;
  http.setTimeout(5000);

  char url[96];
  snprintf(url, sizeof(url), "http://%s:%u%s",
           SENSOR_HOST, (unsigned)SENSOR_PORT, SENSOR_PATH);

  if (!http.begin(client, url)) {
    Serial.println(F("[HTTP] begin failed"));
    return false;
  }
  http.addHeader("Content-Type", "application/json");
  http.addHeader("Connection", "close");

  char body[224];
  snprintf(body, sizeof(body),
           "{\"device_id\":\"esp8266-dht11\",\"temperature\":%.1f,"
           "\"humidity\":%.1f,\"light_raw\":%d}",
           temperature, humidity, lightRaw);

  int code = http.POST(String(body));
  if (code > 0) {
    Serial.printf("[HTTP] POST -> %d\n", code);
  } else {
    Serial.printf("[HTTP] POST failed: %s\n", http.errorToString(code).c_str());
  }
  http.end();
  return code == 200;
}


void setup() {
  Serial.begin(115200);
  delay(800);
  Serial.println();
  Serial.println(F("=== Step 10: ESP8266 + DHT11 + 光敏电阻上报 ==="));

  dht.begin();
  delay(1500);   // DHT11 上电后至少等 1 秒，避免第一次读数失败

  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.setAutoConnect(true);
  WiFi.setAutoReconnect(true);
  WiFi.setSleepMode(WIFI_NONE_SLEEP);
  WiFi.hostname("xiaozhi-dht11");
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  Serial.print(F("Connecting WiFi"));
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(250);
    Serial.print('.');
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print(F("[WiFi] connected, IP: "));
    Serial.println(WiFi.localIP());
  } else {
    Serial.println(F("[WiFi] not connected yet; will retry in loop"));
  }
  lastWifiAttemptAt = millis();
  lastReportAt = millis() - REPORT_INTERVAL_MS;   // 尽快上报第一次
}


void loop() {
  uint32_t now = millis();

  if (WiFi.status() != WL_CONNECTED) {
    if (now - lastWifiAttemptAt >= WIFI_RETRY_MS) {
      lastWifiAttemptAt = now;
      Serial.println(F("[WiFi] reconnecting..."));
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASS);
    }
    delay(100);
    return;
  }

  if (now - lastReportAt >= REPORT_INTERVAL_MS) {
    lastReportAt = now;

    float temperature = dht.readTemperature();   // Celsius
    float humidity = dht.readHumidity();

    if (isnan(temperature) || isnan(humidity)) {
      Serial.println(F("[DHT11] read failed; check D2/VCC/GND and pull-up"));
      return;
    }
    if (temperature < 5.0f || temperature > 60.0f ||
        humidity < 5.0f || humidity > 100.0f) {
      Serial.println(F("[DHT11] reading out of range"));
      return;
    }

    int lightRaw = readLightRaw();
    Serial.printf("[DHT11] %.1f C, %.1f %%RH, light_raw=%d\n",
                  temperature, humidity, lightRaw);
    reportReading(temperature, humidity, lightRaw);
  }

  delay(100);
}
