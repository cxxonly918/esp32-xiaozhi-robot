/*
  ============================================================
  step8_online_voice.ino  —  完整 AI 语音链路（ESP32-S3 + 电脑服务端）
  项目：小智 · ESP32 AI 语音机器人
  主板：ESP32-S3-N16R8
  ============================================================

  【当前链路】
    BOOT -> IDLE -> LISTEN -> THINK -> SPEAK -> IDLE
    LISTEN：INMP441 麦克风采样，VAD 检测说话；低于阈值 2 秒自动断句。
    THINK ：把 16kHz / 16-bit / 单声道 PCM 通过 WebSocket 上传给电脑。
    电脑  ：server_ai.py → faster-whisper → DeepSeek → Windows OneCore TTS，
            由电脑扬声器播放回复。
    SPEAK ：PC_SPEAKER_ONLY=1 时不驱动 MAX98357A；ESP32 仅等待音频时长，
            并继续处理 BOOT 打断，最后发送 tts/done。

  【电脑端服务器】
    先双击运行：server\start_ai.bat（或 python -u server_ai.py）
    服务器：172.22.153.107:8765，路径 /ws。
    注意：电脑 Wi-Fi IP 变了就要改下面的 SERVER_HOST 并重新上传。
    电脑和 ESP32 必须连在同一个 2.4G Wi-Fi 网络。

  【功放接线 / 喇叭】
    MAX98357A：LRC -> GPIO4，BCLK -> GPIO5，DIN -> GPIO7
    VIN -> 外部 5V，GND -> ESP32 GND，SD -> 3.3V，GAIN 可悬空。
    喇叭接功放的 + / -，确认是 4Ω 3W 动圈喇叭。
    当前外接功放/喇叭硬件仍有噪声问题，因此固件默认 PC_SPEAKER_ONLY=1，
    声音由电脑扬声器播放，不再依赖 MAX98357A。

  【Wi-Fi】
    把同目录的 secrets.example.h 复制为 secrets.h 并填写自己的 Wi-Fi；
    secrets.h 包含密码，不要发给别人或上传到公开仓库。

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
      LISTEN/THINK/ERROR 时短按 -> 立即回 IDLE（取消）
      SPEAK 播放时短按 BOOT    -> 立即停止播放，回到 LISTEN（打断后继续说）
      IDLE 时长按 BOOT 1.2s  -> ERROR（演示网络异常表情）
      ERROR 时短按            -> 尝试回到 IDLE
    自动流程：
      BOOT(1.5s) -> IDLE
      LISTEN 由麦克风 VAD 结束 -> THINK 上传录音
      -> 收到电脑 TTS 音频 -> SPEAK 播放 -> IDLE
      手动 ERROR 约 3s 后自动回 IDLE
    8 秒没有检测到说话回 IDLE；单次听 15 秒；THINK 35 秒没有回复回 ERROR。
    运行中 WebSocket 断线 -> 立即中止当前动作并显示 ERROR；
    服务器恢复连接后自动回 IDLE，不需要按复位。

  【VAD 阈值调整】
    当前 VAD 参数：
      开始说话阈值 SPEECH_START_THRESHOLD = 1700
      已检测到声音后的结束阈值 SPEECH_END_THRESHOLD = 1700
      音量低于 1700 持续 2 秒后，结束录音并进入 THINK。
      说话无法触发 -> 把 START 改小；环境噪音误触发 -> 改大。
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
#include <string.h>
#include <WiFi.h>
#include <WebSocketsClient.h>
#include <ArduinoJson.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <driver/i2s_std.h>
#include <esp32-hal-psram.h>

#include "secrets.h"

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

// 功放 I2S 输出（MAX98357A）
#define AMP_LRC       4
#define AMP_BCLK      5
#define AMP_DIN       7    // 诊断时已把 DIN 线从 GPIO6 移到 GPIO7

// 1 = 电脑扬声器模式：不使用 MAX98357A，TTS 由电脑播放；
//     ESP32 只等待同样时长并保持 BOOT 打断、tts/done 流程。
// 0 = 原来的 MAX98357A 播放模式。
#define PC_SPEAKER_ONLY 1

// 电脑 WebSocket 服务器（当前电脑 WLAN IP）
static const char *SERVER_HOST = "172.22.153.107";
static const uint16_t SERVER_PORT = 8765;
static const char *SERVER_PATH = "/ws";

// 音频缓冲：录音最长 15 秒给电脑；回复缓存最大 10 秒
#define RECORD_MAX_BYTES (16000 * 2 * 15)
#define MAX_TTS_BYTES    320000
#define WS_CHUNK_BYTES   640
#define THINK_TIMEOUT_MS 35000

// VAD 参数
#define SPEECH_START_THRESHOLD 1700
#define SPEECH_END_THRESHOLD   1700
#define SPEECH_END_MS     2000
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
static i2s_chan_handle_t tx_handle = nullptr;
static int32_t micBuffer[400 * 2];   // 16k 下 25ms，共 400 帧立体声 32-bit

static uint8_t *recordBuffer = nullptr;   // PSRAM：本次拾音的 16-bit 单声道 PCM
static size_t recordBytes = 0;

static uint8_t *ttsBuffer = nullptr;      // PSRAM：电脑下发的 TTS PCM
static size_t ttsBytes = 0;
static size_t ttsDeclared = 0;
static bool ttsReceiving = false;
static bool ttsReady = false;
static bool ttsOverflow = false;

static WebSocketsClient ws;
static bool wsConnected = false;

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
    recordBytes = 0;
    ttsReady = false;
    ttsReceiving = false;
    ttsOverflow = false;
  }
  if (next == ST_LISTEN) {
    voiceDetected = false;
    lastVoiceAt = 0;
    recordBytes = 0;
    ttsBytes = 0;
    ttsDeclared = 0;
    ttsReceiving = false;
    ttsReady = false;
    ttsOverflow = false;
  }
  if (next == ST_THINK) {
    ttsBytes = 0;
    ttsDeclared = 0;
    ttsReceiving = false;
    ttsReady = false;
    ttsOverflow = false;
  }
  if (next == ST_ERROR) {
    recordBytes = 0;
    ttsBytes = 0;
    ttsDeclared = 0;
    ttsReceiving = false;
    ttsReady = false;
    ttsOverflow = false;
  }

  Serial.printf("[State] %s\n", stateName(next));
}

static void handleShortPress() {
  if (state == ST_IDLE) {
    if (wsConnected && WiFi.status() == WL_CONNECTED) {
      enterState(ST_LISTEN);
    } else {
      enterState(ST_ERROR);
    }
  } else if (state == ST_LISTEN || state == ST_THINK || state == ST_ERROR) {
    enterState(ST_IDLE);
  } else if (state == ST_SPEAK) {
    // 播报中再次按 BOOT：停止当前播放并立即开始下一轮监听。
    enterState(ST_LISTEN);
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
    case ST_ERROR:
      // 运行中断网时保持 ERROR，等 ws 自动重连成功后再回 IDLE；
      // 手动长按进入的 ERROR 在连接正常时仍会 3 秒后自动恢复。
      if (wsConnected && elapsed >= 3000) enterState(ST_IDLE);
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
  int p2p = (p2pLeft > p2pRight) ? p2pLeft : p2pRight;

  // 正在 LISTEN 时把这次拾音块保存成 16-bit 单声道 PCM。
  // 正常接线 L/R 接 GND 是左声道；这里自动选择能量较大的声道，
  // 防止 L/R 接法相反时上传一整段静音。
  if (state == ST_LISTEN && recordBuffer != nullptr) {
    int chosenChannel = (p2pRight > p2pLeft) ? 1 : 0;
    for (size_t i = 0; i < frames; ++i) {
      if (recordBytes + sizeof(int16_t) > RECORD_MAX_BYTES) {
        break;
      }
      int16_t sample = (int16_t)(micBuffer[i * 2 + chosenChannel] >> 16);
      memcpy(recordBuffer + recordBytes, &sample, sizeof(sample));
      recordBytes += sizeof(sample);
    }
  }

  return p2p;
}

// ============================================================
//  功放 I2S 输出（MAX98357A）
// ============================================================
static bool audioInit() {
  i2s_chan_config_t chan_cfg =
      I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  chan_cfg.auto_clear = true;
  if (i2s_new_channel(&chan_cfg, &tx_handle, nullptr) != ESP_OK) {
    return false;
  }

  i2s_std_config_t std_cfg = {};
  std_cfg.clk_cfg.sample_rate_hz = MIC_SAMPLE_RATE;
  std_cfg.clk_cfg.clk_src = I2S_CLK_SRC_DEFAULT;
  std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
  std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
      I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);

  std_cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
  std_cfg.gpio_cfg.bclk = (gpio_num_t)AMP_BCLK;
  std_cfg.gpio_cfg.ws   = (gpio_num_t)AMP_LRC;
  std_cfg.gpio_cfg.dout = (gpio_num_t)AMP_DIN;
  std_cfg.gpio_cfg.din  = I2S_GPIO_UNUSED;
  std_cfg.gpio_cfg.invert_flags.mclk_inv = false;
  std_cfg.gpio_cfg.invert_flags.bclk_inv = false;
  std_cfg.gpio_cfg.invert_flags.ws_inv   = false;

  if (i2s_channel_init_std_mode(tx_handle, &std_cfg) != ESP_OK) {
    return false;
  }
  if (i2s_channel_enable(tx_handle) != ESP_OK) {
    return false;
  }
  return true;
}

static size_t audioWrite(const int16_t *frames, size_t frameCount) {
  size_t bytes = frameCount * 2 * sizeof(int16_t);
  size_t written = 0;
  if (i2s_channel_write(tx_handle, frames, bytes, &written,
                        portMAX_DELAY) != ESP_OK) {
    return 0;
  }
  return written / (2 * sizeof(int16_t));
}

static void stopAudioOutputNow() {
  if (tx_handle) {
    i2s_channel_disable(tx_handle);
    i2s_channel_enable(tx_handle);
  }
}

// 返回 true 表示播放被用户按键或断网中止，false 表示正常播完。
static bool playTtsBuffer() {
#if PC_SPEAKER_ONLY
  // 电脑扬声器模式：电脑端由 server_ai.py 播放同一个回复 WAV。
  // ESP32 不再写 I2S，只按 PCM 时长维持 SPEAK 状态，BOOT 仍可打断。
  if (!ttsBuffer || ttsBytes < 2) return false;
  const uint32_t durationMs =
      (uint32_t)(((uint64_t)ttsBytes * 1000ULL) /
                 ((uint64_t)MIC_SAMPLE_RATE * 2ULL));
  Serial.printf("[Audio] 电脑扬声器模式：等待 %lu ms\n",
                (unsigned long)durationMs);
  uint32_t startedAt = millis();
  while (millis() - startedAt < durationMs) {
    ws.loop();
    pollButton();
    if (state != ST_SPEAK || !wsConnected) {
      Serial.println(F("[Audio] TTS 播放被中止（电脑端同步停止）"));
      return true;
    }
    delay(10);
  }
  Serial.println(F("[Audio] 电脑扬声器计时结束"));
  return false;
#else
  if (!ttsBuffer || ttsBytes < 2) return false;

  const int16_t *mono = reinterpret_cast<const int16_t *>(ttsBuffer);
  const size_t totalSamples = ttsBytes / sizeof(int16_t);
  static const size_t CHUNK_FRAMES = 256;
  int16_t stereo[CHUNK_FRAMES * 2];

  size_t done = 0;
  while (done < totalSamples) {
    size_t n = totalSamples - done;
    if (n > CHUNK_FRAMES) n = CHUNK_FRAMES;

    for (size_t i = 0; i < n; ++i) {
      const int16_t s = mono[done + i];
      stereo[i * 2] = s;
      stereo[i * 2 + 1] = s;
    }

    audioWrite(stereo, n);
    ws.loop();
    pollButton();

    if (state != ST_SPEAK || !wsConnected) {
      stopAudioOutputNow();
      Serial.println(F("[Audio] TTS 播放被中止"));
      return true;
    }

    done += n;
  }

  Serial.println(F("[Audio] TTS 播放结束"));
  return false;
#endif
}

// ============================================================
//  WiFi / WebSocket
// ============================================================
static void connectWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (millis() - start >= 20000) {
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASS);
      start = millis();
    }
    delay(250);
  }

  Serial.print(F("[WiFi] 已连接，IP: "));
  Serial.println(WiFi.localIP());
}

static void sendHello() {
  char hello[192];
  snprintf(hello, sizeof(hello),
           "{\"type\":\"hello\",\"device_id\":\"esp32s3-%012llX\","
           "\"firmware\":\"step8_online_voice\",\"sample_rate\":%u,"
           "\"channels\":1,\"bits\":16}",
           (unsigned long long)ESP.getEfuseMac(),
           (unsigned)MIC_SAMPLE_RATE);
  ws.sendTXT(hello);
  Serial.println(F("[WS] 已发送 hello"));
}

static void handleTextMessage(const uint8_t *payload, size_t length) {
  JsonDocument doc;
  DeserializationError err =
      deserializeJson(doc, (const char *)payload, length);
  if (err) {
    Serial.printf("[WS] JSON 解析失败：%s\n", err.c_str());
    return;
  }

  const char *type = doc["type"] | "";
  if (strcmp(type, "tts") == 0) {
    const char *action = doc["action"] | "";
    if (strcmp(action, "start") == 0) {
      ttsBytes = 0;
      ttsDeclared = doc["bytes"] | 0;
      ttsOverflow = false;
      ttsReceiving = false;
      ttsReady = false;

      if (state == ST_THINK) {
        if (ttsDeclared > 0 && ttsDeclared <= MAX_TTS_BYTES && ttsBuffer) {
          ttsReceiving = true;
        } else {
          ttsOverflow = true;
        }
      }
      Serial.printf("[WS] 收到 tts/start：%u 字节\n",
                    (unsigned)ttsDeclared);
    } else if (strcmp(action, "stop") == 0) {
      ttsReceiving = false;
      if (state == ST_THINK && !ttsOverflow && ttsBytes > 0) {
        ttsReady = true;
      }
      Serial.printf("[WS] 收到 tts/stop：已收 %u 字节\n",
                    (unsigned)ttsBytes);
    }
  } else if (strcmp(type, "error") == 0) {
    const char *message = doc["message"] | "server error";
    Serial.printf("[WS] 服务器错误：%s\n", message);
    if (state == ST_THINK) {
      enterState(ST_ERROR);
    }
  }
}

static void handleBinaryMessage(const uint8_t *payload, size_t length) {
  if (!ttsReceiving || ttsOverflow || !ttsBuffer) return;

  if (ttsBytes + length > MAX_TTS_BYTES) {
    ttsOverflow = true;
    ttsReceiving = false;
    Serial.println(F("[Audio] TTS 接收溢出"));
    return;
  }

  memcpy(ttsBuffer + ttsBytes, payload, length);
  ttsBytes += length;
}

static void onWsEvent(WStype_t type, uint8_t *payload, size_t length) {
  switch (type) {
    case WStype_CONNECTED:
      wsConnected = true;
      Serial.println(F("[WS] 已连接电脑服务器"));
      sendHello();
      break;

    case WStype_DISCONNECTED:
      wsConnected = false;
      Serial.println(F("[WS] 连接断开，后台自动重连..."));
      break;

    case WStype_TEXT:
      handleTextMessage(payload, length);
      break;

    case WStype_BIN:
      handleBinaryMessage(payload, length);
      break;

    case WStype_ERROR:
      Serial.println(F("[WS] WebSocket 错误"));
      break;

    default:
      break;
  }
}

static void sendRecordedAudio() {
  if (!wsConnected) {
    enterState(ST_ERROR);
    return;
  }
  char header[192];
  snprintf(header, sizeof(header),
           "{\"type\":\"listen\",\"action\":\"start\","
           "\"sample_rate\":%u,\"channels\":1,\"bits\":16,\"bytes\":%u}",
           (unsigned)MIC_SAMPLE_RATE, (unsigned)recordBytes);
  ws.sendTXT(header);

  size_t sent = 0;
  unsigned chunks = 0;
  while (sent < recordBytes) {
    size_t n = recordBytes - sent;
    if (n > WS_CHUNK_BYTES) n = WS_CHUNK_BYTES;
    ws.sendBIN(recordBuffer + sent, n);
    sent += n;
    if (++chunks % 32 == 0) {
      ws.loop();
      delay(1);
    }
  }

  ws.sendTXT("{\"type\":\"listen\",\"action\":\"stop\"}");
  Serial.printf("[WS] 已上传录音 %u 字节，等待电脑回复 TTS...\n",
                (unsigned)recordBytes);
}

static void showSetupMessage(const char *text) {
  tft.fillRect(20, 126, 200, 24, COL_BG);
  drawCenteredText(text, 130, 1, COL_WHITE);
}

static void updateListenVad() {
  if (state != ST_LISTEN) return;

  int p2p = readMicP2P();
  drawListenBar(p2p);
  drawListenRaw(p2p);

  uint32_t now = millis();

  // 按当前设置：音量达到 1700 开始检测；低于 1700 连续 2 秒后进入 THINK。
  int activeThreshold =
      voiceDetected ? SPEECH_END_THRESHOLD : SPEECH_START_THRESHOLD;
  if (p2p >= activeThreshold) {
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
      if (recordBytes == 0) {
        enterState(ST_IDLE);
        return;
      }
      enterState(ST_THINK);
      sendRecordedAudio();
    }
  } else if (now - stateEnteredAt >= LISTEN_TIMEOUT_MS) {
    recordBytes = 0;
    enterState(ST_IDLE);
  }
}

static void playReply() {
  enterState(ST_SPEAK);
  Serial.printf("[Audio] 开始播放 TTS：%u 字节\n", (unsigned)ttsBytes);
  bool aborted = playTtsBuffer();

  if (aborted) {
    if (wsConnected) {
      ws.sendTXT("{\"type\":\"tts\",\"status\":\"interrupted\"}");
      Serial.println(F("[WS] 已发送 tts/interrupted 回执"));
    }
    if (state == ST_SPEAK) {
      // 播放中连接断开
      enterState(ST_ERROR);
    }
    return;
  }

  char receipt[96];
  snprintf(receipt, sizeof(receipt),
           "{\"type\":\"tts\",\"status\":\"done\",\"bytes\":%u}",
           (unsigned)ttsBytes);
  if (wsConnected) {
    ws.sendTXT(receipt);
  }
  Serial.println(F("[WS] 已发送 tts/done 回执"));

  enterState(ST_IDLE);
}

void setup() {
  Serial.begin(115200);
  pinMode(BOOT_BTN, INPUT_PULLUP);

  tft.init(TFT_WIDTH, TFT_HEIGHT, SPI_MODE3);
  tft.setRotation(TFT_ROTATION);

  if (!psramFound()) {
    tft.fillScreen(COL_BG);
    drawCenteredText("PSRAM ERROR", 110, 2, COL_RED);
    while (true) {
      delay(1000);
    }
  }

  recordBuffer = (uint8_t *)ps_malloc(RECORD_MAX_BYTES);
  ttsBuffer = (uint8_t *)ps_malloc(MAX_TTS_BYTES);
  if (!recordBuffer || !ttsBuffer) {
    tft.fillScreen(COL_BG);
    drawCenteredText("PSRAM ALLOC FAILED", 110, 2, COL_RED);
    while (true) {
      delay(1000);
    }
  }

  if (!micInit()) {
    tft.fillScreen(COL_BG);
    drawCenteredText("MIC INIT FAILED", 110, 2, COL_RED);
    while (true) {
      delay(1000);
    }
  }

#if !PC_SPEAKER_ONLY
  if (!audioInit()) {
    tft.fillScreen(COL_BG);
    drawCenteredText("AMP INIT FAILED", 110, 2, COL_RED);
    while (true) {
      delay(1000);
    }
  }
#endif

  // 联网等待画面
  tft.fillScreen(COL_BG);
  drawCenteredText("XIAOZHI", 82, 3, COL_CYAN);
  showSetupMessage("CONNECTING WIFI...");
  connectWifi();

  ws.onEvent(onWsEvent);
  ws.setReconnectInterval(3000);
  ws.enableHeartbeat(10000, 3000, 2);
  ws.begin(SERVER_HOST, SERVER_PORT, SERVER_PATH);

  showSetupMessage("WAIT PC SERVER...");
  while (!wsConnected) {
    ws.loop();
    delay(10);
  }

  // 服务器连接成功，进入正常的启动/待机流程
  enterState(ST_BOOT);
}

void loop() {
  ws.loop();

  // 运行中掉线：立即中止当前动作并显示 ERROR。
  // 只有 WebSocket 自动重连成功并收到 CONNECTED 事件后才会离开 ERROR。
  if (!wsConnected && state != ST_ERROR) {
    Serial.println(F("[WS] 连接丢失，进入 ERROR"));
    enterState(ST_ERROR);
  }

  pollButton();
  updateListenVad();

  if (state == ST_THINK) {
    if (ttsReady) {
      ttsReady = false;
      playReply();
    } else if (millis() - stateEnteredAt >= THINK_TIMEOUT_MS) {
      Serial.println(F("[WS] 等待 TTS 超时"));
      enterState(ST_ERROR);
    }
  }

  updateStateTimers();
  updateIdleBlink();
  delay(2);
}
