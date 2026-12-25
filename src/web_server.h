#pragma once

#include <Arduino.h>

namespace WebConsole {
    void begin(bool apMode);
    void loop();
    bool consumeRefreshRequest();
    bool consumeWifiReconnectRequest();
}
