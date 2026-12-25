#pragma once

#include "app_state.h"

namespace Storage {
    bool begin();
    bool loadConfig(AppConfig& cfg);
    bool saveConfig(const AppConfig& cfg);
    bool loadHistory(std::vector<RatePoint>& history);
    bool appendHistoryPoint(std::vector<RatePoint>& history, uint32_t epoch, float rate);
    bool clearHistory(std::vector<RatePoint>& history);
}
