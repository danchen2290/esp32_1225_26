#include "hardware_ctrl.h"
#include "rtc_manager.h"
#include <Adafruit_NeoPixel.h>
#include <math.h>

namespace {
    Adafruit_NeoPixel strip(WS2812_COUNT, PIN_WS2812, NEO_GRB + NEO_KHZ800);
    float currentBrightness = 180.0f;
    uint32_t testUntilMs = 0;
    uint32_t lastLedMs = 0;

    // 微动开关消抖与单击 / 双击 / 长按状态机（INPUT_PULLUP，按下为 LOW）
    constexpr uint32_t BTN_DEBOUNCE_MS  = 25;
    constexpr uint32_t BTN_DBLCLICK_MS  = 350;
    constexpr uint32_t BTN_LONGPRESS_MS = 800;
    bool btnLastRaw = true;
    bool btnStable = true;
    uint32_t btnLastChangeMs = 0;
    uint8_t btnClickCount = 0;
    uint32_t btnLastReleaseMs = 0;
    uint32_t btnPressStartMs = 0;
    bool btnLongPressFired = false;

    void fillAllLeds(uint32_t color) {
        for (uint16_t i = 0; i < WS2812_COUNT; ++i) {
            strip.setPixelColor(i, color);
        }
    }

    uint32_t rgbHexToStripColor(uint32_t rgbHex) {
        uint8_t r = (rgbHex >> 16) & 0xFF;
        uint8_t g = (rgbHex >> 8) & 0xFF;
        uint8_t b = rgbHex & 0xFF;
        return strip.Color(r, g, b);
    }
}

