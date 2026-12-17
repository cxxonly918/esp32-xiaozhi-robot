/*
  ============================================================
  step3_ws_audio.ino  —  WiFi + WebSocket 接收电脑音频并播放
  项目：小智 · ESP32 AI 语音机器人
  主板：ESP32-S3-N16R8
  ============================================================

  【本步验证什么】
    ESP32 连上电脑上的 WebSocket 测试服务器，接收服务器发来的
    16 kHz / 16-bit 单声道 PCM，然后通过 MAX98357A 播放。
    这一步不接麦克风，也不接 TFT。

  【接线】
    和 Step 1 完全一样，只接回功放和喇叭：
      ESP32 GPIO4 -> MAX98357A LRC
      ESP32 GPIO5 -> MAX98357A BCLK
      ESP32 GPIO6 -> MAX98357A DIN
      功放 VIN    -> 3.3V 或独立 5V（和 Step 1 相同即可）
      功放 GND    -> ESP32 GND（用独立 5V 时必须共地）
      功放 SD     -> 3.3V
      喇叭       -> 功放 + / -

  【准备】
    1. 在电脑上启动服务器：双击 server/start_server.bat
       窗口会显示类似 ws://10.140.8.107:8765/ws 的地址。
    2. 把下面的 WIFI_SSID / WIFI_PASS 改成 Step 2 里已经能联网的两行。
    3. SERVER_HOST 填电脑启动服务器时显示的 IP；电脑 IP 变了就改这里。
    4. 开发板设置：ESP32S3 Dev Module / Flash 16MB / PSRAM OPI PSRAM。
    5. 上传后打开串口监视器 115200；按 RST 可重新连接、重新播放。

  【预期结果】
    串口：
      WiFi 已连接
      WebSocket 已连接
      收到 tts/start
      收到 tts/stop
      开始播放...
      播放完成
      已发送 tts/done 回执
    喇叭：
      播放“你好，我是小智，网络连接成功。”

  【协议】
    服务器 -> ESP32：JSON（tts/start）、二进制 PCM、JSON（tts/stop）
    ESP32 -> 服务器：JSON hello、JSON tts/done

  【注意】
    本步骤需要两个库（已安装）：
      WebSockets（Links2004）2.7.2
      ArduinoJson 7.4.3
    音频会先整段收进 PSRAM，再播放；实时流式播放和打断会在后续步骤完善。
  ============================================================
*/

#include <Arduino.h>
#include <WiFi.h>
#include <WebSocketsClient.h>
#include <ArduinoJson.h>
#include <esp_idf_version.h>
#include <esp32-hal-psram.h>
#include <string.h>

// ================= 1) WiFi：和 Step 2 填一样的 =================
const char* WIFI_SSID = "这里填你的2.4G WiFi名称";
const char* WIFI_PASS = "这里填WiFi密码";

// ================= 2) 电脑 WebSocket 服务器 =================
const char* SERVER_HOST = "10.140.8.107";  // 电脑的 WLAN IPv4
const uint16_t SERVER_PORT = 8765;
const char* SERVER_PATH = "/ws";

// ================= 3) 功放 I2S（和 Step 1 相同） =================
#define PIN_LRC   4
#define PIN_BCLK  5
#define PIN_DIN   6

static const uint32_t SAMPLE_RATE = 16000;
static const size_t MAX_AUDIO_BYTES = 160000;  // 16000 * 2 * 5 秒
static const float PLAY_VOLUME = 1.00f;        // 测试音已做峰值归一化与软限制

// ============================================================
//  I2S 音频输出：自动兼容 Arduino-ESP32 2.x / 3.x / 4.x
// ============================================================
#if ESP_IDF_VERSION_MAJOR >= 5
#include <driver/i2s_std.h>

static i2s_chan_handle_t tx_handle = nullptr;

