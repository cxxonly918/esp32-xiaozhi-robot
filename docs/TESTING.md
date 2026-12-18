# 验证记录

记录日期：2026-12-17。所有测试在本机 ESP32-S3-N16R8 + NodeMCU ESP-12E + Windows 11 上完成。

## 已确认可用

| 项目 | 方法 | 结果 |
|---|---|---|
| TFT ST7789 显示 | 烧录显示测试，检查 SPI_MODE3 和表情绘制 | 通过 |
| INMP441 麦克风 / VU / VAD | `step6_mic_vu`、`step7_mic_vad` 串口与屏幕 RAW 值 | 通过 |
| 语音识别 ASR | 真实麦克风录音上传，服务器 faster-whisper 识别中文 | 通过（如“小智播报一下温度”） |
| DeepSeek 对话 | `server_ai.py` 调用 `deepseek-flash` | 通过，返回中文口语短答 |
| OneCore TTS + 电脑扬声器 | 服务器生成 TTS，winsound 在默认音频设备播放；切换过 Kangkang / Yaoyao | 通过 |
| 完整一轮语音对话 | 录音 → ASR → LLM → TTS → 电脑扬声器 → 设备 `tts/done` | 日志中链路完整、ESP32 回执收到 |
| DHT11 温湿度上报 | ESP8266 串口 HTTP 200，`/sensor` 得到数值 | 通过 |
| 温湿度随问随答 | 服务器把最新温湿度加入 LLM system 上下文 | 通过（曾回答室内温度约 25.8℃） |
| 光敏电阻采集 | A0 原始值：无遮挡约 5，手遮住约 70；服务器标签由“明亮”变“偏暗” | 通过（读数与方向） |

## 自动化测试

- `server/tests/test_memory_store.py`：9 个 `unittest` 用例，覆盖名字/偏好的多种说法、问句不误记、重复去重、重启后从 `memory.json` 重新加载、损坏文件不覆盖、助手资料与用户偏好分离。
- 运行：`python -m unittest discover -s server/tests -v`，结果 `OK`。
- GitHub Actions 的 `repository checks` 同时执行 Python 语法检查和上述单元测试。

## 参数配置（待实机回归可再验一次）

- VAD：阈值 1700，低于 1700 持续 2000ms → THINK；8s 无语音 → IDLE；最长 15s。
- 录音字节与实际声明不一致时服务器警告但继续处理。
- BOOT 在 SPEAK 时中断：PC 模式下固件等待 PCM 时长，用 `ws.loop()` + `pollButton()` 保持响应。

## 已放弃的方案

| 项目 | 现象 | 处理 |
|---|---|---|
| MAX98357A + 外接喇叭 | I2S 开启时持续约 2.46kHz 啸叫，多个三声测试只有啸叫；换脚/换软件映射等诊断未解决。喇叭中心已破损 | 改用电脑扬声器；`PC_SPEAKER_ONLY=1` 不初始化功放 I2S |
| 手指心率传感器 | A0 信号弱、偶发在 7 与 1000 间跳变，无法稳定取得心率 | 删除心率代码，A0 改接光敏电阻 |

## 复现检查

```powershell
# 1. Python 语法检查
python -m py_compile server/server_ai.py server/download_model.py

# 2. 长期记忆与持久化单元测试
python -m unittest discover -s server/tests -v

# 3. 启动服务器后查询传感器
Invoke-WebRequest http://127.0.0.1:8766/sensor

# 4. 看服务器日志（默认精简）与完整传感器日志
python server_ai.py
$env:XIAOZHI_VERBOSE_LOGS = "1"; python server_ai.py
```

本仓库没有自动化的硬件在环测试；以上结果来自真实硬件与服务器运行日志。日志示例见 [RUNTIME_LOG_SAMPLE.md](RUNTIME_LOG_SAMPLE.md)。
