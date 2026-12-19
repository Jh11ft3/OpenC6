// ============================================================================
//  Hi · 联网天气桌面时钟 + 机器人模式
//  硬件：微雪 ESP32-C6-LCD-1.3 (ESP32-C6FH4, ST7789V2, 240x240 SPI)
//  框架：Arduino IDE + esp32 by Espressif Systems 3.0.1
//
//  依赖库（Arduino 库管理器安装）：
//    Adafruit ST7735 and ST7789 Library  (ST7789 驱动)
//    Adafruit GFX Library     ≥1.11.9 (图形核心 + FreeFonts，随 ST7789 库自动安装)
//    Adafruit BusIO                     (由上面两个库自动带出)
//    ArduinoJson                6.21.2
//    PNGdec                    1.1.6  (解码 SD 卡里的开机 PNG)
//    SPI / SD / HTTPClient / WiFi 为 ESP32 核心自带
//
//  天气数据：中国天气网 weather.com.cn（HTTP，免注册、国内访问快）
//    实况 + 五日预报来自 http://d1.weather.com.cn/weather_index/<城市码>.html
//  时间：NTP + 本地时区，无 RTC 也能断电重启后自动对时
//  开机画面：读 SD 卡根目录 BOOT.PNG 显示；无卡/无图时回退到内置 Hi 画面
//
//  BOOT 键（GPIO9）：短按 = 时钟界面 <-> 机器人模式
//                    时钟下 5 分钟无操作自动进入机器人模式
//  开机自检：WiFi / NTP / 天气调用地址 / 城市码，失败显示 SD 卡上的英文蓝屏并停机
//  机器人表情：11 种，20~40 秒轮换 + 22:00 后困 + 天气联动 + 随机眨眼
//  WiFi / 城市直接在 config.h 里改（WIFI_SSID / WIFI_PASS / CITY_CODE）
//  内存策略：机器人表情只重绘眼部区域，无整屏 framebuffer；无网络服务、无 JSON 网页。
//
//  开发板设置：ESP32C6 Dev Module / USB CDC On Boot: Enabled /
//              Flash Size: 4MB / Upload Speed: 921600
// ============================================================================

#include "config.h"
#include <Arduino.h>
#include <ctype.h>
#include <math.h>
#include <SPI.h>
#include <Adafruit_GFX.h>          // 图形核心（同时让 IDE 找到 Fonts/ 字体）
#include <Adafruit_ST7789.h>       // ST7789V2 驱动
#include <Fonts/FreeSans9pt7b.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <Fonts/FreeSansBold24pt7b.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <SD.h>
#include <PNGdec.h>
#include <time.h>

// ---------- 显示屏 ----------
// 用核心自带的 SPI 对象；先由 sketch 指定自定义引脚，Adafruit 库内部的
// SPI.begin() 无参调用会因总线已初始化而直接返回，不会覆盖引脚。
Adafruit_ST7789 tft(&SPI, TFT_CS, TFT_DC, TFT_RST);

// ---------- 城市标签（天气返回 nameen 时自动更新） ----------
char cfgLabel[20] = CITY_LABEL;

// ---------- 数据 ----------
struct WeatherData {
  bool  valid = false;
  float temp = 0, feels = 0, humidity = 0, wind = 0;  // wind 单位 km/h
  int   code = 0;                    // 中国天气网天气码
  float hi[3] = {0, 0, 0}, lo[3] = {0, 0, 0};
  int   dcode[3] = {0, 0, 0};       // 三日白天天气码
  char  desc[24] = "---";
  char  updated[8] = "--:--";       // 实况观测时间 HH:MM
} weather;

bool wifiOK = false, timeOK = false, weatherOK = false;
unsigned long lastWeather = 0, lastNtp = 0, lastClock = 0, lastWifiRetry = 0;

// ---------- 开机自检故障码（与 README.md 对照表、SD 卡蓝屏图一一对应） ----------
enum Fault : uint8_t { FAULT_NONE, FAULT_WIFI, FAULT_WEATHER, FAULT_CITY, FAULT_NTP };
enum WFail : uint8_t { WFAIL_NONE, WFAIL_API, WFAIL_CITY };   // 天气失败原因细分
uint8_t bootFault = FAULT_NONE;
uint8_t weatherFail = WFAIL_NONE;
int lastMin = -1, lastSec = -1, lastDay = -1;

// ---------- 布局常量（240x240） ----------
const int16_t LINE1 = 26, LINE2 = 112, LINE3 = 188, LINE4 = 214;

// ---------- 模式 / BOOT 键 ----------
enum Mode : uint8_t { MODE_CLOCK, MODE_ROBOT };
Mode          mode = MODE_CLOCK;
unsigned long lastActivity = 0;

volatile bool keyEdge = false;
void IRAM_ATTR bootKeyISR() { keyEdge = true; }   // ISR 只置标志，绘图/网络都在主循环
bool          keyTracking = false;
unsigned long keyDownMs = 0, lastKeyAction = 0;

// ---------- 机器人表情 ----------
enum Expr : uint8_t {
  EX_NEUTRAL, EX_HAPPY, EX_SAD, EX_SLEEPY, EX_BLINK,
  EX_WINK, EX_SURPRISED, EX_LOVE, EX_ANGRY, EX_DIZZY, EX_CURIOUS
};
Expr          expr = EX_NEUTRAL, moodExpr = EX_NEUTRAL;
unsigned long nextBlink = 0, blinkUntil = 0, nextMood = 0, moodUntil = 0, lastRobotTick = 0;

// 心情池顺序轮换（间隔仍随机），保证每个表情都看得到；const 数据放 Flash 不占 RAM
static const uint8_t MOOD_POOL[] = {
  EX_HAPPY, EX_SAD, EX_WINK, EX_SURPRISED, EX_LOVE, EX_ANGRY, EX_DIZZY, EX_CURIOUS
};
static const uint8_t MOOD_COUNT = sizeof(MOOD_POOL) / sizeof(MOOD_POOL[0]);
uint8_t moodIdx = 0;

