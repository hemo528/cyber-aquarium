# 赛博鱼缸 · ESP32-C3 + 1.54 寸 IPS

用一颗 **ESP32-C3 SuperMini** 和一块 **1.54 寸 240×240 ST7789 IPS 屏** 做成的桌面赛博鱼缸：
纯黑海底上，沙床、礁石、水草、海葵、小鱼与气泡全部由 MCU 实时逐像素绘制——不占 Flash 存图，不依赖任何第三方库。

![REEF 模式](docs/img/mode-reef.png)

| ABYSS | NEON |
| --- | --- |
| ![ABYSS 模式](docs/img/mode-abyss.png) | ![NEON 模式](docs/img/mode-neon.png) |

> 三张图是同一份代码在 240×240 下的实际渲染画面（放大 2 倍展示），只是配色不同。

## 项目内容

- **三种配色**：短按 BOOT 键在 `REEF` → `ABYSS` → `NEON` 之间切换——REEF 青蓝水体配暖沙，ABYSS 深海幽光，NEON 紫红赛博。
- **纯黑海底**：默认只画沙床、礁石、水草、海葵、鱼群和气泡，其余全是纯黑；把 `CY_BLACK_WATER` 改成 0 可切回带水体渐变、光柱、水面波光、电路纹理的完整海景。
- **全程序化渲染**：水体、沙石、水草、气泡都是代码画的；鱼是手绘点阵精灵（两帧摆尾）。
- **整屏帧缓冲**：240×240×2 B = 112.5 KB 帧缓冲放在内部 SRAM，每帧画完再一次性经 SPI 推屏，不撕裂。
- **30 fps**：40 MHz SPI，开机后全部整数运算。
- **可选 HUD**：标题 / 模式 / 遥测栏 / 四角标记（默认关闭，改 `CY_HUD 1` 开启）。
- **零依赖**：只用 Arduino 核心自带的 `SPI`，Arduino IDE 和 PlatformIO 都能编译。

## 硬件

| 部件 | 规格 |
| --- | --- |
| 主控板 | SuperMini-ESP32-C3：ESP32-C3，RISC-V 32 位单核 @160 MHz，400 KB SRAM，4 MB Flash，2.4 GHz Wi-Fi + Bluetooth 5 (LE) |
| 显示屏 | ZJY154T-PG04：1.54" IPS，240×240，65K 色（RGB565），ST7789VW，4 线 SPI |
| 接线 | 8 根杜邦线（VCC / GND / SCL / SDA / CS / DC / RES / BLK） |
| 供电 | USB Type-C 5V 供电，板载 3.3V LDO |

详细的电气参数、引脚定义和选型依据见 [`docs/hardware.md`](docs/hardware.md)。

## 接线

![接线图](docs/img/wiring.png)

| 屏幕 8 针转接板 | ESP32-C3 SuperMini | 说明 |
| --- | --- | --- |
| VCC | 3V3 | 屏 VDD 典型 2.8V（2.5~3.3V 范围） |
| GND | GND | 共地 |
| SCL | GPIO6 | SPI 时钟 |
| SDA | GPIO7 | SPI 数据（MOSI） |
| CS | GPIO10 | 片选，低有效 |
| DC | GPIO4 | 命令 / 数据 |
| RES | GPIO5 | 复位 |
| BLK | GPIO3 | 背光，高电平点亮（串 33~100Ω 限流） |

不需要其他元件：**GPIO9（板载 BOOT 键）切模式，GPIO8 的板载 LED 做 0.5 s 心跳**。

逐针说明、走线注意和排障见 [`docs/wiring.md`](docs/wiring.md)。

## 烧录

### Arduino IDE

1. 打开 `arduino/CyberAquarium/CyberAquarium.ino`（同目录的 `sprites.h` 要一起在）；
2. 开发板选 **ESP32C3 Dev Module**（或装了第三方包的 *Nologo ESP32C3 Super Mini*）；
3. **USB CDC On Boot → Enabled**，否则串口监视器看不到输出；
4. 上传。不需要安装任何第三方库，只用 Arduino 核心自带的 `SPI`。

### PlatformIO

```bash
pio run              # 编译
pio run -t upload    # 烧录
```

`platformio.ini` 已配好 `board = nologo_esp32c3_super_mini`。

参考编译结果（PlatformIO，`pio run`）：

```
RAM:   129968 / 327680  (39.7%)   ← 其中 115200 B 是整屏帧缓冲
Flash: 283932 / 1310720 (21.7%)
```

## 怎么玩

