# 硬件与接线

![套件实物](kit_photo.jpg)

实际显示模块：

![GMT130-V1.0](tft_gmt130.jpg)

## 当前显示模块：GMT130-V1.0 TFT

- 1.3 英寸 IPS TFT，240×240，ST7789 驱动
- 7 针 SPI 接口：GND、VCC、SCK、SDA、RES、DC、BLK
- 模块没有 CS 引脚，CS 在板内固定接地
- VCC 使用 **3.3V**，不要接 5V

## 当前接线（TFT）

> 接线前先拔掉 USB-C。只接 TFT，麦克风与功放先不要接。

| TFT 引脚 | ESP32-S3 |
|---|---|
| GND | GND |
| VCC | **3V3** |
| SCK | **GPIO12** |
| SDA（MOSI） | **GPIO11** |
| RES | **GPIO9** |
| DC | **GPIO8** |
| BLK | **3V3**（背光常亮） |

- CS 不接；代码中使用 `TFT_CS = -1`。
- SPI 使用 ESP32-S3 默认硬件 SPI：SCK=GPIO12，MOSI=GPIO11，MISO 不接。
- 如果屏幕黑屏但串口正常，先确认 VCC=3.3V、GND、RES/DC 与 SCK/SDA 没有接错。
- 如果背光不亮，确认 BLK 已接 3.3V（或接一个输出高电平的 GPIO）。

## 后续引脚规划（待接线验证）

| 模块 | 信号 | ESP32-S3 |
|---|---|---|
| MAX9814 麦克风 | OUT | GPIO4（ADC1） |
| MAX9814 麦克风 | VCC / GND | 3V3 / GND |
| MAX98357A 功放 | BCLK | GPIO5 |
| MAX98357A 功放 | LRC | GPIO6 |
| MAX98357A 功放 | DIN | GPIO7 |
| MAX98357A 功放 | VIN / GND | 5V / GND |
| 喇叭 | + / - | 功放扬声器端子 |

## 供电注意

- TFT、MAX9814 使用 3.3V；MAX98357A 使用 5V，扬声器接功放的扬声器输出端。
- 所有模块共地。
- 功放峰值电流较大，建议在 5V 电源入口并联 1000 µF 电解电容，并让功放电源走线尽量短。
- 不要把 5V 直接接到 ESP32-S3 的 GPIO 或 3V3 引脚。
- 接线前确认电源正负；通电前先用万用表确认 5V / 3.3V 没有短路。

## 两个 USB-C 口

- **USB 口**：ESP32-S3 原生 USB，免驱动；本项目当前使用此口（COM5），Arduino IDE 需设置 `USB CDC On Boot: Enabled`。
- **UART 口**：板载 CH340 / CP210x USB 转串口；需要安装对应驱动。若设备管理器中出现黄色感叹号的 `USB Serial` 或 `CH340`，说明插到了这个口。

## 相关文档

- [项目框架 PDF](../docs/ESP32智能AI语音机器人-项目框架.pdf)
- [项目框架 DOCX](../docs/ESP32智能AI语音机器人-项目框架.docx)
- [根目录 README](../README.md)