// ============================================================================
//  背光渐显 / 渐隐
//  画面先在熄屏状态下画好，再由硬件 PWM 提亮背光，LCD 上即为标准淡入：
//  无撕裂、无闪烁、不占额外内存，黑底始终纯黑。
// ============================================================================
void setBacklightPct(int pct) {
  ledcWrite(TFT_BL, constrain(pct, 0, 100) * 1000 / 100);  // 10-bit，满量程取 1000
}

void fadeBacklight(int from, int to, uint16_t ms) {
  const int steps = FADE_STEPS;
  uint32_t gap = ms / steps;
  for (int i = 0; i <= steps; i++) {
    float t = (float)i / steps;
    float e = t * t * (3.0f - 2.0f * t);            // smoothstep：先慢、中间快、末尾缓
    setBacklightPct(from + (int)((to - from) * e + 0.5f));
    delay(gap);
  }
}

// ============================================================================
//  基础绘图工具
// ============================================================================
void printAt(int16_t x, int16_t y, const char *s, uint16_t fg, const GFXfont *font) {
  tft.setFont(font);
  tft.setTextSize(1);
  tft.setTextColor(fg, C_BG);
  tft.setCursor(x, y);
  tft.print(s);
}

uint16_t textWidth(const char *s, const GFXfont *font) {
  int16_t x1, y1;
  uint16_t w, h;
  tft.setFont(font);
  tft.setTextSize(1);
  tft.getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  return w;
}

void drawFrame() {
  tft.fillScreen(C_BG);
  tft.drawFastHLine(8, LINE1, 224, C_DIM);
  tft.drawFastHLine(8, LINE2, 224, C_DIM);
  tft.drawFastHLine(8, LINE3, 224, C_DIM);
  tft.drawFastHLine(8, LINE4, 224, C_DIM);
  printAt(8, 20, cfgLabel, C_WHITE, &FreeSans9pt7b);
}

// 右上角：天气更新时间 + 状态点（青=正常，橙=天气未更新，粉=断网）
void drawStatus() {
  tft.fillRect(176, 4, 60, 20, C_BG);
  if (weatherOK) printAt(178, 20, weather.updated, C_GRAY, &FreeSans9pt7b);
  uint16_t c = !wifiOK ? C_PINK : (weatherOK ? C_CYAN : C_ORANGE);
  tft.fillCircle(228, 14, 4, c);
}

// ============================================================================
//  天气图标（纯几何绘制，无需图片资源；以 44px 为设计基准等比缩放）
//  kind: 0晴 1少云 2阴 3雾 4雨 5雪 6雷
// ============================================================================
void drawWeatherIcon(int16_t x, int16_t y, int16_t s, uint8_t kind) {
  auto P = [s](float v) -> int16_t { return (int16_t)(v * s / 44.0f + 0.5f); };

  auto sun = [&]() {
    int16_t cx = x + P(17), cy = y + P(17);
    tft.fillCircle(cx, cy, P(9), C_ORANGE);
    for (int i = 0; i < 8; i++) {
      float a = i * 0.78539816f;
      tft.drawLine(cx + P(13) * cosf(a), cy + P(13) * sinf(a),
                    cx + P(17) * cosf(a), cy + P(17) * sinf(a), C_ORANGE);
    }
  };
  auto cloud = [&](int16_t oy) {
    tft.fillCircle(x + P(16), y + oy + P(24), P(10), C_CLOUD);
    tft.fillCircle(x + P(27), y + oy + P(21), P(12), C_CLOUD);
    tft.fillCircle(x + P(36), y + oy + P(26), P(8),  C_CLOUD);
    tft.fillRoundRect(x + P(10), y + oy + P(24), P(30), P(12), P(5), C_CLOUD);
  };

  switch (kind) {
    case 0: sun(); break;
    case 1: sun(); cloud(P(6)); break;
    case 2: cloud(0); tft.fillCircle(x + P(13), y + P(20), P(8), C_CLOUD); break;
    case 3:
      for (int i = 0; i < 3; i++)
        tft.drawFastHLine(x + P(6), y + P(16) + i * P(8), P(32), C_GRAY);
      break;
    case 4:
      cloud(0);
      for (int i = 0; i < 3; i++)
        tft.drawLine(x + P(15) + i * P(8), y + P(36),
                      x + P(11) + i * P(8), y + P(42), C_BLUE);
      break;
    case 5:
      cloud(0);
      for (int i = 0; i < 3; i++)
        tft.fillCircle(x + P(16) + i * P(8), y + P(40), P(2), C_CYAN);
      break;
    case 6:
      cloud(0);
      tft.drawLine(x + P(23), y + P(34), x + P(19), y + P(40), C_ORANGE);
      tft.drawLine(x + P(19), y + P(40), x + P(25), y + P(40), C_ORANGE);
      tft.drawLine(x + P(25), y + P(40), x + P(21), y + P(44), C_ORANGE);
      break;
  }
}

// 中国天气网天气码（weathercode 形如 d01，fa/fb 形如 "02"）
// 00晴 01多云 02阴 03阵雨 04雷阵雨 05雷阵雨伴冰雹 06雨夹雪
// 07小雨 08中雨 09大雨 10暴雨 11大暴雨 12特大暴雨
// 13阵雪 14小雪 15中雪 16大雪 17暴雪 18雾 19冻雨 20沙尘暴
// 21~25 雨量组合 26~28 雪量组合 29浮尘 30扬沙 31强沙尘暴
// 32浓雾 33霾 49强浓雾 53霾
uint8_t iconKind(int c) {
  switch (c) {
    case 0:  return 0;
    case 1:  return 1;
    case 2:  return 2;
    case 4: case 5: return 6;                                  // 雷雨
    case 6: case 13: case 14: case 15: case 16: case 17:
    case 26: case 27: case 28: return 5;                       // 雪
    case 3: case 7: case 8: case 9: case 10: case 11: case 12:
    case 19: case 21: case 22: case 23: case 24: case 25: return 4;  // 雨
    case 18: case 20: case 29: case 30: case 31: case 32:
    case 33: case 49: case 53: return 3;                       // 雾/霾/沙尘
    default: return 2;
  }
}

