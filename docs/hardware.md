# 硬件规格

这套赛博鱼缸只有两样东西：一块 **SuperMini-ESP32-C3** 开发板，一块 **1.54 寸 240×240 ST7789 IPS 屏**（带 8 针转接板），再加 8 根杜邦线和一根 USB-C 线。

| 部件 | 数量 | 说明 |
| --- | --- | --- |
| SuperMini-ESP32-C3 开发板 | 1 | 主控，USB Type-C 供电 / 烧录 |
| ZJY154T-PG04 1.54" IPS 屏（含 8 针转接板） | 1 | 240×240，ST7789，4 线 SPI |
| 杜邦线（母对母） | 8 | 屏与板子对接 |
| USB Type-C 线 | 1 | 5V 供电 + 烧录 |

## 1. 主控板：SuperMini-ESP32-C3

板子丝印版本 **SuperMini-ESP32-C3 V1.0-20230420**。核心是乐鑫 ESP32-C3 SoC：

| 项 | 规格 |
| --- | --- |
| CPU | 32 位 RISC-V 单核，最高 160 MHz |
| 存储 | 400 KB SRAM（其中 16 KB 作 cache）、384 KB ROM |
| Flash | 4 MB（板载 SPI Flash） |
| 无线 | 2.4 GHz Wi-Fi 802.11b/g/n；Bluetooth 5 (LE)，支持 Bluetooth mesh |
| USB | USB Serial/JTAG 控制器（原生 USB，占 GPIO18 / GPIO19），无需 USB 转串口芯片 |
| 其他外设 | GPIO、UART、SPI、I²C、I²S、LED PWM、RMT、TWAI、温度传感器、ADC 等 |
| 逻辑电平 | 3.3V |
| 供电 | USB Type-C 5V 输入；板载 LDO（丝印 ME6211A33M3G）降到 3.3V |

板上资源：

- **GPIO9 = BOOT 按键**（按下为低），固件用它切配色 / 开关 HUD；
- **GPIO8 = 板载 LED**，固件用它做 0.5 s 心跳（不同批次电路不同，不亮也不影响功能）；
- **USB Type-C** 直连芯片的原生 USB（GPIO18 / GPIO19），同时承担供电、烧录、串口；
- 两排各 8 针的排针：

| 排针 | 从上到下（丝印顺序） |
| --- | --- |
| H1 | GPIO5 · GPIO6 · GPIO7 · GPIO8 · GPIO9 · GPIO10 · GPIO20 · GPIO21 |
| H2 | 5V · GND · 3V3 · GPIO4 · GPIO3 · GPIO2 · GPIO1 · GPIO0 |

ESP32-C3 的默认串口（UART0）是 GPIO20（RX）/ GPIO21（TX）；GPIO2 是 strapping 引脚；GPIO18 / 19 留给 USB。

### 本项目用到的引脚

| 用途 | GPIO | 位置 |
| --- | --- | --- |
| 屏 SCL（SPI 时钟） | 6 | H1 |
| 屏 SDA（SPI 数据，MOSI） | 7 | H1 |
| 屏 CS（片选，低有效） | 10 | H1 |
| 屏 DC（命令 / 数据） | 4 | H2 |
| 屏 RES（复位，低有效） | 5 | H1 |
| 屏 BLK（背光，高电平点亮） | 3 | H2 |
| BOOT 按键 | 9 | 板载 |
| 心跳 LED | 8 | 板载 |

没接线的 GPIO：**0、1、2、20、21**。其中 GPIO2 是 strapping 脚，GPIO20 / 21 是默认 UART0 脚。
ESP32-C3 的 SPI2 可以经 GPIO 矩阵映射到任意 IO，所以上面这几个脚都能当硬件 SPI 用。

避让理由：

- GPIO8 / GPIO9 板上已经接了 LED 和 BOOT 键，拿来做屏线会互相打架；
- GPIO18 / GPIO19 是 USB D- / D+，占了就没法用 Type-C 烧录；
- GPIO2 是 strapping 引脚，上电电平要求严。

