#include "data_fetcher.h"
#include "rtc_manager.h"
#include "root_cas.h"
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

namespace {

bool extractTdValues(const String& rowHtml, String outCells[], int maxCells, int& outCount) {
    outCount = 0;
    int pos = 0;
    while (outCount < maxCells) {
        int tdOpen = rowHtml.indexOf("<td", pos);
        if (tdOpen < 0) break;
        int gt = rowHtml.indexOf('>', tdOpen);
        if (gt < 0) break;
        int tdClose = rowHtml.indexOf("</td>", gt + 1);
        if (tdClose < 0) break;
        String val = rowHtml.substring(gt + 1, tdClose);
        val.trim();
        outCells[outCount++] = val;
        pos = tdClose + 5;
    }
    return outCount > 0;
}

} // namespace

namespace DataFetcher {

const char* wmoCodeToZh(int code) {
    switch (code) {
        case 0:  return "晴朗";
        case 1:  return "大部晴朗";
        case 2:  return "多云";
        case 3:  return "阴天";
        case 45:
        case 48: return "有雾";
        case 51:
        case 53:
        case 55:
        case 56:
        case 57: return "毛毛雨";
        case 61: return "小雨";
        case 63: return "中雨";
        case 65: return "大雨";
        case 66:
        case 67: return "冻雨";
        case 71: return "小雪";
        case 73: return "中雪";
        case 75: return "大雪";
        case 77: return "雪粒";
        case 80:
        case 81:
        case 82: return "阵雨";
        case 85:
        case 86: return "阵雪";
        case 95:
        case 96:
        case 99: return "雷阵雨";
        default: return "未知天气";
    }
}

bool fetchBocJpyRate(FxData& outFx) {
    WiFiClientSecure client;
    client.setCACert(ROOT_CA_BOC_DIGICERT_G2);
    client.setTimeout(10);

    HTTPClient http;
    http.setTimeout(10000);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    if (!http.begin(client, BOC_WHPJ_URL)) {
        Serial.println("[FX] HTTP begin failed");
        return false;
    }

    http.addHeader("User-Agent", "Mozilla/5.0 (ESP32-S3)");
    int code = http.GET();
    if (code != HTTP_CODE_OK) {
        Serial.printf("[FX] BOC HTTP error: %d\n", code);
        http.end();
        return false;
    }

    WiFiClient* stream = http.getStreamPtr();
    const String target = "<td>日元</td>";
    String window;
    window.reserve(768);
    String rowBuf;
    rowBuf.reserve(640);

    bool found = false;
    bool rowDone = false;
    uint8_t buf[512];
    uint32_t lastDataMs = millis();

    while (http.connected() && !rowDone && (millis() - lastDataMs < 10000)) {
        size_t avail = stream->available();
        if (avail == 0) {
            delay(5);
            continue;
        }
        lastDataMs = millis();
        size_t toRead = avail > sizeof(buf) ? sizeof(buf) : avail;
        int n = stream->readBytes(buf, toRead);
        if (n <= 0) continue;

        String chunk(reinterpret_cast<const char*>(buf), n);
        if (!found) {
            window += chunk;
            int idx = window.indexOf(target);
            if (idx >= 0) {
                found = true;
                rowBuf = window.substring(idx + target.length());
                if (rowBuf.indexOf("</tr>") >= 0) {
                    rowDone = true;
                }
            } else if (window.length() > 64) {
                window = window.substring(window.length() - 64);
            }
        } else {
            rowBuf += chunk;
            if (rowBuf.indexOf("</tr>") >= 0 || rowBuf.length() > 600) {
                rowDone = true;
            }
        }
    }
    http.end();

    if (!found) {
        Serial.println("[FX] JPY row not found in BOC HTML");
        return false;
    }

    int endTr = rowBuf.indexOf("</tr>");
    if (endTr >= 0) {
        rowBuf = rowBuf.substring(0, endTr);
    }

    // 列顺序: 0=现汇买入, 1=现钞买入, 2=现汇卖出, 3=现钞卖出, 4=中行折算价, 5=发布日期时间, 6=发布时间
    String cells[8];
    int count = 0;
    if (!extractTdValues(rowBuf, cells, 8, count) || count < 6) {
        Serial.printf("[FX] Unexpected BOC column count: %d\n", count);
        return false;
    }

    float spotBuy   = cells[0].toFloat();
    float spotSell  = cells[2].toFloat();
    float bocMiddle = cells[4].toFloat();
    if (spotSell <= 0.1f || spotSell > 100.0f) {
        Serial.printf("[FX] Invalid spotSell parsed: %s\n", cells[2].c_str());
        return false;
    }

    outFx.valid        = true;
    outFx.spotBuy      = spotBuy;
    outFx.spotSell     = spotSell;
    outFx.bocMiddle    = bocMiddle;
    outFx.updatedEpoch = RtcManager::nowEpochUtc();

    // 格式化发布时间 (如 "2026/12/25 21:26:00" -> "12/25 21:26")
    String pub = cells[5];
    if (pub.length() >= 16) {
        String compact = pub.substring(5, 16);
        strlcpy(outFx.publishTime, compact.c_str(), sizeof(outFx.publishTime));
    } else {
        strlcpy(outFx.publishTime, pub.c_str(), sizeof(outFx.publishTime));
    }

    Serial.printf("[FX] BOC JPY spotSell=%.4f spotBuy=%.4f pub=%s\n",
                  outFx.spotSell, outFx.spotBuy, outFx.publishTime);
    return true;
}

bool fetchTokyoWeather(WeatherData& outWeather) {
    WiFiClientSecure client;
    client.setCACert(ROOT_CA_OPEN_METEO_ISRG_X1);
    client.setTimeout(10);

    HTTPClient http;
    http.setTimeout(10000);
    if (!http.begin(client, OPEN_METEO_TOKYO_URL)) {
        Serial.println("[Weather] HTTP begin failed");
        return false;
    }

    int code = http.GET();
    if (code != HTTP_CODE_OK) {
        Serial.printf("[Weather] Open-Meteo HTTP error: %d\n", code);
        http.end();
        return false;
    }

    String payload = http.getString();
    http.end();

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, payload);
    if (err) {
        Serial.printf("[Weather] JSON error: %s\n", err.c_str());
        return false;
    }

    JsonObject cur = doc["current"];
    JsonObject daily = doc["daily"];
    if (cur.isNull() || daily.isNull()) {
        Serial.println("[Weather] Missing current/daily fields");
        return false;
    }

    outWeather.valid        = true;
    outWeather.tempCurrent  = cur["temperature_2m"] | 0.0f;
    outWeather.humidity     = cur["relative_humidity_2m"] | 0;
    outWeather.weatherCode  = cur["weather_code"] | -1;
    outWeather.tempMax      = daily["temperature_2m_max"][0] | 0.0f;
    outWeather.tempMin      = daily["temperature_2m_min"][0] | 0.0f;
    outWeather.updatedEpoch = RtcManager::nowEpochUtc();
    strlcpy(outWeather.conditionZh, wmoCodeToZh(outWeather.weatherCode), sizeof(outWeather.conditionZh));

    Serial.printf("[Weather] Tokyo %.1fC (%.1f~%.1fC), hum=%d%%, %s (WMO %d)\n",
                  outWeather.tempCurrent, outWeather.tempMin, outWeather.tempMax,
                  outWeather.humidity, outWeather.conditionZh, outWeather.weatherCode);
    return true;
}

} // namespace DataFetcher