namespace HardwareCtrl {

void begin() {
    // PWM 背光 (ESP32 Arduino 2.x LEDC API)
    ledcSetup(BLK_PWM_CHANNEL, BLK_PWM_FREQ, BLK_PWM_RES);
    ledcAttachPin(PIN_TFT_BLK, BLK_PWM_CHANNEL);
    ledcWrite(BLK_PWM_CHANNEL, static_cast<uint32_t>(currentBrightness));

    // 微动开关（内部上拉，按下接地）
    pinMode(PIN_BTN_SWITCH, INPUT_PULLUP);
    bool initHigh = (digitalRead(PIN_BTN_SWITCH) == HIGH);
    btnLastRaw = initHigh;
    btnStable = initHigh;
    btnLastChangeMs = millis();

    // WS2812 初始化，默认关闭
    strip.begin();
    strip.setBrightness(12);
    strip.clear();
    strip.show();
}

void updateBacklight(const AppConfig& cfg) {
    float target = static_cast<float>(cfg.dayBrightness);
    if (cfg.autoDimEnabled && RtcManager::isNightTime(cfg.nightStartHour, cfg.nightEndHour)) {
        target = static_cast<float>(cfg.nightBrightness);
    }

    // 平滑渐变，避免亮度突变
    if (fabsf(target - currentBrightness) > 0.5f) {
        currentBrightness += (target - currentBrightness) * 0.15f;
    } else {
        currentBrightness = target;
    }
    ledcWrite(BLK_PWM_CHANNEL, static_cast<uint32_t>(constrain(static_cast<int>(currentBrightness), 5, 255)));
}

void triggerLedTest(uint32_t durationMs) {
    testUntilMs = millis() + durationMs;
}

void updateWs2812(const AppConfig& cfg, bool alertActive, bool weatherValid, float tempCurrent) {
    uint32_t now = millis();
    if (now - lastLedMs < 35) return;
    lastLedMs = now;

    uint8_t maxBri = cfg.ws2812Brightness;
    // 夜间自动再压低一半 WS2812 亮度（非 0 时至少保留 1）
    if (cfg.autoDimEnabled && RtcManager::isNightTime(cfg.nightStartHour, cfg.nightEndHour)) {
        maxBri = (maxBri > 1) ? (maxBri / 2) : maxBri;
    }

    if (now < testUntilMs) {
        // 测试模式：用当前色盘自定义颜色点亮全部灯珠
        strip.setBrightness(maxBri > 0 ? maxBri : 12);
        fillAllLeds(rgbHexToStripColor(cfg.ledColor));
        strip.show();
        return;
    }

    if (!cfg.ledEnabled || maxBri == 0) {
        strip.setBrightness(0);
        strip.clear();
        strip.show();
        return;
    }

    // 最高优先级：汇率达到目标条件时醒目闪烁提示（绿色快闪，500ms 周期）
    if (cfg.alertEnabled && alertActive) {
        uint32_t phaseMs = now % 500;
        if (phaseMs < 220) {
            strip.setBrightness(maxBri);
            fillAllLeds(strip.Color(0, 255, 96));
        } else {
            strip.setBrightness(0);
            strip.clear();
        }
        strip.show();
        return;
    }

    // 常态灯效模式
    if (cfg.ledMode == LED_MODE_CUSTOM_SOLID) {
        strip.setBrightness(maxBri);
        fillAllLeds(rgbHexToStripColor(cfg.ledColor));
        strip.show();
        return;
    }

    uint32_t breathColor = rgbHexToStripColor(cfg.ledColor);
    uint32_t periodMs = 3200;

    if (cfg.ledMode == LED_MODE_TEMP_BREATH) {
        if (weatherValid && tempCurrent < cfg.tempColdC) {
            // 寒冷（默认 < 10°C）：蓝色呼吸
            breathColor = strip.Color(0, 110, 255);
            periodMs = 2800;
        } else if (weatherValid && tempCurrent > cfg.tempHotC) {
            // 炎热（默认 > 28°C）：红色呼吸
            breathColor = strip.Color(255, 36, 20);
            periodMs = 2600;
        } else {
            // 舒适温度或天气尚未抓取：使用色盘自定义颜色柔和呼吸
            breathColor = rgbHexToStripColor(cfg.ledColor);
            periodMs = 3600;
        }
    }

    float phase = static_cast<float>(now % periodMs) / static_cast<float>(periodMs);
    float breath = 0.15f + 0.85f * (0.5f - 0.5f * cosf(phase * 2.0f * PI));
    uint8_t bri = static_cast<uint8_t>(constrain(static_cast<int>(maxBri * breath), 1, 255));
    strip.setBrightness(bri);
    fillAllLeds(breathColor);
    strip.show();
}

ButtonEvent pollButton() {
    uint32_t now = millis();
    bool rawHigh = (digitalRead(PIN_BTN_SWITCH) == HIGH);

    if (rawHigh != btnLastRaw) {
        btnLastRaw = rawHigh;
        btnLastChangeMs = now;
    }

    if ((now - btnLastChangeMs) >= BTN_DEBOUNCE_MS && rawHigh != btnStable) {
        btnStable = rawHigh;
        if (!btnStable) {
            // 检测到按下沿
            btnPressStartMs = now;
            btnLongPressFired = false;
            if (btnClickCount > 0 && (now - btnLastReleaseMs) <= BTN_DBLCLICK_MS) {
                btnClickCount++;
            } else {
                btnClickCount = 1;
            }
        } else {
            // 检测到松开沿：仅在未触发长按时才结算短按/双击
            if (btnLongPressFired) {
                btnLongPressFired = false;
                btnClickCount = 0;
            } else {
                btnLastReleaseMs = now;
                if (btnClickCount >= 2) {
                    btnClickCount = 0;
                    return ButtonEvent::DoubleClick;
                }
            }
        }
    }

    // 持续按住 >= 800ms：触发长按切换灯效开关，并取消挂起的短按/双击
    if (!btnStable && !btnLongPressFired && (now - btnPressStartMs) >= BTN_LONGPRESS_MS) {
        btnLongPressFired = true;
        btnClickCount = 0;
        return ButtonEvent::LongPress;
    }

    if (btnClickCount == 1 && btnStable && (now - btnLastReleaseMs) >= BTN_DBLCLICK_MS) {
        btnClickCount = 0;
        return ButtonEvent::SingleClick;
    }

    return ButtonEvent::None;
}

} // namespace HardwareCtrl