void weatherDesc(int c, char *out, size_t n) {
  const char *s = "UNKNOWN";
  switch (c) {
    case 0:  s = "CLEAR";          break;
    case 1:  s = "CLOUDY";         break;
    case 2:  s = "OVERCAST";       break;
    case 3:  s = "SHOWERS";        break;
    case 4:  s = "THUNDERSHOWER";  break;
    case 5:  s = "THUNDER & HAIL"; break;
    case 6:  s = "SLEET";          break;
    case 7:  s = "LIGHT RAIN";     break;
    case 8:  s = "MODERATE RAIN";  break;
    case 9:  s = "HEAVY RAIN";     break;
    case 10: s = "RAINSTORM";      break;
    case 11: s = "HEAVY STORM";    break;
    case 12: s = "SEVERE STORM";   break;
    case 13: s = "SNOW SHOWERS";   break;
    case 14: s = "LIGHT SNOW";     break;
    case 15: s = "MODERATE SNOW";  break;
    case 16: s = "HEAVY SNOW";     break;
    case 17: s = "SNOWSTORM";      break;
    case 18: s = "FOG";            break;
    case 19: s = "FREEZING RAIN";  break;
    case 20: case 31: s = "SANDSTORM";     break;
    case 21: s = "LIGHT-MOD RAIN";  break;
    case 22: s = "MOD-HEAVY RAIN";  break;
    case 23: case 24: s = "HEAVY RAIN"; break;
    case 25: s = "SEVERE STORM";    break;
    case 26: s = "LIGHT-MOD SNOW";  break;
    case 27: s = "MOD-HEAVY SNOW";  break;
    case 28: s = "SNOWSTORM";       break;
    case 29: s = "DUST";            break;
    case 30: s = "BLOWING SAND";    break;
    case 32: case 49: s = "DENSE FOG"; break;
    case 33: case 53: s = "HAZE";      break;
  }
  snprintf(out, n, "%s", s);
}

// 中国天气网不提供体感温度，用标准风寒公式按实况温度与风速估算（仅低温有风时生效）
float windChill(float t, float v) {
  if (t > 10.0f || v < 4.8f) return t;
  float p = powf(v, 0.16f);
  return 13.12f + 0.6215f * t - 11.37f * p + 0.3965f * t * p;
}

// ============================================================================
//  界面绘制
// ============================================================================
void drawSplash() {
  tft.fillScreen(C_BG);
  printAt(92, 130, "Hi", C_WHITE, &FreeSansBold24pt7b);
  const uint16_t glow[5] = {C_PINK, C_ORANGE, C_VIOLET, C_BLUE, C_CYAN};
  for (int i = 0; i < 5; i++) tft.fillCircle(98 + i * 13, 156, 4, glow[i]);
  printAt(64, 196, "HBS Intelligence", C_GRAY, &FreeSans9pt7b);
  printAt(48, 222, "Connecting WiFi...", C_GRAY, &FreeSans9pt7b);
}

// ============================================================================
//  机器人模式：纯黑底 + 两只青色圆角胶囊眼（取自参考图），无边框
//  每次表情变化只重绘 192x80 的眼部区域，无整屏 framebuffer、无额外内存
// ============================================================================
const int16_t EYE_L = 78, EYE_R = 162, EYE_Y = 118;

// 圆头粗线段：能画任意倾斜的胶囊与弧线；步进 2px，平滑且不过量
void thickLine(int16_t x1, int16_t y1, int16_t x2, int16_t y2, int16_t r, uint16_t c) {
  int steps = max(abs(x2 - x1), abs(y2 - y1)) / 2 + 1;
  for (int i = 0; i <= steps; i++) {
    float t = (float)i / steps;
    tft.fillCircle((int16_t)(x1 + (x2 - x1) * t + 0.5f),
                   (int16_t)(y1 + (y2 - y1) * t + 0.5f), r, c);
  }
}

void capsule(int16_t cx, int16_t cy, int16_t w, int16_t h, uint16_t c) {
  tft.fillRoundRect(cx - w / 2, cy - h / 2, w, h, min(w, h) / 2, c);
}

void drawRobotPanel() {
  tft.fillScreen(C_BG);                             // 纯黑底，不画面板轮廓
}

