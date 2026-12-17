# 接口说明

## 传感器 HTTP API（端口 8766）

### 上报：`POST /sensor`

ESP8266 每 5 秒发送一次，Content-Type: `application/json`：

```json
{
  "device_id": "esp8266-dht11",
  "temperature": 22.4,
  "humidity": 50.0,
  "light_raw": 32
}
```

| 字段 | 类型 | 必填 | 说明 |
|---|---:|---|---|
| `device_id` | string | 否 | 默认 `esp8266-dht11` |
| `temperature` | number | 是 | 5–60℃（DHT11 读数） |
| `humidity` | number | 是 | 5–100%RH |
| `light_raw` | number / null | 否 | 0–1023 原始 ADC；越小越亮 |

成功：`200 {"ok": true}`。验证失败：`400 {"ok": false, "error": "..."}`。服务器日志默认每 30 秒打印一条传感器摘要；设置 `XIAOZHI_VERBOSE_LOGS=1` 可打印每次上报和 HTTP 访问日志。

### 查询：`GET /sensor`

返回最新状态，示例：

```json
{
  "device_id": "esp8266-dht11",
  "temperature": 22.4,
  "humidity": 50.0,
  "timestamp": 1797500780.0,
  "light_raw": 32,
  "age_seconds": 1.2,
  "stale": false,
  "updated_at": "2026-12-17 17:46:20",
  "light_label": "一般"
}
```

- `age_seconds`：距最近一次温湿度上报的秒数；`stale=true` 表示超过 30 秒。
- `light_label`：`light_raw` 的相对分级（明亮/一般/偏暗/很暗）。
- `GET /health`：`200 {"ok": true, "service": "xiaozhi-sensor"}`。

## 语音 WebSocket API（端口 8765，路径 `/ws`）

文本帧为 JSON，二进制帧是 16kHz/16-bit/mono 的 little-endian PCM。ESP32-S3 是客户端，`server_ai.py` 是服务端。

### 1. 设备发 `hello`

```json
{"type":"hello","device_id":"esp32s3-xxxxxxxxxxxx","firmware":"step8_online_voice","sample_rate":16000,"channels":1,"bits":16}
```

设备连接后必须先发送 `hello`（15 秒超时）。

### 2. 一轮录音

```json
{"type":"listen","action":"start","sample_rate":16000,"channels":1,"bits":16,"bytes":110400}
```

随后发送二进制 PCM，设备按 640 字节分块（最后一帧可小于 640），总时长不超过 15 秒：

```json
{"type":"listen","action":"stop"}
```

服务器检查实际字节数，保存 `server/audio/last_upload.wav`，然后发送 ASR 结果：

```json
{"type":"asr","text":"现在温度是多少？"}
```

### 3. 服务器下发 TTS

```json
{
  "type": "tts",
  "action": "start",
  "format": "pcm_s16le",
  "sample_rate": 16000,
  "channels": 1,
  "bits": 16,
  "bytes": 172960,
  "duration_ms": 5405
}
```

紧接若干二进制 PCM 帧（每帧 640 字节），然后：

```json
{"type":"tts","action":"stop"}
```

设备播放完成后回：

```json
{"type":"tts","status":"done","bytes":172960}
```

用户播放中按 BOOT 时回：

```json
{"type":"tts","status":"interrupted"}
```

服务器在收到 interrupted 后同步停止电脑扬声器播放。

### 4. 错误

服务器可能发送：

```json
{"type":"error","message":"asr failed"}
```

常见 `message`：`asr failed`、`deepseek failed`、`tts failed`、`tts overflow`、`empty recording`、`recording too long`、`turn failed`。

### 限制

- 录音缓冲区 480000 字节（15 秒）。
- TTS 缓冲区 320000 字节；服务器最多合成 9.5 秒。
- 路径不是 `/ws` 的连接会被关闭；缺少 API Key 时无法建立对话。
- 语音识别固定使用中文（`language="zh"`）；回复提示词要求中文口语化短答。
