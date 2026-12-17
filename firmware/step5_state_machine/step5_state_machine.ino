/*
  ============================================================
  step5_state_machine.ino  —  TFT 表情 + 按键状态机（模拟版）
  项目：小智 · ESP32 AI 语音机器人
  主板：ESP32-S3-N16R8
  ============================================================

  【本步验证什么】
    屏幕上的 6 种状态画面和状态切换。
    本步还没有接麦克风、功放，也不连接 WiFi，所以 LISTEN 和 THINK
    用定时器模拟；后面接入真实语音和网络时，再替换触发条件。

  【TFT 接线】
    GND -> GND, VCC -> 3V3
    SCK -> GPIO12, SDA/MOSI -> GPIO11
    RES -> GPIO9, DC -> GPIO8
    BLK -> 3V3
    CS -> 无（7 针无 CS 屏，CS=-1）
    注意：这块屏必须用 SPI_MODE3，否则背光亮但黑屏。

  【按键】
    使用板载 BOOT 键（GPIO0，低有效），不需要额外接线：
      IDLE 时短按 BOOT        -> LISTEN
      LISTEN/THINK/SPEAK 时短按 -> 立即回 IDLE（演示打断）
      IDLE 时长按 BOOT 1.2s  -> ERROR（演示网络异常表情）
      ERROR 时短按            -> IDLE
    自动流程（模拟）：
      BOOT(1.5s) -> IDLE
      LISTEN(1.8s) -> THINK(1.5s) -> SPEAK(2.6s) -> IDLE
      ERROR 约 3s 后自动回 IDLE

  【状态画面】
    BOOT    启动画面 XIAOZHI / BOOTING...
    IDLE    待机笑脸，每约 3 秒眨眼
    LISTEN  睁大眼睛、两侧声波
    THINK   眼睛向上看、顶部三个思考点
    SPEAK   张嘴说话、两侧声波
    ERROR   红叉眼、皱眉
  ============================================================
*/

#include <Arduino.h>
#include <SPI.h>
#include <math.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>

#define TFT_WIDTH   240
#define TFT_HEIGHT  240
#define TFT_DC      8
#define TFT_RST     9
#define TFT_ROTATION 2

#define BOOT_BTN    0      // 板载 BOOT 按键，按下为 LOW

// 颜色（RGB565）
static const uint16_t COL_BG     = 0x0864;  // 深蓝黑
static const uint16_t COL_WHITE  = 0xFFFF;
static const uint16_t COL_CYAN   = 0x07FF;
static const uint16_t COL_GREEN  = 0x07E0;
static const uint16_t COL_AMBER  = 0xFD20;
static const uint16_t COL_PINK   = 0xF81F;
static const uint16_t COL_RED    = 0xF800;
static const uint16_t COL_PUPIL  = 0x0210;
static const uint16_t COL_BLUSH  = 0xFA8F;

Adafruit_ST7789 tft(-1, TFT_DC, TFT_RST);

enum AppState : uint8_t {
  ST_BOOT,
  ST_IDLE,
  ST_LISTEN,
  ST_THINK,
  ST_SPEAK,
  ST_ERROR
};

static AppState state = ST_BOOT;
static uint32_t stateEnteredAt = 0;

static bool eyesOpen = true;
static uint32_t lastBlinkAt = 0;

// ============================================================
//  基础绘图
// ============================================================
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

static void drawTitle(uint16_t color) {
  drawCenteredText("XIAOZHI", 12, 2, color);
}

static void drawFooter(const char *text, uint16_t color) {
  drawCenteredText(text, 208, 2, color);
}

static void drawBlush() {
  tft.fillCircle(46, 142, 10, COL_BLUSH);
  tft.fillCircle(194, 142, 10, COL_BLUSH);
}

static void drawEye(int cx, int cy, int radius, bool open, int lookX, int lookY) {
  if (open) {
    tft.fillCircle(cx, cy, radius, COL_WHITE);
    tft.fillCircle(cx + lookX, cy + lookY, radius / 2, COL_PUPIL);
    tft.fillCircle(cx + lookX - 4, cy + lookY - 4, 4, COL_WHITE);
  } else {
    tft.fillCircle(cx, cy, radius + 2, COL_BG);
    tft.fillRect(cx - radius, cy - 2, radius * 2, 4, COL_WHITE);
  }
}