// 参数用 uint8_t：Arduino IDE 自动生成的函数原型不认识自定义 enum
void drawEyePair(uint8_t e) {
  tft.fillRect(24, 80, 192, 80, C_BG);              // 只清眼部区域
  for (int i = 0; i < 2; i++) {
    int16_t cx = i ? EYE_R : EYE_L, cy = EYE_Y;
    switch (e) {
      case EX_HAPPY: {          // 平滑上弯的笑眼 ⌒⌒（抛物线 10 段近似）
        for (int k = 0; k < 10; k++) {
          float t0 = k / 10.0f, t1 = (k + 1) / 10.0f;
          auto px = [cx](float t) { return (int16_t)(cx - 22 + 44 * t); };
          auto py = [cy](float t) { return (int16_t)(cy + 5 - 15 * (1 - (2*t-1)*(2*t-1))); };
          thickLine(px(t0), py(t0), px(t1), py(t1), 6, C_EYE);
        }
        break; }
      case EX_SAD: {            // 对称八字眼（内高外低）+ 同向淡眉
        int16_t x1 = i ? cx - 20 : cx - 22;
        int16_t x2 = i ? cx + 22 : cx + 20;
        int16_t y1 = i ? cy - 6  : cy + 6;
        int16_t y2 = i ? cy + 6  : cy - 6;
        thickLine(x1, y1, x2, y2, 8, C_EYE_GLOW);
        thickLine(x1, y1, x2, y2, 5, C_EYE);
        thickLine(i ? cx - 16 : cx - 20, i ? cy - 24 : cy - 16,
                  i ? cx + 20 : cx + 16, i ? cy - 16 : cy - 24, 2, C_DIM);
        break; }
      case EX_SLEEPY:           // 半闭 + 上眼睑
        capsule(cx, cy + 8, 52, 20, C_EYE_GLOW);
        capsule(cx, cy + 8, 44, 12, C_EYE);
        tft.drawFastHLine(cx - 24, cy - 1, 48, C_DIM);
        break;
      case EX_BLINK:            // 压成一线
        capsule(cx, cy, 46, 5, C_EYE);
        break;
      case EX_WINK:             // 单眼眨眼：左眼正常，右眼压成一线
        if (i == 0) {
          capsule(cx, cy, 52, 38, C_EYE_GLOW);
          capsule(cx, cy, 44, 30, C_EYE);
        } else capsule(cx, cy, 46, 5, C_EYE);
        break;
      case EX_SURPRISED:        // 大圆眼 + 高光
        capsule(cx, cy, 56, 56, C_EYE_GLOW);
        capsule(cx, cy, 46, 46, C_EYE);
        tft.fillCircle(cx - 9, cy - 9, 4, C_WHITE);
        break;
      case EX_LOVE: {           // 爱心眼：双圆 + 三角，外圈淡光晕
        tft.fillCircle(cx - 11, cy - 8, 14, C_EYE_GLOW);
        tft.fillCircle(cx + 11, cy - 8, 14, C_EYE_GLOW);
        tft.fillTriangle(cx - 24, cy - 5, cx + 24, cy - 5, cx, cy + 26, C_EYE_GLOW);
        tft.fillCircle(cx - 10, cy - 7, 11, C_EYE);
        tft.fillCircle(cx + 10, cy - 7, 11, C_EYE);
        tft.fillTriangle(cx - 20, cy - 5, cx + 20, cy - 5, cx, cy + 22, C_EYE);
        break; }
      case EX_ANGRY: {          // 下压斜眉（内侧低）+ 窄眼
        int16_t ya = i ? cy - 12 : cy - 24;
        int16_t yb = i ? cy - 24 : cy - 12;
        thickLine(cx - 22, ya, cx + 22, yb, 4, C_DIM);
        capsule(cx, cy + 4, 44, 18, C_EYE);
        break; }
      case EX_DIZZY: {          // X 眼：先淡光晕再亮线
        thickLine(cx - 18, cy - 16, cx + 18, cy + 16, 8, C_EYE_GLOW);
        thickLine(cx + 18, cy - 16, cx - 18, cy + 16, 8, C_EYE_GLOW);
        thickLine(cx - 18, cy - 16, cx + 18, cy + 16, 5, C_EYE);
        thickLine(cx + 18, cy - 16, cx - 18, cy + 16, 5, C_EYE);
        break; }
      case EX_CURIOUS:          // 大小眼 + 上挑眉
        if (i == 0) {
          capsule(cx, cy, 52, 38, C_EYE_GLOW);
          capsule(cx, cy, 44, 30, C_EYE);
        } else {
          capsule(cx, cy + 4, 34, 24, C_EYE_GLOW);
          capsule(cx, cy + 4, 28, 18, C_EYE);
          thickLine(cx - 18, cy - 26, cx + 18, cy - 20, 3, C_DIM);
        }
        break;
      default:                  // 原样：圆角胶囊（参考图造型）
        capsule(cx, cy, 52, 38, C_EYE_GLOW);
        capsule(cx, cy, 44, 30, C_EYE);
        break;
    }
  }
}

void updateRobotFace() {
  unsigned long now = millis();
  if (now - lastRobotTick < ROBOT_TICK_MS) return;
  lastRobotTick = now;

  struct tm ti;
  int hour = getLocalTime(&ti, 10) ? ti.tm_hour : 12;
  bool night = (hour >= SLEEPY_FROM_HOUR || hour < SLEEPY_TO_HOUR);

  Expr base;
  if (night) base = EX_SLEEPY;
  else if (now < moodUntil) base = moodExpr;         // 轮换到的临时心情
  else {
    uint8_t k = weatherOK ? iconKind(weather.code) : 2;
    base = (k <= 1) ? EX_HAPPY : (k >= 3 ? EX_SAD : EX_NEUTRAL);  // 天气联动
  }
  if (!night && now >= nextMood) {                   // 每 20~40 秒轮换一个心情，保证都看得到
    moodExpr = (Expr)MOOD_POOL[moodIdx];
    moodIdx = (moodIdx + 1) % MOOD_COUNT;
    moodUntil = now + MOOD_HOLD_MS;
    nextMood = now + random(MOOD_MIN_MS, MOOD_MAX_MS);
    base = moodExpr;
  }
  if (now >= nextBlink) {                            // 随机眨眼，夜间变慢
    blinkUntil = now + BLINK_HOLD_MS;
    nextBlink = now + random(night ? BLINK_MIN_MS * 2 : BLINK_MIN_MS,
                             night ? BLINK_MAX_MS * 2 : BLINK_MAX_MS);
  }
  Expr target = (now < blinkUntil) ? EX_BLINK : base;
  if (target != expr) {
    expr = target;
    drawEyePair(expr);
  }
}

