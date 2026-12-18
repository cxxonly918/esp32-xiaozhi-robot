# 小智 · ESP32-S3 AI 语音机器人

一个可运行的桌面 AI 语音机器人：ESP32-S3 负责麦克风、TFT 表情与按键，Windows 电脑负责本地语音识别、DeepSeek 对话、中文 TTS 与电脑扬声器播放；ESP8266 NodeMCU 作为 DHT11 温湿度和光敏电阻采集节点。

## 当前功能

- BOOT 键开始一轮语音对话：`IDLE → LISTEN → THINK → SPEAK → IDLE`
- INMP441 I2S 麦克风采集，VAD 自动断句：音量低于 1700 持续 2 秒进入 THINK；无语音 8 秒回 IDLE，单次最长 15 秒
- 电脑端 `faster-whisper small` 本地 ASR
- DeepSeek `deepseek-flash`（非思考模式）生成中文回复
- Windows OneCore 中文音色 TTS（默认 `Yaoyao`，可改 `Kangkang` / `Huihui`），失败时回退 SAPI Huihui Desktop
- 回复通过**电脑扬声器**播放；播放中再按 BOOT 可打断并回到 LISTEN
- TFT（ST7789 240×240）显示状态表情、监听音量条与 RAW 数值
- ESP8266 NodeMCU：DHT11 温湿度 + 光敏电阻，每 5 秒通过 HTTP 上报到电脑
- 服务器把最新温湿度、光线读数作为上下文交给 LLM，可随问随答
- **本地长期记忆**：名字和偏好保存在 `server/memory.json`，服务器重启后自动载入并加入 DeepSeek 上下文；说“记住，我叫……”或“记住，我喜欢……”会立即写盘
- 普通对话由 DeepSeek 生成；心率检测相关代码已移除

## 系统结构

```text
ESP32-S3：INMP441 麦克风 / TFT / BOOT
    │  16 kHz / 16-bit / mono PCM，WebSocket :8765/ws
    ▼
Windows 电脑：server/server_ai.py
    ├─ faster-whisper small（本机 ASR）
    ├─ DeepSeek API（对话）
    ├─ Windows OneCore TTS → 电脑默认扬声器
    └─ 把 TTS PCM 发回 ESP32 只用于保持 SPEAK 计时和 BOOT 打断

ESP8266 NodeMCU：DHT11 + 光敏电阻
    │  HTTP POST :8766/sensor
    └─ 服务器保存最新读数，并加入 LLM 上下文
```

## 引脚与硬件

### ESP32-S3 主控

| 模块 | 信号 | ESP32-S3 引脚 |
|---|---|---|
| ST7789 TFT | SCK | GPIO12 |
| ST7789 TFT | SDA/MOSI | GPIO11 |
| ST7789 TFT | RES | GPIO9 |
| ST7789 TFT | DC | GPIO8 |
| ST7789 TFT | BLK | 3V3（背光常亮） |
| ST7789 TFT | CS | 模块内部接地，代码 `TFT_CS=-1` |
| INMP441 麦克风 | SCK | GPIO14 |
| INMP441 麦克风 | WS | GPIO15 |
| INMP441 麦克风 | SD | GPIO16 |
| INMP441 麦克风 | L/R | GND，VDD 接 3V3 |
| BOOT 按钮 | 板载 | GPIO0，低有效 |
| MAX98357A（暂未使用） | LRC / BCLK / DIN | GPIO4 / GPIO5 / GPIO7 |
| MAX98357A（暂未使用） | VIN / GND / SD | 5V / GND / 3.3V，GAIN 悬空 |

注意：

- TFT 必须使用 **SPI_MODE3**，否则可能背光亮但黑屏。
- ESP32-S3 没有 GPIO22～25，请勿直接套用经典 ESP32 的 IO22 / IO25 / IO26 接法。
- 当前固件 `PC_SPEAKER_ONLY=1`，**不初始化 MAX98357A 播放**，声音由电脑输出。外接功放/喇叭的硬件问题尚未解决。

### ESP8266 NodeMCU 传感器节点

