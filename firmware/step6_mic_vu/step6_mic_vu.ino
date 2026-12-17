/*
  ============================================================
  step6_mic_vu.ino  —  I2S 数字麦克风拾音自检（TFT 音量条）
  项目：小智 · ESP32 AI 语音机器人
  主板：ESP32-S3-N16R8
  ============================================================

  【本步验证什么】
    从引脚 SD / WS / SCK / L/R 判断，你手上是 I2S 数字麦克风
    （典型型号 INMP441 或同类模块），不是文档里的 MAX9814 模拟麦克风。
    本程序通过 I2S_NUM_1 读取麦克风的 32-bit 立体声数据，取左右声道
    中较大的峰峰值，在 TFT 上画音量条。

  【麦克风接线】
    VDD   -> ESP32-S3 3V3
    GND   -> ESP32-S3 GND
    SCK   -> GPIO14
    WS    -> GPIO15
    SD    -> GPIO16
    L/R   -> GND（选择左声道）

  注意：
    - 不要把麦克风接到 GPIO4/5/6（功放 I2S 输出用）。
    - 不要接 5V；INMP441 这类麦克风用 3.3V。
    - I2S 麦克风的 SCK/WS/SD 线尽量短。
    - 这一步不使用功放；功放可以先不接。

  【TFT 接线】
    与 Step 5 相同：
      GND -> GND, VCC -> 3V3, BLK -> 3V3
      SCK -> GPIO12, SDA/MOSI -> GPIO11
      RES -> GPIO9, DC -> GPIO8, CS 无
    这块屏必须用 SPI_MODE3，否则背光亮但黑屏。

  【预期结果】
    上电后屏幕显示 MIC TEST、I2S MIC、音量条、RAW 数值。
    安静时音量条很短/为空；对着麦克风说话或拍手时，音量条明显
    变长并可能变成黄色、红色，RAW 数值同步增大。

  【调试】
    如果音量条几乎不动，先把 map(adjusted, 0, 1500, ...) 中的
    1500 改小（比如 500），再上传观察；如果一直满格，就改大。
    这只是本步的诊断参数，后面做放音/录音时会换成真实音频参数。
  ============================================================
*/

#include <Arduino.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <driver/i2s_std.h>

// TFT
#define TFT_DC       8
#define TFT_RST      9
#define TFT_ROTATION 2

// I2S 数字麦克风（INMP441 一类）
#define MIC_SCK      14
#define MIC_WS       15
#define MIC_SD       16
#define SAMPLE_RATE  16000

// 音量条参数
#define SEG_COUNT    24
#define MAX_DELAY_MS 1000

static const uint16_t COL_BG    = 0x0841;
static const uint16_t COL_WHITE = 0xFFFF;
static const uint16_t COL_CYAN  = 0x07FF;
static const uint16_t COL_GREEN = 0x07E0;
static const uint16_t COL_AMBER = 0xFD20;
static const uint16_t COL_RED   = 0xF800;

Adafruit_ST7789 tft(-1, TFT_DC, TFT_RST);

static i2s_chan_handle_t rx_handle = nullptr;

// 16k / 25ms = 400 帧；每帧 2 个 32-bit 数据（左、右）
static int32_t micBuffer[400 * 2];

static void drawCenteredText(const char *text, int y, uint8_t size, uint16_t color) {
  tft.setTextSize(size);
  tft.setTextColor(color, COL_BG);
  tft.setTextWrap(false);

  int16_t x1, y1;
  uint16_t w, h;
  tft.getTextBounds(text, 0, 0, &x1, &y1, &w, &h);
  int x = (240 - (int)w) / 2 - x1;
  tft.setCursor(x, y - y1);
  tft.print(text);
}

static void drawVolumeBar(int segments) {
  // 音量条内部区域
  tft.fillRect(24, 84, 191, 26, COL_BG);

  for (int i = 0; i < segments; ++i) {
    uint16_t color = COL_GREEN;
    if (i >= 20) {
      color = COL_RED;
    } else if (i >= 14) {
      color = COL_AMBER;
    }
    tft.fillRect(24 + i * 8, 84, 5, 26, color);
  }
}

static void drawRawValue(int p2p) {
  char text[24];
  snprintf(text, sizeof(text), "RAW %5d", p2p);
  tft.fillRect(40, 140, 160, 18, COL_BG);
  drawCenteredText(text, 140, 2, COL_CYAN);
}

static bool micInit() {
  i2s_chan_config_t chan_cfg =
      I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);

  if (i2s_new_channel(&chan_cfg, nullptr, &rx_handle) != ESP_OK) {
    return false;
  }

  i2s_std_config_t std_cfg = {};
  std_cfg.clk_cfg.sample_rate_hz = SAMPLE_RATE;
  std_cfg.clk_cfg.clk_src = I2S_CLK_SRC_DEFAULT;
  std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;

  // INMP441 发送 24-bit 数据放在 32-bit slot 中，这里按 32-bit 立体声接收。
  std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
      I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO);

  std_cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
  std_cfg.gpio_cfg.bclk = (gpio_num_t)MIC_SCK;
  std_cfg.gpio_cfg.ws   = (gpio_num_t)MIC_WS;
  std_cfg.gpio_cfg.din  = (gpio_num_t)MIC_SD;   // 麦克风数据输入 ESP32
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

void setup() {
  Serial.begin(115200);

  tft.init(240, 240, SPI_MODE3);
  tft.setRotation(TFT_ROTATION);
  tft.fillScreen(COL_BG);

  drawCenteredText("MIC TEST", 14, 2, COL_CYAN);
  drawCenteredText("I2S MIC", 48, 1, COL_WHITE);

  tft.drawRoundRect(18, 78, 204, 38, 8, COL_WHITE);
  drawVolumeBar(0);
  drawRawValue(0);
  drawCenteredText("CLAP OR SPEAK", 196, 1, COL_WHITE);

  if (!micInit()) {
    drawCenteredText("I2S INIT FAILED", 140, 1, COL_RED);
    while (true) {
      delay(1000);
    }
  }

  Serial.println("I2S microphone initialized");
}

void loop() {
  size_t bytesRead = 0;
  esp_err_t err = i2s_channel_read(rx_handle, micBuffer, sizeof(micBuffer),
                                   &bytesRead, MAX_DELAY_MS);

  int p2p = 0;
  if (err == ESP_OK && bytesRead >= 2 * sizeof(int32_t)) {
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
    p2p = (p2pLeft > p2pRight) ? p2pLeft : p2pRight;
  }

  int adjusted = p2p - 30;   // 低噪声门槛
  if (adjusted < 0) adjusted = 0;

  int segments = map(adjusted, 0, 1500, 0, SEG_COUNT);
  segments = constrain(segments, 0, SEG_COUNT);

  drawVolumeBar(segments);
  drawRawValue(p2p);

  Serial.printf("mic p2p=%d\n", p2p);
}
