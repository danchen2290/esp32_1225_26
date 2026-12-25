#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <vector>
#include "config.h"

enum ThemeMode : uint8_t {
    THEME_AUTO  = 0, // 按 JST 时间自动切换（白天亮色 / 夜间深色）
    THEME_DARK  = 1,
    THEME_LIGHT = 2
};

enum LedMode : uint8_t {
    LED_MODE_TEMP_BREATH   = 0, // 自动冷暖呼吸（低温蓝 / 高温红 / 舒适区自定义色）
    LED_MODE_CUSTOM_BREATH = 1, // 自定义 RGB 颜色呼吸
    LED_MODE_CUSTOM_SOLID  = 2  // 自定义 RGB 颜色常亮
};

struct AppConfig {
    char wifiSsid[64]     = "";
    char wifiPass[64]     = "";
    char webPass[32]      = "esp32desk";
    uint16_t fxIntervalSec      = 300;   // 默认每 5 分钟抓一次中行汇率
    uint16_t weatherIntervalSec = 900;   // 默认每 15 分钟抓一次东京天气
    uint16_t pageSwitchSec      = 8;     // 默认每 8 秒轮播切换一屏
    ThemeMode themeMode         = THEME_AUTO;
    bool autoDimEnabled         = true;
    uint8_t dayBrightness       = 220;   // 白天背光 (0~255)
    uint8_t nightBrightness     = 35;    // 夜间背光 (0~255)
    uint8_t nightStartHour      = 23;    // 23:00 进入夜间模式
    uint8_t nightEndHour        = 7;     // 07:00 退出夜间模式
    bool alertEnabled           = true;
    float alertTargetRate       = 4.10f; // 目标汇率 (100 JPY = X CNY)
    bool alertWhenBelow         = true;  // true: <= 目标价提醒 (买日元更便宜)
    uint8_t ws2812Brightness    = 12;    // 默认压低亮度 (0~255)，避免无遮光罩刺眼
    bool ledEnabled             = true;  // WS2812 灯效总开关（支持长按微动切换）
    LedMode ledMode             = LED_MODE_TEMP_BREATH;
    uint32_t ledColor           = 0x00B4FF; // 自定义 RGB 颜色 (0xRRGGBB)
    float tempColdC             = 10.0f; // 低于此温度蓝色呼吸 (°C)
    float tempHotC              = 28.0f; // 高于此温度红色呼吸 (°C)
};

struct RatePoint {
    uint32_t epoch; // Unix timestamp (UTC)
    float rate;     // 100 JPY = X CNY (现汇卖出价)
};

struct FxData {
    bool valid = false;
    float spotSell  = 0.0f; // 现汇卖出价 (主显示: 100 JPY = X CNY)
    float spotBuy   = 0.0f; // 现汇买入价
    float bocMiddle = 0.0f; // 中行折算价
    char publishTime[24] = "--/-- --:--";
    uint32_t updatedEpoch = 0;
};

struct WeatherData {
    bool valid = false;
    float tempCurrent = 0.0f;
    float tempMax     = 0.0f;
    float tempMin     = 0.0f;
    int humidity      = 0;
    int weatherCode   = -1;
    char conditionZh[24] = "加载中";
    uint32_t updatedEpoch = 0;
};

struct SharedState {
    SemaphoreHandle_t mutex = nullptr;
    AppConfig config;
    FxData fx;
    WeatherData weather;
    std::vector<RatePoint> history;

    bool wifiConnected = false;
    bool apMode = false;
    char ipAddr[24] = "0.0.0.0";
    bool rtcAvailable = false;
    bool alertActive = false;

    uint32_t dataVersion = 0;   // 数据变化版本号，UI 据此按需重绘
    uint32_t configVersion = 0; // 配置变化版本号

    void init() {
        mutex = xSemaphoreCreateRecursiveMutex();
        history.reserve(MAX_HISTORY_POINTS);
    }

    bool lock(TickType_t ticks = portMAX_DELAY) {
        return mutex && xSemaphoreTakeRecursive(mutex, ticks) == pdTRUE;
    }

    void unlock() {
        if (mutex) xSemaphoreGiveRecursive(mutex);
    }
};

extern SharedState gState;
