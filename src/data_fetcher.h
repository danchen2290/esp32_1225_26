#pragma once

#include "app_state.h"

namespace DataFetcher {
    bool fetchBocJpyRate(FxData& outFx);
    bool fetchTokyoWeather(WeatherData& outWeather);
    const char* wmoCodeToZh(int code);
}