void enterRobot() {
  mode = MODE_ROBOT;
  fadeBacklight(BACKLIGHT, 0, BOOT_FADE_OUT_MS);
  drawRobotPanel();
  expr = EX_NEUTRAL;
  drawEyePair(EX_NEUTRAL);
  nextBlink = millis() + random(BLINK_MIN_MS, BLINK_MAX_MS);
  nextMood  = millis() + random(MOOD_MIN_MS, MOOD_MAX_MS);
  lastRobotTick = millis();
  fadeBacklight(0, BACKLIGHT, BOOT_FADE_OUT_MS);
  Serial.println("[Mode] ROBOT");
}

// ============================================================================
//  开机图片：SD 卡 + PNGdec 逐行解码（与微雪官方 Video_demo 同款方案）
//  TF 卡槽与屏幕共用一条 SPI 总线，仅 CS 不同（4 vs 14），
//  因此复用 setup() 已初始化好的全局 SPI 对象，绝不重新 SPI.begin()。
// ============================================================================
static PNG pngBoot;
static File bootFile;

void *pngOpen(const char *filename, int32_t *size) {
  bootFile = SD.open(filename);
  if (!bootFile) return nullptr;
  *size = bootFile.size();
  return &bootFile;
}
void pngClose(void *handle) {
  (void)handle;
  if (bootFile) bootFile.close();
}
int32_t pngRead(PNGFILE *page, uint8_t *buf, int32_t len) {
  (void)page;
  return bootFile ? bootFile.read(buf, len) : 0;
}
int32_t pngSeek(PNGFILE *page, int32_t pos) {
  (void)page;
  return bootFile ? bootFile.seek(pos) : 0;
}
// 返回 1 继续解码；返回 0 会让 PNGdec 提前中止
int pngDraw(PNGDRAW *pDraw) {
  uint16_t line[240];
  pngBoot.getLineAsRGB565(pDraw, line, PNG_RGB565_BIG_ENDIAN, 0xffffffff);
  // BIG_ENDIAN 输出是可直接发送的字节流，按小端 uint16_t 解释需换回正确色值；
  // drawRGBBitmap 内部的 writePixels 会再做一次 endian-swap 送给 ST7789。
  for (int i = 0; i < pDraw->iWidth; i++)
    line[i] = (line[i] >> 8) | (line[i] << 8);
  tft.drawRGBBitmap(0, pDraw->y, line, pDraw->iWidth, 1);
  return 1;
}

// 通用：把 SD 卡上的 240x240 PNG 解码到整屏（开机图 / 蓝屏共用同一套解码器）
bool showSdPng(const char *path) {
  // format_if_empty=false：避免误格式化已有内容的卡
  if (!SD.begin(SD_CS, SPI, SD_SPI_SPEED, "/sd", 5, false)) {
    Serial.println("[SD] SD init failed");
    return false;
  }
  if (SD.cardType() == CARD_NONE || !SD.exists(path)) {
    Serial.printf("[SD] no card or %s missing\n", path);
    SD.end();
    return false;
  }
  int16_t rc = pngBoot.open(path, pngOpen, pngClose, pngRead, pngSeek, pngDraw);
  if (rc != PNG_SUCCESS) {
    Serial.printf("[SD] PNG open error %d\n", rc);
    SD.end();
    return false;
  }
  int w = pngBoot.getWidth(), h = pngBoot.getHeight();
  if (w > 240 || h > 240) {
    Serial.printf("[SD] PNG too large %dx%d (need <=240x240)\n", w, h);
    pngBoot.close();
    SD.end();
    return false;
  }
  tft.fillScreen(C_BG);
  uint32_t t0 = millis();
  rc = pngBoot.decode(NULL, 0);
  pngBoot.close();
  SD.end();                    // 只注销 VFS，不会关闭 TFT 共用的 SPI 总线
  if (rc != PNG_SUCCESS) {
    Serial.printf("[SD] PNG decode error %d\n", rc);
    return false;
  }
  Serial.printf("[SD] PNG %s %dx%d shown in %lu ms\n", path, w, h, millis() - t0);
  return true;
}

bool showBootImage() { return showSdPng(BOOT_IMAGE); }

void drawClock() {
  struct tm ti;
  if (!getLocalTime(&ti, 10)) {
    printAt(8, 80, "--:--", C_WHITE, &FreeSansBold24pt7b);
    return;
  }
  if (ti.tm_sec != lastSec) {
    tft.fillRect(186, 44, 48, 38, C_BG);
    char ss[4];
    snprintf(ss, sizeof(ss), "%02d", ti.tm_sec);
    printAt(194, 80, ss, C_CYAN, &FreeSansBold12pt7b);
    lastSec = ti.tm_sec;
  }
  if (ti.tm_min != lastMin || ti.tm_mday != lastDay) {
    tft.fillRect(8, 44, 176, 38, C_BG);
    char hm[8];
    snprintf(hm, sizeof(hm), "%02d:%02d", ti.tm_hour, ti.tm_min);
    printAt(8, 80, hm, C_WHITE, &FreeSansBold24pt7b);

    tft.fillRect(8, 90, 224, 18, C_BG);
    char d[32];
    strftime(d, sizeof(d), "%a, %d %b %Y", &ti);
    for (char *p = d; *p; ++p) *p = toupper((unsigned char)*p);
    printAt(8, 104, d, C_GRAY, &FreeSans9pt7b);
    lastMin = ti.tm_min;
    lastDay = ti.tm_mday;
  }
}

