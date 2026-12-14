/*
 * 02_tft_test.ino
 * ESP32-S3 + GMT130-V1.0 1.3" 240x240 IPS TFT (ST7789) 待机表情测试
 *
 * 接线：
 *   TFT GND -> GND
 *   TFT VCC -> 3V3
 *   TFT SCK -> GPIO12
 *   TFT SDA -> GPIO11
 *   TFT RES -> GPIO9
 *   TFT DC  -> GPIO8
 *   TFT BLK -> 3V3
 *   TFT CS  -> 模块内部固定接地，代码中用 -1
 *
 * 依赖库：
 *   Adafruit GFX Library
 *   Adafruit ST7735 and ST7789 Library
 *   Adafruit BusIO
 *
 * 开发板：ESP32S3 Dev Module
 * USB CDC On Boot: Enabled
 * 串口：115200
 *
 * 说明：Adafruit 默认字库不支持中文，先用 XIAOZHI / STANDBY 占位。
 */

#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>

#define TFT_CS   -1     // GMT130 没有 CS 引脚，模块内部接地
#define TFT_DC   8
#define TFT_RST  9
// TFT_SCK = GPIO12, TFT_SDA/MOSI = GPIO11 (ESP32-S3 default SPI)
// TFT_BLK -> 3.3V (always on)

Adafruit_ST7789 tft = Adafruit_ST7789(TFT_CS, TFT_DC, TFT_RST);

void drawStandbyFace() {
  const uint16_t teal   = tft.color565(46, 196, 182);
  const uint16_t orange = tft.color565(242, 140, 40);
  const uint16_t white  = ST77XX_WHITE;

  tft.fillScreen(ST77XX_BLACK);

  // 天线
  tft.drawLine(120, 18, 120, 30, orange);
  tft.fillCircle(120, 15, 5, orange);

  // 脸
  tft.drawRoundRect(45, 28, 150, 124, 36, teal);
  tft.drawRoundRect(47, 30, 146, 120, 34, teal);

  // 眼睛
  tft.fillCircle(98, 88, 12, teal);
  tft.fillCircle(142, 88, 12, teal);
  tft.fillCircle(102, 84, 4, white);
  tft.fillCircle(146, 84, 4, white);

  // 微笑（多画几层加粗）
  for (int i = 0; i < 3; i++) {
    tft.drawLine(92, 118 + i, 100, 128 + i, teal);
    tft.drawLine(100, 128 + i, 112, 134 + i, teal);
    tft.drawLine(112, 134 + i, 128, 134 + i, teal);
    tft.drawLine(128, 134 + i, 140, 128 + i, teal);
    tft.drawLine(140, 128 + i, 148, 118 + i, teal);
  }

  // 文字
  tft.setTextWrap(false);
  tft.setTextColor(white);
  tft.setTextSize(3);
  tft.setCursor(57, 170);
  tft.print("XIAOZHI");

  tft.setTextColor(teal);
  tft.setTextSize(2);
  tft.setCursor(78, 206);
  tft.print("STANDBY");
}

void setup() {
  Serial.begin(115200);
  delay(600);
  Serial.println("TFT test start");

  tft.init(240, 240);
  tft.setRotation(2);
  drawStandbyFace();

  Serial.println("TFT init done");
}

void loop() {}
