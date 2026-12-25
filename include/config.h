#pragma once

#include <Arduino.h>

// ============================================================================
// 硬件引脚定义 (ESP32-S3-N16R8，已避开 Octal PSRAM GPIO 35~37 及 USB/启动脚)
// ============================================================================

// 1.8" ST7735S (128x160，横屏使用 160x128)
// SPI 引脚已在 platformio.ini 中通过 TFT_eSPI 编译宏定义：
// MOSI=11, SCLK=12, CS=10, DC=9, RST=14, BLK=13
constexpr uint8_t PIN_TFT_BLK = 13;

// DS3231 RTC (I2C)
constexpr uint8_t PIN_I2C_SDA = 4;
constexpr uint8_t PIN_I2C_SCL = 5;

// WS2812 汇率提醒灯珠（外接串联 2 颗 WS2812，数据线接 GPIO 15）
constexpr uint8_t PIN_WS2812 = 15;
constexpr uint16_t WS2812_COUNT = 2;

// 手动切屏微动开关（一端接 GPIO 6，另一端接 GND，启用内部上拉）
// 单击：切屏；双击：锁定当前屏；锁定状态下再次单击：恢复自动轮播
constexpr uint8_t PIN_BTN_SWITCH = 6;

// ============================================================================
// 屏幕参数
// ============================================================================
constexpr uint16_t SCREEN_WIDTH  = 160;
constexpr uint16_t SCREEN_HEIGHT = 128;
constexpr uint8_t  SCREEN_ROTATION = 1; // 1 或 3 为横屏 160x128

// PWM 背光参数
constexpr uint8_t  BLK_PWM_CHANNEL = 0;
constexpr uint32_t BLK_PWM_FREQ    = 5000;
constexpr uint8_t  BLK_PWM_RES     = 8; // 0~255

// ============================================================================
// 网络与数据接口
// ============================================================================
constexpr const char* BOC_WHPJ_URL = "https://www.boc.cn/sourcedb/whpj/";
constexpr const char* OPEN_METEO_TOKYO_URL =
    "https://api.open-meteo.com/v1/forecast"
    "?latitude=35.6762&longitude=139.6503"
    "&current=temperature_2m,relative_humidity_2m,weather_code"
    "&daily=temperature_2m_max,temperature_2m_min,weather_code"
    "&timezone=Asia%2FTokyo&forecast_days=1";

// 日本标准时间 JST (UTC+9)
constexpr long JST_UTC_OFFSET_SEC = 9 * 3600;
constexpr const char* NTP_SERVER_1 = "ntp.nict.jp";
constexpr const char* NTP_SERVER_2 = "pool.ntp.org";

// 配网热点默认名称与 WPA2 密码（避免明文热点传输 Wi-Fi 凭据）
constexpr const char* AP_SSID = "ESP32-FX-Weather";
constexpr const char* AP_PASS = "esp32desk";

// Web 控制台与 OTA 默认认证凭据（可在 Web 控制台修改密码）
constexpr const char* WEB_AUTH_USER = "admin";
constexpr const char* WEB_AUTH_DEFAULT_PASS = "esp32desk";
constexpr const char* OTA_HOSTNAME = "esp32-fx-weather";

// 历史汇率最多保留点数 (每 10 分钟 1 点，144 点 = 24 小时，720 点 = 5 天)
constexpr size_t MAX_HISTORY_POINTS = 288;
// 屏幕折线图显示的点数
constexpr size_t CHART_DISPLAY_POINTS = 36;