| 操作 | 效果 |
| --- | --- |
| 短按 BOOT（GPIO9） | 切换配色：REEF → ABYSS → NEON |
| 长按 1.2 s | 显示 / 隐藏 HUD（`CY_HUD 1` 时有效；默认已关闭） |

### 可调参数（`CyberAquarium.ino` 开头「1. 引脚 / 参数」）

| 宏 | 默认 | 说明 |
| --- | --- | --- |
| `CY_BLACK_WATER` | 1 | 1 = 纯黑海底；0 = 完整海景（水体渐变、光柱、水面波光、电路纹理） |
| `CY_HUD` | 0 | 1 = 显示标题 / 模式 / 遥测栏 |
| `CY_SCREEN_W` / `CY_SCREEN_H` | 240 | 屏幕尺寸 |
| `TFT_SPI_HZ` | 40000000 | SPI 频率；花屏 / 闪屏就降到 27000000 或 20000000 |
| `TFT_INVERSION` | 1 | 颜色反了（像底片）就改 0 |
| `TFT_ROTATION` | 0 | 画面方向 0/1/2/3（0°/90°/180°/270°） |
| `FPS_TARGET` | 30 | 目标帧率 |

HUD 上的温度 / PH / O₂ / 运行时间是按正弦缓慢变化的**演示数据**，并非真实传感器读数。

## 代码结构

```
arduino/CyberAquarium/
├── CyberAquarium.ino   ← 全部固件：画布、场景、HUD、ST7789 驱动、主循环
└── sprites.h           ← 鱼的像素点阵（字符网格）
pio/main.cpp            ← PlatformIO 入口（include 上面的 .ino）
platformio.ini
docs/
├── wiring.md           ← 接线方式、逐针说明、排障
├── hardware.md         ← 硬件规格介绍
└── img/                ← 接线图与三种模式截图
```

`.ino` 从上往下分成十几段：引脚参数 → 数学/颜色 → 画布 → 调色板 → 场景结构 → 背景/水草/鱼 → HUD → 帧循环 → ST7789 驱动 → 按键主循环。
想改视觉主要动两处：开头的引脚 / 帧率常量，和三个调色板 `PAL_REEF` / `PAL_ABYSS` / `PAL_NEON`。

## 实现要点

- **整屏帧缓冲**：240×240×2 B = 112.5 KB 放在内部 SRAM，每帧先在内存里画完再一次性推给屏，所以画面不撕裂。40 MHz SPI 推一屏约 23 ms，30 fps 的预算够用。
- **SPI 加速**：直接用 `SPI.writePixels()`（底层走 `MSB_PIX_SET` 字节交换），比一个个 `write16` 快得多。
- **不用浮点**：三角函数用开机建好的 Q12 正弦表（`sinQ` / `cosQ`），每帧只有整数运算。
- **鱼是点阵精灵**：三种鱼各两帧摆尾，规格 26×12 / 26×20 / 24×18；固件里只做最近邻缩放和水平镜像。
- **游姿不抽搐**：每条鱼 10~22 px/s，只在到点或顶到边时才通过 `fishRetarget()` 挑新目标，并优先沿当前方向再游 60~120 px，前方没余地才掉头；上下起伏是叠加在绘制坐标上的正弦（幅度 4~8 px、周期约 2 s），不参与巡游逻辑。
- **纯黑海底**：`renderScene()` 里用 `CY_BLACK_WATER` 条件编译——黑底时整屏清成黑，跳过水体、光柱、水面波光、电路纹理和浮游微粒。
- **水草 / 气泡**：海草是逐行带状曲线；气泡和浮游粒子各有一套回收池；鱼按体长自动留边，不会被屏幕边缘切掉。

## 排障

| 现象 | 处理 |
| --- | --- |
| 全白 / 全黑 | 先看 BLK 有没有拉高、RES 有没有接对；再确认 CS 没接错 |
| 花屏、局部撕裂、闪屏 | `TFT_SPI_HZ` 从 40 MHz 降到 27 MHz 或 20 MHz |
| 颜色反了（像底片） | `TFT_INVERSION` 改 0 |
| 画面转了 90° / 上下颠倒 | 改 `TFT_ROTATION`（0/1/2/3 依次 0°/90°/180°/270°）重新烧 |
| 背光暗 | 屏 BLK 是恒流背光，串 33~100Ω 限流；别直接拿 5V 怼 |
| 烧录后没反应 | Arduino IDE 里打开 **USB CDC On Boot**，或按住 BOOT 再点复位进下载模式 |

更多细节：[`docs/wiring.md`](docs/wiring.md)。

## License

[MIT](LICENSE)
