#include "hardware_ctrl.h"
#include "rtc_manager.h"
#include <Adafruit_NeoPixel.h>
#include <math.h>

namespace {
    Adafruit_NeoPixel strip(WS2812_COUNT, PIN_WS2812, NEO_GRB + NEO_KHZ800);
    float currentBrightness = 180.0f;
    volatile uint32_t testUntilMs = 0;

    // 250Hz 逐灯珠错相时间抖动（误差扩散）累积器，支持亮度 1 也实现无频闪平滑呼吸
    float ditherErr[WS2812_COUNT][3] = {};

    uint32_t lastNightCheckMs = 0;
    bool cachedIsNight = false;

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

    void resetDither() {
        for (uint16_t i = 0; i < WS2812_COUNT; ++i) {
            // 双灯珠错开半个周期（0.0 / 0.5），降低极低亮度下的总体光通量波动
            float initPhase = static_cast<float>(i) / static_cast<float>(WS2812_COUNT);
            ditherErr[i][0] = initPhase;
            ditherErr[i][1] = initPhase;
            ditherErr[i][2] = initPhase;
        }
    }

    void showScaledStatic(uint8_t baseR, uint8_t baseG, uint8_t baseB, float scale) {
        resetDither();
        if (scale <= 0.0f || (baseR == 0 && baseG == 0 && baseB == 0)) {
            strip.clear();
            strip.show();
            return;
        }
        int r = constrain(static_cast<int>(lroundf(static_cast<float>(baseR) * scale)), 0, 255);
        int g = constrain(static_cast<int>(lroundf(static_cast<float>(baseG) * scale)), 0, 255);
        int b = constrain(static_cast<int>(lroundf(static_cast<float>(baseB) * scale)), 0, 255);
        // 极低亮度（如夜间设为 1）时保留最大值通道为 1，避免常亮全黑或灰/白色偏红
        if (r == 0 && g == 0 && b == 0) {
            uint8_t maxCh = max(baseR, max(baseG, baseB));
            if (baseR == maxCh) r = 1;
            if (baseG == maxCh) g = 1;
            if (baseB == maxCh) b = 1;
        }
        fillAllLeds(strip.Color(static_cast<uint8_t>(r),
                                static_cast<uint8_t>(g),
                                static_cast<uint8_t>(b)));
        strip.show();
    }

