/*
  ============================================================
  step1_amp_beep.ino  —  MAX98357A 功放自检
  项目：小智 · ESP32 AI 语音机器人
  日期：2026-12-15
  ============================================================

  【用途】
    验证 ESP32 -> MAX98357A -> 喇叭 的 I2S 音频输出链路是否正常。
    播完三声短音后进入空循环，不会自动重复。

  【接线】（主板已确认为 ESP32-S3-N16R8，引脚与框架文档的 ESP32-WROOM-32 不同）
    ESP32 GPIO4   ->  MAX98357A LRC (LRCLK / WS)
    ESP32 GPIO5   ->  MAX98357A BCLK
    ESP32 GPIO6   ->  MAX98357A DIN
    功放 VIN      ->  5V 供电（见下方“供电”说明）
    ESP32 GND     ->  MAX98357A GND
    ESP32 3.3V    ->  MAX98357A SD   （使能功放；不同模块丝印可能是 SHDN / SD_MODE）
    喇叭正负极    ->  MAX98357A + / -（4Ω 3W 喇叭）
    GAIN 脚：悬空 = 9 dB（先保持悬空）
    建议：在功放 VIN / GND 之间并一只 1000 µF 电解电容（长脚接 VIN，短脚/白条接 GND），靠近功放。

  【供电（这块 S3 板特别注意）】
    本板 5Vin 默认是输入脚，不是 5V 输出。需要 5V 给功放时，三种办法任选：
      a) 用焊锡/0Ω电阻短接板上的 IN-OUT 焊盘，5Vin 才输出 5V；
      b) 用独立 5V（充电头/充电宝）给功放 VIN，ESP32 与功放必须共地；
      c) 先做小音量自检：功放 VIN 临时接 3.3V（MAX98357A 支持 2.5~5.5V，声音会小很多）。

  【注意】
    1. 先确认 TFT 没有占用 GPIO4/5/6。若占用，改下面三个宏，或先断开屏的对应线。
    2. 不要带电插拔喇叭线；先接线、再上电。
    3. 测试时先把音量放在较低水平（代码里的 volume=0.35f），确认正常后再调大。
    4. 最终使用 5V 播放更响；自检阶段用 3.3V 也能响，不要同时接 3.3V 和 5V。

  【兼容性】
    Arduino-ESP32 3.x（ESP-IDF 5.x）-> 使用新版 i2s_std 驱动
    Arduino-ESP32 2.0.x（ESP-IDF 4.4）-> 使用旧版 driver/i2s.h 驱动
    编译时有 I2S 警告属正常现象，只要没有 error 即可。

  【开发板设置】
    Arduino IDE -> 工具 -> 开发板: ESP32S3 Dev Module
    Flash Size: 16MB (128Mb)
    PSRAM: OPI PSRAM
    上传口和 USB CDC On Boot 保持你点亮 TFT 时能用的设置即可。
    GPIO35 / 36 / 37 被 N16R8 的 Octal PSRAM 占用，本项目不使用这三个脚。

  【验证】
    - 串口监视器 115200：看到 "I2S 初始化成功" 后，应听到三声短音。
    - 没有声音请按以下顺序排查：
        a) SD 脚是否接 3.3V（使能）；b) 喇叭是否接在 +/- 输出上；
        c) VIN 是否有电（5V 输出需要短接 IN-OUT）；d) GND 是否共地；e) 引脚是否被 TFT 占用；
        f) 串口是否打印 I2S 初始化失败（如果是，看是否引脚冲突）。
  ============================================================
*/

#include <Arduino.h>
#include <math.h>
#include <esp_idf_version.h>

// ---------- 引脚（为 ESP32-S3-N16R8 重新分配，避开 PSRAM / USB / TFT 常用脚） ----------
#define PIN_LRC   5    // 临时诊断：假设 LRC/BCLK 接反，软件对调
#define PIN_BCLK  4    // 临时诊断：假设 LRC/BCLK 接反，软件对调
#define PIN_DIN   7    // 临时诊断：DIN 从 GPIO6 改到 GPIO7
#define SAMPLE_RATE 16000

// ============================================================
//  音频后端：按 ESP-IDF 版本自动选择新旧 I2S 驱动
// ============================================================
#if ESP_IDF_VERSION_MAJOR >= 5
#include <driver/i2s_std.h>

static i2s_chan_handle_t tx_handle = nullptr;

static bool audioInit() {
  i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  chan_cfg.auto_clear = true;  // 无数据时自动输出静音，避免重复播放旧数据
  if (i2s_new_channel(&chan_cfg, &tx_handle, nullptr) != ESP_OK) return false;

  i2s_std_config_t std_cfg = {};
  std_cfg.clk_cfg.sample_rate_hz = SAMPLE_RATE;
  std_cfg.clk_cfg.clk_src = I2S_CLK_SRC_DEFAULT;
  std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
  // 用立体声发送，左右声道写一样的数据；无论模块选择左、右还是混合声道都能响
  std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
      I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  std_cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
  std_cfg.gpio_cfg.bclk = (gpio_num_t)PIN_BCLK;
  std_cfg.gpio_cfg.ws   = (gpio_num_t)PIN_LRC;
  std_cfg.gpio_cfg.dout = (gpio_num_t)PIN_DIN;
  std_cfg.gpio_cfg.din  = I2S_GPIO_UNUSED;
  std_cfg.gpio_cfg.invert_flags.mclk_inv = false;
  std_cfg.gpio_cfg.invert_flags.bclk_inv = false;
  std_cfg.gpio_cfg.invert_flags.ws_inv   = false;

  if (i2s_channel_init_std_mode(tx_handle, &std_cfg) != ESP_OK) return false;
  if (i2s_channel_enable(tx_handle) != ESP_OK) return false;
  return true;
}

