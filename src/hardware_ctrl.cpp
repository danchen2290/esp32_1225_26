#include "hardware_ctrl.h"
#include "rtc_manager.h"
#include <Adafruit_NeoPixel.h>
#include <math.h>

namespace {
    Adafruit_NeoPixel strip(WS2812_COUNT, PIN_WS2812, NEO_GRB + NEO_KHZ800);
    float currentBrightness = 180.0f;
    uint32_t testUntilMs = 0;
    uint32_t lastLedMs = 0;
}

namespace HardwareCtrl {

void begin() {
    // PWM 背光 (ESP32 Arduino 2.x LEDC API)
    ledcSetup(BLK_PWM_CHANNEL, BLK_PWM_FREQ, BLK_PWM_RES);
    ledcAttachPin(PIN_TFT_BLK, BLK_PWM_CHANNEL);
    ledcWrite(BLK_PWM_CHANNEL, static_cast<uint32_t>(currentBrightness));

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
        // 测试模式：柔和青色呼吸
        strip.setBrightness(maxBri > 0 ? maxBri : 12);
        strip.setPixelColor(0, strip.Color(0, 180, 255));
        strip.show();
        return;
    }

    if (cfg.alertEnabled && alertActive && maxBri > 0) {
        // 达到目标汇率：柔和绿色呼吸提示（2.4 秒周期）
        float phase = (now % 2400) / 2400.0f;
        float breath = 0.25f + 0.75f * (0.5f - 0.5f * cosf(phase * 2.0f * PI));
        uint8_t bri = static_cast<uint8_t>(constrain(static_cast<int>(maxBri * breath), 1, 255));
        strip.setBrightness(bri);
        strip.setPixelColor(0, strip.Color(0, 255, 96));
        strip.show();
    } else {
        strip.setBrightness(0);
        strip.clear();
        strip.show();
    }
}

} // namespace HardwareCtrl
