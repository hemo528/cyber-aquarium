/* =====================================================================
   CyberAquarium  ——  ESP32-C3 + ST7789 1.54" 240x240 赛博鱼缸
   ---------------------------------------------------------------------
   一块 1.54 寸彩色屏 + 一颗 ESP32-C3 SuperMini，纯 C++ 手写驱动 + 手写渲染，
   不依赖任何第三方库（只用 Arduino 自带的 SPI）。

   接线（屏幕 8 针转接板 -> SuperMini）：
        GND -> GND      VCC -> 3V3      SCL -> GPIO6
        SDA -> GPIO7    RES -> GPIO5    DC  -> GPIO4
        CS  -> GPIO10   BLK -> GPIO3
   板载 BOOT 键（GPIO9）：短按切换场景，长按开关 HUD。

   本文件既是 Arduino IDE 草图（直接打开、选 ESP32C3 Dev Module 上传），
   也是 PlatformIO 工程的编译单元（pio/main.cpp 里 #include 本文件）。
   定义 CY_HOST_BUILD 后可在电脑上编译同一份渲染代码（不带硬件驱动部分）。
   ===================================================================== */

#ifndef CY_HOST_BUILD
#include <Arduino.h>
#include <SPI.h>
#else
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#endif

#include "sprites.h"   // 鱼的像素点阵

/* ===================== 1. 引脚 / 参数（想改就改这里） ===================== */
#define PIN_TFT_SCLK   6
#define PIN_TFT_MOSI   7
#define PIN_TFT_CS    10
#define PIN_TFT_DC     4
#define PIN_TFT_RST    5
#define PIN_TFT_BLK    3
#define PIN_BTN        9     // 板载 BOOT 键，按下为低
#define PIN_STATUS_LED 8     // 板载 LED（不同批次极性不同，只做心跳）

#define TFT_SPI_HZ     40000000UL   // 花屏/闪屏就降到 27000000 或 20000000
#define TFT_WIDTH      240
#define TFT_HEIGHT     240

#define FPS_TARGET     30
#define FRAME_MS       (1000 / FPS_TARGET)

#define CY_SCREEN_W    240
#define CY_SCREEN_H    240
#define SAND_BASE      197          // 沙床基准高度
#define CY_BLACK_WATER 1            // 1=纯黑海底（只留沙床/石头/水草/鱼/气泡）0=原海景
#define CY_HUD         0            // 1=显示标题/模式/遥测栏 0=只留画面
#define MAX_FISH       7
#define MAX_BUBBLES    22
#define MAX_PARTICLES  26

/* ===================== 1b. 类型定义（必须放在所有函数之前） =====================
   Arduino IDE 会把函数原型插到第一个函数定义前面，原型里用到的类型都得先声明好，
   否则 IDE 编译会报 "'Palette' does not name a type"。 */
struct Palette {
  uint16_t waterTop, waterMid, waterBot;
  uint16_t surfaceHi, surfaceLo;
  uint16_t sandHi, sandLo, grain;
  uint16_t rockHi, rockLo, rockRim;
  uint16_t kelp1a, kelp1b, kelp2a, kelp2b;
  uint16_t anemA, anemB;
  uint16_t fishBody[4], fishBelly[4], fishAccent[4];
  uint16_t hud, hudDim, hudHot;
  uint16_t ray, bubbleCol, particle, circuit;
};

struct Fish {
  int16_t xq, yq;       // Q4 坐标
  int16_t tx, ty;       // 巡游目标（像素）
  int8_t  dir;          // +1 朝右
  uint8_t type;         // 0 霓虹灯鱼 1 神仙鱼 2 河豚
  uint8_t size;         // 体长（像素）
  uint8_t phase;        // 摆尾相位
  uint8_t wag;          // 摆尾速度
  uint8_t speed;        // 巡游速度（约等于 px/s）
  uint8_t vAmp;         // 上下起伏幅度（px）
  uint8_t vPh;          // 起伏相位
};

struct Bubble {
  int16_t x, y;         // Q4
  uint8_t r;
  uint8_t phase;
  uint8_t spd;
  uint8_t pop;          // >0 表示在水面破裂
};

struct Mote {           // 水中悬浮微粒
  int16_t x, y;
  uint8_t spd;
  uint8_t phase;
};

struct Plant {
  int16_t x, baseY;
  uint8_t height, seg, sway, phase, kind;
};

/* ===================== 2. 基础数学 ===================== */
static int16_t s_sin[256];      // Q12 正弦表，4096 = 1.0
static uint8_t s_sqrt[33];      // 32*sqrt(1-(i/32)^2)，画椭圆用
static uint32_t s_rng = 0x9E3779B9u;

static uint32_t rndNext() {
  s_rng ^= s_rng << 13;
  s_rng ^= s_rng >> 17;
  s_rng ^= s_rng << 5;
  return s_rng;
}
static int rndInt(int lo, int hi) {           // [lo, hi]
  if (hi <= lo) return lo;
  return lo + (int)(rndNext() % (uint32_t)(hi - lo + 1));
}
// 相位 p（0..65535）对应的 Q12 正弦值
static inline int16_t sinQ(uint16_t p) { return s_sin[(uint8_t)(p >> 8)]; }
static inline int16_t cosQ(uint16_t p) { return s_sin[(uint8_t)((p >> 8) + 64)]; }

static void mathInit() {
  for (int i = 0; i < 256; i++) {
#ifdef CY_HOST_BUILD
    double v = 4096.0 * sin(i * 6.283185307179586 / 256.0);
    s_sin[i] = (int16_t)(v >= 0 ? v + 0.5 : v - 0.5);
#else
    // 设备端没有 FPU，开机用一次软件浮点没关系，之后全部整数
    float v = 4096.0f * sinf(i * 6.283185307179586f / 256.0f);
    s_sin[i] = (int16_t)(v >= 0 ? v + 0.5f : v - 0.5f);
#endif
  }
  for (int i = 0; i <= 32; i++) {
    float x = i / 32.0f;
    float v = 32.0f * sqrtf(1.0f - x * x);
    if (v < 0) v = 0;
    s_sqrt[i] = (uint8_t)(v + 0.5f);
  }
}

