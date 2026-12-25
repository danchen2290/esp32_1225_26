#include "storage.h"
#include <LittleFS.h>
#include <ArduinoJson.h>

namespace {
    constexpr const char* CONFIG_PATH  = "/config.json";
    constexpr const char* HISTORY_PATH = "/fx_history.csv";

    bool saveHistoryFile(const std::vector<RatePoint>& history) {
        File f = LittleFS.open(HISTORY_PATH, FILE_WRITE);
        if (!f) return false;
        for (const auto& pt : history) {
            f.printf("%lu,%.4f\n", static_cast<unsigned long>(pt.epoch), pt.rate);
        }
        f.close();
        return true;
    }
}

namespace Storage {

bool begin() {
    if (!LittleFS.begin(true)) {
        Serial.println("[Storage] LittleFS mount failed");
        return false;
    }
    Serial.printf("[Storage] LittleFS mounted: %u / %u bytes used\n",
                  static_cast<unsigned>(LittleFS.usedBytes()),
                  static_cast<unsigned>(LittleFS.totalBytes()));
    return true;
}

bool loadConfig(AppConfig& cfg) {
    if (!LittleFS.exists(CONFIG_PATH)) {
        return false;
    }
    File f = LittleFS.open(CONFIG_PATH, FILE_READ);
    if (!f) return false;

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, f);
    f.close();
    if (err) {
        Serial.printf("[Storage] Config JSON error: %s\n", err.c_str());
        return false;
    }

    strlcpy(cfg.wifiSsid, doc["wifiSsid"] | "", sizeof(cfg.wifiSsid));
    strlcpy(cfg.wifiPass, doc["wifiPass"] | "", sizeof(cfg.wifiPass));
    strlcpy(cfg.webPass,  doc["webPass"]  | WEB_AUTH_DEFAULT_PASS, sizeof(cfg.webPass));
    if (strlen(cfg.webPass) == 0) {
        strlcpy(cfg.webPass, WEB_AUTH_DEFAULT_PASS, sizeof(cfg.webPass));
    }
    cfg.fxIntervalSec      = constrain(doc["fxIntervalSec"] | 300, 60, 3600);
    cfg.weatherIntervalSec = constrain(doc["weatherIntervalSec"] | 900, 300, 7200);
    cfg.pageSwitchSec      = constrain(doc["pageSwitchSec"] | 8, 3, 60);
    cfg.themeMode          = static_cast<ThemeMode>(constrain(doc["themeMode"] | 0, 0, 2));
    cfg.autoDimEnabled     = doc["autoDimEnabled"] | true;
    cfg.dayBrightness      = constrain(doc["dayBrightness"] | 220, 10, 255);
    cfg.nightBrightness    = constrain(doc["nightBrightness"] | 35, 5, 255);
    cfg.nightStartHour     = constrain(doc["nightStartHour"] | 23, 0, 23);
    cfg.nightEndHour       = constrain(doc["nightEndHour"] | 7, 0, 23);
    cfg.alertEnabled       = doc["alertEnabled"] | true;
    cfg.alertTargetRate    = doc["alertTargetRate"] | 4.10f;
    cfg.alertWhenBelow     = doc["alertWhenBelow"] | true;
    cfg.ws2812Brightness   = constrain(doc["ws2812Brightness"] | 12, 0, 255);
    cfg.ledEnabled         = doc["ledEnabled"] | true;
    cfg.ledMode            = static_cast<LedMode>(constrain(doc["ledMode"] | 0, 0, 2));
    cfg.ledColor           = static_cast<uint32_t>(doc["ledColor"] | 0x00B4FFU) & 0xFFFFFFU;
    cfg.tempColdC          = constrain(doc["tempColdC"] | 10.0f, -20.0f, 35.0f);
    cfg.tempHotC           = constrain(doc["tempHotC"] | 28.0f, 0.0f, 50.0f);
    if (cfg.tempHotC <= cfg.tempColdC + 1.0f) {
        cfg.tempHotC = cfg.tempColdC + 5.0f;
    }
    return true;
}

bool saveConfig(const AppConfig& cfg) {
    JsonDocument doc;
    doc["wifiSsid"]           = cfg.wifiSsid;
    doc["wifiPass"]           = cfg.wifiPass;
    doc["webPass"]            = cfg.webPass;
    doc["fxIntervalSec"]      = cfg.fxIntervalSec;
    doc["weatherIntervalSec"] = cfg.weatherIntervalSec;
    doc["pageSwitchSec"]      = cfg.pageSwitchSec;
    doc["themeMode"]          = static_cast<uint8_t>(cfg.themeMode);
    doc["autoDimEnabled"]     = cfg.autoDimEnabled;
    doc["dayBrightness"]      = cfg.dayBrightness;
    doc["nightBrightness"]    = cfg.nightBrightness;
    doc["nightStartHour"]     = cfg.nightStartHour;
    doc["nightEndHour"]       = cfg.nightEndHour;
    doc["alertEnabled"]       = cfg.alertEnabled;
    doc["alertTargetRate"]    = cfg.alertTargetRate;
    doc["alertWhenBelow"]     = cfg.alertWhenBelow;
    doc["ws2812Brightness"]   = cfg.ws2812Brightness;
    doc["ledEnabled"]         = cfg.ledEnabled;
    doc["ledMode"]            = static_cast<uint8_t>(cfg.ledMode);
    doc["ledColor"]           = cfg.ledColor;
    doc["tempColdC"]          = cfg.tempColdC;
    doc["tempHotC"]           = cfg.tempHotC;

    File f = LittleFS.open(CONFIG_PATH, FILE_WRITE);
    if (!f) return false;
    bool ok = (serializeJson(doc, f) > 0);
    f.close();
    return ok;
}

bool loadHistory(std::vector<RatePoint>& history) {
    history.clear();
    if (!LittleFS.exists(HISTORY_PATH)) {
        return true;
    }
    File f = LittleFS.open(HISTORY_PATH, FILE_READ);
    if (!f) return false;

    while (f.available()) {
        String line = f.readStringUntil('\n');
        line.trim();
        int comma = line.indexOf(',');
        if (comma <= 0) continue;
        uint32_t epoch = strtoul(line.substring(0, comma).c_str(), nullptr, 10);
        float rate = line.substring(comma + 1).toFloat();
        if (rate > 0.1f && rate < 100.0f) {
            history.push_back({epoch, rate});
        }
    }
    f.close();

    if (history.size() > MAX_HISTORY_POINTS) {
        history.erase(history.begin(), history.end() - MAX_HISTORY_POINTS);
    }
    Serial.printf("[Storage] Loaded %u FX history points\n", static_cast<unsigned>(history.size()));
    return true;
}

bool appendHistoryPoint(std::vector<RatePoint>& history, uint32_t epoch, float rate) {
    if (rate <= 0.1f || rate >= 100.0f) return false;

    // 避免同一时间戳重复写入
    if (!history.empty() && epoch > 0 && history.back().epoch == epoch) {
        history.back().rate = rate;
    } else {
        history.push_back({epoch, rate});
    }

    if (history.size() > MAX_HISTORY_POINTS) {
        history.erase(history.begin(), history.end() - MAX_HISTORY_POINTS);
    }
    return saveHistoryFile(history);
}

bool clearHistory(std::vector<RatePoint>& history) {
    history.clear();
    if (LittleFS.exists(HISTORY_PATH)) {
        LittleFS.remove(HISTORY_PATH);
    }
    return true;
}

} // namespace Storage