void drawWeather() {
  // 主区：图标 + 大温度 + 体感
  tft.fillRect(8, 114, 224, 72, C_BG);
  drawWeatherIcon(10, 118, 44, iconKind(weather.code));

  char t[10];
  snprintf(t, sizeof(t), "%.0f", weather.temp);
  printAt(64, 162, t, C_WHITE, &FreeSansBold24pt7b);
  uint16_t tw = textWidth(t, &FreeSansBold24pt7b);
  int16_t dx = 64 + tw + 6;
  tft.fillCircle(dx + 3, 136, 3, C_ORANGE);          // 度符号
  printAt(dx + 10, 158, "C", C_ORANGE, &FreeSans9pt7b);
  char feel[20];
  snprintf(feel, sizeof(feel), "FEELS %.0fC", weather.feels);
  printAt(64, 180, feel, C_GRAY, &FreeSans9pt7b);

  // 描述行
  tft.fillRect(8, 192, 224, 18, C_BG);
  printAt(8, 206, weather.desc, C_CYAN, &FreeSans9pt7b);
  char extra[24];
  snprintf(extra, sizeof(extra), "RH%.0f  W%.0f", weather.humidity, weather.wind);
  printAt(158, 206, extra, C_GRAY, &FreeSans9pt7b);

  // 三日高低温（含小图标）
  tft.fillRect(8, 216, 224, 22, C_BG);
  for (int i = 0; i < 3; i++) {
    int16_t cx = 8 + i * 76;
    drawWeatherIcon(cx + 2, 216, 14, iconKind(weather.dcode[i]));
    char hl[16];
    snprintf(hl, sizeof(hl), "%.0f/%.0f", weather.hi[i], weather.lo[i]);
    printAt(cx + 26, 232, hl, (i == 0) ? C_WHITE : C_GRAY, &FreeSans9pt7b);
  }
}

void drawWeatherError() {
  tft.fillRect(8, 192, 224, 18, C_BG);
  printAt(8, 206, "WEATHER OFFLINE", C_PINK, &FreeSans9pt7b);
  printAt(158, 206, "RETRY IN 5M", C_GRAY, &FreeSans9pt7b);
}

// ============================================================================
//  网络
// ============================================================================
bool connectWifi() {
  Serial.printf("[WiFi] connecting to %s ...\n", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.disconnect(true);
  delay(200);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long t = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t < WIFI_TIMEOUT_MS) delay(300);
  bool ok = WiFi.status() == WL_CONNECTED;
  Serial.printf("[WiFi] %s  IP=%s\n", ok ? "OK" : "FAILED",
                ok ? WiFi.localIP().toString().c_str() : "-");
  return ok;
}

bool syncTime() {
  Serial.println("[NTP] sync ...");
  configTime(GMT_OFFSET, 0, NTP1, NTP2, NTP3);
  struct tm ti;
  for (int i = 0; i < 20; i++) {
    if (getLocalTime(&ti, 500)) {
      Serial.printf("[NTP] OK  %04d-%02d-%02d %02d:%02d:%02d\n",
                    ti.tm_year + 1900, ti.tm_mon + 1, ti.tm_mday,
                    ti.tm_hour, ti.tm_min, ti.tm_sec);
      return true;
    }
    delay(500);
  }
  Serial.println("[NTP] FAILED");
  return false;
}

// 响应是多个 "var xxx ={...};" 拼接，不是单个 JSON。
// 按花括号配对截出指定变量后的第一个完整 JSON 对象，再交给 ArduinoJson。
String extractJson(const String &s, const char *marker) {
  int p = s.indexOf(marker);
  if (p < 0) return "";
  p = s.indexOf('{', p);
  if (p < 0) return "";
  int depth = 0;
  bool inStr = false;
  for (int i = p; i < (int)s.length(); i++) {
    char c = s[i];
    if (inStr) {
      if (c == '\\') { i++; continue; }   // 跳过转义字符，如 "5km\/h"
      if (c == '"') inStr = false;
    } else {
      if (c == '"') inStr = true;
      else if (c == '{') depth++;
      else if (c == '}' && --depth == 0) return s.substring(p, i + 1);
    }
  }
  return "";
}