static bool audioInit() {
  i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  chan_cfg.auto_clear = true;
  if (i2s_new_channel(&chan_cfg, &tx_handle, nullptr) != ESP_OK) return false;

  i2s_std_config_t std_cfg = {};
  std_cfg.clk_cfg.sample_rate_hz = SAMPLE_RATE;
  std_cfg.clk_cfg.clk_src = I2S_CLK_SRC_DEFAULT;
  std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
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
//  WebSocket 接收与播放
// ============================================================
static WebSocketsClient ws;

static uint8_t *pcmBuffer = nullptr;
static size_t pcmBytes = 0;
static size_t declaredBytes = 0;
static bool receiving = false;
static bool playPending = false;
static bool overflow = false;

static void playBufferedAudio() {
  const size_t totalSamples = pcmBytes / sizeof(int16_t);
  if (totalSamples == 0) return;

  const int16_t *mono = reinterpret_cast<const int16_t *>(pcmBuffer);
  static const size_t FRAMES = 256;
  int16_t stereo[FRAMES * 2];

  size_t done = 0;
  while (done < totalSamples) {
    size_t n = totalSamples - done;
    if (n > FRAMES) n = FRAMES;

    for (size_t i = 0; i < n; ++i) {
      int32_t sample = (int32_t)((float)mono[done + i] * PLAY_VOLUME);
      if (sample > 32767) sample = 32767;
      if (sample < -32768) sample = -32768;
      const int16_t s = (int16_t)sample;
      stereo[i * 2] = s;
      stereo[i * 2 + 1] = s;
    }

    audioWrite(stereo, n);
    done += n;
  }

  Serial.println(F("[Audio] 播放结束"));
}

static void sendHello() {
  char hello[192];
  const uint64_t chipId = ESP.getEfuseMac();
  snprintf(hello, sizeof(hello),
           "{\"type\":\"hello\",\"device_id\":\"esp32s3-%012llX\","
           "\"firmware\":\"step3_ws_audio\",\"sample_rate\":%u,\"channels\":1}",
           (unsigned long long)chipId, (unsigned)SAMPLE_RATE);
  ws.sendTXT(hello);
  Serial.print(F("[WS] 已发送 hello："));
  Serial.println(hello);
}

static void handleTextMessage(const uint8_t *payload, size_t length) {
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, (const char *)payload, length);
  if (err) {
    Serial.printf("[WS] JSON 解析失败：%s\n", err.c_str());
    return;
  }

  const char *type = doc["type"] | "";
  if (strcmp(type, "tts") == 0) {
    const char *action = doc["action"] | "";

    if (strcmp(action, "start") == 0) {
      pcmBytes = 0;
      declaredBytes = doc["bytes"] | 0;
      overflow = false;
      playPending = false;
      receiving = true;
      Serial.printf("[WS] 收到 tts/start：%u 字节，%u Hz\n",
                    (unsigned)declaredBytes, (unsigned)(doc["sample_rate"] | 0));
      if (declaredBytes > MAX_AUDIO_BYTES) {
        overflow = true;
        receiving = false;
        Serial.println(F("[Audio] 音频超过 PSRAM 缓冲上限，拒绝接收"));
      }
    } else if (strcmp(action, "stop") == 0) {
      receiving = false;
      Serial.printf("[WS] 收到 tts/stop：已收 %u 字节\n", (unsigned)pcmBytes);
      if (!overflow && pcmBytes > 0) {
        playPending = true;
      } else if (overflow) {
        Serial.println(F("[Audio] 音频超限，本次不播放"));
      }
    } else {
      Serial.printf("[WS] 未知 tts action：%s\n", action);
    }
  } else {
    Serial.print(F("[WS] 文本帧："));
    Serial.write(payload, length);
    Serial.println();
  }
}

static void handleBinaryMessage(const uint8_t *payload, size_t length) {
  if (!receiving) return;

  if (pcmBytes + length > MAX_AUDIO_BYTES) {
    overflow = true;
    receiving = false;
    Serial.println(F("[Audio] 接收溢出，已停止接收"));
    return;
  }

  memcpy(pcmBuffer + pcmBytes, payload, length);
  pcmBytes += length;
}

static void onWsEvent(WStype_t type, uint8_t *payload, size_t length) {
  switch (type) {
    case WStype_CONNECTED:
      Serial.println(F("[WS] 已连接电脑服务器"));
      sendHello();
      break;

    case WStype_DISCONNECTED:
      Serial.println(F("[WS] 连接断开，稍后自动重连..."));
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

static void connectWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  Serial.print(F("正在连接 WiFi"));
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print('.');
    if (millis() - start >= 20000) {
      Serial.println(F(" 超时，重试"));
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASS);
      start = millis();
    }
  }

  Serial.println();
  Serial.print(F("WiFi 已连接，IP: "));
  Serial.print(WiFi.localIP());
  Serial.printf("，RSSI: %d dBm\n", WiFi.RSSI());
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  Serial.println();
  Serial.println(F("=== Step 3: WiFi + WebSocket 接收电脑音频并播放 ==="));
  Serial.printf("芯片: %s\n", ESP.getChipModel());

  if (strcmp(WIFI_SSID, "这里填你的2.4G WiFi名称") == 0 ||
      strcmp(WIFI_PASS, "这里填WiFi密码") == 0) {
    Serial.println(F("请先填写 WiFi 名称和密码（与 Step 2 相同）。"));
    while (true) delay(1000);
  }

  if (!psramFound()) {
    Serial.println(F("PSRAM 未检测到，检查开发板是否选择 OPI PSRAM。"));
  }
  pcmBuffer = (uint8_t *)ps_malloc(MAX_AUDIO_BYTES);
  if (!pcmBuffer) {
    Serial.println(F("PSRAM 分配音频缓冲失败，检查 PSRAM 设置后重启。"));
    while (true) delay(1000);
  }
  Serial.printf("PSRAM 音频缓冲: %u 字节（最多 5 秒）\n",
                (unsigned)MAX_AUDIO_BYTES);

  if (!audioInit()) {
    Serial.println(F("I2S 初始化失败，检查 GPIO4/5/6 是否被其他模块占用。"));
    while (true) delay(1000);
  }
  Serial.println(F("I2S 功放初始化成功"));

  connectWifi();

  ws.onEvent(onWsEvent);
  ws.setReconnectInterval(3000);
  ws.enableHeartbeat(10000, 3000, 2);
  ws.begin(SERVER_HOST, SERVER_PORT, SERVER_PATH);

  Serial.printf("正在连接电脑服务器：ws://%s:%u%s\n",
                SERVER_HOST, (unsigned)SERVER_PORT, SERVER_PATH);
}

void loop() {
  ws.loop();

  if (playPending) {
    playPending = false;

    if (declaredBytes != pcmBytes) {
      Serial.printf("[Audio] 字节数不一致：声明 %u，实际 %u\n",
                    (unsigned)declaredBytes, (unsigned)pcmBytes);
    }

    Serial.println(F("[Audio] 开始播放..."));
    playBufferedAudio();

    char receipt[96];
    snprintf(receipt, sizeof(receipt),
             "{\"type\":\"tts\",\"status\":\"done\",\"bytes\":%u}",
             (unsigned)pcmBytes);
    ws.sendTXT(receipt);
    Serial.println(F("[WS] 已发送 tts/done 回执"));
  }

  delay(2);
}
