/*
  ============================================================
  step7_mic_vad.ino  —  TFT 状态机 + I2S 麦克风 VAD
  项目：小智 · ESP32 AI 语音机器人
  主板：ESP32-S3-N16R8
  ============================================================

  【本步验证什么】
    在 Step5 状态机基础上接入 I2S 数字麦克风（INMP441 一类）。
    LISTEN 状态现在真实采样麦克风，并用音量阈值做 VAD：
      - 检测到说话后，静音约 700ms 自动进入 THINK
      - 8 秒没有检测到说话，自动回到 IDLE
      - 单次最长听 15 秒，超时也进入 THINK
    THINK 和 SPEAK 仍然是模拟计时（还没有接云端 AI/TTS）。

  【TFT 接线】
    GND -> GND, VCC -> 3V3
    SCK -> GPIO12, SDA/MOSI -> GPIO11
    RES -> GPIO9, DC -> GPIO8
    BLK -> 3V3
    CS -> 无（7 针无 CS 屏，CS=-1）
    注意：这块屏必须用 SPI_MODE3，否则背光亮但黑屏。

  【I2S 麦克风接线】
    VDD -> 3V3, GND -> GND, L/R -> GND
    SCK -> GPIO14, WS -> GPIO15, SD -> GPIO16
    使用 I2S_NUM_1，不会占用功放的 GPIO4/5/6。

  【按键】
    使用板载 BOOT 键（GPIO0，低有效），不需要额外接线：
      IDLE 时短按 BOOT        -> LISTEN
      LISTEN/THINK/SPEAK 时短按 -> 立即回 IDLE（打断/取消）
      IDLE 时长按 BOOT 1.2s  -> ERROR（演示网络异常表情）
      ERROR 时短按            -> IDLE
    自动流程：
      BOOT(1.5s) -> IDLE
      LISTEN 由麦克风 VAD 结束 -> THINK(1.5s) -> SPEAK(2.6s) -> IDLE
      ERROR 约 3s 后自动回 IDLE

  【VAD 阈值调整】
    默认 SPEECH_THRESHOLD = 250。
      说话无法触发 -> 改小（如 150）
      环境噪音误触发 -> 改大（如 400）
    进入 LISTEN 后，屏幕顶部会显示实时音量条和 RAW 数值，方便判断。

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
#include <driver/i2s_std.h>

#define TFT_WIDTH   240
#define TFT_HEIGHT  240
#define TFT_DC      8
#define TFT_RST     9
#define TFT_ROTATION 2

#define BOOT_BTN    0      // 板载 BOOT 按键，按下为 LOW

// I2S 麦克风
#define MIC_SCK       14
#define MIC_WS        15
#define MIC_SD        16
#define MIC_SAMPLE_RATE 16000

// VAD 参数
#define SPEECH_THRESHOLD  250
#define SPEECH_END_MS     700
#define LISTEN_TIMEOUT_MS 8000
#define LISTEN_MAX_MS     15000
#define MIC_READ_TIMEOUT_MS 1000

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

static i2s_chan_handle_t rx_handle = nullptr;
static int32_t micBuffer[400 * 2];   // 16k 下 25ms，共 400 帧立体声 32-bit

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

static bool voiceDetected = false;
static uint32_t lastVoiceAt = 0;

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

static void drawListenBar(int p2p) {
  int adjusted = p2p - 30;
  if (adjusted < 0) adjusted = 0;

  int width = (int)((int32_t)adjusted * 172 / 1500);
  if (width < 0) width = 0;
  if (width > 172) width = 172;

  tft.fillRect(34, 35, 172, 8, COL_BG);
  if (width > 0) {
    uint16_t color = COL_GREEN;
    if (p2p >= 900) {
      color = COL_RED;
    } else if (p2p >= 450) {
      color = COL_AMBER;
    }
    tft.fillRect(34, 35, width, 8, color);
  }
}

static void drawListenRaw(int p2p) {
  char text[24];
  snprintf(text, sizeof(text), "RAW %5d", p2p);
  tft.fillRect(60, 50, 120, 12, COL_BG);
  drawCenteredText(text, 50, 1, COL_WHITE);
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

  // LISTEN 时屏幕顶部的实时麦克风音量条
  tft.drawRoundRect(30, 32, 180, 14, 5, COL_CYAN);
  drawListenBar(0);
  drawListenRaw(0);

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
  if (next == ST_LISTEN) {
    voiceDetected = false;
    lastVoiceAt = 0;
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

static bool micInit() {
  i2s_chan_config_t chan_cfg =
      I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);

  if (i2s_new_channel(&chan_cfg, nullptr, &rx_handle) != ESP_OK) {
    return false;
  }

  i2s_std_config_t std_cfg = {};
  std_cfg.clk_cfg.sample_rate_hz = MIC_SAMPLE_RATE;
  std_cfg.clk_cfg.clk_src = I2S_CLK_SRC_DEFAULT;
  std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;

  // INMP441 发送 24-bit 数据放在 32-bit slot 中，这里按 32-bit 立体声接收。
  std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
      I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO);

  std_cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
  std_cfg.gpio_cfg.bclk = (gpio_num_t)MIC_SCK;
  std_cfg.gpio_cfg.ws   = (gpio_num_t)MIC_WS;
  std_cfg.gpio_cfg.din  = (gpio_num_t)MIC_SD;
  std_cfg.gpio_cfg.dout = I2S_GPIO_UNUSED;
  std_cfg.gpio_cfg.invert_flags.mclk_inv = false;
  std_cfg.gpio_cfg.invert_flags.bclk_inv = false;
  std_cfg.gpio_cfg.invert_flags.ws_inv   = false;

  if (i2s_channel_init_std_mode(rx_handle, &std_cfg) != ESP_OK) {
    return false;
  }
  if (i2s_channel_enable(rx_handle) != ESP_OK) {
    return false;
  }
  return true;
}

static int readMicP2P() {
  size_t bytesRead = 0;
  esp_err_t err = i2s_channel_read(rx_handle, micBuffer, sizeof(micBuffer),
                                   &bytesRead, MIC_READ_TIMEOUT_MS);
  if (err != ESP_OK || bytesRead < 2 * sizeof(int32_t)) {
    return 0;
  }

  size_t frames = bytesRead / (2 * sizeof(int32_t));
  int32_t minLeft = 32767, maxLeft = -32768;
  int32_t minRight = 32767, maxRight = -32768;

  for (size_t i = 0; i < frames; ++i) {
    // 32-bit 槽中的 24-bit 数据左对齐，右移 16 位取高 16 位
    int32_t left = micBuffer[i * 2] >> 16;
    int32_t right = micBuffer[i * 2 + 1] >> 16;

    if (left < minLeft) minLeft = left;
    if (left > maxLeft) maxLeft = left;
    if (right < minRight) minRight = right;
    if (right > maxRight) maxRight = right;
  }

  int p2pLeft = (int)(maxLeft - minLeft);
  int p2pRight = (int)(maxRight - minRight);
  return (p2pLeft > p2pRight) ? p2pLeft : p2pRight;
}

static void updateListenVad() {
  if (state != ST_LISTEN) return;

  int p2p = readMicP2P();
  drawListenBar(p2p);
  drawListenRaw(p2p);

  uint32_t now = millis();

  if (p2p >= SPEECH_THRESHOLD) {
    if (!voiceDetected) {
      voiceDetected = true;
      tft.fillRect(60, 204, 120, 20, COL_BG);
      drawFooter("HEARD", COL_GREEN);
    }
    lastVoiceAt = now;
  }

  if (voiceDetected) {
    if (now - lastVoiceAt >= SPEECH_END_MS ||
        now - stateEnteredAt >= LISTEN_MAX_MS) {
      enterState(ST_THINK);
    }
  } else if (now - stateEnteredAt >= LISTEN_TIMEOUT_MS) {
    enterState(ST_IDLE);
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(BOOT_BTN, INPUT_PULLUP);

  tft.init(TFT_WIDTH, TFT_HEIGHT, SPI_MODE3);
  tft.setRotation(TFT_ROTATION);

  if (!micInit()) {
    tft.fillScreen(COL_BG);
    drawCenteredText("MIC INIT FAILED", 110, 2, COL_RED);
    while (true) {
      delay(1000);
    }
  }

  enterState(ST_BOOT);
}

void loop() {
  pollButton();
  updateListenVad();
  updateStateTimers();
  updateIdleBlink();
  delay(5);
}