static void drawEyesNormal(bool open) {
  drawEye(78, 105, 26, open, 0, 4);
  drawEye(162, 105, 26, open, 0, 4);
}

static void drawEyesLook(int lookX, int lookY) {
  drawEye(78, 105, 26, true, lookX, lookY);
  drawEye(162, 105, 26, true, lookX, lookY);
}

static void drawXEye(int cx, int cy) {
  for (int offset = -2; offset <= 2; offset += 2) {
    tft.drawLine(cx - 22 + offset, cy - 22, cx + 22 + offset, cy + 22, COL_RED);
    tft.drawLine(cx - 22 + offset, cy + 22, cx + 22 + offset, cy - 22, COL_RED);
  }
}

static void drawSmile(uint16_t color) {
  // 向下弯的微笑弧线
  for (int deg = 25; deg <= 155; deg += 2) {
    float rad = deg * 0.0174532925f;
    int x = 120 + (int)(cos(rad) * 42.0f);
    int y = 150 + (int)(sin(rad) * 42.0f);
    tft.fillCircle(x, y, 4, color);
  }
}

static void drawFrown(uint16_t color) {
  // 向上拱的难过嘴角（∩ 形）
  for (int deg = 200; deg <= 340; deg += 2) {
    float rad = deg * 0.0174532925f;
    int x = 120 + (int)(cos(rad) * 34.0f);
    int y = 178 + (int)(sin(rad) * 34.0f);
    tft.fillCircle(x, y, 4, color);
  }
}

static void drawListenMouth() {
  tft.fillCircle(120, 178, 11, COL_WHITE);
  tft.fillCircle(120, 178, 5, COL_BG);
}

static void drawFlatMouth() {
  tft.fillRoundRect(101, 177, 38, 5, 2, COL_WHITE);
}

static void drawOpenMouth() {
  tft.fillRoundRect(98, 164, 44, 28, 14, COL_WHITE);
  tft.fillRoundRect(108, 173, 24, 10, 5, COL_BG);
}

static void drawSideWaves(uint16_t color) {
  // 两侧的声波条
  static const int heights[3] = {18, 28, 38};
  static const int xsLeft[3] = {18, 30, 42};
  static const int xsRight[3] = {222, 210, 198};

  for (int i = 0; i < 3; ++i) {
    tft.fillRoundRect(xsLeft[i] - 3, 105 - heights[i] / 2, 6, heights[i], 3, color);
    tft.fillRoundRect(xsRight[i] - 3, 105 - heights[i] / 2, 6, heights[i], 3, color);
  }
}

static void drawThoughtDots() {
  tft.fillCircle(174, 62, 4, COL_AMBER);
  tft.fillCircle(188, 62, 4, COL_AMBER);
  tft.fillCircle(202, 62, 4, COL_AMBER);
}

// ============================================================
//  6 种状态的画面
// ============================================================
static void drawBootScreen() {
  tft.fillScreen(COL_BG);
  drawCenteredText("XIAOZHI", 82, 3, COL_CYAN);
  drawCenteredText("BOOTING...", 130, 1, COL_WHITE);
}

static void drawIdleScreen() {
  tft.fillScreen(COL_BG);
  drawTitle(COL_CYAN);
  drawBlush();

  eyesOpen = true;
  drawEyesNormal(true);
  drawSmile(COL_WHITE);

  drawFooter("IDLE", COL_GREEN);
}

static void drawListenScreen() {
  tft.fillScreen(COL_BG);
  drawTitle(COL_CYAN);
  drawBlush();

  drawEyesNormal(true);
  drawListenMouth();
  drawSideWaves(COL_CYAN);

  drawFooter("LISTEN", COL_CYAN);
}

static void drawThinkScreen() {
  tft.fillScreen(COL_BG);
  drawTitle(COL_AMBER);
  drawBlush();

  drawEyesLook(-4, -5);
  drawFlatMouth();
  drawThoughtDots();

  drawFooter("THINK", COL_AMBER);
}

static void drawSpeakScreen() {
  tft.fillScreen(COL_BG);
  drawTitle(COL_PINK);
  drawBlush();

  drawEyesNormal(true);
  drawOpenMouth();
  drawSideWaves(COL_PINK);

  drawFooter("SPEAK", COL_PINK);
}

