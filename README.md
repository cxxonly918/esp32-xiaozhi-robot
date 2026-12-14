# 小智 · 基于 ESP32-S3 的 AI 语音机器人

> 硬件点亮、音频链路、云端对话、表情交互的完整项目，按 6 个里程碑逐步实现。

**当前状态：M1 已完成，M2 进行中。**

- M1 板级点亮：Arduino IDE + ESP32 core 4.0.0-cn + ESP32-S3 串口 / Wi-Fi 扫描测试通过
- M2 音频/显示：OLED 测试固件已准备，下一步验证 OLED，再接入 MAX9814 与 MAX98357A

## 项目简介

小智是一台面向桌面陪伴与嵌入式教学的低成本 AI 语音机器人：

- 主控：ESP32-S3
- 显示：0.96 英寸 OLED（SSD1306，128×64，I2C）
- 拾音：MAX9814 麦克风模块
- 发声：MAX98357A I2S 功放 + 4Ω 3W 喇叭
- 交互：按键 / 语音唤醒、云端 ASR / LLM / TTS、OLED 表情与字幕
- 目标：完成“听到 → 理解 → 回应”的完整闭环

项目最初的项目框架按经典 ESP32 编写，实际开发板经 esptool 确认为 **ESP32-S3**。本文档和 `docs/` 中的框架已按 ESP32-S3 更新；旧框架里的 ESP32-WROOM-32 与 GPIO34 / GPIO21 / GPIO22 / GPIO25 / GPIO26 / GPIO27 引脚不再适用。

## 硬件清单

| 部件 | 型号 / 规格 | 说明 |
|---|---|---|
| 主控 | ESP32-S3 开发板（双 USB-C：USB + UART） | 实际主控 |
| 显示 | 0.96" OLED SSD1306 128×64 | I2C，3.3V |
| 拾音 | MAX9814 驻极体麦克风模块 | 模拟输出，3.3V 供电 |
| 发声 | MAX98357A I2S 功放 + 4Ω 3W 喇叭 | 5V 供电，扬声器输出 |
| 搭建 | 830 孔面包板 + 杜邦线 | 免焊接 |
| 供电 | 5V USB / 移动电源 | 功放峰值建议加 1000 µF 电容 |

套件实物照片见 [hardware/kit_photo.jpg](hardware/kit_photo.jpg)。

## 引脚分配

| 功能 | ESP32-S3 引脚 | 状态 |
|---|---|---|
| OLED SDA | GPIO8 | 方案已定，待验证 |
| OLED SCL | GPIO9 | 方案已定，待验证 |
| MAX9814 OUT | GPIO4（ADC1） | 计划中，尚未接线 |
| MAX98357A BCLK | GPIO5 | 计划中，尚未接线 |
| MAX98357A LRC | GPIO6 | 计划中，尚未接线 |
| MAX98357A DIN | GPIO7 | 计划中，尚未接线 |
| 供电 | OLED / 麦克风 3.3V；功放 5V；共地 | 接线前务必确认 |

说明：

- GPIO4–9 全部引出到开发板排针，避开了 USB（GPIO19/20）、UART0（GPIO43/44）、启动配置脚和 Flash 常用脚。
- 麦克风、功放的引脚是后续步骤的规划，接线前以实际模块丝印和本表为准。
- 旧框架中的 GPIO34（S3 没有引出）、GPIO21/22、GPIO25/26/27 不要再使用。

## 开发环境

| 项目 | 配置 |
|---|---|
| Arduino IDE | 2.3.11 |
| ESP32 开发板支持 | 4.0.0-cn（乐鑫国内镜像） |
| 开发板选择 | ESP32S3 Dev Module |
| 端口 | COM5（以设备管理器实际为准） |
| USB CDC On Boot | Enabled |
| Partition Scheme | Huge APP (3MB No OTA/1MB SPIFFS) |
| 串口监视器 | 115200 |
| 依赖库 | Adafruit SSD1306 2.5.18、Adafruit GFX 2.0.1、Adafruit BusIO 1.17.4 |

国内镜像索引（Arduino IDE 的 Additional boards manager URLs）：

```text
https://git.espressif.com.cn/espressif/arduino-esp32/raw/branch/gh-pages/package_esp32_index_cn.json
```

## 关于两个 USB-C 口

ESP32-S3 开发板有两个 USB-C 口：

- **USB 口**：ESP32-S3 原生 USB，电脑直接识别，无需驱动；本项目使用这个口，并在 Arduino IDE 中把 `USB CDC On Boot` 设为 `Enabled`。
- **UART 口**：板载 CH340 / CP210x USB 转串口。如果设备管理器出现带黄色感叹号的 `USB Serial` 或 `CH340`，说明插到了 UART 口且驱动未安装。可以换回 USB 口，或安装 CH340 驱动后使用 UART 口（此时关闭 USB CDC On Boot）。

如果 COM 口消失，先确认插的是哪个口、线是否支持数据传输，再检查设备管理器。

## 目录结构

```text
esp32-xiaozhi-robot/
├─ README.md
├─ CHANGELOG.md
├─ docs/
│  ├─ ESP32智能AI语音机器人-项目框架.docx
│  └─ ESP32智能AI语音机器人-项目框架.pdf
├─ firmware/
│  ├─ 01_bringup_test/
│  │  └─ 01_bringup_test.ino
│  └─ 02_oled_test/
│     └─ 02_oled_test.ino
└─ hardware/
   ├─ README.md
   └─ kit_photo.jpg
```

## 快速开始

### 1. 板级点亮测试

打开：

```text
firmware/01_bringup_test/01_bringup_test.ino
```

选择 `ESP32S3 Dev Module` 和正确的端口，上传后打开 Serial Monitor（115200），按一下开发板 EN 键。正常输出类似：

```text
chip=ESP32-S3 flash=...
wifi=...
```

### 2. OLED 测试

按 [hardware/README.md](hardware/README.md) 接好 OLED（VCC→3V3，GND→GND，SDA→GPIO8，SCL→GPIO9），打开：

```text
firmware/02_oled_test/02_oled_test.ino
```

上传后串口应打印：

```text
OLED test start
OLED OK at 0x3C
```

OLED 显示机器人笑脸及 `XIAOZHI / STANDBY`。

> 目前使用 Adafruit 默认字库，只有英文占位。中文“小智 · 待命”与 6 套表情会在后续步骤用位图或中文字库实现。

## 里程碑

| 阶段 | 内容 | 状态 |
|---|---|---|
| M1 硬件点亮 | Arduino IDE、ESP32-S3 支持、串口与 Wi-Fi 扫描 | 已完成 |
| M2 音频链路 | OLED 表情、MAX9814 采样、MAX98357A 播放 | 进行中 |
| M3 云端对话 | WebSocket + ASR / LLM / TTS 联调 | 计划中 |
| M4 交互与表情 | 状态机、唤醒、打断、6 套表情 | 计划中 |
| M5 整机优化 | 延迟、稳定性、续航、外壳 | 计划中 |
| M6 验收交付 | 演示、文档、视频、仓库整理 | 计划中 |

## 项目文档

- [项目框架 PDF](docs/ESP32智能AI语音机器人-项目框架.pdf)
- [项目框架 DOCX](docs/ESP32智能AI语音机器人-项目框架.docx)

## 更新日志

见 [CHANGELOG.md](CHANGELOG.md)。

## 许可证

暂未选择开源许可证。如果后续要公开仓库，请先补充 `LICENSE`。
