#pragma once

#include "app_state.h"

namespace HardwareCtrl {
    void begin();
    void updateBacklight(const AppConfig& cfg);
    void updateWs2812(const AppConfig& cfg, bool alertActive);
    void triggerLedTest(uint32_t durationMs = 2500);
}