/* ===================== 3. 颜色（RGB565） ===================== */
static constexpr uint16_t C565(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
// 线性混合：t=0 -> a，t=32 -> b
static inline uint16_t mix565(uint16_t a, uint16_t b, uint8_t t) {
  uint16_t ra = (a >> 11) & 0x1F, ga = (a >> 5) & 0x3F, ba = a & 0x1F;
  uint16_t rb = (b >> 11) & 0x1F, gb = (b >> 5) & 0x3F, bb = b & 0x1F;
  uint16_t it = 32 - t;
  return (uint16_t)((((ra * it + rb * t) >> 5) << 11) |
                    (((ga * it + gb * t) >> 5) << 5) |
                    ((ba * it + bb * t) >> 5));
}
// 加色（用于霓虹光晕）
static inline uint16_t add565(uint16_t a, uint16_t b) {
  int r = ((a >> 11) & 0x1F) + ((b >> 11) & 0x1F);
  int g = ((a >> 5) & 0x3F) + ((b >> 5) & 0x3F);
  int bl = (a & 0x1F) + (b & 0x1F);
  if (r > 31) r = 31;
  if (g > 63) g = 63;
  if (bl > 31) bl = 31;
  return (uint16_t)((r << 11) | (g << 5) | bl);
}
// 变亮 / 变暗（整数近似）
static inline uint16_t shade(uint16_t c, uint8_t t) {   // t: 0..32 亮度系数
  uint16_t r = ((c >> 11) & 0x1F) * t >> 5;
  uint16_t g = ((c >> 5) & 0x3F) * t >> 5;
  uint16_t b = (c & 0x1F) * t >> 5;
  return (uint16_t)((r << 11) | (g << 5) | b);
}

/* ===================== 4. 5x7 点阵字体（ASCII 32..90） ===================== */
// 每个字符 35 个字符：7 行 x 5 列，'#' 为亮点
static const char* const kFont[] = {
  /*   */ "     " "     " "     " "     " "     " "     " "     ",
  /* ! */ "  #  " "  #  " "  #  " "  #  " "  #  " "     " "  #  ",
  /* " */ " # # " " # # " "     " "     " "     " "     " "     ",
  /* # */ " # # " " # # " "#####" " # # " "#####" " # # " " # # ",
  /* $ */ "  #  " " ####" "# #  " " ### " "  # #" "#### " "  #  ",
  /* % */ "##  #" "##  #" "   # " "  #  " " #   " "#  ##" "#  ##",
  /* & */ " ##  " "#  # " "# #  " " #   " "# # #" "#  # " " ## #",
  /* ' */ "  #  " "  #  " "     " "     " "     " "     " "     ",
  /* ( */ "   # " "  #  " " #   " " #   " " #   " "  #  " "   # ",
  /* ) */ " #   " "  #  " "   # " "   # " "   # " "  #  " " #   ",
  /* * */ "     " "# # #" " ### " "#####" " ### " "# # #" "     ",
  /* + */ "     " "  #  " "  #  " "#####" "  #  " "  #  " "     ",
  /* , */ "     " "     " "     " "     " "  ## " "  ## " " ##  ",
  /* - */ "     " "     " "     " " ### " "     " "     " "     ",
  /* . */ "     " "     " "     " "     " "     " "  ## " "  ## ",
  /* / */ "    #" "   # " "   # " "  #  " " #   " " #   " "#    ",
  /* 0 */ " ### " "#   #" "#  ##" "# # #" "##  #" "#   #" " ### ",
  /* 1 */ "  #  " " ##  " "  #  " "  #  " "  #  " "  #  " " ### ",
  /* 2 */ " ### " "#   #" "    #" "   # " "  #  " " #   " "#####",
  /* 3 */ "#####" "   # " "  #  " "   # " "    #" "#   #" " ### ",
  /* 4 */ "   # " "  ## " " # # " "#  # " "#####" "   # " "   # ",
  /* 5 */ "#####" "#    " "#### " "    #" "    #" "#   #" " ### ",
  /* 6 */ "  ## " " #   " "#    " "#### " "#   #" "#   #" " ### ",
  /* 7 */ "#####" "    #" "   # " "  #  " " #   " " #   " " #   ",
  /* 8 */ " ### " "#   #" "#   #" " ### " "#   #" "#   #" " ### ",
  /* 9 */ " ### " "#   #" "#   #" " ####" "    #" "   # " " ##  ",
  /* : */ "     " "  ## " "  ## " "     " "  ## " "  ## " "     ",
  /* ; */ "     " "  ## " "  ## " "     " "  ## " "  ## " " #   ",
  /* < */ "   # " "  #  " " #   " "#    " " #   " "  #  " "   # ",
  /* = */ "     " "     " "#####" "     " "#####" "     " "     ",
  /* > */ " #   " "  #  " "   # " "    #" "   # " "  #  " " #   ",
  /* ? */ " ### " "#   #" "    #" "   # " "  #  " "     " "  #  ",
  /* @ */ " ### " "#   #" "# ###" "# # #" "# ###" "#    " " ### ",
  /* A */ " ### " "#   #" "#   #" "#####" "#   #" "#   #" "#   #",
  /* B */ "#### " "#   #" "#   #" "#### " "#   #" "#   #" "#### ",
  /* C */ " ### " "#   #" "#    " "#    " "#    " "#   #" " ### ",
  /* D */ "#### " "#   #" "#   #" "#   #" "#   #" "#   #" "#### ",
  /* E */ "#####" "#    " "#    " "#### " "#    " "#    " "#####",
  /* F */ "#####" "#    " "#    " "#### " "#    " "#    " "#    ",
  /* G */ " ### " "#   #" "#    " "#  ##" "#   #" "#   #" " ####",
  /* H */ "#   #" "#   #" "#   #" "#####" "#   #" "#   #" "#   #",
  /* I */ " ### " "  #  " "  #  " "  #  " "  #  " "  #  " " ### ",
  /* J */ "  ###" "   # " "   # " "   # " "   # " "#  # " " ##  ",
  /* K */ "#   #" "#  # " "# #  " "##   " "# #  " "#  # " "#   #",
  /* L */ "#    " "#    " "#    " "#    " "#    " "#    " "#####",
  /* M */ "#   #" "## ##" "# # #" "# # #" "#   #" "#   #" "#   #",
  /* N */ "#   #" "##  #" "# # #" "# # #" "#  ##" "#   #" "#   #",
  /* O */ " ### " "#   #" "#   #" "#   #" "#   #" "#   #" " ### ",
  /* P */ "#### " "#   #" "#   #" "#### " "#    " "#    " "#    ",
  /* Q */ " ### " "#   #" "#   #" "#   #" "# # #" "#  # " " ## #",
  /* R */ "#### " "#   #" "#   #" "#### " "# #  " "#  # " "#   #",
  /* S */ " ####" "#    " "#    " " ### " "    #" "    #" "#### ",
  /* T */ "#####" "  #  " "  #  " "  #  " "  #  " "  #  " "  #  ",
  /* U */ "#   #" "#   #" "#   #" "#   #" "#   #" "#   #" " ### ",
  /* V */ "#   #" "#   #" "#   #" "#   #" "#   #" " # # " "  #  ",
  /* W */ "#   #" "#   #" "#   #" "# # #" "# # #" "## ##" "#   #",
  /* X */ "#   #" "#   #" " # # " "  #  " " # # " "#   #" "#   #",
  /* Y */ "#   #" "#   #" " # # " "  #  " "  #  " "  #  " "  #  ",
  /* Z */ "#####" "    #" "   # " "  #  " " #   " "#    " "#####",
};
#define FONT_FIRST 32
#define FONT_LAST  90

/* ===================== 5. 画布 ===================== */
static uint16_t s_fb[CY_SCREEN_W * CY_SCREEN_H];

struct Canvas {
  uint16_t* p;

  void clear(uint16_t c) {
    uint32_t v = (uint32_t)c | ((uint32_t)c << 16);
    uint32_t* q = (uint32_t*)p;
    for (int i = 0; i < (CY_SCREEN_W * CY_SCREEN_H) / 2; i++) q[i] = v;
  }
  inline void put(int x, int y, uint16_t c) {
    if ((unsigned)x < (unsigned)CY_SCREEN_W && (unsigned)y < (unsigned)CY_SCREEN_H)
      p[y * CY_SCREEN_W + x] = c;
  }
  inline uint16_t get(int x, int y) {
    if ((unsigned)x < (unsigned)CY_SCREEN_W && (unsigned)y < (unsigned)CY_SCREEN_H)
      return p[y * CY_SCREEN_W + x];
    return 0;
  }
  void hspan(int x, int y, int n, uint16_t c) {
    if ((unsigned)y >= (unsigned)CY_SCREEN_H || n <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int x1 = x + n > CY_SCREEN_W ? CY_SCREEN_W : x + n;
    uint16_t* r = p + y * CY_SCREEN_W;
    for (int i = x0; i < x1; i++) r[i] = c;
  }
  void vspan(int x, int y, int n, uint16_t c) {
    if ((unsigned)x >= (unsigned)CY_SCREEN_W || n <= 0) return;
    int y0 = y < 0 ? 0 : y;
    int y1 = y + n > CY_SCREEN_H ? CY_SCREEN_H : y + n;
    for (int i = y0; i < y1; i++) p[i * CY_SCREEN_W + x] = c;
  }
  void rect(int x, int y, int w, int h, uint16_t c) {
    int y0 = y < 0 ? 0 : y;
    int y1 = y + h > CY_SCREEN_H ? CY_SCREEN_H : y + h;
    for (int yy = y0; yy < y1; yy++) hspan(x, yy, w, c);
  }
  void frame(int x, int y, int w, int h, uint16_t c) {
    hspan(x, y, w, c);
    hspan(x, y + h - 1, w, c);
    vspan(x, y, h, c);
    vspan(x + w - 1, y, h, c);
  }
  // 半透明叠加（t: 0..32）
  void hspanMix(int x, int y, int n, uint16_t c, uint8_t t) {
    if ((unsigned)y >= (unsigned)CY_SCREEN_H || n <= 0 || t == 0) return;
    int x0 = x < 0 ? 0 : x;
    int x1 = x + n > CY_SCREEN_W ? CY_SCREEN_W : x + n;
    uint16_t* r = p + y * CY_SCREEN_W;
    for (int i = x0; i < x1; i++) r[i] = mix565(r[i], c, t);
  }
  // 两行一起混合：光柱逐行叠加时省一半调用
  void hspan2Mix(int x, int y, int n, uint16_t c, uint8_t t) {
    if (t == 0) return;
    hspanMix(x, y, n, c, t);
    hspanMix(x, y + 1, n, c, t);
  }
  void hspanAdd(int x, int y, int n, uint16_t c) {
    if ((unsigned)y >= (unsigned)CY_SCREEN_H || n <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int x1 = x + n > CY_SCREEN_W ? CY_SCREEN_W : x + n;
    uint16_t* r = p + y * CY_SCREEN_W;
    for (int i = x0; i < x1; i++) r[i] = add565(r[i], c);
  }
  void vgrad(int x, int y, int w, int h, uint16_t top, uint16_t bot) {
    for (int i = 0; i < h; i++) {
      uint16_t c = mix565(top, bot, (uint8_t)((i + 1) * 32 / (h ? h : 1)));
      hspan(x, y + i, w, c);
    }
  }
  int textW(const char* s, int sc) {
    int n = 0;
    while (s[n]) n++;
    return n * 6 * sc - sc;
  }
  int text(int x, int y, const char* s, uint16_t c, int sc) {
    int cx = x;
    for (const char* q = s; *q; q++) {
      int ch = (unsigned char)*q;
      if (ch < FONT_FIRST || ch > FONT_LAST) ch = ' ';
      const char* g = kFont[ch - FONT_FIRST];
      for (int r = 0; r < 7; r++) {
        const char* rowp = g + r * 5;
        for (int col = 0; col < 5; col++) {
          if (rowp[col] != ' ') {
            if (sc == 1) put(cx + col, y + r, c);
            else rect(cx + col * sc, y + r * sc, sc, sc, c);
          }
        }
      }
      cx += 6 * sc;
    }
    return cx - x;
  }
  // 带 1 像素描边的字，暗背景下更清楚
  int textShadow(int x, int y, const char* s, uint16_t c, uint16_t sh, int sc) {
    static const int8_t ox[4] = {-1, 1, 0, 0};
    static const int8_t oy[4] = {0, 0, -1, 1};
    for (int i = 0; i < 4; i++) text(x + ox[i], y + oy[i], s, sh, sc);
    return text(x, y, s, c, sc);
  }
  void disc(int cx, int cy, int r, uint16_t c) {
    for (int dy = -r; dy <= r; dy++) {
      int w = (int)((s_sqrt[(abs(dy) * 32) / (r ? r : 1)] * r) >> 5);
      hspan(cx - w, cy + dy, w * 2 + 1, c);
    }
  }
  void ring(int cx, int cy, int r, uint16_t c) {
    for (int dy = -r; dy <= r; dy++) {
      int w = (int)((s_sqrt[(abs(dy) * 32) / (r ? r : 1)] * r) >> 5);
      put(cx - w, cy + dy, c);
      put(cx + w, cy + dy, c);
    }
  }
};
static Canvas cv;

/* ===================== 6. 三套配色 ===================== */
static const Palette PAL_REEF = {
  C565(26, 122, 156), C565(10, 62, 84), C565(4, 18, 30),
  C565(215, 250, 255), C565(60, 170, 190),
  C565(158, 144, 112), C565(62, 54, 40), C565(206, 194, 160),
  C565(88, 80, 66), C565(28, 24, 18), C565(150, 140, 112),
  C565(12, 110, 92), C565(120, 255, 214), C565(10, 90, 120), C565(70, 230, 255),
  C565(60, 200, 190), C565(180, 255, 250),
  {C565(150, 235, 255), C565(255, 130, 220), C565(255, 200, 90), C565(140, 220, 255)},
  {C565(235, 252, 255), C565(255, 215, 245), C565(255, 240, 190), C565(220, 248, 255)},
  {C565(255, 70, 200), C565(255, 240, 255), C565(255, 130, 60), C565(120, 255, 240)},
  C565(130, 250, 255), C565(40, 120, 130), C565(255, 80, 175),
  C565(120, 225, 245), C565(200, 250, 255), C565(120, 200, 215), C565(30, 140, 150)
};

static const Palette PAL_ABYSS = {
  C565(12, 44, 66), C565(5, 20, 32), C565(1, 6, 12),
  C565(110, 210, 255), C565(24, 80, 110),
  C565(56, 64, 74), C565(14, 18, 24), C565(104, 116, 128),
  C565(38, 44, 52), C565(8, 10, 14), C565(96, 150, 180),
  C565(5, 44, 50), C565(40, 255, 210), C565(6, 30, 56), C565(50, 160, 255),
  C565(30, 150, 160), C565(150, 255, 240),
  {C565(30, 90, 130), C565(70, 40, 110), C565(120, 80, 30), C565(40, 110, 150)},
  {C565(120, 220, 255), C565(190, 140, 255), C565(255, 210, 120), C565(120, 220, 255)},
  {C565(60, 255, 220), C565(255, 95, 215), C565(255, 170, 60), C565(60, 255, 220)},
  C565(70, 210, 225), C565(20, 80, 95), C565(255, 60, 140),
  C565(30, 90, 130), C565(120, 210, 255), C565(90, 160, 190), C565(20, 110, 130)
};

static const Palette PAL_NEON = {
  C565(74, 17, 96), C565(33, 10, 58), C565(10, 4, 24),
  C565(255, 180, 255), C565(160, 50, 190),
  C565(96, 44, 112), C565(26, 10, 38), C565(168, 92, 200),
  C565(64, 26, 78), C565(16, 6, 26), C565(200, 110, 220),
  C565(95, 20, 110), C565(255, 130, 235), C565(12, 70, 90), C565(80, 255, 230),
  C565(120, 40, 150), C565(255, 200, 250),
  {C565(70, 255, 230), C565(255, 95, 190), C565(255, 200, 70), C565(120, 230, 255)},
  {C565(225, 255, 252), C565(255, 215, 240), C565(255, 240, 190), C565(230, 250, 255)},
  {C565(255, 50, 165), C565(255, 240, 255), C565(255, 120, 50), C565(60, 255, 220)},
  C565(255, 130, 235), C565(110, 45, 100), C565(90, 255, 230),
  C565(190, 80, 235), C565(255, 200, 255), C565(200, 120, 220), C565(150, 40, 180)
};

static const Palette* s_pal = &PAL_REEF;
static uint8_t s_mode = 0;      // 0 珊瑚礁 1 深海 2 霓虹
static bool s_hudOn = true;

/* ===================== 7. 场景数据 ===================== */
static Fish  s_fish[MAX_FISH];
static Bubble s_bub[MAX_BUBBLES];
static Mote  s_mote[MAX_PARTICLES];
static Plant s_plants[8];
static uint8_t s_plantCount = 0;
static uint16_t s_waterRow[CY_SCREEN_H];
static uint8_t s_sandTop[CY_SCREEN_W];
static uint32_t s_nowMs = 0;
static uint32_t s_frameNo = 0;

/* ===================== 8. 背景绘制 ===================== */
// 一行水体的抖动填充：4 像素一组的棋盘，消除色带
static void fillWaterRow(int y, uint16_t c0) {
  uint16_t c1 = add565(c0, 0x0842);
  uint32_t a = (uint32_t)c0 | ((uint32_t)c0 << 16);
  uint32_t b = (uint32_t)c1 | ((uint32_t)c1 << 16);
  uint32_t* q = (uint32_t*)(cv.p + y * CY_SCREEN_W);
  int ph = (y & 1);
  for (int i = 0; i < 60; i++) {
    q[i * 2 + ph] = a;
    q[i * 2 + 1 - ph] = b;
  }
}

static void buildWaterGradient() {
  const Palette& p = *s_pal;
  for (int y = 0; y < CY_SCREEN_H; y++) {
    uint16_t c;
    if (y < 110) c = mix565(p.waterTop, p.waterMid, (uint8_t)(y * 32 / 110));
    else         c = mix565(p.waterMid, p.waterBot, (uint8_t)((y - 110) * 32 / (CY_SCREEN_H - 110)));
    s_waterRow[y] = c;
  }
}

static void drawWater(uint32_t ms) {
  // 缓慢起伏的亮带，让水有呼吸感
  int band = 60 + (int)((sinQ((uint16_t)(ms * 2)) * 26) >> 12);
  for (int y = 0; y < CY_SCREEN_H; y++) {
    uint16_t c = s_waterRow[y];
    int d = y - band;
    if (d > -22 && d < 22) {
      int k = 22 - (d < 0 ? -d : d);          // 0..22
      c = mix565(c, add565(c, 0x10A2), (uint8_t)(k / 2));
    }
    fillWaterRow(y, c);
  }
}

// 水面：上方亮带 + 两条摆动的反光线
static void drawSurface(uint32_t ms) {
  const Palette& p = *s_pal;
  for (int y = 0; y < 16; y++) {
    uint8_t a = (uint8_t)((16 - y) * 2);
    cv.hspanMix(0, y, CY_SCREEN_W, p.surfaceLo, a > 30 ? 30 : a);
  }
  for (int x = 0; x < CY_SCREEN_W; x++) {
    int y = 2 + ((sinQ((uint16_t)(x * 260 + ms * 12)) * 3) >> 12);
    cv.hspanMix(x, y, 1, p.surfaceHi, 18);
    int y2 = 7 + ((sinQ((uint16_t)(x * 190 - ms * 9)) * 2) >> 12);
    cv.hspanMix(x, y2, 1, p.surfaceHi, 8);
  }
  // 反光碎片
  for (int i = 0; i < 5; i++) {
    int x = (int)((ms / 9 + i * 53) % (CY_SCREEN_W + 40)) - 20;
    int y = 5 + (i * 3) % 6;
    cv.hspanMix(x, y, 10 + i * 3, p.surfaceHi, 20);
  }
}

static void buildSandProfile() {
  for (int x = 0; x < CY_SCREEN_W; x++) {
    int v = (sinQ((uint16_t)(x * 411)) * 3) >> 12;
    v += (sinQ((uint16_t)(x * 137 + 2000)) * 2) >> 12;
    s_sandTop[x] = (uint8_t)(SAND_BASE + v);
  }
}

static void drawSand(uint32_t ms) {
  const Palette& p = *s_pal;
  const int top = SAND_BASE - 12;
  for (int y = top; y < CY_SCREEN_H; y++) {
    int k = y - top;
    uint16_t base = mix565(p.sandHi, p.sandLo, (uint8_t)((k * 32) / 46));
    uint16_t* r = cv.p + y * CY_SCREEN_W;
    for (int x = 0; x < CY_SCREEN_W; x++) {
      if (y < s_sandTop[x]) continue;
      uint16_t c = base;
      int g = (x * 13 + y * 7) & 31;
      if (g == 0) c = mix565(base, p.grain, 10);
      else if (g == 5) c = mix565(base, C565(0, 0, 0), 5);
      // 沙纹：越深越宽的水平细纹
      if (k > 8 && (((y + (x >> 5)) & 3) == 0)) c = mix565(c, p.sandLo, 6);
      r[x] = c;
    }
  }
  // 沙面亮边
  for (int x = 0; x < CY_SCREEN_W; x++) {
    cv.hspanMix(x, s_sandTop[x], 1, p.sandHi, 16);
  }
}

// 石头：一列一列画，顶部轮廓光 + 内部颗粒
static void drawRock(int cx, int cy, int rx, int ry) {
  const Palette& p = *s_pal;
  for (int x = cx - rx; x <= cx + rx; x++) {
    if ((unsigned)x >= (unsigned)CY_SCREEN_W) continue;
    int dx = x > cx ? x - cx : cx - x;
    int h = (s_sqrt[(dx * 32) / rx] * ry) >> 5;
    int top = cy - h;
    int bot = cy + (h >> 1);
    if (bot > CY_SCREEN_H - 1) bot = CY_SCREEN_H - 1;
    if (top < 0) top = 0;
    int span = bot - top + 1;
    if (span < 1) span = 1;
    for (int y = top; y <= bot; y++) {
      uint8_t t = (uint8_t)(((y - top) * 32) / span);
      uint16_t c = mix565(p.rockHi, p.rockLo, t);
      int n = (x * 7 + y * 13) & 31;
      if (n == 0) c = mix565(c, p.rockRim, 10);
      else if (n == 1) c = mix565(c, C565(0, 0, 0), 8);
      cv.p[y * CY_SCREEN_W + x] = c;
    }
    // 顶部轮廓光：越靠两侧越淡
    int edge = 20 - (dx * 16) / (rx + 1);
    if (edge > 0) cv.p[top * CY_SCREEN_W + x] = mix565(p.rockHi, p.rockRim, (uint8_t)edge);
  }
}

static void line(int x0, int y0, int x1, int y1, uint16_t c) {
  int dx = x1 - x0, dy = y1 - y0;
  int sx = dx > 0 ? 1 : -1, sy = dy > 0 ? 1 : -1;
  if (dx < 0) dx = -dx;
  if (dy < 0) dy = -dy;
  int err = (dx > dy ? dx : -dy) / 2;
  while (true) {
    cv.put(x0, y0, c);
    if (x0 == x1 && y0 == y1) break;
    int e2 = err;
    if (e2 > -dx) { err -= dy; x0 += sx; }
    if (e2 < dy) { err += dx; y0 += sy; }
  }
}

// 沙层里的霓虹电路：细折线 + 焊盘 + 沿线流动的电流
static void drawCircuits(uint32_t ms) {
  const Palette& p = *s_pal;
  static const uint8_t wire[3][8] = {
    {16, 205, 44, 205, 56, 213, 84, 213},
    {96, 210, 124, 210, 138, 202, 166, 202},
    {176, 212, 198, 212, 210, 219, 230, 219}
  };
  uint16_t dim = mix565(p.circuit, C565(0, 0, 0), 16);
  for (int w = 0; w < 3; w++) {
    for (int i = 0; i < 3; i++) {
      line(wire[w][i * 2], wire[w][i * 2 + 1], wire[w][i * 2 + 2], wire[w][i * 2 + 3], dim);
    }
    // 起始焊盘
    int px0 = wire[w][0], py0 = wire[w][1];
    cv.hspan(px0 - 1, py0 - 1, 3, mix565(p.circuit, C565(0, 0, 0), 8));
    cv.put(px0, py0, add565(p.circuit, 0x1082));

    // 电流点：按曼哈顿长度换算成沿折线滚动的坐标
    int segLen[3];
    int total = 0;
    for (int i = 0; i < 3; i++) {
      int dx = wire[w][i * 2 + 2] - wire[w][i * 2];
      int dy = wire[w][i * 2 + 3] - wire[w][i * 2 + 1];
      if (dx < 0) dx = -dx;
      if (dy < 0) dy = -dy;
      segLen[i] = dx + dy + 1;
      total += segLen[i];
    }
    int t = (int)((ms / 4 + (uint32_t)w * 37u) % (uint32_t)total);
    for (int i = 0; i < 3; i++) {
      if (t <= segLen[i]) {
        int x0 = wire[w][i * 2], y0 = wire[w][i * 2 + 1];
        int x1 = wire[w][i * 2 + 2], y1 = wire[w][i * 2 + 3];
        int x = x0 + (x1 - x0) * t / segLen[i];
        int y = y0 + (y1 - y0) * t / segLen[i];
        cv.hspan(x - 1, y, 3, mix565(p.circuit, C565(255, 255, 240), 10));
        cv.put(x, y, C565(255, 255, 245));
        break;
      }
      t -= segLen[i];
    }
  }
}

// 光柱：三段叠加模拟柔边，越往深处越淡
static void drawRays(uint32_t ms) {
  const Palette& p = *s_pal;
  static const uint8_t rayX[4] = {40, 96, 156, 208};
  static const uint8_t rayW[4] = {14, 20, 16, 12};
  for (int r = 0; r < 4; r++) {
    for (int y = 0; y < SAND_BASE; y += 2) {
      int t = (y * 32) / SAND_BASE;
      int w = rayW[r] + (t * 10) / 32;                 // 越深越散
      int sway = (sinQ((uint16_t)(ms * 4 + y * 80 + r * 9000)) * 6) >> 12;
      int cx = rayX[r] + (t * 26) / 32 + sway;         // 光柱随深度向外偏移
      int a = 9 - (t * 8) / 32;                        // 9..1
      if (a < 1) continue;
      cv.hspan2Mix(cx - w, y, w * 2, p.ray, (uint8_t)(a / 3));
      cv.hspan2Mix(cx - (w * 2) / 3, y, (w * 4) / 3, p.ray, (uint8_t)((a * 2) / 3));
      cv.hspan2Mix(cx - w / 3, y, (w * 2) / 3, p.ray, (uint8_t)a);
    }
  }
}

/* ===================== 9. 生物 ===================== */
static void drawKelp(const Plant& pl, uint32_t ms) {
  const Palette& p = *s_pal;
  uint16_t c1 = (pl.kind == 0) ? p.kelp1a : p.kelp2a;
  uint16_t c2 = (pl.kind == 0) ? p.kelp1b : p.kelp2b;
  int h = pl.height;
  if (h < 10) h = 10;
  int tipX = pl.x, tipY = pl.baseY - h;
  for (int i = 0; i < h; i++) {
    int t = (i * 32) / h;                        // 0 = 根部，32 = 顶端
    int amp = (pl.sway * t) / 24;                // 越往上摆幅越大
    uint16_t ph = (uint16_t)(pl.phase * 257) + (uint16_t)(ms * 3) + (uint16_t)(i * 46);
    int off = (sinQ(ph) * amp) >> 12;
    int x = pl.x + off;
    int y = pl.baseY - i;
    int w = 5 - (t * 4) / 32;                    // 5..1 逐级收窄成带状
    if (w < 1) w = 1;
    int half = w / 2;
    uint16_t c = mix565(c1, c2, (uint8_t)t);
    cv.hspan(x - half, y, w, c);
    if (w >= 3) {                                // 两侧压暗，做出体积
      cv.put(x - half, y, shade(c, 30));
      cv.put(x + half, y, shade(c, 34));
    }
    if ((i % 7) == 3) {                          // 交替伸出小叶
      int d = (i & 8) ? 1 : -1;
      cv.hspan(d > 0 ? x + half + 1 : x - half - 3, y, 3, mix565(c, c2, 14));
    }
    if (i == h - 1) { tipX = x; tipY = y; }
  }
  // 发光尖端
  cv.put(tipX, tipY, add565(c2, 0x18C6));
  cv.hspanMix(tipX - 1, tipY - 1, 3, c2, 12);
  cv.hspanMix(tipX - 2, tipY - 2, 5, c2, 6);
}

// 海葵：一圈会呼吸的触手
static void drawAnemone(const Plant& pl, uint32_t ms) {
  const Palette& p = *s_pal;
  const int n = 9;
  for (int i = 0; i < n; i++) {
    int a0 = -11500 + i * 2875;              // 约 -63°..+63°，全部朝上张开
    int len = 11 + ((i * 5) % 4) * 4;
    for (int s = 1; s <= len; s++) {
      uint16_t ph = (uint16_t)(ms * 3 + i * 811 + s * 620);
      int curl = (sinQ(ph) * 2400) >> 12;    // 每格 ±14° 的卷曲
      int ang = a0 + curl;
      int px = pl.x + ((cosQ((uint16_t)ang) * s) >> 12);
      int py = pl.baseY - ((sinQ((uint16_t)ang) * s) >> 12);
      uint16_t c = mix565(p.anemA, p.anemB, (uint8_t)(s * 32 / len));
      cv.put(px, py, c);
      if (s >= len - 2) cv.put(px, py - 1, add565(c, 0x0841));   // 亮尖
    }
  }
  cv.disc(pl.x, pl.baseY, 3, shade(p.anemA, 16));
  cv.hspan(pl.x - 4, pl.baseY + 1, 9, shade(p.anemA, 26));
}

/* ---------- 鱼 ----------
   鱼是点阵精灵（sprites.h），程序里只做最近邻缩放 + 水平镜像：
   这样每像素都是“画出来的”，比在 240x240 上用几何图形拼更快也更像鱼。
   两帧精灵靠 phase 交替，得到摆尾的错觉；体长 size 决定缩放后的宽高。      */
// 点阵精灵：字符 1..9 对应 pal[0..8]，'.' 透明；最近邻缩放 + 水平镜像
static void drawSprite(const FishSprite& sp, const char* const* rows, int cx, int cy,
                       int W, int H, int dir, const uint16_t* pal) {
  if (W < 1 || H < 1) return;
  int x0 = cx - W / 2, y0 = cy - H / 2;
  for (int y = 0; y < H; y++) {
    int sy = (y * sp.h) / H;
    if (sy >= sp.h) sy = sp.h - 1;
    const char* r = rows[sy];
    for (int x = 0; x < W; x++) {
      int sx = (x * sp.w) / W;
      if (dir < 0) sx = sp.w - 1 - sx;
      char ch = r[sx];
      if (ch < '1' || ch > '9') continue;
      cv.put(x0 + x, y0 + y, pal[ch - '1']);
    }
  }
}

// 把调色板映射成 9 个精灵颜色
static void fishPalette(int type, uint16_t* pal) {
  const Palette& p = *s_pal;
  uint16_t body = p.fishBody[type & 3], belly = p.fishBelly[type & 3];
  uint16_t acc = p.fishAccent[type & 3];
  pal[0] = C565(6, 10, 18);                        // 1 描边
  pal[1] = body;                                   // 2 背
  pal[2] = mix565(body, belly, 12);                // 3 中间
  pal[3] = belly;                                  // 4 腹
  pal[4] = acc;                                    // 5 荧光
  pal[5] = C565(240, 248, 255);                    // 6 高光
  pal[6] = C565(250, 250, 255);                    // 7 眼白
  pal[7] = C565(8, 10, 16);                        // 8 瞳孔
  pal[8] = mix565(body, C565(255, 255, 255), 12);  // 9 鳍
}

static void drawFishOne(const Fish& f, uint32_t ms) {
  (void)ms;
  int cx = f.xq >> 4, cy = f.yq >> 4;
  // 上下起伏：正弦叠加，鱼身整体轻飘，不影响巡游目标
  cy += (sinQ((uint16_t)(f.vPh * 233 + f.phase * 37)) * (int)f.vAmp) >> 12;
  if (cy < 24) cy = 24;
  if (cy > 208) cy = 208;
  int W = f.size;
  if (W < 16) W = 16;
  int idx = f.type % 3;
  const FishSprite& sp = SPR_PAIR[idx][(f.phase >> 5) & 1];   // 摆尾约 3~4 Hz
  int H = (W * sp.h + sp.w / 2) / sp.w;
  uint16_t pal[9];
  fishPalette(idx, pal);
  drawSprite(sp, sp.rows, cx, cy, W, H, f.dir, pal);
}

static void drawFish(uint32_t ms) {
  // 小的先画，形成前后层次
  for (int pass = 0; pass < 3; pass++) {
    for (int i = 0; i < MAX_FISH; i++) {
      const Fish& f = s_fish[i];
      if (!f.size) continue;
      int tier = (f.size < 26) ? 0 : (f.size < 32 ? 1 : 2);
      if (tier != pass) continue;
      drawFishOne(f, ms);
    }
  }
}

static void drawBubbles(uint32_t ms) {
  const Palette& p = *s_pal;
  for (int i = 0; i < MAX_BUBBLES; i++) {
    Bubble& b = s_bub[i];
    if (!b.r) continue;
    int x = b.x >> 4, y = b.y >> 4;
    cv.ring(x, y, b.r, p.bubbleCol);
    if (b.r > 1) {
      cv.put(x - 1, y - 1, C565(255, 255, 255));
      cv.hspanMix(x - b.r, y, b.r * 2 + 1, p.bubbleCol, 6);
    }
  }
}

static void drawMotes(uint32_t ms) {
  for (int i = 0; i < MAX_PARTICLES; i++) {
    Mote& m = s_mote[i];
    cv.hspanMix(m.x, m.y, 1, s_pal->particle, 8);
  }
}

/* ===================== 10. 场景初始化与更新 ===================== */
static void plantInit() {
  s_plantCount = 0;
  // 左侧海藻丛
  for (int i = 0; i < 3; i++) {
    Plant& pl = s_plants[s_plantCount++];
    pl.x = 16 + i * 13;
    pl.baseY = s_sandTop[pl.x] + 2;
    pl.height = 58 + i * 20;
    pl.seg = 8;
    pl.sway = 12 + i * 3;
    pl.phase = (uint8_t)(i * 37 + 10);
    pl.kind = 0;
  }
  // 右侧海藻
  for (int i = 0; i < 2; i++) {
    Plant& pl = s_plants[s_plantCount++];
    pl.x = 196 + i * 14;
    pl.baseY = s_sandTop[pl.x] + 2;
    pl.height = 52 + i * 26;
    pl.seg = 8;
    pl.sway = 10 + i * 4;
    pl.phase = (uint8_t)(i * 61 + 120);
    pl.kind = 1;
  }
  // 中间小海葵
  Plant& an = s_plants[s_plantCount++];
  an.x = 120;
  an.baseY = s_sandTop[an.x] + 6;
  an.height = 0;
  an.seg = 1;
  an.sway = 0;
  an.phase = 40;
  an.kind = 2;
}

static void fishInit() {
  // 预先排好层次：小灯鱼在深水区，神仙鱼居中，河豚贴底
  static const uint8_t sizes[MAX_FISH] = {30, 34, 42, 38, 32, 26, 40};
  static const uint8_t types[MAX_FISH] = {0, 0, 1, 1, 2, 0, 2};
  static const uint8_t xs[MAX_FISH] = {26, 88, 142, 64, 188, 214, 110};
  static const uint8_t ys[MAX_FISH] = {168, 150, 104, 126, 164, 76, 140};
  for (int i = 0; i < MAX_FISH; i++) {
    Fish& f = s_fish[i];
    f.size = sizes[i];
    f.type = types[i];
    f.xq = (int16_t)((xs[i] + rndInt(-5, 5)) << 4);
    f.yq = (int16_t)((ys[i] + rndInt(-4, 4)) << 4);
    f.tx = rndInt(30, 210);
    f.ty = ys[i];
    f.dir = (rndNext() & 1) ? 1 : -1;
    f.phase = (uint8_t)rndInt(0, 255);
    f.wag = (uint8_t)rndInt(2, 5);
    f.speed = (uint8_t)rndInt(10, 22);            // 约 10~22 px/s，大鱼慢一点
    f.vAmp = (uint8_t)rndInt(4, 9);
    f.vPh = (uint8_t)rndInt(0, 255);
  }
}

static void bubbleInit() {
  for (int i = 0; i < MAX_BUBBLES; i++) {
    Bubble& b = s_bub[i];
    b.r = (uint8_t)rndInt(1, 3);
    b.x = (int16_t)(rndInt(20, 220) << 4);
    b.y = (int16_t)(rndInt(60, 200) << 4);
    b.phase = (uint8_t)rndInt(0, 255);
    b.spd = (uint8_t)rndInt(4, 11);
    b.pop = 0;
  }
}

static void moteInit() {
  for (int i = 0; i < MAX_PARTICLES; i++) {
    Mote& m = s_mote[i];
    m.x = (int16_t)rndInt(4, CY_SCREEN_W - 4);
    m.y = (int16_t)rndInt(20, CY_SCREEN_H - 50);
    m.spd = (uint8_t)rndInt(1, 4);
    m.phase = (uint8_t)rndInt(0, 255);
  }
}

static void sceneInit() {
  buildSandProfile();
  buildWaterGradient();
  plantInit();
  fishInit();
  bubbleInit();
  moteInit();
}

// 更新一帧的仿真状态，dtMs 是距离上一帧的毫秒数
// 挑一个新的巡游目标：优先沿当前方向继续游，前方没余地了才掉头，
// 这样鱼不会在原地反复甩头，游出一道一段的弧线。
static void fishRetarget(Fish& f) {
  int cx = f.xq >> 4;
  int margin = (int)f.size / 2 + 6;
  int left = margin;
  int right = CY_SCREEN_W - margin;

  int room = (f.dir > 0) ? (right - cx) : (cx - left);
  if (room < 70) {                       // 同向只剩一小段，掉头
    f.dir = (int8_t)-f.dir;
    room = (f.dir > 0) ? (right - cx) : (cx - left);
  }
  if (room < 24) room = 24;
  int span = 60 + rndInt(0, 60);         // 每趟游 60~120 px
  if (span > room) span = room;

  int tx = cx + f.dir * span;
  if (tx < left) tx = left;
  if (tx > right) tx = right;
  f.tx = (int16_t)tx;
  f.ty = (int16_t)rndInt(58, 168);
  f.vAmp = (uint8_t)rndInt(4, 9);        // 每趟换个起伏幅度
}

static void sceneUpdate(uint32_t ms, uint16_t dtMs) {
  if (dtMs > 120) dtMs = 120;
  // 鱼
  for (int i = 0; i < MAX_FISH; i++) {
    Fish& f = s_fish[i];
    if (!f.size) continue;
    // 水平：速度约等于 speed px/s，方向只在换目标时变
    int step = ((int)f.speed * dtMs + 32) >> 6;   // Q4 步长
    if (step < 1) step = 1;
    f.xq += (int16_t)(f.dir * step);
    // 垂直：缓慢趋近目标高度，叠加上下起伏（在绘制时叠加，见 drawFishOne）
    int vy = (f.ty - (f.yq >> 4)) >> 1;
    if (vy > 8) vy = 8;
    if (vy < -8) vy = -8;
    f.yq += (int16_t)vy;
    f.phase += (uint8_t)((f.wag * dtMs) / 40 + 1);
    f.vPh += (uint8_t)(dtMs / 10 + 2);
    // 按鱼自己的体长留边，别让大鱼被左右边缘切掉
    const int margin = (int)f.size / 2 + 6;
    int nx = f.xq >> 4;
    if (nx < margin || nx > CY_SCREEN_W - margin || abs(f.tx - nx) < 8) {
      fishRetarget(f);
    }
    if ((f.yq >> 4) < 54) f.yq = 54 << 4;
    if ((f.yq >> 4) > 168) f.yq = 168 << 4;
  }
  // 气泡
  for (int i = 0; i < MAX_BUBBLES; i++) {
    Bubble& b = s_bub[i];
    b.y -= (int16_t)(((int)b.spd * dtMs) / 6);
    b.phase += (uint8_t)(dtMs / 6 + 1);
    int wob = (sinQ((uint16_t)(b.phase * 257)) * 3) >> 12;
    int y = b.y >> 4;
    if (y <= 8) {
      b.y = (int16_t)(rndInt(190, 215) << 4);
      b.x = (int16_t)(rndInt(14, 226) << 4);
      b.r = (uint8_t)rndInt(1, 3);
      b.spd = (uint8_t)rndInt(4, 11);
    }
    b.x += (int16_t)wob;
    if ((b.x >> 4) < 6) b.x = 6 << 4;
    if ((b.x >> 4) > CY_SCREEN_W - 6) b.x = (CY_SCREEN_W - 6) << 4;
  }
  // 微粒
  for (int i = 0; i < MAX_PARTICLES; i++) {
    Mote& m = s_mote[i];
    m.y += (int16_t)((m.spd * dtMs) / 40 + 1);
    m.x += (int16_t)((sinQ((uint16_t)(m.phase * 257 + ms / 12)) * 1) >> 13);
    if (m.y > SAND_BASE - 4) {
      m.y = 16;
      m.x = (int16_t)rndInt(4, CY_SCREEN_W - 4);
    }
  }
}

/* ===================== 11. HUD 界面 ===================== */
// 三套场景的名字，屏幕上一律显示 ASCII（点阵字库只有 ASCII）
static const char* kModeName[3] = {"01 REEF", "02 ABYSS", "03 NEON"};
static const char* kModeTitle[3] = {"REEF", "ABYSS", "NEON"};

static uint32_t s_toastUntil = 0;  // 模式切换横幅的消失时刻
static uint32_t s_toastDur = 1;

static char* putCh(char* d, char c) { *d = c; return d + 1; }
static char* putStr(char* d, const char* s) { while (*s) *d++ = *s++; return d; }
static char* putDig(char* d, int v) { return putCh(d, (char)('0' + (v % 10))); }
static char* put2(char* d, int v) {  // 两位补零
  d[0] = (char)('0' + ((v / 10) % 10));
  d[1] = (char)('0' + (v % 10));
  return d + 2;
}

// 四角括线：赛博仪表盘的基本骨架
static void cornerBrackets(uint16_t col) {
  const int m = 4, a = 12;
  cv.hspan(m, m, a, col);
  cv.vspan(m, m, a, col);
  cv.hspan(CY_SCREEN_W - m - a, m, a, col);
  cv.vspan(CY_SCREEN_W - m - 1, m, a, col);
  cv.hspan(m, CY_SCREEN_H - m - 1, a, col);
  cv.vspan(m, CY_SCREEN_H - m - a, a, col);
  cv.hspan(CY_SCREEN_W - m - a, CY_SCREEN_H - m - 1, a, col);
  cv.vspan(CY_SCREEN_W - m - 1, CY_SCREEN_H - m - a, a, col);
}

// 切换模式时中央弹出的横幅
static void drawToast(uint32_t ms) {
  if (s_toastUntil == 0 || ms >= s_toastUntil) return;
  const char* t = kModeTitle[s_mode];
  int tw = cv.textW(t, 3);
  int bx = (CY_SCREEN_W - tw) / 2 - 14;
  int by = 96;
  int bw = tw + 28;
  int bh = 40;
  for (int y = by; y < by + bh; y++) cv.hspanMix(bx, y, bw, C565(0, 5, 12), 24);
  cv.frame(bx, by, bw, bh, s_pal->hudDim);
  cv.text((CY_SCREEN_W - tw) / 2, by + 7, t, s_pal->hudHot, 3);
  // 底部剩余时间进度条
  int bar = (int)((bw - 6) * (int)(s_toastUntil - ms) / (int)s_toastDur);
  if (bar > 0) cv.hspan(bx + 3, by + bh - 5, bar, s_pal->hudHot);
}

static void drawHUD(uint32_t ms) {
#if !CY_HUD
  (void)ms;
  return;                       // 关掉 HUD：标题、模式行、遥测栏、角标都不画
#endif
  const Palette* p = s_pal;
  uint16_t c = p->hud;
  uint16_t dim = p->hudDim;
  uint16_t mid = mix565(c, C565(0, 0, 0), 9);   // 次级文字：比 hudDim 亮，压得住水面反光

  cornerBrackets(dim);
  if (!s_hudOn) return;

  // 标题 + 闪烁光标
  cv.textShadow(12, 8, "CYBER AQUARIUM", c, C565(1, 6, 12), 2);
  if ((ms / 450) & 1) {
    int cx = 12 + cv.textW("CYBER AQUARIUM", 2) + 6;
    cv.rect(cx, 10, 6, 12, mix565(c, p->hudHot, 24));
  }

  // 第二行：模式名 + LIVE 呼吸点
  int y2 = 27;
  cv.text(12, y2, "MODE", mid, 1);
  cv.text(12 + 5 * 6 + 4, y2, kModeName[s_mode], c, 1);
  int pulse = (int)((sinQ((uint16_t)(ms * 3)) + 4096) >> 7);  // 0..64
  if (pulse > 32) pulse = 32;
  cv.disc(200, y2 + 3, 2, mix565(p->fishAccent[0], C565(255, 255, 255), (uint8_t)pulse));
  cv.text(207, y2, "LIVE", mid, 1);

  // 底部遥测：温度 / pH / 溶氧（缓慢漂移的假数据）
  int t10 = 246 + (int)((sinQ((uint16_t)(ms / 9)) * 12) >> 12);
  int ph100 = 724 + (int)((sinQ((uint16_t)(ms / 12 + 9000)) * 20) >> 12);
  int o2 = 96 + (int)((sinQ((uint16_t)(ms / 15 + 4000)) * 3) >> 12);
  char b[48];
  char* q = b;
  q = putStr(q, "T ");
  q = put2(q, t10 / 10); q = putCh(q, '.'); q = putDig(q, t10 % 10); q = putCh(q, 'C');
  q = putStr(q, "  PH ");
  q = putDig(q, ph100 / 100); q = putCh(q, '.'); q = put2(q, ph100 % 100);
  q = putStr(q, "  O2 ");
  q = put2(q, o2); q = putCh(q, '%');
  *q = 0;
  cv.textShadow(12, 222, b, mid, C565(1, 6, 12), 1);

  // 右下角运行时间
  uint32_t sec = ms / 1000;
  char u[12];
  q = u;
  q = put2(q, (int)((sec / 60) % 100));
  q = putCh(q, ':');
  q = put2(q, (int)(sec % 60));
  *q = 0;
  cv.text(CY_SCREEN_W - 12 - cv.textW(u, 1), 222, u, c, 1);

  drawToast(ms);
}

/* ===================== 12. 渲染管线 ===================== */
// 从上往下扫的扫描线，只有几像素高，营造“正在被渲染”的感觉
static void drawSweep(uint32_t ms) {
  const int period = 6000;
  int y = (int)((ms % (uint32_t)period) * (uint32_t)(CY_SCREEN_H + 60) / (uint32_t)period) - 30;
  for (int i = 0; i < 5; i++) {
    int yy = y - i * 3;
    if (yy < 0 || yy >= CY_SCREEN_H) continue;
    cv.hspanMix(0, yy, CY_SCREEN_W, s_pal->hud, (uint8_t)(6 - i));
  }
}

static void renderScene(uint32_t ms) {
#if CY_BLACK_WATER
  cv.clear(C565(0, 0, 0));      // 纯黑海底：不画水体渐变、光柱、水面波光
#else
  drawWater(ms);
  drawRays(ms);
  drawSurface(ms);
#endif
  drawSand(ms);
  drawRock(40, 212, 30, 16);
  drawRock(206, 214, 22, 13);
  drawRock(120, 217, 12, 8);
#if !CY_BLACK_WATER
  drawCircuits(ms);
#endif
  for (int i = 0; i < s_plantCount; i++) {
    if (s_plants[i].kind == 2) drawAnemone(s_plants[i], ms);
    else drawKelp(s_plants[i], ms);
  }
#if !CY_BLACK_WATER
  drawMotes(ms);
#endif
  drawBubbles(ms);
  drawFish(ms);
  drawHUD(ms);
  drawSweep(ms);
}

/* ===================== 13. 对外接口 ===================== */
// 换模式：换配色 + 重算水体渐变 + 弹横幅
void cySetMode(uint8_t m) {
  s_mode = (uint8_t)(m % 3);
  if (s_mode == 0) s_pal = &PAL_REEF;
  else if (s_mode == 1) s_pal = &PAL_ABYSS;
  else s_pal = &PAL_NEON;
  buildWaterGradient();
  s_toastDur = 1500;
  s_toastUntil = s_nowMs + s_toastDur;
}

void cyNextMode() { cySetMode((uint8_t)((s_mode + 1) % 3)); }

void cyToggleHud() { s_hudOn = !s_hudOn; }

uint8_t cyMode() { return s_mode; }

bool cyHudOn() { return s_hudOn; }

// 帧缓冲指针：Arduino 侧直接交给 SPI 刷屏
const uint16_t* cyFb() { return s_fb; }

void cyBegin() {
  s_nowMs = 0;
  s_frameNo = 0;
  cv.p = s_fb;
  mathInit();
  buildWaterGradient();
  buildSandProfile();
  sceneInit();
  cv.clear(0);
}

void cyFrame(uint32_t ms) {
  static uint32_t last = 0;
  uint32_t dt = ms - last;
  if (last == 0 || dt > 200) dt = 33;  // 首帧 / 卡顿后用默认步长，避免物体瞬移
  last = ms;
  s_nowMs = ms;
  sceneUpdate(ms, (uint16_t)dt);
  renderScene(ms);
  s_frameNo++;
}

#ifndef CY_HOST_BUILD
/* ===================== 14. ST7789 驱动（4 线 SPI） ===================== */
// 花屏/颜色发白可先试 TFT_INVERSION=0；闪屏则把 TFT_SPI_HZ 降到 27000000
#define TFT_INVERSION 1
// 画面转了就改这里：0=0° 1=90° 2=180° 3=270°（改完重新烧）
// 当前按原样 0°（第一次刷进去时的方向）
#define TFT_ROTATION  0

static inline void stSelect() { digitalWrite(PIN_TFT_CS, LOW); }
static inline void stDeselect() { digitalWrite(PIN_TFT_CS, HIGH); }

static void stCmd(uint8_t c) {
  digitalWrite(PIN_TFT_DC, LOW);
  stSelect();
  SPI.write(c);
  stDeselect();
}

static void stData(const uint8_t* d, size_t n) {
  if (!n) return;
  digitalWrite(PIN_TFT_DC, HIGH);
  stSelect();
  SPI.writeBytes(d, n);
  stDeselect();
}

static void stCmdData(uint8_t c, const uint8_t* d, size_t n) {
  stCmd(c);
  stData(d, n);
}

// 开窗：0x2A/0x2B 都是 16 位起止坐标
static void stWindow(uint16_t x0, uint16_t y0, uint16_t w, uint16_t h) {
  uint8_t b[4];
  uint16_t x1 = (uint16_t)(x0 + w - 1);
  uint16_t y1 = (uint16_t)(y0 + h - 1);
  b[0] = (uint8_t)(x0 >> 8); b[1] = (uint8_t)x0; b[2] = (uint8_t)(x1 >> 8); b[3] = (uint8_t)x1;
  stCmdData(0x2A, b, 4);
  b[0] = (uint8_t)(y0 >> 8); b[1] = (uint8_t)y0; b[2] = (uint8_t)(y1 >> 8); b[3] = (uint8_t)y1;
  stCmdData(0x2B, b, 4);
  stCmd(0x2C);
}

// 推像素：writePixels 内部会把每个 uint16 转成 MSB first 的字节序
static void stPush(const uint16_t* px, uint32_t count) {
  digitalWrite(PIN_TFT_DC, HIGH);
  stSelect();
  SPI.writePixels(px, count * 2);
  stDeselect();
}

static void stBlit() {
  stWindow(0, 0, CY_SCREEN_W, CY_SCREEN_H);
  stPush(s_fb, (uint32_t)CY_SCREEN_W * CY_SCREEN_H);
}

static void tftInit() {
  pinMode(PIN_TFT_CS, OUTPUT);
  pinMode(PIN_TFT_DC, OUTPUT);
  pinMode(PIN_TFT_RST, OUTPUT);
  pinMode(PIN_TFT_BLK, OUTPUT);
  digitalWrite(PIN_TFT_CS, HIGH);
  digitalWrite(PIN_TFT_BLK, LOW);  // 背光先关，避免上电白屏/花屏

  // 硬复位：ST7789 要求复位后至少 120ms 才能发命令
  digitalWrite(PIN_TFT_RST, LOW);
  delay(30);
  digitalWrite(PIN_TFT_RST, HIGH);
  delay(150);

  SPI.begin(PIN_TFT_SCLK, -1, PIN_TFT_MOSI, -1);
  SPI.beginTransaction(SPISettings(TFT_SPI_HZ, MSBFIRST, SPI_MODE0));

  uint8_t v;
  stCmd(0x01);  // 软复位
  delay(150);
  stCmd(0x11);  // 退出睡眠
  delay(150);

  // MADCTL：0x00 竖屏 / 0x60 90° / 0xC0 180° / 0xA0 270°
  { static const uint8_t kMad[4] = {0x00, 0x60, 0xC0, 0xA0};
    v = kMad[TFT_ROTATION & 3]; }
  stCmdData(0x36, &v, 1);
  v = 0x05;  stCmdData(0x3A, &v, 1);  // 65K 色 / 16bit

  const uint8_t b2[5] = {0x0C, 0x0C, 0x00, 0x33, 0x33};
  stCmdData(0xB2, b2, 5);  //  porch 设置
  v = 0x35; stCmdData(0xB7, &v, 1);  // 栅极电压
  v = 0x32; stCmdData(0xBB, &v, 1);  // VCOM
  v = 0x01; stCmdData(0xC2, &v, 1);  // VDV/VRH 使能
  v = 0x15; stCmdData(0xC3, &v, 1);  // VRH
  v = 0x20; stCmdData(0xC4, &v, 1);  // VDV
  v = 0x0F; stCmdData(0xC6, &v, 1);  // 帧率
  const uint8_t d0[2] = {0xA4, 0xA1};
  stCmdData(0xD0, d0, 2);            // 电源控制

  // 正/负 gamma（厂商例程值）
  const uint8_t gp[14] = {0xD0, 0x08, 0x0E, 0x09, 0x09, 0x05, 0x31, 0x33,
                          0x48, 0x17, 0x14, 0x15, 0x31, 0x34};
  const uint8_t gn[14] = {0xD0, 0x08, 0x0E, 0x09, 0x09, 0x05, 0x31, 0x33,
                          0x48, 0x17, 0x14, 0x15, 0x31, 0x34};
  stCmdData(0xE0, gp, 14);
  stCmdData(0xE1, gn, 14);

#if TFT_INVERSION
  stCmd(0x21);  // IPS 反显
#else
  stCmd(0x20);  // 正显
#endif
  stCmd(0x29);  // 开显示

  // 清屏，避免显示出显存里的随机内容
  stWindow(0, 0, CY_SCREEN_W, CY_SCREEN_H);
  uint16_t zero = 0;
  digitalWrite(PIN_TFT_DC, HIGH);
  stSelect();
  for (int i = 0; i < CY_SCREEN_W * CY_SCREEN_H; i++) SPI.write16(zero);
  stDeselect();
}

/* ===================== 15. 按键 / 主循环 ===================== */
static bool s_btnDown = false;
static uint32_t s_btnAt = 0;
static bool s_btnLong = false;

// 短按换场景，长按 1.2s 开关 HUD（板载 BOOT 键，低电平有效）
static void handleButton(uint32_t ms) {
  bool down = (digitalRead(PIN_BTN) == LOW);
  if (down && !s_btnDown) {
    s_btnDown = true;
    s_btnAt = ms;
    s_btnLong = false;
  } else if (down && s_btnDown && !s_btnLong && (ms - s_btnAt) > 1200) {
    s_btnLong = true;
    cyToggleHud();
  } else if (!down && s_btnDown) {
    s_btnDown = false;
    if (!s_btnLong && (ms - s_btnAt) > 30) cyNextMode();  // 30ms 消抖
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_BTN, INPUT_PULLUP);
  pinMode(PIN_STATUS_LED, OUTPUT);

  tftInit();
  cyBegin();

  // 开机画面
  cv.clear(C565(0, 0, 0));
  const char* t1 = "CYBER AQUARIUM";
  cv.textShadow((CY_SCREEN_W - cv.textW(t1, 2)) / 2, 100, t1, PAL_REEF.hud, C565(0, 8, 14), 2);
  const char* t2 = "240X240 / ESP32-C3";
  cv.text((CY_SCREEN_W - cv.textW(t2, 1)) / 2, 130, t2, PAL_REEF.hudDim, 1);
  stBlit();
  digitalWrite(PIN_TFT_BLK, HIGH);  // 点亮背光
  delay(800);
}

void loop() {
  uint32_t t0 = millis();

  handleButton(t0);
  cyFrame(t0);
  stBlit();

  digitalWrite(PIN_STATUS_LED, (t0 / 500) & 1);  // 心跳：0.5s 翻转

  uint32_t spent = millis() - t0;
  if (spent < FRAME_MS) delay(FRAME_MS - spent);
}
#endif  // CY_HOST_BUILD
