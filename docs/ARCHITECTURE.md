# 架构说明

## 总览

```mermaid
flowchart LR
    subgraph Sensor["ESP8266 NodeMCU 传感器节点"]
        DHT["DHT11 温湿度"]
        LDR["光敏电阻"]
        NODE["DHT11 + 光敏固件"]
        DHT --> NODE
        LDR --> NODE
    end

    subgraph Bot["ESP32-S3 语音终端"]
        MIC["INMP441 麦克风 (I2S1)"]
        BTN["BOOT 键 GPIO0"]
        TFT["ST7789 TFT 240x240"]
        VOICE["step8_online_voice"]
        MIC --> VOICE
        BTN --> VOICE
        VOICE --> TFT
    end

    subgraph PC["Windows 电脑"]
        HTTP["传感器 HTTP :8766"]
        WS["WebSocket :8765/ws"]
        SERVER["server_ai.py"]
        MODEL["faster-whisper small 本地 ASR"]
        LLM["DeepSeek deepseek-flash"]
        TTS["Windows OneCore TTS → 电脑扬声器"]
        WS --> SERVER
        SERVER --> MODEL
        MODEL --> SERVER
        SERVER --> LLM
        LLM --> SERVER
        SERVER --> TTS
        HTTP --> SERVER
    end

    NODE -- "POST /sensor 每 5 秒" --> HTTP
    VOICE -- "hello / listen PCM" --> WS
    SERVER -- "asr / tts PCM" --> WS
```

## ESP32-S3 语音终端

- 主控：ESP32-S3-N16R8（16MB Flash，8MB PSRAM，Arduino core 4.0.0-cn）。
- 拾音：INMP441，I2S_NUM_1，SCK=GPIO14，WS=GPIO15，SD=GPIO16；L/R 接 GND。
- 显示：1.3" ST7789 TFT，240×240，SPI_MODE3；SCK=GPIO12，MOSI=GPIO11，DC=GPIO8，RST=GPIO9，CS 不接（`TFT_CS=-1`），BLK 接 3V3。
- 按键：GPIO0 上的 BOOT 键，低有效；短按/长按由 `pollButton()` 处理。
- 音频输出：当前 `PC_SPEAKER_ONLY=1`，不初始化 MAX98357A 的 I2S TX。电脑端完成真正的 TTS 播放，ESP32 只按 TTS 字节数等待相同时长，以维持状态机与 BOOT 打断。

### 状态机

`BOOT → IDLE → LISTEN → THINK → SPEAK → IDLE`，另有 `ERROR`。

| 状态 | 进入条件 | 主要动作 | 退出 |
|---|---|---|---|
| IDLE | 启动、回复完成、取消 | 显示待机脸、眨眼 | 短按 BOOT 且 WebSocket 已连接 → LISTEN；长按 1.2s → ERROR |
| LISTEN | 短按 BOOT | INMP441 采样、VAD、TFT 音量条 | 音量≥1700 开始检测；低于 1700 连续 2s → THINK；8s 无语音 → IDLE；最长 15s |
| THINK | 断句且已有录音 | 发送 `listen/start`、PCM 分块、`listen/stop` | 收到完整 TTS → SPEAK；35s 无回复或断线 → ERROR |
| SPEAK | 收到 TTS 且 `ttsBytes>0` | 等待 `ttsBytes / 32000` 秒；`ws.loop()` 与按键检查；显示说话脸 | 计时结束 → 发送 `tts/done` → IDLE；按 BOOT → 发送 `tts/interrupted` → LISTEN |
| ERROR | 连接断开、手动长按 | 红叉脸 | 连接正常并经过约 3s 自动回 IDLE，或短按 |

VAD 采用单一阈值 1700 与 2 秒静音窗口，即“音量在 1700 以下持续 2 秒进入 THINK”。`SPEECH_START_THRESHOLD`、`SPEECH_END_THRESHOLD`、`SPEECH_END_MS` 位于 `firmware/step8_online_voice/step8_online_voice.ino` 顶部。

### 内存与缓冲

- 录音缓冲：PSRAM，最大 15s × 16000 × 2B = 480000B。
- TTS 缓冲：PSRAM，最大 320000B（10s）；服务器侧 `MAX_TTS_SECONDS=9.5`。
- 录音与 TTS 都用 16kHz、16-bit、单声道 PCM；设备发送/接收按 640B 分块。

