#include "web_server.h"
#include "app_state.h"
#include "storage.h"
#include "rtc_manager.h"
#include "hardware_ctrl.h"
#include <WebServer.h>
#include <DNSServer.h>
#include <Update.h>
#include <ArduinoOTA.h>
#include <WiFi.h>
#include <ArduinoJson.h>

namespace {

WebServer server(80);
DNSServer dnsServer;
bool inApMode = false;
bool otaStarted = false;
bool otaAuthorized = false;
bool otaUploadSucceeded = false;
volatile bool refreshRequested = false;
volatile bool wifiReconnectRequested = false;

String getAuthPass() {
    char pass[32] = "";
    if (gState.lock()) {
        strlcpy(pass, gState.config.webPass, sizeof(pass));
        gState.unlock();
    }
    if (strlen(pass) == 0) {
        return String(WEB_AUTH_DEFAULT_PASS);
    }
    return String(pass);
}

bool isDigestAuthenticated() {
    if (!server.hasHeader("Authorization") ||
        !server.header("Authorization").startsWith("Digest ")) {
        return false;
    }
    String pass = getAuthPass();
    return server.authenticate(WEB_AUTH_USER, pass.c_str());
}

bool requireAuth() {
    if (!isDigestAuthenticated()) {
        server.requestAuthentication(DIGEST_AUTH, "ESP32-FX-Weather", "Authentication Required");
        return false;
    }
    return true;
}

void startArduinoOtaIfNeeded() {
    if (otaStarted) return;
    String pass = getAuthPass();
    ArduinoOTA.setHostname(OTA_HOSTNAME);
    ArduinoOTA.setPassword(pass.c_str());
    ArduinoOTA.begin();
    otaStarted = true;
}

const char INDEX_HTML[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP32-S3 汇率天气桌面控制台</title>
<style>
  :root{--bg:#0f172a;--card:#1e293b;--fg:#f1f5f9;--muted:#94a3b8;--acc:#38bdf8;--ok:#22c55e;--bd:#334155}
  body{margin:0;padding:16px;font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",sans-serif;background:var(--bg);color:var(--fg)}
  .wrap{max-width:680px;margin:0 auto}
  h1{font-size:20px;margin:0 0 12px}
  .card{background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:14px;margin-bottom:14px}
  .grid{display:grid;grid-template-columns:1fr 1fr;gap:10px}
  .stat{background:#0b1220;border-radius:8px;padding:10px}
  .stat .k{font-size:12px;color:var(--muted)}
  .stat .v{font-size:20px;font-weight:700;margin-top:4px}
  label{display:block;font-size:13px;color:var(--muted);margin:10px 0 4px}
  input,select{width:100%;box-sizing:border-box;padding:8px 10px;border-radius:8px;border:1px solid var(--bd);background:#0b1220;color:var(--fg);font-size:14px}
  .row{display:flex;gap:10px;flex-wrap:wrap;margin-top:12px}
  button{background:var(--acc);color:#0f172a;border:0;border-radius:8px;padding:9px 14px;font-weight:600;cursor:pointer;font-size:14px}
  button.sec{background:#334155;color:var(--fg)}
  button.ok{background:var(--ok);color:#052e16}
  .chk{display:flex;align-items:center;gap:8px;margin-top:10px;font-size:14px;color:var(--fg)}
  .chk input{width:auto}
  #msg{font-size:13px;color:var(--ok);margin-top:8px;min-height:18px}
  .small{font-size:12px;color:var(--muted)}
</style>
</head>
<body>
<div class="wrap">
  <h1>ESP32-S3 日元汇率 &amp; 东京天气控制台</h1>

  <div class="card">
    <div class="grid">
      <div class="stat"><div class="k">中行现汇卖出价 (100 JPY)</div><div class="v" id="fx">--</div><div class="small" id="fxTime">--</div></div>
      <div class="stat"><div class="k">东京天气</div><div class="v" id="wx">--</div><div class="small" id="wxSub">--</div></div>
      <div class="stat"><div class="k">日本时间 (JST)</div><div class="v" id="jst">--:--</div><div class="small" id="rtcStat">--</div></div>
      <div class="stat"><div class="k">设备状态</div><div class="v" id="ip">--</div><div class="small" id="mem">--</div></div>
    </div>
    <div class="row">
      <button onclick="post('/api/refresh','已触发立即刷新')">立即刷新数据</button>
      <button class="sec" onclick="post('/api/test-led','已触发 WS2812 测试')">测试 WS2812</button>
      <button class="sec" onclick="if(confirm('清空历史汇率曲线？'))post('/api/clear-history','已清空历史记录')">清空历史曲线</button>
    </div>
    <div id="msg"></div>
  </div>

  <div class="card">
    <form id="cfgForm" onsubmit="saveCfg(event)">
      <strong>Wi-Fi、安全与刷新设置</strong>
      <div class="grid">
        <div><label>Wi-Fi SSID</label><input id="wifiSsid" name="wifiSsid"></div>
        <div><label>Wi-Fi 密码（留空则不修改）</label><input id="wifiPass" name="wifiPass" type="password" placeholder="••••••"></div>
      </div>
      <label class="chk"><input id="clearWifiPass" name="clearWifiPass" type="checkbox"> 开放网络（清除已保存的 Wi-Fi 密码）</label>
      <div>
        <label>控制台 / OTA 登录密码（用户 admin，最长 31 字节，留空则不修改）</label>
        <input id="webPass" name="webPass" type="password" placeholder="留空保持当前密码">
      </div>
      <div class="grid">
        <div><label>汇率刷新间隔（秒）</label><input id="fxIntervalSec" name="fxIntervalSec" type="number" min="60" max="3600"></div>
        <div><label>天气刷新间隔（秒）</label><input id="weatherIntervalSec" name="weatherIntervalSec" type="number" min="300" max="7200"></div>
      </div>

      <hr style="border-color:var(--bd);margin:14px 0">
      <strong>显示主题与 PWM 背光</strong>
      <div class="grid">
        <div><label>轮播切屏间隔（秒）</label><input id="pageSwitchSec" name="pageSwitchSec" type="number" min="3" max="60"></div>
        <div><label>黑白主题模式</label>
          <select id="themeMode" name="themeMode">
            <option value="0">自动（白天浅色 / 夜间深色）</option>
            <option value="1">始终深色（黑底）</option>
            <option value="2">始终浅色（白底）</option>
          </select>
        </div>
      </div>
      <label class="chk"><input id="autoDimEnabled" name="autoDimEnabled" type="checkbox"> 启用昼夜自动 PWM 调光</label>
      <div class="grid">
        <div><label>白天背光亮度 (10~255)</label><input id="dayBrightness" name="dayBrightness" type="number" min="10" max="255"></div>
        <div><label>夜间背光亮度 (5~255)</label><input id="nightBrightness" name="nightBrightness" type="number" min="5" max="255"></div>
        <div><label>夜间开始小时 (0~23)</label><input id="nightStartHour" name="nightStartHour" type="number" min="0" max="23"></div>
        <div><label>夜间结束小时 (0~23)</label><input id="nightEndHour" name="nightEndHour" type="number" min="0" max="23"></div>
      </div>

      <hr style="border-color:var(--bd);margin:14px 0">
      <strong>汇率提醒 &amp; WS2812</strong>
      <label class="chk"><input id="alertEnabled" name="alertEnabled" type="checkbox"> 启用目标汇率提醒</label>
      <div class="grid">
        <div><label>目标汇率 (100 JPY = X CNY)</label><input id="alertTargetRate" name="alertTargetRate" type="number" step="0.0001" min="0.1" max="50"></div>
        <div><label>触发条件</label>
          <select id="alertWhenBelow" name="alertWhenBelow">
            <option value="1">低于等于目标价（买日元划算）</option>
            <option value="0">高于等于目标价</option>
          </select>
        </div>
      </div>
      <label>WS2812 亮度上限 (0~255，无遮光罩建议 8~20)</label>
      <input id="ws2812Brightness" name="ws2812Brightness" type="number" min="0" max="255">

      <div class="row">
        <button class="ok" type="submit">保存配置</button>
      </div>
    </form>
  </div>

  <div class="card">
    <strong>OTA 无线固件升级</strong>
    <p class="small">选择 PlatformIO 编译生成的 <code>.pio/build/esp32s3_n16r8/firmware.bin</code> 上传即可无线升级。</p>
    <form method="POST" action="/update" enctype="multipart/form-data">
      <input type="file" name="update" accept=".bin" required>
      <div class="row"><button type="submit">上传并刷写固件</button></div>
    </form>
  </div>
</div>

<script>
async function loadStatus(populateForm){
  const r = await fetch('/api/status');
  if (!r.ok) return;
  const d = await r.json();
  document.getElementById('fx').textContent = d.fxValid ? (d.spotSell.toFixed(4) + ' CNY') : '等待抓取';
  document.getElementById('fxTime').textContent = '发布: ' + d.publishTime + ' | 历史点数: ' + d.historyCount + (d.alertActive ? ' | ★已触发提醒' : '');
  document.getElementById('wx').textContent = d.wxValid ? (d.tempCurrent.toFixed(1) + '°C ' + d.conditionZh) : '等待抓取';
  document.getElementById('wxSub').textContent = d.wxValid ? ('今日 ' + d.tempMin.toFixed(0) + '~' + d.tempMax.toFixed(0) + '°C  湿度 ' + d.humidity + '%') : '--';
  document.getElementById('jst').textContent = d.jstTime;
  document.getElementById('rtcStat').textContent = d.rtcAvailable ? 'DS3231 在线' : '使用系统时钟';
  document.getElementById('ip').textContent = d.ipAddr;
  document.getElementById('mem').textContent = 'Heap ' + d.freeHeapKB + 'KB / PSRAM ' + d.freePsramKB + 'KB';

  if (populateForm) {
    const c = d.config;
    for (const k of ['wifiSsid','fxIntervalSec','weatherIntervalSec','pageSwitchSec','themeMode','dayBrightness','nightBrightness','nightStartHour','nightEndHour','alertTargetRate','ws2812Brightness']){
      const el = document.getElementById(k);
      if (el) el.value = c[k];
    }
    document.getElementById('autoDimEnabled').checked = !!c.autoDimEnabled;
    document.getElementById('alertEnabled').checked = !!c.alertEnabled;
    document.getElementById('alertWhenBelow').value = c.alertWhenBelow ? '1' : '0';
    document.getElementById('clearWifiPass').checked = false;
  }
}

async function saveCfg(e){
  e.preventDefault();
  const webPassVal = document.getElementById('webPass').value;
  if (new TextEncoder().encode(webPassVal).length > 31) {
    document.getElementById('msg').textContent = '保存失败：控制台 / OTA 密码最长 31 字节';
    return;
  }
  const body = {
    wifiSsid: document.getElementById('wifiSsid').value.trim(),
    wifiPass: document.getElementById('wifiPass').value,
    clearWifiPass: document.getElementById('clearWifiPass').checked,
    webPass: webPassVal,
    fxIntervalSec: Number(document.getElementById('fxIntervalSec').value),
    weatherIntervalSec: Number(document.getElementById('weatherIntervalSec').value),
    pageSwitchSec: Number(document.getElementById('pageSwitchSec').value),
    themeMode: Number(document.getElementById('themeMode').value),
    autoDimEnabled: document.getElementById('autoDimEnabled').checked,
    dayBrightness: Number(document.getElementById('dayBrightness').value),
    nightBrightness: Number(document.getElementById('nightBrightness').value),
    nightStartHour: Number(document.getElementById('nightStartHour').value),
    nightEndHour: Number(document.getElementById('nightEndHour').value),
    alertEnabled: document.getElementById('alertEnabled').checked,
    alertTargetRate: Number(document.getElementById('alertTargetRate').value),
    alertWhenBelow: document.getElementById('alertWhenBelow').value === '1',
    ws2812Brightness: Number(document.getElementById('ws2812Brightness').value)
  };
  const r = await fetch('/api/config', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify(body)});
  let errTxt = '保存失败';
  if (!r.ok) {
    try { const j = await r.json(); if (j && j.error) errTxt = '保存失败：' + j.error; } catch (_) {}
  }
  document.getElementById('msg').textContent = r.ok ? '配置已保存！如修改了 Wi-Fi 或密码将自动重启生效。' : errTxt;
  document.getElementById('wifiPass').value = '';
  document.getElementById('webPass').value = '';
  document.getElementById('clearWifiPass').checked = false;
  setTimeout(() => loadStatus(true), 500);
}

async function post(url, txt){
  const r = await fetch(url, {method:'POST'});
  document.getElementById('msg').textContent = r.ok ? txt : '操作失败';
}

loadStatus(true);
setInterval(() => loadStatus(false), 10000);
</script>
</body>
</html>)HTML";

void sendCaptiveRedirect() {
    String url = "http://" + WiFi.softAPIP().toString() + "/";
    server.sendHeader("Location", url, true);
    server.sendHeader("Cache-Control", "no-cache, no-store, must-revalidate");
    server.sendHeader("Pragma", "no-cache");
    server.sendHeader("Expires", "-1");
    server.send(302, "text/plain", "");
}

void handleRoot() {
    if (inApMode) {
        String host = server.hostHeader();
        String apIp = WiFi.softAPIP().toString();
        if (host.length() > 0 && host != apIp && !host.startsWith(apIp + ":")) {
            sendCaptiveRedirect();
            return;
        }
    }
    if (!requireAuth()) return;
    server.send_P(200, "text/html; charset=utf-8", INDEX_HTML);
}

void handleNotFound() {
    if (inApMode) {
        // 对手机 Captive Portal 探测（/generate_204、/hotspot-detect.html 等）直接返回 302 跳转，
        // 避免返回 401 导致 Android / iOS 不自动弹出配网页面
        sendCaptiveRedirect();
        return;
    }
    server.send(404, "text/plain", "Not Found");
}

void handleStatus() {
    if (!requireAuth()) return;
    JsonDocument doc;
    char jstBuf[24] = "--:--:--";
    struct tm t;
    if (RtcManager::getJstTime(t)) {
        snprintf(jstBuf, sizeof(jstBuf), "%04d-%02d-%02d %02d:%02d:%02d",
                 t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
    }

    if (gState.lock()) {
        doc["fxValid"]      = gState.fx.valid;
        doc["spotSell"]     = gState.fx.spotSell;
        doc["spotBuy"]      = gState.fx.spotBuy;
        doc["publishTime"]  = gState.fx.publishTime;
        doc["historyCount"] = gState.history.size();
        doc["alertActive"]  = gState.alertActive;

        doc["wxValid"]      = gState.weather.valid;
        doc["tempCurrent"]  = gState.weather.tempCurrent;
        doc["tempMax"]      = gState.weather.tempMax;
        doc["tempMin"]      = gState.weather.tempMin;
        doc["humidity"]     = gState.weather.humidity;
        doc["conditionZh"]  = gState.weather.conditionZh;

        doc["jstTime"]      = jstBuf;
        doc["rtcAvailable"] = gState.rtcAvailable;
        doc["ipAddr"]       = gState.ipAddr;
        doc["freeHeapKB"]   = ESP.getFreeHeap() / 1024;
        doc["freePsramKB"]  = ESP.getFreePsram() / 1024;

        JsonObject c = doc["config"].to<JsonObject>();
        c["wifiSsid"]           = gState.config.wifiSsid;
        c["fxIntervalSec"]      = gState.config.fxIntervalSec;
        c["weatherIntervalSec"] = gState.config.weatherIntervalSec;
        c["pageSwitchSec"]      = gState.config.pageSwitchSec;
        c["themeMode"]          = static_cast<uint8_t>(gState.config.themeMode);
        c["autoDimEnabled"]     = gState.config.autoDimEnabled;
        c["dayBrightness"]      = gState.config.dayBrightness;
        c["nightBrightness"]    = gState.config.nightBrightness;
        c["nightStartHour"]     = gState.config.nightStartHour;
        c["nightEndHour"]       = gState.config.nightEndHour;
        c["alertEnabled"]       = gState.config.alertEnabled;
        c["alertTargetRate"]    = gState.config.alertTargetRate;
        c["alertWhenBelow"]     = gState.config.alertWhenBelow;
        c["ws2812Brightness"]   = gState.config.ws2812Brightness;
        gState.unlock();
    }

    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

void handleSaveConfig() {
    if (!requireAuth()) return;
    if (!server.hasArg("plain")) {
        server.send(400, "text/plain", "Missing JSON body");
        return;
    }

    JsonDocument doc;
    if (deserializeJson(doc, server.arg("plain"))) {
        server.send(400, "text/plain", "Invalid JSON");
        return;
    }

    const char* newWebPwdPrecheck = doc["webPass"] | "";
    if (strlen(newWebPwdPrecheck) >= sizeof(AppConfig::webPass)) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"密码最长 31 字节\"}");
        return;
    }

    bool wifiChanged = false;
    bool webPassChanged = false;
    if (gState.lock()) {
        AppConfig& cfg = gState.config;
        const char* newSsid   = doc["wifiSsid"] | "";
        const char* newPass   = doc["wifiPass"] | "";
        bool clearWifiPass    = doc["clearWifiPass"] | false;
        const char* newWebPwd = doc["webPass"] | "";

        if (strcmp(cfg.wifiSsid, newSsid) != 0) {
            strlcpy(cfg.wifiSsid, newSsid, sizeof(cfg.wifiSsid));
            wifiChanged = true;
        }
        if (clearWifiPass) {
            if (strlen(cfg.wifiPass) > 0) {
                cfg.wifiPass[0] = '\0';
                wifiChanged = true;
            }
        } else if (strlen(newPass) > 0 && strcmp(cfg.wifiPass, newPass) != 0) {
            strlcpy(cfg.wifiPass, newPass, sizeof(cfg.wifiPass));
            wifiChanged = true;
        }
        if (strlen(newWebPwd) > 0 && strcmp(cfg.webPass, newWebPwd) != 0) {
            strlcpy(cfg.webPass, newWebPwd, sizeof(cfg.webPass));
            webPassChanged = true;
        }

        cfg.fxIntervalSec      = constrain(doc["fxIntervalSec"] | cfg.fxIntervalSec, 60, 3600);
        cfg.weatherIntervalSec = constrain(doc["weatherIntervalSec"] | cfg.weatherIntervalSec, 300, 7200);
        cfg.pageSwitchSec      = constrain(doc["pageSwitchSec"] | cfg.pageSwitchSec, 3, 60);
        cfg.themeMode          = static_cast<ThemeMode>(constrain(doc["themeMode"] | static_cast<int>(cfg.themeMode), 0, 2));
        cfg.autoDimEnabled     = doc["autoDimEnabled"] | cfg.autoDimEnabled;
        cfg.dayBrightness      = constrain(doc["dayBrightness"] | cfg.dayBrightness, 10, 255);
        cfg.nightBrightness    = constrain(doc["nightBrightness"] | cfg.nightBrightness, 5, 255);
        cfg.nightStartHour     = constrain(doc["nightStartHour"] | cfg.nightStartHour, 0, 23);
        cfg.nightEndHour       = constrain(doc["nightEndHour"] | cfg.nightEndHour, 0, 23);
        cfg.alertEnabled       = doc["alertEnabled"] | cfg.alertEnabled;
        cfg.alertTargetRate    = doc["alertTargetRate"] | cfg.alertTargetRate;
        cfg.alertWhenBelow     = doc["alertWhenBelow"] | cfg.alertWhenBelow;
        cfg.ws2812Brightness   = constrain(doc["ws2812Brightness"] | cfg.ws2812Brightness, 0, 255);

        // 重新评估提醒状态
        if (gState.fx.valid && cfg.alertEnabled) {
            gState.alertActive = cfg.alertWhenBelow
                ? (gState.fx.spotSell <= cfg.alertTargetRate)
                : (gState.fx.spotSell >= cfg.alertTargetRate);
        } else {
            gState.alertActive = false;
        }

        Storage::saveConfig(cfg);
        gState.configVersion++;
        gState.dataVersion++;
        gState.unlock();
    }

    if (webPassChanged && otaStarted) {
        // ArduinoOTA 内部仅在首次初始化且密码为空时接受 setPassword()，
        // 立即停止旧 OTA 服务并触发重启以应用新密码
        ArduinoOTA.end();
        otaStarted = false;
        wifiReconnectRequested = true;
    }
    if (wifiChanged) {
        wifiReconnectRequested = true;
    }
    server.send(200, "application/json", "{\"ok\":true}");
}

void handleOtaUpload() {
    HTTPUpload& upload = server.upload();
    if (upload.status == UPLOAD_FILE_START) {
        otaUploadSucceeded = false;
        otaAuthorized = isDigestAuthenticated();
        if (!otaAuthorized) {
            Serial.println("[OTA] Unauthorized upload rejected");
            return;
        }
        Serial.printf("[OTA] Web upload start: %s\n", upload.filename.c_str());
        if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
            Update.printError(Serial);
        }
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (!otaAuthorized) return;
        if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
            Update.printError(Serial);
        }
    } else if (upload.status == UPLOAD_FILE_END) {
        if (!otaAuthorized) return;
        if (Update.end(true)) {
            otaUploadSucceeded = true;
            Serial.printf("[OTA] Upload success: %u bytes\n", upload.totalSize);
        } else {
            Update.printError(Serial);
        }
    } else if (upload.status == UPLOAD_FILE_ABORTED) {
        if (otaAuthorized) {
            Update.abort();
        }
        otaAuthorized = false;
        otaUploadSucceeded = false;
        Serial.println("[OTA] Upload aborted");
    }
}

void handleOtaDone() {
    bool wasAuthorized = otaAuthorized;
    bool uploadOk = otaUploadSucceeded;
    otaAuthorized = false;
    otaUploadSucceeded = false;

    if (!requireAuth()) {
        return;
    }
    bool ok = wasAuthorized && uploadOk && !Update.hasError();
    server.sendHeader("Connection", "close");
    server.send(ok ? 200 : 500, "text/html; charset=utf-8",
                ok ? "<h3>固件升级成功，设备正在重启...</h3>" : "<h3>固件升级失败，请检查串口日志。</h3>");
    if (ok) {
        delay(800);
        ESP.restart();
    }
}

} // namespace

namespace WebConsole {

void begin(bool apMode) {
    inApMode = apMode;
    if (apMode) {
        dnsServer.setErrorReplyCode(DNSReplyCode::NoError);
        dnsServer.start(53, "*", WiFi.softAPIP());
    }

    server.on("/", HTTP_GET, handleRoot);
    server.on("/api/status", HTTP_GET, handleStatus);
    server.on("/api/config", HTTP_POST, handleSaveConfig);
    server.on("/api/refresh", HTTP_POST, []() {
        if (!requireAuth()) return;
        refreshRequested = true;
        server.send(200, "application/json", "{\"ok\":true}");
    });
    server.on("/api/test-led", HTTP_POST, []() {
        if (!requireAuth()) return;
        HardwareCtrl::triggerLedTest(2500);
        server.send(200, "application/json", "{\"ok\":true}");
    });
    server.on("/api/clear-history", HTTP_POST, []() {
        if (!requireAuth()) return;
        if (gState.lock()) {
            Storage::clearHistory(gState.history);
            gState.dataVersion++;
            gState.unlock();
        }
        server.send(200, "application/json", "{\"ok\":true}");
    });
    server.on("/update", HTTP_POST, handleOtaDone, handleOtaUpload);
    server.onNotFound(handleNotFound);
    server.begin();

    if (!apMode) {
        startArduinoOtaIfNeeded();
    }
    Serial.printf("[Web] Server started on %s (user=%s)\n",
                  apMode ? WiFi.softAPIP().toString().c_str() : WiFi.localIP().toString().c_str(),
                  WEB_AUTH_USER);
}

void onStaConnected() {
    if (inApMode) {
        dnsServer.stop();
        inApMode = false;
    }
    startArduinoOtaIfNeeded();
    Serial.printf("[Web] Switched to STA mode on %s\n", WiFi.localIP().toString().c_str());
}

void loop() {
    if (inApMode) {
        dnsServer.processNextRequest();
    }
    if (otaStarted) {
        ArduinoOTA.handle();
    }
    server.handleClient();
}

bool consumeRefreshRequest() {
    if (refreshRequested) {
        refreshRequested = false;
        return true;
    }
    return false;
}

bool consumeWifiReconnectRequest() {
    if (wifiReconnectRequested) {
        wifiReconnectRequested = false;
        return true;
    }
    return false;
}

} // namespace WebConsole
