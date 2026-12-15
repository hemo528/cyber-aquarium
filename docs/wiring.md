# 接线说明（ESP32-C3 SuperMini ↔ 1.54" IPS 240×240）

![接线图](img/wiring.png)

## 1. 屏幕

| 项 | 值 |
| --- | --- |
| 型号 | ZJY154T-PG04，1.54" IPS |
| 分辨率 | 240 × 240，65K 色（RGB565） |
| 驱动 IC | **ST7789VW** |
| 接口 | 4 线 SPI（SCL / SDA / CS / DC / RES）+ BLK 背光 |
| VDD | 典型 2.8V（2.5 ~ 3.3V） |
| 背光 | 典型 3.0V / 60mA，最大 90mA |

12 pin FPC 顺序：`GND, LEDK, LEDA, VDD, GND, GND, D/C, CS, SCL, SDA, RESET, GND`；
转接板把它整理成 8 个针：`GND VCC SCL SDA RES DC CS BLK`——**照着丝印接就行**。

## 2. 一根一根对

| 屏脚 | 板子 | 为什么是这个脚 |
| --- | --- | --- |
| VCC | **3V3** | 屏 VDD 2.8V 左右，3.3V 在允许范围；转接板若带 LDO 也接 3V3 |
| GND | **GND** | 共地 |
| SCL | **GPIO6** | SPI 时钟 |
| SDA | **GPIO7** | SPI 数据（MOSI） |
| CS | **GPIO10** | 避开 GPIO8（板载 LED）、GPIO9（BOOT 键） |
| DC | **GPIO4** | 在 H2 排针上，跟 GPIO3 / GPIO5 挨着好走线 |
| RES | **GPIO5** | 复位线单独一根，别和 DC 共用 |
| BLK | **GPIO3** | 高电平点亮；**串 33~100Ω** 限流更稳 |

板载资源：

- **GPIO9 = BOOT 键**：短按切配色，长按 1.2 s 开关 HUD；
- **GPIO8 = 板载 LED**：固件里做 0.5 s 心跳（不同批次电路不同，`digitalWrite` 不亮也不影响功能）；
- **GPIO20 / 21**（默认 UART0 的 RX / TX）空着没接。

没有占用的脚：**GPIO2**（strapping 引脚，上电电平要求严）、**GPIO18 / 19**（USB D-/D+）、**GPIO0 / 1**、**GPIO20 / 21**。

## 3. 焊接 / 插线的几个坑

1. **先断电再插线**，ST7789 的 IO 不耐 5V，别把 5V 误接到 SDA / SCL。
2. 排线尽量短（< 15 cm），40 MHz 下太长容易花屏；实在要长就降频。
3. 背光电流 60 mA 级别，从板子 3V3 就近取，别跟 WiFi 大电流共用细线。
4. 屏的 FPC 是**金手指朝下**插进转接板的（插反不亮但一般不会烧，翻过来再插）。
5. 用杜邦线试的时候，先只接 VCC / GND / BLK / CS / DC / RES + SCL / SDA，全接好再上电。

## 4. 上电自检顺序

固件 `setup()` 里是这么走的，出问题可以对着看：

1. `tftInit()`：拉低 RES 100 ms → 拉高 → 发初始化序列（`0x11` 休眠退出等 120 ms → `0x36` 方向 → `0x3A` 16 位色 → 一堆电压 / 伽马 → `0x21` 反色 → `0x29` 开显示）；
2. `cyBegin()`：建正弦 / 开方表、初始化场景；
3. 画开机画面 `CYBER AQUARIUM` 并推一屏；
4. `digitalWrite(BLK, HIGH)` 点亮背光；
5. `loop()`：按键 → 渲染 → 推屏 → 心跳灯 → 补足 33 ms。

**背光故意放在推完第一屏之后才开**——这样上电不会先闪一下雪花。

## 5. 排障表

| 现象 | 先查 |
| --- | --- |
| 全白 | VCC / GND 是否接反；RES 是否一直低；CS 是否接错脚 |
| 全黑但背光有微弱亮 | BLK 是否拉高；`0x11` 后 120 ms 延时是否被改小 |
| 花屏 / 斜纹 | SPI 太快 → `TFT_SPI_HZ` 降 27 MHz；或杜邦线太长 |
| 颜色像底片 | `TFT_INVERSION` 改 0 |
| 图像转了 90° / 上下颠倒 | 改 `.ino` 里的 `TFT_ROTATION`（0/1/2/3 对应 0°/90°/180°/270°） |
| 只显示一部分 | 开窗坐标 `0x2A` / `0x2B` 是 16 位；确认没当成 8 位发 |
| 烧录后串口无输出 | Arduino IDE 勾 **USB CDC On Boot** |
| 板子进了下载模式出不来 | 拔插 USB；或按一下 RESET |

## 6. 想换引脚

改 `.ino` 开头这一段就行，其它地方都用宏：

```cpp
#define PIN_TFT_SCLK   6
#define PIN_TFT_MOSI   7
#define PIN_TFT_CS    10
#define PIN_TFT_DC     4
#define PIN_TFT_RST    5
#define PIN_TFT_BLK    3
#define PIN_BTN        9
#define PIN_STATUS_LED 8
```

只要还满足：**都在两侧排针上**、**别用 GPIO18 / 19（USB）和 GPIO2（strapping）**、**别和 GPIO8 / 9 抢**，换哪组都行。
