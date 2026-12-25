#pragma once

#include <Arduino.h>

namespace WebConsole {
    void begin(bool apMode);
    void onStaConnected();
    void loop();
    bool consumeRefreshRequest();
    bool consumeWifiReconnectRequest();
}
