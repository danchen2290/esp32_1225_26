#include "rtc_manager.h"
#include "config.h"
#include <Wire.h>
#include <RTClib.h>
#include <sys/time.h>
#include <esp_sntp.h>

namespace {
    RTC_DS3231 rtc;
    bool rtcFound = false;
    bool rtcTimeValid = false;
    volatile bool sntpSynced = false;

    void setSystemUtcTime(uint32_t epochUtc) {
        struct timeval tv;
        tv.tv_sec = static_cast<time_t>(epochUtc);
        tv.tv_usec = 0;
        settimeofday(&tv, nullptr);
    }

    void onSntpSync(struct timeval* /*tv*/) {
        sntpSynced = true;
    }
}

namespace RtcManager {

bool begin() {
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
    rtcFound = rtc.begin(&Wire);
    if (!rtcFound) {
        Serial.println("[RTC] DS3231 not found on I2C (will use NTP/system clock)");
        return false;
    }

    if (rtc.lostPower()) {
        rtcTimeValid = false;
        Serial.println("[RTC] DS3231 lost power, ignoring stored time until NTP sync");
    } else {
        DateTime dt = rtc.now();
        if (dt.year() >= 2024) {
            rtcTimeValid = true;
            setSystemUtcTime(dt.unixtime());
            Serial.printf("[RTC] DS3231 loaded UTC %04d-%02d-%02d %02d:%02d:%02d\n",
                          dt.year(), dt.month(), dt.day(),
                          dt.hour(), dt.minute(), dt.second());
        } else {
            rtcTimeValid = false;
        }
    }
    return true;
}

bool isAvailable() {
    return rtcFound;
}

bool pollPendingSync() {
    if (!sntpSynced) return false;
    time_t now = 0;
    time(&now);
    if (now > 1700000000L) {
        sntpSynced = false;
        if (rtcFound) {
            rtc.adjust(DateTime(static_cast<uint32_t>(now)));
            rtcTimeValid = true;
            Serial.println("[RTC] DS3231 synced from NTP");
        }
        return true;
    }
    return false;
}

bool syncFromNtp(uint32_t timeoutMs) {
    // 使用 SNTP 回调确认本次确实收到新响应，避免把旧的 DS3231 时间误判为同步成功
    sntpSynced = false;
    sntp_set_time_sync_notification_cb(onSntpSync);

    // 系统内部保持 UTC，展示时统一加 JST (+9h)
    configTime(0, 0, NTP_SERVER_1, NTP_SERVER_2);
    uint32_t start = millis();
    while (millis() - start < timeoutMs) {
        if (pollPendingSync()) {
            return true;
        }
        delay(100);
    }
    Serial.println("[RTC] NTP sync timed out (will write back to DS3231 if fallback server responds later)");
    return false;
}

uint32_t nowEpochUtc() {
    time_t now = 0;
    time(&now);
    if (now > 1700000000L) {
        return static_cast<uint32_t>(now);
    }
    if (rtcFound && rtcTimeValid) {
        DateTime dt = rtc.now();
        if (dt.year() >= 2024) {
            return dt.unixtime();
        }
    }
    return 0;
}

bool getJstTime(struct tm& outTm) {
    uint32_t utc = nowEpochUtc();
    if (utc == 0) return false;
    time_t jst = static_cast<time_t>(utc + JST_UTC_OFFSET_SEC);
    gmtime_r(&jst, &outTm);
    return true;
}

bool isNightTime(uint8_t nightStartHour, uint8_t nightEndHour) {
    struct tm t;
    if (!getJstTime(t)) return false;
    uint8_t h = static_cast<uint8_t>(t.tm_hour);
    if (nightStartHour > nightEndHour) {
        return (h >= nightStartHour || h < nightEndHour);
    }
    return (h >= nightStartHour && h < nightEndHour);
}

} // namespace RtcManager