## Windows 服务器

`server/server_ai.py` 是单进程 asyncio 服务，同时启动一个 `ThreadingHTTPServer` 监听 8766 端口。

一轮对话：

1. 接收 `hello` 与一段 `listen` 录音（存入 `audio/last_upload.wav`）。
2. `asyncio.to_thread(transcribe_audio)`：本地 faster-whisper small（CPU int8，8 线程）识别。
3. 先交给 `MemoryStore.apply_command()` 检查“记住，我叫…… / 记住，我喜欢……”等明确长期记忆指令；命中则直接写盘并回复，不调用 DeepSeek。
4. `asyncio.to_thread(call_deepseek)`：DeepSeek `deepseek-flash`，关闭 thinking，temperature 0.8，max_tokens 90。
5. `asyncio.to_thread(synthesize_tts_pcm)`：Windows OneCore 音色（默认 Yaoyao）合成，失败回退 SAPI Huihui Desktop；归一化并加头尾静音，写 `audio/last_reply.wav`。
6. `send_tts_pcm`：把 PCM 发给 ESP32 用于计时；随后 `start_pc_playback()` 用 `winsound` 在电脑默认音频设备播放同一 WAV。
7. 设备回 `tts/done` 或 `tts/interrupted`；后者会调用 `stop_pc_playback()`。

### 传感器上下文

- ESP8266 每 5 秒 `POST` 到 `:8766/sensor`，服务器把状态保存在 `_sensor_state`（线程锁保护）。
- `sensor_snapshot()` 为状态添加 `age_seconds`、`stale`、`updated_at`，以及光线的 `light_label`。原始 `light_raw` 越小越亮。
- 每次调用 LLM 前，`sensor_context_text()` 生成最新上下文，并作为**历史对话之后的 system 消息**传入，避免历史中旧的“没有数据/离线”说法干扰（`call_deepseek`）。
- 温湿度过期阈值 30 秒；过期时提示 LLM 明说数据不可用，不编造。
- 温湿度校验：5–60℃、5–100%RH；`light_raw` 校验 0–1023。异常上报被 HTTP 400 拒绝并记日志。

### 对话历史

`_histories` 以 `device_id` 为键，保留最近 20 条消息（约 10 轮）仅在内存中，服务器重启清空。`chat_log.txt` 仅本机保留，已被 `.gitignore` 排除。

### 长期记忆

- `server/memory_store.py` 把用户名字、用户偏好和助手资料保存在本机 `server/memory.json`；文件不存在时自动创建，解析失败时保留原文件并回退到默认值。
- 启动时 `main()` 创建 `MemoryStore` 并读取文件；每轮调用 DeepSeek 前，把 `prompt_context()` 作为 system 消息插入到历史对话之后（传感器上下文之前）。
- 识别到“记住……”指令时在 ASR 后直接写盘并回复，下一轮立即生效；外部手工编辑文件后需重启服务器。
- 该文件属于本地个人数据，已加入 `.gitignore`；详细字段和指令见 [MEMORY.md](MEMORY.md)。

## ESP8266 传感器节点

- 主控：NodeMCU ESP-12E，Arduino core esp8266 3.1.2。
- DHT11 数据接 D2/GPIO4；光敏模块 AO/SIG 接 A0（ESP8266 唯一 ADC 输入）。
- 每 5 秒读取并平均 16 次 `analogRead(A0)`，POST JSON：`device_id/temperature/humidity/light_raw`。
- 失效 DHT 读数（NaN 或明显越界）不上报；Wi-Fi 断开时每 10 秒重连。
- 光线相对分档：≤20 明亮、21–45 一般、46–200 偏暗、>200 很暗（由服务器根据 `light_raw` 计算）。

心率检测代码/接线方案已移除，当前 A0 只用于光敏电阻。

## 扩展点

- 修改 `server/server_ai.py` 的 `SYSTEM_PROMPT` 可调整小智人设和回答风格。
- 修改 `TTS_VOICE` 可在本机 OneCore 可用音色之间切换。
- 新的 ESP8266 传感器数据可加入 `/sensor` 的 JSON；在 `sensor_context_text()` 中把新字段接到 LLM 上下文即可。