bool fetchWeather() {
  weatherFail = WFAIL_NONE;
  if (WiFi.status() != WL_CONNECTED) { weatherFail = WFAIL_API; return false; }

  // 调用地址由 config.h 的 WEATHER_HOST / WEATHER_PATH 拼出；填错 → 0xC602 蓝屏
  // _= 是防缓存参数，用 NTP 时间生成 13 位毫秒时间戳
  String url = String("http://") + WEATHER_HOST + WEATHER_PATH + CITY_CODE +
               ".html?_=" + String((unsigned long)time(nullptr)) + "000";

  WiFiClient client;
  client.setTimeout(HTTP_TIMEOUT_MS);   // Stream::setTimeout 单位是毫秒
  HTTPClient http;
  if (!http.begin(client, url)) {
    Serial.println("[Weather] begin failed");
    weatherFail = WFAIL_API;
    return false;
  }
  http.setTimeout(HTTP_TIMEOUT_MS);
  // 实测：Referer 与 Mozilla 系 UA 缺任意一个都会返回 403
  http.addHeader("Referer", WEATHER_REFERER);
  http.setUserAgent("Mozilla/5.0 (compatible; HiWeatherClock/1.0)");

  int httpCode = http.GET();
  if (httpCode != HTTP_CODE_OK) {
    Serial.printf("[Weather] HTTP %d\n", httpCode);
    http.end();
    weatherFail = WFAIL_API;
    return false;
  }
  String payload = http.getString();
  http.end();
  if (payload.length() < 200) {
    Serial.println("[Weather] empty payload");
    weatherFail = WFAIL_API;
    return false;
  }

  // 区分"调用地址错"与"城市码不存在"：
  //   页面里完全没有天气变量 → 地址填错（返回的是别的页面）
  //   有天气变量但缺实况/城市不符 → 城市码不存在
  bool hasSK = payload.indexOf("var dataSK") >= 0;
  bool hasFC = payload.indexOf("var fc") >= 0;
  if (!hasSK && !hasFC) {
    Serial.println("[Weather] no weather variables in response");
    weatherFail = WFAIL_API;
    return false;
  }

  // ---- 实况 dataSK：温度/湿度/风速/天气码/观测时间 ----
  String sk = extractJson(payload, "var dataSK");
  if (!sk.length()) { Serial.println("[Weather] dataSK missing"); weatherFail = WFAIL_CITY; return false; }
  DynamicJsonDocument docSK(1024);
  DeserializationError err = deserializeJson(docSK, sk);
  if (err) {
    Serial.printf("[Weather] dataSK JSON: %s\n", err.c_str());
    weatherFail = WFAIL_API;
    return false;
  }
  String city = docSK["city"] | "";
  if (city.length() && city != CITY_CODE) {
    Serial.printf("[Weather] city mismatch: %s\n", city.c_str());
    weatherFail = WFAIL_CITY;
    return false;
  }
  weather.temp     = atof(docSK["temp"] | "0");   // "-1.2"
  weather.humidity = atof(docSK["SD"]   | "0");   // "40%"
  weather.wind     = atof(docSK["wse"]  | "0");   // "5km/h"
  const char *wc = docSK["weathercode"] | "d00";  // "d01" / "n02"
  weather.code = atoi(wc[0] == 'd' || wc[0] == 'n' ? wc + 1 : wc);
  weather.feels = windChill(weather.temp, weather.wind);
  weatherDesc(weather.code, weather.desc, sizeof(weather.desc));
  snprintf(weather.updated, sizeof(weather.updated), "%s", docSK["time"] | "--:--");

  // ---- 五日预报 fc.f[]：取前三天的最高温/最低温/白天天气码 ----
  String fc = extractJson(payload, "var fc");
  if (!fc.length()) { Serial.println("[Weather] fc missing"); weatherFail = WFAIL_CITY; return false; }
  DynamicJsonDocument docFC(4096);
  DeserializationError err2 = deserializeJson(docFC, fc);
  if (err2) {
    Serial.printf("[Weather] fc JSON: %s\n", err2.c_str());
    weatherFail = WFAIL_API;
    return false;
  }
  JsonArray f = docFC["f"].as<JsonArray>();
  for (int i = 0; i < 3; i++) {
    if (i < (int)f.size()) {
      weather.hi[i]    = atof(f[i]["fc"] | "0");   // 最高温，如 "0" / "-4"
      weather.lo[i]    = atof(f[i]["fd"] | "0");   // 最低温
      weather.dcode[i] = atoi(f[i]["fa"] | "0");   // 白天天气码，如 "02"
    } else {
      weather.hi[i] = weather.lo[i] = 0;
      weather.dcode[i] = 2;
    }
  }

  // 中国天气网返回 nameen（如 "tianjin"），自动更新屏幕城市标签，
  // 这样自定义 9 位城市代码也能显示正确名称，无需内置城市名表
  const char *ne = docSK["nameen"] | "";
  if (*ne) {
    uint8_t n = 0;
    for (; ne[n] && n < sizeof(cfgLabel) - 1; n++)
      cfgLabel[n] = toupper((unsigned char)ne[n]);
    cfgLabel[n] = '\0';
  }

  weather.valid = true;
  Serial.printf("[Weather] OK  %s  %.1fC(feels %.1f)  code=%02d %s  RH%.0f%%  %.1fkm/h  %s\n",
                cfgLabel, weather.temp, weather.feels, weather.code, weather.desc,
                weather.humidity, weather.wind, weather.updated);
  Serial.printf("[Weather] 3d: %.0f/%.0f  %.0f/%.0f  %.0f/%.0f\n",
                weather.hi[0], weather.lo[0], weather.hi[1], weather.lo[1],
                weather.hi[2], weather.lo[2]);
  return true;
}

// ============================================================================
//  模式切换 / BOOT 键
// ============================================================================
void redrawClock() {
  fadeBacklight(BACKLIGHT, 0, BOOT_FADE_OUT_MS);
  lastMin = lastSec = lastDay = -1;      // 强制时钟区全量重绘
  drawFrame();
  drawStatus();
  drawClock();
  if (weatherOK) drawWeather();
  else drawWeatherError();
  fadeBacklight(0, BACKLIGHT, BOOT_FADE_OUT_MS);
}

void enterClock() {
  mode = MODE_CLOCK;
  lastActivity = millis();
  redrawClock();
  Serial.println("[Mode] CLOCK");
}

// 天气刷新后仅在时钟模式更新界面；机器人模式靠天气联动表情，无需绘制
void refreshWeatherUI() {
  if (mode != MODE_CLOCK) return;
  // 不能用 drawFrame()（内含 fillScreen 会清掉时钟数字），只重绘城市标签区
  tft.fillRect(8, 4, 160, 20, C_BG);
  printAt(8, 20, cfgLabel, C_WHITE, &FreeSans9pt7b);
  if (weatherOK) drawWeather();
  else drawWeatherError();
  drawStatus();
}

void handleBootKey() {
  unsigned long now = millis();
  if (keyEdge) {
    keyEdge = false;
    if (!keyTracking && digitalRead(BOOT_KEY_PIN) == LOW) {
      keyTracking = true;
      keyDownMs = now;
    }
  }
  if (!keyTracking) return;
  unsigned long held = now - keyDownMs;
  if (digitalRead(BOOT_KEY_PIN) == HIGH) {          // 已松开
    keyTracking = false;
    if (held >= KEY_DEBOUNCE_MS && now - lastKeyAction >= 250) {
      lastKeyAction = now;
      lastActivity = now;
      if (mode == MODE_CLOCK) enterRobot();
      else enterClock();
    }
  }
}