static void drawErrorScreen() {
  tft.fillScreen(COL_BG);
  drawTitle(COL_RED);

  drawXEye(78, 105);
  drawXEye(162, 105);
  drawFrown(COL_RED);

  drawFooter("ERROR", COL_RED);
}

// ============================================================
//  状态机
// ============================================================
static const char *stateName(AppState s) {
  switch (s) {
    case ST_BOOT:   return "BOOT";
    case ST_IDLE:   return "IDLE";
    case ST_LISTEN: return "LISTEN";
    case ST_THINK:  return "THINK";
    case ST_SPEAK:  return "SPEAK";
    case ST_ERROR:  return "ERROR";
    default:        return "?";
  }
}

static void enterState(AppState next) {
  state = next;

  switch (next) {
    case ST_BOOT:   drawBootScreen();   break;
    case ST_IDLE:   drawIdleScreen();   break;
    case ST_LISTEN: drawListenScreen(); break;
    case ST_THINK:  drawThinkScreen();  break;
    case ST_SPEAK:  drawSpeakScreen();  break;
    case ST_ERROR:  drawErrorScreen();  break;
  }

  stateEnteredAt = millis();
  if (next == ST_IDLE) {
    eyesOpen = true;
    lastBlinkAt = stateEnteredAt;
  }

  Serial.printf("[State] %s\n", stateName(next));
}

static void handleShortPress() {
  if (state == ST_IDLE) {
    enterState(ST_LISTEN);
  } else if (state == ST_LISTEN || state == ST_THINK ||
             state == ST_SPEAK || state == ST_ERROR) {
    enterState(ST_IDLE);
  }
}

static void handleLongPress() {
  if (state == ST_IDLE) {
    enterState(ST_ERROR);
  }
}

static void pollButton() {
  static const uint32_t DEBOUNCE_MS = 25;
  static const uint32_t LONG_PRESS_MS = 1200;

  static bool rawDown = false;
  static bool stableDown = false;
  static bool longPressSent = false;
  static uint32_t rawChangedAt = 0;
  static uint32_t downSince = 0;

  uint32_t now = millis();
  bool reading = (digitalRead(BOOT_BTN) == LOW);

  if (reading != rawDown) {
    rawDown = reading;
    rawChangedAt = now;
  }

  if (rawDown != stableDown && now - rawChangedAt >= DEBOUNCE_MS) {
    stableDown = rawDown;
    if (stableDown) {
      downSince = now;
      longPressSent = false;
    } else {
      if (!longPressSent) handleShortPress();
      longPressSent = false;
    }
  }

  if (stableDown && !longPressSent && now - downSince >= LONG_PRESS_MS) {
    longPressSent = true;
    handleLongPress();
  }
}

static void updateStateTimers() {
  uint32_t elapsed = millis() - stateEnteredAt;

  switch (state) {
    case ST_BOOT:
      if (elapsed >= 1500) enterState(ST_IDLE);
      break;
    case ST_LISTEN:
      if (elapsed >= 1800) enterState(ST_THINK);
      break;
    case ST_THINK:
      if (elapsed >= 1500) enterState(ST_SPEAK);
      break;
    case ST_SPEAK:
      if (elapsed >= 2600) enterState(ST_IDLE);
      break;
    case ST_ERROR:
      if (elapsed >= 3000) enterState(ST_IDLE);
      break;
    default:
      break;
  }
}

static void updateIdleBlink() {
  if (state != ST_IDLE) return;

  uint32_t now = millis();
  if (eyesOpen && now - lastBlinkAt >= 3000) {
    eyesOpen = false;
    lastBlinkAt = now;
    drawEyesNormal(false);
  } else if (!eyesOpen && now - lastBlinkAt >= 150) {
    eyesOpen = true;
    lastBlinkAt = now;
    drawEyesNormal(true);
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(BOOT_BTN, INPUT_PULLUP);

  tft.init(TFT_WIDTH, TFT_HEIGHT, SPI_MODE3);
  tft.setRotation(TFT_ROTATION);

  enterState(ST_BOOT);
}

void loop() {
  pollButton();
  updateStateTimers();
  updateIdleBlink();
  delay(5);
}
