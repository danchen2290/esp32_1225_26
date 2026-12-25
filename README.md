# ESP32-S3 日元汇率 & 东京天气桌面仪表盘

基于 **ESP32-S3-N16R8** + **1.8" ST7735S (160×128 横屏)** + **DS3231** + **WS2812**，使用 VSCode + PlatformIO 编译烧录。

## 功能清单

- **第 1 屏 — 中行日元现汇卖出价 + 历史折线图**：直连中国银行外汇牌价页，按 `100 JPY = X.XXXX CNY` 显示，LittleFS 本地持久化历史点位并绘制 LVGL 折线图。
- **第 2 屏 — 东京当日天气与气温**：直连 Open-Meteo 免费接口，中文显示实时气温、当日最低/最高温、湿度及矢量天气图标。
- **LVGL 动效与黑白双主题**：完整 GB2312 一级常用中文字库（12px / 16px），双核分离（Core 0 网络与 Web/OTA，Core 1 LVGL + SPI DMA），支持自动滑屏轮播与昼夜黑白主题切换。
- **DS3231 离线走时 + NTP 校准**：断网保持 JST 时间，联网自动通过 `ntp.nict.jp` 校准并写回 DS3231。
- **PWM 昼夜自动调光**：`BLK` 接 PWM，按 JST 夜间时段平滑降低背光亮度。
- **WS2812 目标汇率提醒（2 颗串联）**：达到目标汇率时 2 颗串联灯珠柔和呼吸提示，软件默认压低亮度（12/255，可在 Web 端调节）。
- **微动开关手动控屏**：单击立即切屏；双击锁定/保持当前屏（右下角显示 `HOLD`）；锁定状态下再次单击恢复自动轮播。
- **局域网 Web 控制台 + 无线 OTA**：支持手机热点首次配网、参数实时调整，以及浏览器 `/update` 与 `ArduinoOTA` 无线升级固件。

## 硬件接线表（ESP32-S3-N16R8）

已避开 Octal PSRAM 引脚（GPIO 35~37）及 USB / Strapping 引脚：

| 外设 | 模块引脚 | ESP32-S3 引脚 | 备注 |
| --- | --- | --- | --- |
| **1.8" ST7735S (SPI2)** | `VCC` / `GND` | `3V3` / `GND` | 3.3V 供电 |
| | `SCL (SCK)` | `GPIO 12` | SPI 时钟 |
| | `SDA (MOSI)` | `GPIO 11` | SPI 数据 |
| | `CS` | `GPIO 10` | 片选 |
| | `DC` | `GPIO 9` | 数据/命令 |
| | `RES (RST)` | `GPIO 14` | 复位 |
| | `BLK` | `GPIO 13` | PWM 背光调光 |
| **DS3231 (I2C)** | `VCC` / `GND` | `3V3` / `GND` | 3.3V 供电 |
| | `SDA` | `GPIO 4` | I2C 数据 |
| | `SCL` | `GPIO 5` | I2C 时钟 |
| **WS2812（2 颗串联）** | `VCC` / `GND` / `DIN` | `5V`（或 `3V3`）/ `GND` / `GPIO 15` | 第一颗 `DOUT` 接第二颗 `DIN`，可在 `include/config.h` 调整引脚与颗数 |
| **微动开关** | 两脚按键 | `GPIO 6` + `GND` | 内部上拉 `INPUT_PULLUP`，无需外接电阻；单击切屏、双击保持、再单击恢复轮播 |

## 编译与烧录（VSCode + PlatformIO）

1. 用 VSCode 打开本仓库目录，等待 PlatformIO 自动加载 `platformio.ini` 依赖。
2. 将 ESP32-S3-N16R8 通过 USB-C 接入电脑，点击底部状态栏 **PlatformIO: Upload** 烧录。
3. 首次开机未配置 Wi-Fi 时，设备会开启 WPA2 加密热点 **`ESP32-FX-Weather`**（默认密码 **`esp32desk`**），手机或电脑连接后访问 **`http://192.168.4.1`**（默认登录账号 **`admin`** / 密码 **`esp32desk`**，可在控制台修改）填写 Wi-Fi 即可自动重连。
4. 联网后从串口日志或路由器查看设备 IP，浏览器打开 **`http://<设备IP>`** 即可调整刷新频率、目标汇率、黑白主题、PWM 亮度、WS2812 亮度及上传 `.bin` 进行 OTA 升级（`ArduinoOTA` 同样使用上述控制台密码）。

## 常见问题

- **屏幕红蓝反色或边缘偏移 1~2 像素**：在 `platformio.ini` 中将 `-DST7735_GREENTAB=1` 替换为 `-DST7735_REDTAB=1` 或 `-DST7735_BLACKTAB=1` 重新烧录。
- **屏幕上下颠倒**：在 `include/config.h` 中将 `SCREEN_ROTATION` 从 `1` 改为 `3`。
