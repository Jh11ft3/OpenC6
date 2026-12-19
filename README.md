# Open C6 · Hi 天气时钟

基于 **微雪 ESP32-C6-LCD-1.3**（ESP32-C6FH4 / ST7789V2 / 240×240）的联网天气桌面时钟，带开机图片渐显、机器人模式与开机自检蓝屏。

- 文档站：<https://jh11ft3.github.io/openc6>
- 仓库：<https://github.com/jh11ft3/openc6>
- 许可：MIT

## 功能一览

| 功能 | 说明 |
| --- | --- |
| 天气时钟 | 中国天气网实况 + 三日预报、体感温度、NTP 自动对时 |
| 开机画面 | 读 SD 卡 `BOOT.PNG`，背光 smoothstep 渐显 / 渐隐 |
| 机器人模式 | 11 种表情，20~40 秒轮换；22:00 后犯困，天气联动心情，随机眨眼 |
| BOOT 键 | 短按切换「时钟 ↔ 机器人」；时钟下 5 分钟无操作自动进入机器人模式 |
| 开机自检蓝屏 | WiFi / NTP / 天气地址 / 城市码出错时显示英文蓝屏并停机，附故障代码与二维码 |
| 低内存 | 无整屏 framebuffer，网页/大 JSON 全不参与，RAM 占用约 25% |

## 硬件与物料

- 微雪 `ESP32-C6-LCD-1.3` 开发板（板载 TF 卡槽）
- MicroSD 卡，**FAT32 / MS-DOS (FAT)** 格式（ExFAT、APFS 不行）
- USB Type-C 数据线、2.4GHz WiFi

---

## 1. 安装 Arduino IDE

1. 到 <https://www.arduino.cc/en/software> 下载并安装 **Arduino IDE 2.x**。
2. 建议把本工程放在**纯英文路径**（例如 `C:\WeatherClock\WeatherClock\`），中文路径会让 esp32 核心的预构建钩子报错。
3. 打开 `WeatherClock.ino`，IDE 会自动把同目录的 `config.h`、`partitions.csv` 作为附属文件加载。

## 2. 开发板管理器（装核心）

1. **文件 → 首选项**（Windows：`文件 → 首选项`；macOS：`Arduino IDE → Settings`），在「附加开发板管理器网址」里填：
   ```
   https://espressif.github.io/arduino-esp32/package_esp32_index.json
   ```
2. **工具 → 开发板 → 开发板管理器…**（或左侧「开发板管理器」图标），搜索 `esp32`，安装 **esp32 by Espressif Systems 3.0.1**（3.0.0 也可）。
   > ⚠️ 不要用国内定制的 `3.0.0-cn`：它编译出的固件异常庞大（约 3.16MB，装不进 1.25MB 的 app 分区），且在中文 Windows 上会报 `cmd /c if EXIST ... COPY` 预构建钩子错误。
3. **工具 → 开发板 → esp32 → ESP32C6 Dev Module**。
4. 「工具」菜单按下表设置：

   | 菜单项 | 值 |
   | --- | --- |
   | USB CDC On Boot | Enabled（串口监视器用） |
   | Flash Size | 4MB |
   | Partition Scheme | **Custom**（使用工程自带 `partitions.csv`，app 3.875MB；官方核心下选默认 1.2MB 也能装下） |
   | Upload Speed | 921600 |
   | 端口 | 板子对应的 COMx / /dev/cu.usbmodemxxx |

## 3. 库管理器（添加库）

打开 **工具 → 管理库…**（或左侧「库管理器」图标），逐个搜索并安装：

| 库名 | 版本 | 备注 |
| --- | --- | --- |
| Adafruit ST7735 and ST7789 Library | 最新 | ST7789V2 驱动 |
| Adafruit GFX Library | ≥1.11.9 | 一般会随上面的库自动带出 |
| Adafruit BusIO | 最新 | 自动带出 |
| ArduinoJson | 6.21.2 | 天气 JSON 解析 |
| PNGdec | 1.1.6 | 解码 SD 卡 PNG |

`SPI / SD / HTTPClient / WiFi / Preferences / time` 等由 esp32 核心自带，无需安装。

**另一种添加方式**：若拿到的是 `.zip` 库，用 **项目 → 包含库 → 添加 .ZIP 库…**（旧版叫「加载库 → 添加 .ZIP 库」）导入即可。

## 4. ★ 修改 `config.h`（用户自己配置）

**这是唯一需要你动手改代码的地方**：打开 `config.h`，只改顶部的「用户配置区」，保存后重新编译烧录。若从 GitHub clone 得到工程（仓库不含 `config.h`），先执行 `cp config.example.h config.h` 再修改。

```cpp
#define WIFI_SSID   "你的WiFi名称"     // 仅 2.4GHz
#define WIFI_PASS   "你的WiFi密码"
#define CITY_CODE   "101030100"        // 中国天气网 9 位城市码，天津
#define CITY_LABEL  "TIANJIN"          // 天气未拉取时的占位标签

