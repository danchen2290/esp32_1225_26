#pragma once

#include <Arduino.h>
#include <time.h>

namespace RtcManager {
    bool begin();
    bool isAvailable();
    bool syncFromNtp(uint32_t timeoutMs = 8000);
    bool pollPendingSync();
    uint32_t nowEpochUtc();
    bool getJstTime(struct tm& outTm);
    bool isNightTime(uint8_t nightStartHour, uint8_t nightEndHour);
}
