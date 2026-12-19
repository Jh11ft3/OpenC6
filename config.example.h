#pragma once
// ============================================================
//  config.example.h —— 脱敏配置模板
//  用法：复制为 config.h，按 README.md 第 4 节填写自己的配置。
//  config.h 已被 .gitignore 忽略，请勿把真实 WiFi 密码提交到公开仓库。
//
//  Hi · 天气时钟 + 机器人模式
//  硬件：微雪 ESP32-C6-LCD-1.3 (ESP32-C6FH4 / ST7789V2 / 240x240)
//  文档与故障代码对照：https://jh11ft3.github.io/openc6
// ============================================================

// ################################################################
// #  用户配置区 —— 只改这一段，保存后重新编译烧录即可
// #  改错会在开机自检时显示英文蓝屏，代码含义见 README.md
// ################################################################

// --- WiFi（仅 2.4GHz；连不上 → 0xC601 蓝屏）---
#define WIFI_SSID   "YOUR_WIFI_SSID"
#define WIFI_PASS   "YOUR_WIFI_PASSWORD"

// --- 城市（中国天气网 9 位城市码；不存在 → 0xC603 蓝屏）---
#define CITY_CODE   "101030100"     // 天津
#define CITY_LABEL  "TIANJIN"       // 仅在天气未拉取时显示的占位标签

// --- 天气调用地址（拼成 http://<HOST><PATH><城市码>.html?_=<时间戳>）---
//     填错 → 0xC602 蓝屏；Referer 与 UA 由中国天气网要求，勿删
#define WEATHER_HOST    "d1.weather.com.cn"
#define WEATHER_PATH    "/weather_index/"
#define WEATHER_REFERER "http://www.weather.com.cn/"

// --- 时区 / NTP（校时失败 → 0xC604 蓝屏）---
#define GMT_OFFSET  (8 * 3600)      // 东八区，单位秒
#define NTP1        "ntp.aliyun.com"
#define NTP2        "ntp.tencent.com"
#define NTP3        "pool.ntp.org"

// ################################################################
// #  以下为高级设置，一般不用改
// ################################################################

// ---------- 刷新周期 ----------
#define WEATHER_INTERVAL_MS  (30UL * 60UL * 1000UL)
#define WEATHER_RETRY_MS     (5UL * 60UL * 1000UL)
#define NTP_INTERVAL_MS      (6UL * 60UL * 60UL * 1000UL)
#define WIFI_RETRY_MS        (30UL * 1000UL)
#define WIFI_TIMEOUT_MS      15000
#define HTTP_TIMEOUT_MS      12000

// ---------- 硬件引脚（与微雪官方 Display_ST7789.h 一致，勿改） ----------
#define TFT_MISO   5
#define TFT_MOSI   6
#define TFT_SCK    7
#define TFT_CS     14
#define TFT_DC     15
#define TFT_RST    21
#define TFT_BL     22
#define SPI_SPEED  80000000      // 花屏可降到 40000000
#define BACKLIGHT  100           // 0-100
#define TFT_ROTATION 2           // 对应官方 MADCTL 0x00；若画面倒置改成 0

// ---------- BOOT 键 / 模式（GPIO9 与官方 LVGL_Video.cpp 一致） ----------
#define BOOT_KEY_PIN       9
#define KEY_DEBOUNCE_MS    60
#define IDLE_TO_ROBOT_MS   (5UL * 60UL * 1000UL)    // 时钟模式无操作 5 分钟自动待机

// ---------- 机器人表情节奏 ----------
#define BLINK_MIN_MS  3000
#define BLINK_MAX_MS  7000
#define BLINK_HOLD_MS 150
#define MOOD_MIN_MS   20000
#define MOOD_MAX_MS   40000
#define MOOD_HOLD_MS  2600
#define SLEEPY_FROM_HOUR 22                         // 22:00 起困了
#define SLEEPY_TO_HOUR   6                          // 06:00 前也算困
#define ROBOT_TICK_MS 60                            // 表情检查节流

// ---------- SD 卡开机图片（板载 TF 卡槽，与屏幕共用 SPI 总线） ----------
#define SD_CS        4
#define SD_SPI_SPEED 80000000
#define BOOT_IMAGE   "/BOOT.PNG"
#define BOOT_FADE_IN_MS   900
#define BOOT_SHOW_MS      2500
#define BOOT_FADE_OUT_MS  450
#define FADE_STEPS        32

// ---------- 开机自检蓝屏（SD 卡根目录，按故障代码选图，8.3 短名） ----------
#define BSOD_WIFI     "/BSOD01.PNG"    // 0xC601 · 网络不能连接
#define BSOD_WEATHER  "/BSOD02.PNG"    // 0xC602 · 天气调用地址填写错误
#define BSOD_CITY     "/BSOD03.PNG"    // 0xC603 · 城市码不存在
#define BSOD_NTP      "/BSOD04.PNG"    // 0xC604 · NTP 校验时间错误

// ---------- 颜色（RGB565） ----------
#define C565(r, g, b) ((uint16_t)((((uint16_t)(r) & 0xF8) << 8) | \
                                   (((uint16_t)(g) & 0xFC) << 3) | \
                                   ((uint16_t)(b) >> 3)))
#define C_BG      C565(0x00, 0x00, 0x00)
#define C_WHITE   C565(0xF5, 0xF5, 0xF7)
#define C_GRAY    C565(0x86, 0x86, 0x8B)
#define C_DIM     C565(0x3A, 0x3A, 0x40)
#define C_CLOUD   C565(0xB0, 0xB0, 0xB8)
#define C_PINK    C565(0xFF, 0x37, 0x5F)
#define C_ORANGE  C565(0xFF, 0x9F, 0x0A)
#define C_VIOLET  C565(0xBF, 0x5A, 0xF2)
#define C_BLUE    C565(0x0A, 0x84, 0xFF)
#define C_CYAN    C565(0x64, 0xD2, 0xFF)
#define C_EYE       C565(0x28, 0xD8, 0xE8)   // 参考图里的青色眼睛
#define C_EYE_GLOW  C565(0x0C, 0x3C, 0x48)   // 眼睛外圈极淡光晕
