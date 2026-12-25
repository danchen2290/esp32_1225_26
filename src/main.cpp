#include <Arduino.h>
#include <WiFi.h>
#include "config.h"
#include "app_state.h"
#include "storage.h"
#include "rtc_manager.h"
#include "data_fetcher.h"
#include "hardware_ctrl.h"
#include "web_server.h"
#include "ui_manager.h"

SharedState gState;

namespace {

bool connectWifi(const char* ssid, const char* pass, uint32_t timeoutMs = 15000) {
    if (!ssid || strlen(ssid) == 0) return false;
    Serial.printf("[WiFi] Connecting to %s ...\n", ssid);
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(ssid, pass);

    uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < timeoutMs) {
        vTaskDelay(pdMS_TO_TICKS(250));
    }

    if (WiFi.status() == WL_CONNECTED) {
        Serial.printf("[WiFi] Connected! IP: %s\n", WiFi.localIP().toString().c_str());
        return true;
    }
    Serial.println("[WiFi] Connection failed");
    return false;
}

void startApFallback() {
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID);
    IPAddress ip = WiFi.softAPIP();
    Serial.printf("[WiFi] AP mode started: SSID=%s IP=%s\n", AP_SSID, ip.toString().c_str());

    if (gState.lock()) {
        gState.wifiConnected = false;
        gState.apMode = true;
        strlcpy(gState.ipAddr, ip.toString().c_str(), sizeof(gState.ipAddr));
        gState.dataVersion++;
        gState.unlock();
    }
    WebConsole::begin(true);
}

void evaluateAlertLocked() {
    if (gState.fx.valid && gState.config.alertEnabled) {
        gState.alertActive = gState.config.alertWhenBelow
            ? (gState.fx.spotSell <= gState.config.alertTargetRate)
            : (gState.fx.spotSell >= gState.config.alertTargetRate);
    } else {
        gState.alertActive = false;
    }
}

// ============================================================================
// Core 0: 网络、HTTPS 抓取、NTP 对时、Web 控制台与 OTA
// ============================================================================
void networkTask(void* /*param*/) {
    char ssid[64] = "";
    char pass[64] = "";
    if (gState.lock()) {
        strlcpy(ssid, gState.config.wifiSsid, sizeof(ssid));
        strlcpy(pass, gState.config.wifiPass, sizeof(pass));
        gState.unlock();
    }

    bool connected = connectWifi(ssid, pass);
    if (connected) {
        if (gState.lock()) {
            gState.wifiConnected = true;
            gState.apMode = false;
            strlcpy(gState.ipAddr, WiFi.localIP().toString().c_str(), sizeof(gState.ipAddr));
            gState.dataVersion++;
            gState.unlock();
        }
        RtcManager::syncFromNtp();
        WebConsole::begin(false);
    } else {
        startApFallback();
    }

    uint32_t lastFxMs = 0;
    uint32_t lastWxMs = 0;
    uint32_t lastNtpMs = millis();
    bool firstFetchDone = false;

    for (;;) {
        WebConsole::loop();

        if (WebConsole::consumeWifiReconnectRequest()) {
            Serial.println("[WiFi] Config changed, rebooting to apply new Wi-Fi...");
            vTaskDelay(pdMS_TO_TICKS(600));
            ESP.restart();
        }

        if (WiFi.getMode() == WIFI_STA && WiFi.status() == WL_CONNECTED) {
            uint32_t now = millis();
            uint16_t fxInterval = 300;
            uint16_t wxInterval = 900;
            if (gState.lock()) {
                fxInterval = gState.config.fxIntervalSec;
                wxInterval = gState.config.weatherIntervalSec;
                gState.unlock();
            }

            bool forceRefresh = WebConsole::consumeRefreshRequest();

            // 1. 抓取中行日元现汇卖出价
            if (!firstFetchDone || forceRefresh || (now - lastFxMs >= static_cast<uint32_t>(fxInterval) * 1000UL)) {
                FxData fx;
                if (DataFetcher::fetchBocJpyRate(fx)) {
                    if (gState.lock()) {
                        gState.fx = fx;
                        Storage::appendHistoryPoint(gState.history, fx.updatedEpoch, fx.spotSell);
                        evaluateAlertLocked();
                        gState.dataVersion++;
                        gState.unlock();
                    }
                    lastFxMs = millis();
                } else {
                    // 失败后 30 秒重试
                    lastFxMs = millis() - (static_cast<uint32_t>(fxInterval) * 1000UL) + 30000UL;
                }
            }

            // 2. 抓取东京当日天气与气温
            if (!firstFetchDone || forceRefresh || (now - lastWxMs >= static_cast<uint32_t>(wxInterval) * 1000UL)) {
                WeatherData wx;
                if (DataFetcher::fetchTokyoWeather(wx)) {
                    if (gState.lock()) {
                        gState.weather = wx;
                        gState.dataVersion++;
                        gState.unlock();
                    }
                    lastWxMs = millis();
                } else {
                    lastWxMs = millis() - (static_cast<uint32_t>(wxInterval) * 1000UL) + 30000UL;
                }
            }

            firstFetchDone = true;

            // 3. 每 6 小时自动 NTP 校准一次 DS3231
            if (now - lastNtpMs >= 6UL * 3600UL * 1000UL) {
                RtcManager::syncFromNtp(4000);
                lastNtpMs = millis();
            }
        }

        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

// ============================================================================
// Core 1: LVGL 渲染、滑屏动效、PWM 背光与 WS2812
// ============================================================================
void uiTask(void* /*param*/) {
    UiManager::begin();
    for (;;) {
        UiManager::tick();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

} // namespace

void setup() {
    Serial.begin(115200);
    delay(400);
    Serial.println("\n=== ESP32-S3-N16R8 JPY FX & Tokyo Weather Desk ===");

    gState.init();
    HardwareCtrl::begin();
    Storage::begin();

    if (gState.lock()) {
        Storage::loadConfig(gState.config);
        Storage::loadHistory(gState.history);
        gState.rtcAvailable = RtcManager::begin();
        gState.unlock();
    }

    // Core 1: UI 任务 (高帧率 LVGL)
    xTaskCreatePinnedToCore(uiTask, "ui_task", 12288, nullptr, 2, nullptr, 1);

    // Core 0: 网络与 Web/OTA 任务 (TLS 栈较大，分配 16KB)
    xTaskCreatePinnedToCore(networkTask, "net_task", 16384, nullptr, 1, nullptr, 0);
}

void loop() {
    vTaskDelay(pdMS_TO_TICKS(1000));
}
