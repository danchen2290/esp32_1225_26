#pragma once

#include "app_state.h"

namespace HardwareCtrl {
    enum class ButtonEvent : uint8_t {
        None = 0,
        SingleClick = 1,
        DoubleClick = 2,
        LongPress = 3
    };

    void begin();
    void updateBacklight(const AppConfig& cfg);
    void updateWs2812(const AppConfig& cfg, bool alertActive, bool weatherValid, float tempCurrent);
    void triggerLedTest(uint32_t durationMs = 2500);
    ButtonEvent pollButton();
}