| 模块 | 信号 | NodeMCU 引脚 |
|---|---|---|
| DHT11 | DATA | D2 / GPIO4 |
| DHT11 | VCC / GND | 3V3 / G |
| 光敏电阻模块 | AO / SIG | A0 |
| 光敏电阻模块 | VCC / GND | 3V3 / G |

- ESP8266 只有 **A0** 是模拟输入；光敏信号不要接 D0（D0 是 GPIO16，只能数字输入）。
- DHT11 数据线若为裸 4 脚元件，需要 10kΩ 上拉；常见 3 脚模块通常自带上拉。
- 光敏读数 `light_raw` 是 0–1023 原始值，**数值越小越亮**。当前相对分档：≤20 明亮、21–45 一般、46–200 偏暗、>200 很暗；不是照度计。

## 目录

```text
firmware/
  step1_amp_beep/              I2S 功放三声短音测试
  step2_wifi/                  Wi-Fi 联网测试
  step3_ws_audio/              WebSocket 接收音频测试
  step4_tft_face/              TFT 表情测试
  step5_state_machine/         按键状态机演示
  step6_mic_vu/                INMP441 麦克风音量测试
  step7_mic_vad/               麦克风 VAD 测试
  step8_online_voice/          ★ 当前主固件（ESP32-S3），含 secrets.example.h
  step10_sensor_node/          ★ 当前传感器节点固件（ESP8266），含 secrets.example.h
server/
  server_ai.py                 ★ 主服务器：ASR + LLM + TTS + 电脑播放 + 传感器 HTTP
  memory_store.py              本地长期记忆：memory.json 读写与“记住……”指令解析
  memory.example.json          长期记忆结构模板（复制为 memory.json）
  tests/test_memory_store.py   长期记忆单元测试
  sapi_tts.ps1                 SAPI Huihui 回退 TTS 脚本
  requirements.txt             Python 依赖
  download_model.py            下载 faster-whisper small
  start_ai.bat                 启动服务器（Windows）
  .env.example                 DeepSeek API Key 环境变量模板
  audio/.gitkeep               本地音频输出目录
hardware/                      硬件说明与实物照片
docs/                          架构、接口、验证记录与运行日志示例
```

文档索引：[架构说明](docs/ARCHITECTURE.md) · [接口说明](docs/API.md) · [长期记忆](docs/MEMORY.md) · [验证记录](docs/TESTING.md) · [运行日志示例](docs/RUNTIME_LOG_SAMPLE.md)

## 快速开始

### 1. 电脑服务器（Windows 10/11）

```powershell
cd server
python -m pip install -r requirements.txt
copy .env.example .env
# 编辑 .env，把 DEEPSEEK_API_KEY 替换为你的 DeepSeek API Key
python download_model.py
python server_ai.py
```

也可以双击 `server\start_ai.bat` 启动。启动后：

- WebSocket：`ws://电脑局域网IP:8765/ws`
- 传感器上报/查询：`http://电脑局域网IP:8766/sensor`

`server_ai.py` 需要 Windows 中文 OneCore 语音。默认音色在 `server_ai.py` 的 `TTS_VOICE` 设置；本机可使用 `Yaoyao`、`Kangkang`、`Huihui`。无 OneCore 时回退到系统 SAPI 的 Huihui Desktop。

服务器第一次生成/下载的模型保存在 `server/models/faster-whisper-small/`，该目录和 `.env` 已被 `.gitignore` 排除。

长期记忆默认保存在 `server/memory.json`。首次运行会自动生成模板；也可以先 `copy memory.example.json memory.json` 再手动填写。该文件同样被 `.gitignore` 排除。

### 2. ESP32-S3 主固件

Arduino IDE 2.x，开发板选择 `ESP32S3 Dev Module`，核心 `esp32:esp32 4.0.0-cn`。FQBN：

```text
esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi
```

Arduino 库：Adafruit GFX、Adafruit ST7735 and ST7789、WebSockets（Markus Sattler）、ArduinoJson。

```powershell
cd firmware\step8_online_voice
copy secrets.example.h secrets.h    # 填入自己的 Wi-Fi 名称/密码
```

把 `step8_online_voice.ino` 中的 `SERVER_HOST` 改成电脑的局域网 IP（当前为 `172.22.153.107`），上传到 ESP32-S3。

