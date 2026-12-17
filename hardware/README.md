# 硬件与接线

![套件实物](kit_photo.jpg)

实际显示模块：

![GMT130-V1.0](tft_gmt130.jpg)

## ESP32-S3 主控

| 模块 | 信号 | ESP32-S3 引脚 |
|---|---|---|
| ST7789 TFT（GMT130-V1.0，1.3" 240×240） | GND / VCC | GND / 3V3 |
| ST7789 TFT | SCK | GPIO12 |
| ST7789 TFT | SDA / MOSI | GPIO11 |
| ST7789 TFT | RES | GPIO9 |
| ST7789 TFT | DC | GPIO8 |
| ST7789 TFT | BLK | 3V3（背光常亮） |
| ST7789 TFT | CS | 无（模块内部接地，代码 `TFT_CS=-1`） |
| INMP441 麦克风 | VDD / GND | 3V3 / GND |
| INMP441 麦克风 | L/R | GND |
| INMP441 麦克风 | SCK | GPIO14 |
| INMP441 麦克风 | WS | GPIO15 |
| INMP441 麦克风 | SD | GPIO16 |
| 板载 BOOT 键 | — | GPIO0，低有效 |

- 屏幕为 7 针 SPI、没有独立的 CS；必须用 `SPI_MODE3`。
- 当前主固件用电脑扬声器播放（`PC_SPEAKER_ONLY=1`），MAX98357A 不参与播放。
- 保留的 MAX98357A 引脚：LRC=GPIO4，BCLK=GPIO5，DIN=GPIO7；VIN=5V，GND=GND，SD=3.3V，GAIN 悬空。外接功放/喇叭的噪声问题尚未解决。
- ESP32-S3 没有 GPIO22～25，经典 ESP32 图中的 IO22 / IO25 / IO26 不能直接照抄。

## ESP8266 NodeMCU（传感器节点）

| 模块 | 信号 | NodeMCU 引脚 |
|---|---|---|
| DHT11 | DATA | D2 / GPIO4 |
| DHT11 | VCC / GND | 3V3 / G |
| 光敏电阻模块 | AO / SIG | A0 |
| 光敏电阻模块 | VCC / GND | 3V3 / G |

- ESP8266 只有 A0 是模拟输入；D0（GPIO16）不能用于模拟采样。
- 光敏原始值 `light_raw` 越小越亮，相对分档：≤20 明亮、21–45 一般、46–200 偏暗、>200 很暗。它不是精确照度计。
- 心率检测已从项目中移除，A0 现用于光敏电阻。

## 供电注意

- TFT、INMP441、DHT11、光敏电阻使用 3.3V；所有模块共地。
- MAX98357A 如需试验，VIN 用 5V，并在 5V 入口附近并 1000µF 电解电容。
- 不要把 5V 直接接到 ESP32-S3 的 GPIO 或 3V3 引脚。

## 早期资料

- [项目框架 PDF](../docs/ESP32智能AI语音机器人-项目框架.pdf) / [DOCX](../docs/ESP32智能AI语音机器人-项目框架.docx)
- 这两份是最初的框架文档，其中部分器件/引脚规划已被当前实现替换；以根目录 [README](../README.md) 为准。