// frames: 每个采样点占左右 2 个 int16；frameCount 为采样点数
static size_t audioWrite(const int16_t *frames, size_t frameCount) {
  size_t bytes = frameCount * 2 * sizeof(int16_t);
  size_t written = 0;
  if (i2s_channel_write(tx_handle, frames, bytes, &written, portMAX_DELAY) != ESP_OK) {
    return 0;
  }
  return written / (2 * sizeof(int16_t));
}

#else  // ESP-IDF 4.x -> Arduino-ESP32 2.0.x
#include <driver/i2s.h>

static bool audioInit() {
  i2s_config_t cfg = {};
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  cfg.sample_rate = SAMPLE_RATE;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  // 兼容 ESP-IDF 4.4 的旧式枚举名
  cfg.communication_format =
      (i2s_comm_format_t)(I2S_COMM_FORMAT_I2S | I2S_COMM_FORMAT_I2S_MSB);
  cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  cfg.dma_buf_count = 8;
  cfg.dma_buf_len = 256;
  cfg.use_apll = false;
  cfg.tx_desc_auto_clear = true;
  cfg.fixed_mclk = 0;

  if (i2s_driver_install(I2S_NUM_0, &cfg, 0, nullptr) != ESP_OK) return false;

  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = PIN_BCLK;
  pins.ws_io_num = PIN_LRC;
  pins.data_out_num = PIN_DIN;
  pins.data_in_num = I2S_PIN_NO_CHANGE;

  if (i2s_set_pin(I2S_NUM_0, &pins) != ESP_OK) return false;
  i2s_zero_dma_buffer(I2S_NUM_0);
  return true;
}

static size_t audioWrite(const int16_t *frames, size_t frameCount) {
  size_t bytes = frameCount * 2 * sizeof(int16_t);
  size_t written = 0;
  if (i2s_write(I2S_NUM_0, frames, bytes, &written, portMAX_DELAY) != ESP_OK) {
    return 0;
  }
  return written / (2 * sizeof(int16_t));
}
#endif

// ============================================================
//  测试音生成
// ============================================================
static void playTone(float freqHz, uint32_t ms, float volume) {
  const size_t FRAMES = 256;
  int16_t buf[FRAMES * 2];
  const float twoPi = 6.28318530718f;
  const float phaseStep = twoPi * freqHz / SAMPLE_RATE;
  static float phase = 0.0f;

  uint32_t total = (uint32_t)((uint64_t)SAMPLE_RATE * ms / 1000);
  uint32_t done = 0;
  while (done < total) {
    size_t n = FRAMES;
    if (total - done < n) n = (size_t)(total - done);

    for (size_t i = 0; i < n; ++i) {
      int16_t s = (int16_t)(sinf(phase) * 32767.0f * volume);
      buf[i * 2] = s;
      buf[i * 2 + 1] = s;  // 左右声道写相同数据
      phase += phaseStep;
      if (phase >= twoPi) phase -= twoPi;
    }
    audioWrite(buf, n);
    done += (uint32_t)n;
  }
}

static void playSilence(uint32_t ms) {
  const size_t FRAMES = 256;
  static int16_t zeros[FRAMES * 2] = {0};
  uint32_t total = (uint32_t)((uint64_t)SAMPLE_RATE * ms / 1000);
  uint32_t done = 0;
  while (done < total) {
    size_t n = FRAMES;
    if (total - done < n) n = (size_t)(total - done);
    audioWrite(zeros, n);
    done += (uint32_t)n;
  }
}

void setup() {
  Serial.begin(115200);
  delay(800);

  Serial.println();
  Serial.println(F("=== Step 1: MAX98357A / I2S 自检 ==="));
  Serial.printf("芯片: %s, Flash: %u MB\n", ESP.getChipModel(),
                (unsigned)(ESP.getFlashChipSize() / (1024 * 1024)));
#if ESP_IDF_VERSION_MAJOR >= 5
  Serial.println(F("I2S 驱动：新版 i2s_std（Arduino-ESP32 3.x）"));
#else
  Serial.println(F("I2S 驱动：旧版 driver/i2s.h（Arduino-ESP32 2.x）"));
#endif
  Serial.printf("引脚：LRC=%d BCLK=%d DIN=%d，采样率=%d Hz\n", PIN_LRC, PIN_BCLK, PIN_DIN, SAMPLE_RATE);

  if (!audioInit()) {
    Serial.println(F("I2S 初始化失败！检查 GPIO4/5/6 是否被 TFT 或其他模块占用。"));
    while (true) delay(1000);
  }

  Serial.println(F("I2S 初始化成功，开始播放测试音..."));
  playTone(1000.0f, 200, 0.35f);  // 第 1 声
  playSilence(150);
  playTone(1500.0f, 200, 0.35f);  // 第 2 声
  playSilence(150);
  playTone(880.0f, 200, 0.35f);   // 第 3 声
  playSilence(400);

  Serial.println(F("测试结束：应听到三声短音（1 kHz / 1.5 kHz / 880 Hz）。"));
  Serial.println(F("若无声或异常，请按代码顶部注释排查。"));

  // 诊断：播完后再关闭 I2S TX，让 MAX98357A 失去 BCLK/LRCK 进入待机。
  // 如果此时持续杂音消失，说明杂音是 I2S 空闲时钟/功放开启状态造成的；
  // 如果杂音仍然存在，则问题在功放/电源/喇叭这一侧。
#if ESP_IDF_VERSION_MAJOR >= 5
  i2s_channel_disable(tx_handle);
  Serial.println(F("I2S TX disabled after the test tone."));
#endif
}

void loop() {
  delay(1000);
}
