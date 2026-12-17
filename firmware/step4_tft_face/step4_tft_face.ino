/*
  ============================================================
  step4_tft_face.ino  —  TFT 表情显示自检
  项目：小智 · ESP32 AI 语音机器人
  主板：ESP32-S3-N16R8
  ============================================================

  【本步验证什么】
    验证屏幕接线、驱动和显示效果。先不接麦克风和功放，
    也不联网，只让 TFT 显示一个会眨眼的表情。

  【接线】
    TFT GND       -> ESP32-S3 GND
    TFT VCC       -> ESP32-S3 3V3
    TFT SCK       -> GPIO12
    TFT SDA/MOSI  -> GPIO11
    TFT RES       -> GPIO9
    TFT DC        -> GPIO8
    TFT BLK       -> 3V3（背光常亮）
    TFT CS        -> 无（模块上没有 CS；程序里设为 -1）

  【说明】
    7 针、无 CS、SCK=12 / MOSI=11 是 ESP32-S3 默认 FSPI 引脚，
    这类屏幕常见为 1.3 寸 ST7789、240x240。
    如果屏幕尺寸/驱动不同，需要改下面的 TFT_WIDTH、TFT_HEIGHT
    和使用的显示库。

  【预期结果】
    上电先显示 “XIAOZHI / TFT READY”，约 1 秒后出现深蓝底色的
    卡通笑脸，底部显示 “IDLE”，每约 3 秒眨一次眼。
  ============================================================
*/

#include <Arduino.h>
#include <SPI.h>
#include <math.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>

#ifndef TFT_WIDTH
#define TFT_WIDTH 240
#endif
#ifndef TFT_HEIGHT
#define TFT_HEIGHT 240
#endif

// ================= 按你的接线填写 =================
#define TFT_DC   8
#define TFT_RST  9
#define TFT_SCK  12
#define TFT_MOSI 11
// 屏幕没有 CS 引脚，传 -1；库会自动跳过 CS 控制。
// ESP32-S3 默认 FSPI 引脚正好是 SCK=12、MOSI=11。
#define TFT_ROTATION 2   // 如果画面倒着/侧着，改成 0、1、3 再上传

// 颜色（RGB565）
static const uint16_t COL_BG     = 0x0864;  // 深蓝黑
static const uint16_t COL_WHITE  = 0xFFFF;
static const uint16_t COL_TITLE  = 0x07FF;  // 青色
static const uint16_t COL_PUPIL  = 0x0210;  // 深色
static const uint16_t COL_BLUSH  = 0xFA8F;  // 粉色
static const uint16_t COL_FOOTER = 0x07E0;  // 绿色

Adafruit_ST7789 tft(-1, TFT_DC, TFT_RST);

static bool eyesOpen = true;
static uint32_t lastBlinkAt = 0;

static void drawCenteredText(const char *text, int y, uint8_t size, uint16_t color) {
  tft.setTextSize(size);
  tft.setTextColor(color, COL_BG);
  tft.setTextWrap(false);

  int16_t x1, y1;
  uint16_t w, h;
  tft.getTextBounds(text, 0, 0, &x1, &y1, &w, &h);
  int x = (TFT_WIDTH - (int)w) / 2 - x1;
  tft.setCursor(x, y - y1);
  tft.print(text);
}

static void drawEye(int cx, int cy, bool open) {
  if (open) {
    tft.fillCircle(cx, cy, 26, COL_WHITE);
    tft.fillCircle(cx, cy + 4, 12, COL_PUPIL);
    tft.fillCircle(cx - 4, cy - 1, 4, COL_WHITE);  // 眼睛高光
  } else {
    tft.fillCircle(cx, cy, 28, COL_BG);
    tft.fillRect(cx - 26, cy - 2, 52, 4, COL_WHITE);
  }
}

static void drawEyes() {
  drawEye(78, 105, eyesOpen);
  drawEye(162, 105, eyesOpen);
}

static void drawSmile() {
  // 用一系列小圆组成一条向下弯的微笑弧线
  for (int deg = 25; deg <= 155; deg += 2) {
    float rad = deg * 0.0174532925f;
    int x = 120 + (int)(cos(rad) * 42.0f);
    int y = 150 + (int)(sin(rad) * 42.0f);
    tft.fillCircle(x, y, 4, COL_WHITE);
  }
}

static void drawIdleFace() {
  tft.fillScreen(COL_BG);

  drawCenteredText("XIAOZHI", 14, 2, COL_TITLE);

  // 腮红
  tft.fillCircle(46, 140, 10, COL_BLUSH);
  tft.fillCircle(194, 140, 10, COL_BLUSH);

  eyesOpen = true;
  drawEyes();
  drawSmile();

  drawCenteredText("IDLE", 208, 2, COL_FOOTER);
  lastBlinkAt = millis();
}

void setup() {
  Serial.begin(115200);
  delay(200);

  // 库会使用 ESP32-S3 默认 FSPI：SCK=12、MOSI=11，与接线一致。
  // 这块 7 针无 CS 的 ST7789 屏必须用 SPI 模式 3；
  // 之前用 SPI_MODE0 时背光亮但画面全黑。
  tft.init(TFT_WIDTH, TFT_HEIGHT, SPI_MODE3);
  tft.setRotation(TFT_ROTATION);
  tft.fillScreen(COL_BG);

  // 启动画面
  drawCenteredText("XIAOZHI", 88, 3, COL_TITLE);
  drawCenteredText("TFT READY", 136, 1, COL_WHITE);
  delay(900);

  drawIdleFace();
}

void loop() {
  uint32_t now = millis();

  if (eyesOpen && now - lastBlinkAt >= 3000) {
    eyesOpen = false;
    lastBlinkAt = now;
    drawEyes();
  } else if (!eyesOpen && now - lastBlinkAt >= 150) {
    eyesOpen = true;
    lastBlinkAt = now;
    drawEyes();
  }

  delay(10);
}