### 3. ESP8266 传感器节点

Arduino IDE 开发板选择 `NodeMCU 1.0 (ESP-12E Module)`，核心 `esp8266:esp8266 3.1.2`（需在开发板管理器添加 esp8266 索引）。FQBN：

```text
esp8266:esp8266:nodemcuv2
```

Arduino 库：DHT sensor library（Adafruit）与 Adafruit Unified Sensor。

```powershell
cd firmware\step10_sensor_node
copy secrets.example.h secrets.h
```

把 `SENSOR_HOST` 改成电脑局域网 IP，然后通过 ESP8266 的串口上传。

## 服务器接口

### 传感器端点

- `POST http://<电脑IP>:8766/sensor`：ESP8266 每 5 秒上报一次，JSON 示例：

  ```json
  {"device_id":"esp8266-dht11","temperature":22.4,"humidity":50.0,"light_raw":32}
  ```

- `GET http://<电脑IP>:8766/sensor`：查看最新值。返回 `temperature`、`humidity`、`light_raw`、`age_seconds`、`stale`、`light_label`。
- 超过 30 秒没有新上报，服务器会把温湿度/光线视为过期；LLM 上下文会说明数据不可用，不会编造读数。
- 温湿度会过滤明显异常值（温度或湿度低于 5 等），光敏 `light_raw` 必须在 0–1023。

### 语音 WebSocket

ESP32-S3 连接 `ws://<电脑IP>:8765/ws`。设备先发 `hello`；一轮对话依次是 `listen/start` → 640 字节整数倍 PCM binary → `listen/stop` → 服务器 `asr` / `tts start` / PCM / `tts stop` → 设备回执 `tts/done` 或 `tts/interrupted`。

完整帧格式见 [docs/API.md](docs/API.md)。

## 长期记忆

说一句 **“记住，我叫小明”** 或 **“记住，我喜欢喝无糖可乐”**，服务器会直接写入本地 `server/memory.json` 并语音确认；重启服务器后仍会记住。

- 支持：名字（“记住，我叫……”“以后叫我……”）、偏好（“记住，我喜欢……”“记住，我的偏好是……”）。
- 每轮调用 DeepSeek 时，当前名字/偏好会作为 system 消息放在历史对话之后。
- 普通聊天和问句不会误存；重复偏好会自动去重。
- 数据只在本地，不会进入 Git 仓库；手工编辑后重启服务器即可生效。

详细的数据结构、指令和容错说明见 [docs/MEMORY.md](docs/MEMORY.md)。

## 日志

- 终端输出以 `[ASR]`、`[传感器]`、`[传感器上下文]`、`[小智]`、`TTS 已发送`、`ESP32 回执` 等标签组织，并带时间戳。
- ESP8266 每 5 秒上报但终端默认每 30 秒汇总一条，避免刷屏；`XIAOZHI_VERBOSE_LOGS=1` 可显示每次上报与 HTTP 请求。
- 完整日志示例与字段说明见 [docs/RUNTIME_LOG_SAMPLE.md](docs/RUNTIME_LOG_SAMPLE.md)。

## 已知限制

- 外接 MAX98357A + 喇叭曾只输出噪声，疑与功放模块/喇叭硬件有关；当前改用电脑扬声器，外接音频输出不作为可用功能。
- 心率传感器因信号太弱未纳入项目；A0 当前接光敏电阻。不要接 D0 当模拟输入。
- 光敏电阻只能作相对明暗判断，未校准成 lux。
- 最近的对话历史只在内存中，服务器重启后清空；但在 `server/memory.json` 中保存的名字和偏好会保留。聊天记录在本地 `chat_log.txt`，已加入 `.gitignore`。
- 电脑和 ESP32-S3 / ESP8266 必须处于同一个 2.4 GHz 局域网，代码中的 IP 为开发时所用 IP，换网络后需修改。

## 安全

仓库不含 Wi-Fi 密码和 DeepSeek API Key。`secrets.h`、`server/.env`、`server/models/`、`server/audio/`、`server/memory.json` 与聊天记录都被忽略；使用同目录的 `.example` 文件自行填写。
