#include "hardware_ctrl.h"
#include "rtc_manager.h"
#include <Adafruit_NeoPixel.h>
#include <math.h>

namespace {
    Adafruit_NeoPixel strip(WS2812_COUNT, PIN_WS2812, NEO_GRB + NEO_KHZ800);
    float currentBrightness = 180.0f;
    uint32_t testUntilMs = 0;
    uint32_t lastLedMs = 0;

    // 微动开关消抖与单/双击状态机（INPUT_PULLUP，按下为 LOW）
    constexpr uint32_t BTN_DEBOUNCE_MS = 25;
    constexpr uint32_t BTN_DBLCLICK_MS = 350;
    bool btnLastRaw = true;
    bool btnStable = true;
    uint32_t btnLastChangeMs = 0;
    bool btnPendingSingle = false;
    uint32_t btnFirstPressMs = 0;

    void fillAllLeds(uint32_t color) {
        for (uint16_t i = 0; i < WS2812_COUNT; ++i) {
            strip.setPixelColor(i, color);
        }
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

void updateWs2812(const AppConfig& cfg, bool alertActive) {
    uint32_t now = millis();
    if (now - lastLedMs < 40) return;
    lastLedMs = now;

    uint8_t maxBri = cfg.ws2812Brightness;
    // 夜间自动再压低一半 WS2812 亮度
    if (cfg.autoDimEnabled && RtcManager::isNightTime(cfg.nightStartHour, cfg.nightEndHour)) {
        maxBri = maxBri / 2;
    }

    if (now < testUntilMs) {
        // 测试模式：全部灯珠柔和青色
        strip.setBrightness(maxBri > 0 ? maxBri : 12);
        fillAllLeds(strip.Color(0, 180, 255));
        strip.show();
        return;
    }

    if (cfg.alertEnabled && alertActive && maxBri > 0) {
        // 达到目标汇率：2 颗串联灯珠柔和绿色同步呼吸（2.4 秒周期）
        float phase = (now % 2400) / 2400.0f;
        float breath = 0.25f + 0.75f * (0.5f - 0.5f * cosf(phase * 2.0f * PI));
        uint8_t bri = static_cast<uint8_t>(constrain(static_cast<int>(maxBri * breath), 1, 255));
        strip.setBrightness(bri);
        fillAllLeds(strip.Color(0, 255, 96));
        strip.show();
    } else {
        strip.setBrightness(0);
        strip.clear();
        strip.show();
    }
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
            if (btnPendingSingle && (now - btnFirstPressMs) <= BTN_DBLCLICK_MS) {
                btnPendingSingle = false;
                return ButtonEvent::DoubleClick;
            }
            btnPendingSingle = true;
            btnFirstPressMs = now;
        }
    }

    if (btnPendingSingle && btnStable && (now - btnFirstPressMs) >= BTN_DBLCLICK_MS) {
        btnPendingSingle = false;
        return ButtonEvent::SingleClick;
    }

    return ButtonEvent::None;
}

} // namespace HardwareCtrl
