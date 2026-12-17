# 运行日志示例

以下是服务器正常运行时终端日志的结构示例（时间、IP、数值等已简化）。默认只打印关键阶段和每 30 秒一条传感器摘要；设置 `XIAOZHI_VERBOSE_LOGS=1` 可查看每次传感器上报与 HTTP 访问日志。

```text
=== 小智 · AI 语音服务器 ===
ESP32 连接地址：ws://192.168.1.100:8765/ws
ESP8266 传感器上报：POST http://192.168.1.100:8766/sensor
语音识别：本机 faster-whisper small | LLM：DeepSeek deepseek-flash（非思考） | TTS：Windows OneCore Yaoyao（回退 SAPI）
电脑扬声器播放：已启用（回复会同时由这台电脑的默认音频设备播放）
日志模式：精简（传感器终端摘要每 30s 一条；实时数据请 GET /sensor；XIAOZHI_VERBOSE_LOGS=1 可看全部记录）
服务器已启动（0.0.0.0:8765），等待 ESP32 连接...

[18:00:01] ESP32 已连接：192.168.1.50:50475，路径=/ws
[18:00:01] 收到 hello：device_id=esp32s3-xxxxxxxxxxxx firmware=step8_online_voice sample_rate=16000
[18:00:01] 等待 ESP32 上传录音（按 BOOT 说一句话）...

[18:00:06] [传感器] 收到 esp8266-dht11 上报：温度 22.4℃，湿度 50.0%RH，光敏 light_raw=32

[18:00:12] 开始接收录音：sample_rate=16000 bits=16 declared_bytes=110400
[18:00:13] 收到 listen/stop：实际 110400 字节（声明 110400）
[18:00:13] [录音] 110400 字节 / 3.45 秒（last_upload.wav 已保存）
[18:00:15] [ASR] 现在温度是多少？（1.70s）
[18:00:15] [传感器上下文] ...ESP8266 DHT11 室内温湿度读数：温度 22.4℃，湿度 50.0%（...，0 秒前）...
[18:00:16] [小智] 室内温度大约 22.4 度，湿度 50%。（LLM 0.70s）
[18:00:16] TTS 音色：Microsoft Yaoyao
[18:00:16] 电脑扬声器开始播放回复（last_reply.wav）。
[18:00:16] TTS 已发送 172960 字节 / 5.41 秒；耗时 ASR 1.70s | LLM 0.70s | TTS 0.15s，等待 tts/done...
[18:00:22] ESP32 回执：TTS 播放完成，172960 字节
```

日志中可用的阶段标签：

| 标签 | 含义 |
|---|---|
| `[录音]` | 本次上传的字节数、时长，已保存到 `server/audio/last_upload.wav` |
| `[ASR]` | 本地语音识别文本与耗时 |
| `[传感器]` | ESP8266 最新温湿度/光敏摘要（默认每 30s 一条） |
| `[传感器上下文]` | 本轮实际送给 LLM 的最新传感器描述 |
| `[小智]` | 模型回复文本与 LLM 耗时 |
| `TTS 音色` | 实际选择的 OneCore 声音 |
| `TTS 已发送` | 文本/音频字节数与 ASR/LLM/TTS 各阶段耗时 |
| `ESP32 回执` | 设备播放完成或被打断 |

用户所见对话另外保存在本地 `server/chat_log.txt`（不进仓库）。要查看全部记录可临时启动：

```powershell
$env:XIAOZHI_VERBOSE_LOGS = "1"
python server_ai.py
```
