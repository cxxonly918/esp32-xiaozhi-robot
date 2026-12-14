/*
 * 01_bringup_test.ino
 * ESP32-S3 板级点亮测试：
 *   1. 打印芯片型号、版本、Flash 大小、MAC、SDK 版本
 *   2. 扫描 2.4 GHz Wi-Fi 并打印 RSSI
 *
 * 开发板：ESP32S3 Dev Module
 * 串口：115200
 * 注意：使用 ESP32-S3 的 USB 口时，Arduino IDE 需设置 USB CDC On Boot: Enabled
 */

#include <WiFi.h>

void setup() {
  Serial.begin(115200);
  delay(800);

  Serial.println();
  Serial.println("=== ESP32 bring-up test ===");
  Serial.printf("chip model : %s\n", ESP.getChipModel());
  Serial.printf("chip rev   : %d\n", ESP.getChipRevision());
  Serial.printf("flash size : %u MB\n", ESP.getFlashChipSize() / (1024 * 1024));
  Serial.printf("MAC        : %s\n", WiFi.macAddress().c_str());
  Serial.printf("SDK        : %s\n", ESP.getSdkVersion());

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  Serial.println("scanning 2.4 GHz Wi-Fi ...");

  int n = WiFi.scanNetworks();
  Serial.printf("found %d networks\n", n);
  for (int i = 0; i < n; i++) {
    Serial.printf("%2d  %-24s  RSSI=%d  ch=%d\n",
                  i + 1,
                  WiFi.SSID(i).c_str(),
                  WiFi.RSSI(i),
                  WiFi.channel(i));
  }
  WiFi.scanDelete();
}

void loop() {}
