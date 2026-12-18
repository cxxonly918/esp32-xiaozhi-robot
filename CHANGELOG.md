# 更新日志

## 2026-12-18

- 新增本地长期记忆：用户名字、用户偏好保存在 `server/memory.json`，服务器启动时自动加载，每轮作为 system 消息加入 DeepSeek 上下文。
- 支持“记住，我叫……”“记住，我喜欢……”“以后叫我……”等语音指令，立即写盘；普通问句不会误记，重复偏好自动去重。
- 新增 `memory_store.py`、`memory.example.json`、`docs/MEMORY.md` 和 9 个 `unittest` 用例；GitHub Actions 加入单元测试。
- `server/memory.json` 加入 `.gitignore`，个人资料不进入仓库。

## 2026-12-17

- 完成 ESP32-S3 语音链路：INMP441 采集，VAD 断句，TFT 状态表情，BOOT 打断。
- 服务器加入 faster-whisper 本地识别、DeepSeek 对话、Windows OneCore 中文 TTS（Yaoyao）以及电脑扬声器播放。
- 将 VAD 阈值设为 1700，低于 1700 持续 2 秒进入 THINK。
- 加入 ESP8266 传感器节点：DHT11 温湿度和光敏电阻上报到 8766 端口；温湿度和相对光线读数进入对话上下文。
- 移除心率检测相关代码，A0 改接光敏电阻。
- 仓库补充 `.env.example`、`secrets.example.h` 和 `.gitignore`，不提交 Wi-Fi 密码、API Key、模型、音频或聊天日志。
- 更新 README 为当前实际硬件、引脚和使用方法。
- 整理仓库：移除过时的早期框架文档、旧里程碑固件和临时诊断固件；新增架构/接口/验证记录/运行日志示例。
- 优化服务器日志：默认精简，传感器摘要每 30 秒一条，`XIAOZHI_VERBOSE_LOGS=1` 可显示详细日志。

## 2026-12-14

- 建立仓库，整理项目框架、阶段固件与硬件说明。
- 确认实际主控为 **ESP32-S3**，更新项目框架中的主控、蓝牙版本与引脚分配。
- 完成 Arduino IDE + ESP32 core 4.0.0-cn 环境配置。
- 通过串口打印芯片信息与 2.4 GHz Wi-Fi 扫描测试（M1 完成）。
- 确认实际显示模块为 **GMT130-V1.0 1.3" 240×240 IPS TFT（ST7789，SPI）**，替换原 OLED 方案。
- 增加 TFT 测试固件（M2 进行中），更新接线说明与项目框架。

## 2026-12-11

- 完成《ESP32 智能 AI 语音机器人-项目框架》V1.0。