#define WEATHER_HOST    "d1.weather.com.cn"   // 天气调用地址（主机）
#define WEATHER_PATH    "/weather_index/"     // 天气调用地址（路径）
#define WEATHER_REFERER "http://www.weather.com.cn/"

#define GMT_OFFSET  (8 * 3600)        // 东八区，秒
#define NTP1 ... NTP3                 // NTP 服务器
```

- 城市码可在 <http://www.weather.com.cn/> 查到（如北京 `101010100`、上海 `101020100`）。天气拉取成功后屏幕城市名会用接口返回的 `nameen` 自动更新，不必手改 `CITY_LABEL`。
- `WEATHER_REFERER` 和代码里的 Mozilla 系 User-Agent 缺任意一个，中国天气网都会返回 403，请勿删除。
- **改错不用怕**：开机自检会显示英文蓝屏并给出故障代码，对照下表排查即可。

> 🔒 **隐私提醒**：`config.h` 里有你的真实 WiFi 密码，已被 `.gitignore` 忽略，**不要提交到公开仓库**。仓库中提供脱敏的 `config.example.h`，clone 后执行 `cp config.example.h config.h` 再填写自己的配置。

## 5. 准备 SD 卡

1. 用 **FAT32 / MS-DOS (FAT)** 格式化 MicroSD 卡（macOS「磁盘工具」选 MS-DOS (FAT)；iPad/iPhone 抹掉时同样选 MS-DOS (FAT)）。
2. 把 `SD_Card/` 目录下**所有** `.PNG` 拷到卡**根目录**，插入开发板 TF 卡槽。

| 文件 | 作用 |
| --- | --- |
| `BOOT.PNG` | 开机图片（渐显） |
| `BSOD01.PNG` ~ `BSOD04.PNG` | 4 种故障对应的英文蓝屏 |
| `QR.PNG` | 独立二维码图片（备用 / 文档用，代码不读取） |

所有图片均为 **240×240、8-bit RGB、非隔行 PNG**，由 PNGdec 逐行解码。没有卡或缺少蓝屏图时，自检失败会退化为代码绘制的纯蓝底 + 故障代码，不会黑屏。

## 6. 编译

点左上角 **✓ 验证**。正常输出类似：

```
Sketch uses 1080056 bytes (82%) of program storage space. Maximum is 1310720 bytes.
Global variables use 83496 bytes (25%) of dynamic memory...
```

常见报错：

| 现象 | 原因 / 解决 |
| --- | --- |
| `text section exceeds available space in board` / `Sketch uses 3311237 bytes (253%)` | 用了 `3.0.0-cn` 核心 → 换官方 3.0.1；或把 Partition Scheme 选 **Custom**（`partitions.csv` 已在工程里） |
| `cmd /c if EXIST ... COPY ...` 预构建钩子失败 | 中文 Windows 的 cmd 编码问题 → 换官方核心 + 纯英文路径 |
| 缺库 / 找不到 `Adafruit_ST7789.h` | 回到第 3 节装库 |

## 7. 烧录

1. 用 USB-C 连接开发板，在「工具 → 端口」选中它。
2. 点 **→ 上传**，等待 `Writing at 0x... (100%)` 与 `Hard resetting via RTS pin...`。
3. 若一直卡在 `Connecting.....`，按住板上 **BOOT** 键再点上传，进入下载模式后松开。
4. 打开 **工具 → 串口监视器**，波特率 **115200**，可看到自检日志（`[SelfTest] PASS` 或 `[SelfTest] FAILED 0xC6xx`）。

---

## 开机自检与故障代码对照表

开机顺序：开机图渐显 → **自检（WiFi → NTP → 天气）** → 时钟界面。任一步失败即熄屏换成 SD 卡上对应的英文蓝屏，显示 `Stop code: 0xC6xx` 并停机，修好配置后按复位键重启。蓝屏保留经典布局与配色（原 `99% 完成` 位置改为故障代码），文字全部英文化，去掉了「收集某些错误信息 / 致电支持人员提供信息」等段落；二维码按 **<https://jh11ft3.github.io/openc6>** 实时生成，屏上统一显示 `jh11ft3.github.io/openc6`。

| 故障代码 | 助记 | 蓝屏文件 | 对应错误 | 触发条件 | 排查 |
| --- | --- | --- | --- | --- | --- |
| `0xC601` | `WIFI_CONNECT_FAILED` | `BSOD01.PNG` | 网络不能连接 | `connectWifi()` 15 秒内未连上 | 核对 `WIFI_SSID` / `WIFI_PASS`；只用 2.4GHz；靠近路由器 |
| `0xC602` | `WEATHER_API_INVALID` | `BSOD02.PNG` | 天气调用地址填写错误 | HTTP 连接失败 / 非 200 / 返回内容过短且没有天气变量 | 核对 `WEATHER_HOST`、`WEATHER_PATH`、`WEATHER_REFERER`；确认网络能访问 weather.com.cn |
| `0xC603` | `CITY_NOT_FOUND` | `BSOD03.PNG` | 城市名/城市码不存在 | 接口正常返回但缺 `dataSK`、`city` 与配置不符、或缺 `fc` | 核对 `CITY_CODE` 是否为 9 位有效城市码 |
| `0xC604` | `NTP_SYNC_FAILED` | `BSOD04.PNG` | NTP 校验时间错误 | `syncTime()` 约 10 秒内未对时成功 | 核对 `NTP1`~`NTP3`、`GMT_OFFSET`；检查网络是否放行 UDP 123 |

> 自检只在开机阶段判定。运行中的天气刷新失败仍按「成功 30 分钟 / 失败 5 分钟重试」的原有策略后台重试，不触发蓝屏。

## 使用说明

| 操作 | 效果 |
| --- | --- |
| 短按 BOOT | 时钟 ↔ 机器人模式 |
| 时钟下静置 5 分钟 | 自动进入机器人模式 |
| 22:00 – 06:00 | 机器人固定「困」表情 |
| 20~40 秒 | 轮换一个心情表情（8 种按顺序轮换） |
| 3~7 秒 | 随机眨眼一次（150ms） |

天气数据来自中国天气网 `http://d1.weather.com.cn/weather_index/<城市码>.html`，时间为 NTP + 本地时区，断电重启自动对时。

## 目录结构

```
WeatherClock/
├── WeatherClock.ino          # 主程序
├── config.h                  # ★ 用户配置（本地，含密码，不上传）
├── config.example.h          # 脱敏配置模板
├── partitions.csv            # Custom 分区表（app 3.875MB）
├── README.md
├── LICENSE                   # MIT
├── .gitignore
├── SD_Card/                  # 拷到 FAT32 卡根目录
│   ├── BOOT.PNG
│   ├── BSOD01.PNG ~ BSOD04.PNG
│   └── QR.PNG
└── robot-faces-preview.png   # 11 种表情预览
```

## 开源

文档站 <https://jh11ft3.github.io/openc6> · 仓库 <https://github.com/jh11ft3/openc6>。欢迎提 Issue / PR；提交前请确认没有把 `config.h` 里的真实 WiFi 密码推上去。基于 MIT 许可，详见 [LICENSE](LICENSE)。
