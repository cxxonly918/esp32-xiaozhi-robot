/*
 * 02_oled_test.ino
 * ESP32-S3 + 0.96" SSD1306 OLED 待机表情测试
 *
 * 接线：
 *   OLED GND -> GND
 *   OLED VCC -> 3V3
 *   OLED SDA -> GPIO8
 *   OLED SCL -> GPIO9
 *
 * 依赖库：
 *   Adafruit SSD1306
 *   Adafruit GFX Library
 *   Adafruit BusIO
 *
 * 开发板：ESP32S3 Dev Module
 * USB CDC On Boot: Enabled
 * 串口：115200
 *
 * 说明：Adafruit 默认字库不支持中文，先用 XIAOZHI / STANDBY 占位。
 */

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

#define SCREEN_W 128
#define SCREEN_H 64
#define OLED_SDA 8
#define OLED_SCL 9

Adafruit_SSD1306 display(SCREEN_W, SCREEN_H, &Wire, -1);

void drawStandbyFace() {
  display.clearDisplay();

  // 脸
  display.drawRoundRect(39, 2, 50, 38, 12, SSD1306_WHITE);

  // 眼睛
  display.fillCircle(54, 18, 4, SSD1306_WHITE);
  display.fillCircle(74, 18, 4, SSD1306_WHITE);

  // 微笑
  display.drawLine(54, 26, 59, 31, SSD1306_WHITE);
  display.drawLine(59, 31, 69, 31, SSD1306_WHITE);
  display.drawLine(69, 31, 74, 26, SSD1306_WHITE);

  // 英文占位，后续加中文
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(44, 45);
  display.print("XIAOZHI");
  display.setCursor(43, 55);
  display.print("STANDBY");

  display.display();
}

void setup() {
  Serial.begin(115200);
  delay(600);
  Serial.println("OLED test start");

  Wire.begin(OLED_SDA, OLED_SCL);
  Wire.setClock(400000);

  bool ok = false;
  for (uint8_t addr : {0x3C, 0x3D}) {
    if (display.begin(SSD1306_SWITCHCAPVCC, addr)) {
      Serial.printf("OLED OK at 0x%02X\n", addr);
      ok = true;
      break;
    }
  }

  if (!ok) {
    Serial.println("OLED not found: check VCC=3V3 GND SDA=GPIO8 SCL=GPIO9");
    while (true) {
      delay(1000);
    }
  }

  drawStandbyFace();
}

void loop() {}