// ============================================================================
//  开机自检 + 英文蓝屏
//  自检失败时按故障代码读取 SD 卡上对应蓝屏 PNG，直接显示并停机；
//  运行过程中的天气刷新失败仍按原策略重试，不触发蓝屏。
// ============================================================================
bool runSelfTest() {
  Serial.println("[SelfTest] start ...");
  wifiOK = connectWifi();
  if (!wifiOK) { bootFault = FAULT_WIFI; return false; }
  timeOK = syncTime();
  if (!timeOK) { bootFault = FAULT_NTP; return false; }
  weatherOK = fetchWeather();
  if (!weatherOK) {
    bootFault = (weatherFail == WFAIL_CITY) ? FAULT_CITY : FAULT_WEATHER;
    return false;
  }
  Serial.println("[SelfTest] PASS");
  return true;
}

// 无 SD 卡 / 蓝屏图缺失时的兜底：纯蓝底 + 故障代码，避免黑屏无提示
void drawBlueScreenFallback(const char *code) {
  uint16_t blue = C565(0x18, 0x74, 0xD9);
  tft.fillScreen(blue);
  printAt(24, 90,  "Your device ran into a problem", C_WHITE, &FreeSans9pt7b);
  printAt(24, 116, "and needs to restart.", C_WHITE, &FreeSans9pt7b);
  printAt(24, 150, "Stop code:", C_WHITE, &FreeSans9pt7b);
  printAt(24, 176, code, C_WHITE, &FreeSansBold12pt7b);
  printAt(12, 216, "jh11ft3.github.io/openc6", C_WHITE, &FreeSans9pt7b);
}

void showBlueScreen() {
  const char *path, *code;
  switch (bootFault) {
    case FAULT_WIFI:    path = BSOD_WIFI;    code = "0xC601"; break;
    case FAULT_WEATHER: path = BSOD_WEATHER; code = "0xC602"; break;
    case FAULT_CITY:    path = BSOD_CITY;    code = "0xC603"; break;
    default:            path = BSOD_NTP;     code = "0xC604"; break;
  }
  Serial.printf("[SelfTest] FAILED %s -> %s\n", code, path);
  fadeBacklight(BACKLIGHT, 0, BOOT_FADE_OUT_MS);   // 熄屏换图，无闪烁
  if (!showSdPng(path)) drawBlueScreenFallback(code);
  fadeBacklight(0, BACKLIGHT, BOOT_FADE_IN_MS);
  Serial.println("[SelfTest] halted; fix config.h / network, then reset");
  while (true) delay(1000);                        // 停机，等待复位
}

// ============================================================================
//  setup / loop
// ============================================================================
void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\n=== Hi Weather Clock + Robot ===");
  Serial.printf("[Info] Free heap: %u bytes\n", ESP.getFreeHeap());

  // 背光（官方示例同款 PWM 配置）；开机先熄屏，画面画好后再渐显
  ledcAttach(TFT_BL, 1000, 10);
  setBacklightPct(0);

  SPI.begin(TFT_SCK, TFT_MISO, TFT_MOSI, TFT_CS);
  tft.init(240, 240, SPI_MODE0);
  tft.setSPISpeed(SPI_SPEED);
  // rotation=2 时 MADCTL=0x00 且行列偏移为 0，与微雪官方初始化等效
  tft.setRotation(TFT_ROTATION);

  pinMode(BOOT_KEY_PIN, INPUT_PULLUP);   // 官方同款：按下为 LOW
  attachInterrupt(digitalPinToInterrupt(BOOT_KEY_PIN), bootKeyISR, FALLING);

  // 熄屏状态下解码并显示开机图片；无卡/无图时回退到内置 Hi 画面
  if (!showBootImage()) drawSplash();
  fadeBacklight(0, BACKLIGHT, BOOT_FADE_IN_MS);
  delay(BOOT_SHOW_MS);                  // 停留（联网期间画面继续保持）

  // 开机自检：WiFi → NTP → 天气；任一步失败即显示英文蓝屏并停机
  if (!runSelfTest()) showBlueScreen();

  lastWeather = lastNtp = lastActivity = millis();

  // 淡出 → 熄屏重绘时钟界面 → 淡入，避免从开机图硬切
  fadeBacklight(BACKLIGHT, 0, BOOT_FADE_OUT_MS);
  lastMin = lastSec = lastDay = -1;
  drawFrame();
  drawStatus();
  drawClock();
  if (weatherOK) drawWeather();
  else drawWeatherError();
  fadeBacklight(0, BACKLIGHT, BOOT_FADE_OUT_MS);
  Serial.println("[Mode] CLOCK");
}

void loop() {
  unsigned long now = millis();
  handleBootKey();

  if (mode == MODE_ROBOT) updateRobotFace();
  else if (now - lastActivity >= IDLE_TO_ROBOT_MS) enterRobot();   // 5 分钟待机

  // WiFi 掉线自动重连（节流，避免频繁阻塞）
  if (WiFi.status() != WL_CONNECTED) {
    if (wifiOK || now - lastWifiRetry > WIFI_RETRY_MS) {
      lastWifiRetry = now;
      wifiOK = false;
      if (mode == MODE_CLOCK) drawStatus();
      if (connectWifi()) {
        wifiOK = true;
        timeOK = syncTime();
        lastNtp = now;
        if (mode == MODE_CLOCK) drawStatus();
      }
    }
  } else if (!wifiOK) {
    wifiOK = true;
    if (mode == MODE_CLOCK) drawStatus();
  }

  // 每秒刷新时钟（只在时钟界面绘制）
  if (mode == MODE_CLOCK && now - lastClock >= 1000) {
    lastClock = now;
    drawClock();
  }

  // 定期重新对时
  if (wifiOK && now - lastNtp >= NTP_INTERVAL_MS) {
    lastNtp = now;
    syncTime();
  }

  // 定期更新天气：成功按 30 分钟，失败按 5 分钟重试；机器人模式仍后台更新供表情联动
  unsigned long interval = weatherOK ? WEATHER_INTERVAL_MS : WEATHER_RETRY_MS;
  if (wifiOK && now - lastWeather >= interval) {
    lastWeather = now;
    weatherOK = fetchWeather();
    refreshWeatherUI();
  }
}