    void showScaledDithered(uint8_t baseR, uint8_t baseG, uint8_t baseB, float scale) {
        if (scale <= 0.0f || (baseR == 0 && baseG == 0 && baseB == 0)) {
            resetDither();
            strip.clear();
            strip.show();
            return;
        }

        // 限制主通道每帧平均占空比 >= 0.30（>= 75Hz），在保留亮度 1 呼吸感的同时避免波谷低频闪烁
        uint8_t maxCh = max(baseR, max(baseG, baseB));
        float minScale = 0.30f / static_cast<float>(maxCh);
        if (scale < minScale) {
            scale = minScale;
        }

        // 250Hz 逐灯珠错相误差扩散，允许 0↔1 亚整数级平滑过渡（亮度设为 1 也能呼吸）
        for (uint16_t i = 0; i < WS2812_COUNT; ++i) {
            float fr = static_cast<float>(baseR) * scale + ditherErr[i][0];
            float fg = static_cast<float>(baseG) * scale + ditherErr[i][1];
            float fb = static_cast<float>(baseB) * scale + ditherErr[i][2];

            int r = constrain(static_cast<int>(floorf(fr)), 0, 255);
            int g = constrain(static_cast<int>(floorf(fg)), 0, 255);
            int b = constrain(static_cast<int>(floorf(fb)), 0, 255);

            ditherErr[i][0] = constrain(fr - static_cast<float>(r), 0.0f, 0.999f);
            ditherErr[i][1] = constrain(fg - static_cast<float>(g), 0.0f, 0.999f);
            ditherErr[i][2] = constrain(fb - static_cast<float>(b), 0.0f, 0.999f);

            strip.setPixelColor(i, strip.Color(static_cast<uint8_t>(r),
                                               static_cast<uint8_t>(g),
                                               static_cast<uint8_t>(b)));
        }
        strip.show();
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

    // WS2812 初始化：保持硬件亮度满量程 255，由 250Hz 错相时间抖动精确控亮
    resetDither();
    strip.begin();
    strip.setBrightness(255);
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
    uint32_t until = millis() + durationMs;
    testUntilMs = (until == 0) ? 1 : until;
}

void updateWs2812(const AppConfig& cfg, bool alertActive, bool weatherValid, float tempCurrent) {
    uint32_t now = millis();

    if (now - lastNightCheckMs >= 1000 || lastNightCheckMs == 0) {
        lastNightCheckMs = now;
        cachedIsNight = RtcManager::isNightTime(cfg.nightStartHour, cfg.nightEndHour);
    }

    float maxBri = static_cast<float>(cfg.ws2812Brightness);
    // 夜间自动再压低一半 WS2812 亮度（非 0 时至少保留 1.0，避免峰值低于最小有效呼吸区间）
    if (cfg.autoDimEnabled && cachedIsNight && maxBri > 0.0f) {
        maxBri = max(maxBri * 0.5f, 1.0f);
    }

    uint8_t customR = (cfg.ledColor >> 16) & 0xFF;
    uint8_t customG = (cfg.ledColor >> 8) & 0xFF;
    uint8_t customB = cfg.ledColor & 0xFF;

    uint32_t testUntil = testUntilMs;
    if (testUntil != 0) {
        if (static_cast<int32_t>(testUntil - now) > 0) {
            // 测试模式：用当前色盘自定义颜色稳定点亮全部灯珠
            float testBri = (maxBri > 0.0f) ? maxBri : 12.0f;
            showScaledStatic(customR, customG, customB, testBri / 255.0f);
            return;
        }
        testUntilMs = 0;
    }

    if (!cfg.ledEnabled || maxBri <= 0.0f) {
        showScaledStatic(0, 0, 0, 0.0f);
        return;
    }

    // 最高优先级：汇率达到目标条件时醒目闪烁提示（绿色快闪，500ms 周期）
    if (cfg.alertEnabled && alertActive) {
        uint32_t phaseMs = now % 500;
        if (phaseMs < 220) {
            showScaledStatic(0, 255, 96, maxBri / 255.0f);
        } else {
            showScaledStatic(0, 0, 0, 0.0f);
        }
        return;
    }

    // 常态灯效模式：自定义常亮（静态输出，避免低亮度时间抖动闪烁）
    if (cfg.ledMode == LED_MODE_CUSTOM_SOLID) {
        showScaledStatic(customR, customG, customB, maxBri / 255.0f);
        return;
    }

    uint8_t baseR = customR;
    uint8_t baseG = customG;
    uint8_t baseB = customB;
    uint32_t periodMs = 3400;

    if (cfg.ledMode == LED_MODE_TEMP_BREATH) {
        if (weatherValid && tempCurrent < cfg.tempColdC) {
            // 寒冷（默认 < 10°C）：蓝色呼吸
            baseR = 0; baseG = 110; baseB = 255;
            periodMs = 3200;
        } else if (weatherValid && tempCurrent > cfg.tempHotC) {
            // 炎热（默认 > 28°C）：红色呼吸
            baseR = 255; baseG = 36; baseB = 20;
            periodMs = 3000;
        } else {
            // 舒适温度或天气尚未抓取：使用色盘自定义颜色柔和呼吸
            periodMs = 3800;
        }
    }

    // 余弦呼吸波 + Gamma 2.2 感知校正 + 100Hz 时间抖动，低亮度依然丝滑无台阶
    float phase = static_cast<float>(now % periodMs) / static_cast<float>(periodMs);
    float wave = 0.5f - 0.5f * cosf(phase * 2.0f * PI);
    float gammaWave = powf(wave, 2.2f);
    float breath = 0.06f + 0.94f * gammaWave;
    float scale = (maxBri / 255.0f) * breath;
    showScaledDithered(baseR, baseG, baseB, scale);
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