## 2. 显示屏：ZJY154T-PG04（1.54" IPS 240×240）

| 项 | 规格 |
| --- | --- |
| 型号 | ZJY154T-PG04（规格书 REV A） |
| 尺寸 / 类型 | 1.54 英寸，IPS（显示模式 Normally black） |
| 分辨率 | 240 (H) × 240 (V) 像素 |
| 有效显示区 | 27.72 × 27.72 mm |
| 像素间距 | 0.1155 × 0.1155 mm |
| 模组外形 | 31.52 × 33.72 × 1.9 mm |
| 显示颜色 | 面板 262K 色；本固件用 RGB565（65K 色）16 位模式 |
| 驱动 IC | ST7789（规格书写 ST7789V3，随附芯片手册为 ST7789VW） |
| 接口 | 4 线 SPI（SCL / SDA / CS / DC / RES），SCL 上升沿锁存 SDA |
| 亮度 | 400 cd/m²（典型值，最小值 350） |
| 对比度 | 900（典型） |
| 可视角度 | 全视角，各方向 ≥ 70° |
| 响应时间 | 30 ~ 40 ms |
| 工作 / 存储温度 | -20 ~ +70 ℃ / -30 ~ +80 ℃ |
| 重量 | 2.8 g |

### 电气参数

| 项 | 符号 | 最小 | 典型 | 最大 | 单位 |
| --- | --- | --- | --- | --- | --- |
| 逻辑供电 | VDD | 2.5 | 2.8 | 3.3 | V |
| 工作电流 | I_DD | – | 8 | 10 | mA |
| 背光电压 | VLED | 2.8 | 3.0 | 3.2 | V |
| 背光电流 | ILED | – | 60 | 90 | mA |
| 背光功耗 | Pbl | – | 180 | 288 | mW |

背光是 **3 颗白光 LED 并联**（共阳 LEDA / 共阴 LEDK），规格书建议用恒流驱动（如 AW9364）。
本项目直接由 ESP32-C3 的 GPIO3 经 **33~100 Ω 限流电阻** 接到背光（BLK），是低成本的简法：亮度够用，但背光电流会随电压略有波动。

### FPC 12 针定义

| 脚 | 符号 | 说明 |
| --- | --- | --- |
| 1 | GND | 地 |
| 2 | LEDK | 背光阴极 |
| 3 | LEDA | 背光阳极 |
| 4 | VDD | 电源 |
| 5 | GND | 地 |
| 6 | GND | 地 |
| 7 | D/C | 命令 / 数据选择 |
| 8 | CS | 片选，低有效 |
| 9 | SCL | SPI 时钟 |
| 10 | SDA | SPI 数据输入（MOSI） |
| 11 | RESET | 复位，低有效 |
| 12 | GND | 地 |

转接板把 FPC 整理成 8 个针，常见丝印顺序为：
`GND · VCC · SCL · SDA · RES · DC · CS · BLK`（以板上丝印为准）。

## 3. 整机电气摘要

- 3.3V 轨由 USB 5V 经板载 LDO 提供，供 ESP32-C3（约几十 mA，Wi-Fi 发射峰值更高）和屏：
  - 屏逻辑 VDD 8~10 mA；
  - 背光 60 mA（典型，最大 90 mA）。
- 屏的 IO 耐压跟 VDD 走，**不能接 5V**。BLK 接到 GPIO3 时请串 33~100 Ω 限流电阻。
- 背光、屏逻辑都由板子的 **3V3** 引脚取电（不是 5V）。
- 杜邦线尽量短于 15 cm；40 MHz SPI 下过长会花屏，此时把 `TFT_SPI_HZ` 降到 27 MHz / 20 MHz。

## 4. 资料出处

- ESP32-C3 系列芯片技术规格书（Espressif，v1.2）与 ESP32-C3 Technical Reference Manual；
- SuperMini-ESP32-C3 V1.0-20230420 原理图、尺寸图；
- ZJY154T-PG04 TFT LCD Module 规格书（REV A）；
- ST7789VW 芯片手册；
- ME6211A33M3G 数据手册。
