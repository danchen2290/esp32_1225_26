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
#include <esp_system.h>

namespace {

WebServer server(80);
DNSServer dnsServer;
bool inApMode = false;
bool otaStarted = false;
bool otaAuthorized = false;
bool otaUploadSucceeded = false;
volatile bool refreshRequested = false;
volatile bool wifiReconnectRequested = false;

constexpr size_t MAX_AUTH_SESSIONS = 4;
constexpr uint32_t SESSION_TTL_MS = 24UL * 3600UL * 1000UL;

struct AuthSession {
    bool active = false;
    char token[33] = "";
    IPAddress ip;
    uint32_t lastSeenMs = 0;
};

AuthSession authSessions[MAX_AUTH_SESSIONS];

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

bool constantTimeEquals(const char* a, const char* b) {
    size_t la = strlen(a);
    size_t lb = strlen(b);
    size_t maxLen = (la > lb) ? la : lb;
    uint8_t diff = static_cast<uint8_t>(la ^ lb);
    for (size_t i = 0; i < maxLen; ++i) {
        uint8_t ca = (i < la) ? static_cast<uint8_t>(a[i]) : 0;
        uint8_t cb = (i < lb) ? static_cast<uint8_t>(b[i]) : 0;
        diff |= static_cast<uint8_t>(ca ^ cb);
    }
    return diff == 0;
}

void generateSessionToken(char out[33]) {
    for (int i = 0; i < 4; ++i) {
        uint32_t r = esp_random();
        snprintf(out + i * 8, 9, "%08lx", static_cast<unsigned long>(r));
    }
    out[32] = '\0';
}

String extractCookieSid() {
    if (!server.hasHeader("Cookie")) return "";
    String cookie = server.header("Cookie");
    int pos = cookie.indexOf("sid=");
    if (pos < 0) return "";
    int start = pos + 4;
    int end = cookie.indexOf(';', start);
    String sid = (end < 0) ? cookie.substring(start) : cookie.substring(start, end);
    sid.trim();
    return sid;
}

void clearAllSessions() {
    for (auto& s : authSessions) {
        s.active = false;
        s.token[0] = '\0';
    }
}

void rememberClientSession(const IPAddress& ip, char outToken[33]) {
    uint32_t now = millis();
    generateSessionToken(outToken);

    int slot = -1;
    uint32_t oldestAge = 0;
    int oldestSlot = 0;
    for (size_t i = 0; i < MAX_AUTH_SESSIONS; ++i) {
        if (authSessions[i].active && authSessions[i].ip == ip) {
            slot = static_cast<int>(i);
            break;
        }
        if (!authSessions[i].active && slot < 0) {
            slot = static_cast<int>(i);
        }
        uint32_t age = now - authSessions[i].lastSeenMs;
        if (age >= oldestAge) {
            oldestAge = age;
            oldestSlot = static_cast<int>(i);
        }
    }
    if (slot < 0) slot = oldestSlot;

    authSessions[slot].active = true;
    strlcpy(authSessions[slot].token, outToken, sizeof(authSessions[slot].token));
    authSessions[slot].ip = ip;
    authSessions[slot].lastSeenMs = now;
}

bool isSessionAuthenticated() {
    uint32_t now = millis();
    IPAddress remoteIp = server.client().remoteIP();
    String sid = extractCookieSid();

    for (auto& s : authSessions) {
        if (!s.active) continue;
        if ((now - s.lastSeenMs) > SESSION_TTL_MS) {
            s.active = false;
            continue;
        }
        bool tokenMatch = (sid.length() == 32 && constantTimeEquals(sid.c_str(), s.token));
        bool ipMatch = (remoteIp != IPAddress(0, 0, 0, 0) && s.ip == remoteIp);
        if (tokenMatch || ipMatch) {
            s.lastSeenMs = now;
            return true;
        }
    }
    return false;
}

bool requireAuth() {
    if (!isSessionAuthenticated()) {
        server.send(401, "application/json", "{\"ok\":false,\"error\":\"请先登录\"}");
        return false;
    }
    return true;
}

uint32_t parseHexColor(const char* hexStr, uint32_t fallback) {
    if (!hexStr) return fallback;
    if (hexStr[0] == '#') hexStr++;
    if (strlen(hexStr) != 6) return fallback;
    char* endPtr = nullptr;
    unsigned long v = strtoul(hexStr, &endPtr, 16);
    if (!endPtr || *endPtr != '\0') return fallback;
    return static_cast<uint32_t>(v) & 0xFFFFFFU;
}

const char LOGIN_HTML[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>登录 - ESP32-S3 控制台</title>
<style>
  :root{--bg:#0f172a;--card:#1e293b;--fg:#f1f5f9;--muted:#94a3b8;--acc:#38bdf8;--err:#f87171;--bd:#334155}
  body{margin:0;min-height:100vh;display:flex;align-items:center;justify-content:center;padding:16px;font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",sans-serif;background:var(--bg);color:var(--fg)}
  .box{width:100%;max-width:340px;background:var(--card);border:1px solid var(--bd);border-radius:14px;padding:20px}
  h1{font-size:18px;margin:0 0 6px}
  p{font-size:12px;color:var(--muted);margin:0 0 14px}
  label{display:block;font-size:13px;color:var(--muted);margin:10px 0 4px}
  input{width:100%;box-sizing:border-box;padding:10px;border-radius:8px;border:1px solid var(--bd);background:#0b1220;color:var(--fg);font-size:15px}
  button{width:100%;margin-top:16px;background:var(--acc);color:#0f172a;border:0;border-radius:8px;padding:10px;font-weight:700;font-size:15px;cursor:pointer}
  #err{font-size:13px;color:var(--err);margin-top:10px;min-height:18px}
</style>
</head>
<body>
<div class="box">
  <h1>ESP32-S3 桌面控制台</h1>
  <p>登录一次后将记住当前设备 IP 与会话，无需反复登录。</p>
  <form onsubmit="doLogin(event)">
    <label>账号</label>
    <input id="u" value="admin" autocomplete="username" required>
    <label>密码</label>
    <input id="p" type="password" placeholder="默认 esp32desk" autocomplete="current-password" required autofocus>
    <button type="submit">登录后台</button>
    <div id="err"></div>
  </form>
</div>
<script>
async function doLogin(e){
  e.preventDefault();
  document.getElementById('err').textContent = '';
  const r = await fetch('/api/login', {
    method:'POST',
    headers:{'Content-Type':'application/json'},
    body:JSON.stringify({user:document.getElementById('u').value.trim(), pass:document.getElementById('p').value})
  });
  if (r.ok) {
    location.replace('/');
  } else {
    let msg = '账号或密码错误';
    try { const j = await r.json(); if (j && j.error) msg = j.error; } catch(_) {}
    document.getElementById('err').textContent = msg;
  }
}
</script>
</body>
</html>)HTML";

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
  .wheel-wrap{display:flex;align-items:center;gap:14px;flex-wrap:wrap;margin-top:8px}
  #rgbWheel{border-radius:50%;cursor:crosshair;touch-action:none;border:2px solid var(--bd);flex-shrink:0}
  .swatches{display:flex;gap:8px;flex-wrap:wrap;margin-top:8px}
  .sw{width:26px;height:26px;border-radius:50%;border:2px solid var(--bd);cursor:pointer;padding:0}
  .color-row{display:flex;align-items:center;gap:8px}
  .color-row input[type=color]{width:44px;height:36px;padding:2px;cursor:pointer}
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
      <button class="sec" onclick="doLogout()">退出登录</button>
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
      <strong>汇率提醒 &amp; WS2812 灯效</strong>
      <label class="chk"><input id="alertEnabled" name="alertEnabled" type="checkbox"> 启用目标汇率闪烁提醒（达标时优先绿色快闪）</label>
      <div class="grid">
        <div><label>目标汇率 (100 JPY = X CNY)</label><input id="alertTargetRate" name="alertTargetRate" type="number" step="0.0001" min="0.1" max="50"></div>
        <div><label>触发条件</label>
          <select id="alertWhenBelow" name="alertWhenBelow">
            <option value="1">低于等于目标价（买日元划算）</option>
            <option value="0">高于等于目标价</option>
          </select>
        </div>
      </div>

      <label class="chk"><input id="ledEnabled" name="ledEnabled" type="checkbox"> 开启 WS2812 灯效（也可长按微动开关 0.8 秒切换）</label>
      <div class="grid">
        <div><label>灯效模式</label>
          <select id="ledMode" name="ledMode">
            <option value="0">自动冷暖呼吸（低温蓝 / 高温红 / 舒适区自定义色）</option>
            <option value="1">自定义颜色呼吸</option>
            <option value="2">自定义颜色常亮</option>
          </select>
        </div>
        <div><label>WS2812 亮度上限 (0~255，无遮光罩建议 8~20)</label>
          <input id="ws2812Brightness" name="ws2812Brightness" type="number" min="0" max="255">
        </div>
        <div><label>寒冷蓝灯阈值 (°C，低于此温度蓝呼吸)</label>
          <input id="tempColdC" name="tempColdC" type="number" step="0.5" min="-20" max="35">
        </div>
        <div><label>炎热红灯阈值 (°C，高于此温度红呼吸)</label>
          <input id="tempHotC" name="tempHotC" type="number" step="0.5" min="0" max="50">
        </div>
      </div>

      <label>RGB 圆盘调色（用于舒适温度呼吸或自定义模式）</label>
      <div class="wheel-wrap">
        <canvas id="rgbWheel" width="136" height="136"></canvas>
        <div style="flex:1;min-width:170px">
          <div class="color-row">
            <input id="ledColor" name="ledColor" type="color" value="#00b4ff">
            <span id="ledColorHex" style="font-family:monospace;font-size:14px">#00B4FF</span>
          </div>
          <div class="swatches">
            <button type="button" class="sw" style="background:#0078ff" title="冰蓝" onclick="setLedColor('#0078ff')"></button>
            <button type="button" class="sw" style="background:#ff2814" title="暖红" onclick="setLedColor('#ff2814')"></button>
            <button type="button" class="sw" style="background:#00e676" title="薄荷绿" onclick="setLedColor('#00e676')"></button>
            <button type="button" class="sw" style="background:#ffb300" title="琥珀金" onclick="setLedColor('#ffb300')"></button>
            <button type="button" class="sw" style="background:#a855f7" title="极光紫" onclick="setLedColor('#a855f7')"></button>
            <button type="button" class="sw" style="background:#ffe4b5" title="暖白" onclick="setLedColor('#ffe4b5')"></button>
          </div>
          <div class="small" style="margin-top:6px">拖动左侧圆盘或点击色块，保存后即刻生效</div>
        </div>
      </div>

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
let ledEnabledDirty = false;
function setLedColor(hex){
  const v = hex.toLowerCase();
  document.getElementById('ledColor').value = v;
  document.getElementById('ledColorHex').textContent = v.toUpperCase();
}

function initRgbWheel(){
  const cv = document.getElementById('rgbWheel');
  if (!cv) return;
  const ctx = cv.getContext('2d');
  const w = cv.width, h = cv.height, cx = w / 2, cy = h / 2, r = w / 2;
  const img = ctx.createImageData(w, h);
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const dx = x - cx, dy = y - cy;
      const dist = Math.sqrt(dx * dx + dy * dy);
      if (dist <= r) {
        const hue = (Math.atan2(dy, dx) * 180 / Math.PI + 360) % 360;
        const sat = dist / r;
        const c = sat, xx = c * (1 - Math.abs((hue / 60) % 2 - 1)), m = 1 - c;
        let rr = 0, gg = 0, bb = 0;
        if (hue < 60) { rr = c; gg = xx; }
        else if (hue < 120) { rr = xx; gg = c; }
        else if (hue < 180) { gg = c; bb = xx; }
        else if (hue < 240) { gg = xx; bb = c; }
        else if (hue < 300) { rr = xx; bb = c; }
        else { rr = c; bb = xx; }
        const idx = (y * w + x) * 4;
        img.data[idx]     = Math.round((rr + m) * 255);
        img.data[idx + 1] = Math.round((gg + m) * 255);
        img.data[idx + 2] = Math.round((bb + m) * 255);
        img.data[idx + 3] = 255;
      }
    }
  }
  ctx.putImageData(img, 0, 0);

  const pick = (ev) => {
    const rect = cv.getBoundingClientRect();
    const px = Math.floor(((ev.clientX - rect.left) / rect.width) * w);
    const py = Math.floor(((ev.clientY - rect.top) / rect.height) * h);
    if (px < 0 || py < 0 || px >= w || py >= h) return;
    const d = ctx.getImageData(px, py, 1, 1).data;
    if (d[3] === 0) return;
    const hex = '#' + [d[0], d[1], d[2]].map(v => v.toString(16).padStart(2, '0')).join('');
    setLedColor(hex);
  };
  let dragging = false;
  cv.addEventListener('pointerdown', (ev) => { dragging = true; cv.setPointerCapture(ev.pointerId); pick(ev); });
  cv.addEventListener('pointermove', (ev) => { if (dragging) pick(ev); });
  cv.addEventListener('pointerup', () => { dragging = false; });
  document.getElementById('ledColor').addEventListener('input', (ev) => setLedColor(ev.target.value));
  document.getElementById('ledEnabled').addEventListener('change', () => { ledEnabledDirty = true; });
}

async function loadStatus(populateForm){
  const r = await fetch('/api/status');
  if (r.status === 401) { location.reload(); return; }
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
    for (const k of ['wifiSsid','fxIntervalSec','weatherIntervalSec','pageSwitchSec','themeMode','dayBrightness','nightBrightness','nightStartHour','nightEndHour','alertTargetRate','ws2812Brightness','ledMode','tempColdC','tempHotC']){
      const el = document.getElementById(k);
      if (el) el.value = c[k];
    }
    document.getElementById('autoDimEnabled').checked = !!c.autoDimEnabled;
    document.getElementById('alertEnabled').checked = !!c.alertEnabled;
    document.getElementById('alertWhenBelow').value = c.alertWhenBelow ? '1' : '0';
    document.getElementById('ledEnabled').checked = !!c.ledEnabled;
    ledEnabledDirty = false;
    if (c.ledColor) setLedColor(c.ledColor);
    document.getElementById('clearWifiPass').checked = false;
  } else if (!ledEnabledDirty && d.config) {
    document.getElementById('ledEnabled').checked = !!d.config.ledEnabled;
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
    ws2812Brightness: Number(document.getElementById('ws2812Brightness').value),
    ledMode: Number(document.getElementById('ledMode').value),
    ledColor: document.getElementById('ledColor').value,
    tempColdC: Number(document.getElementById('tempColdC').value),
    tempHotC: Number(document.getElementById('tempHotC').value)
  };
  if (ledEnabledDirty) {
    body.ledEnabled = document.getElementById('ledEnabled').checked;
  }
  const r = await fetch('/api/config', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify(body)});
  if (r.status === 401) { location.reload(); return; }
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
  if (r.status === 401) { location.reload(); return; }
  document.getElementById('msg').textContent = r.ok ? txt : '操作失败';
}

async function doLogout(){
  await fetch('/api/logout', {method:'POST'});
  location.reload();
}

initRgbWheel();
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
    if (!isSessionAuthenticated()) {
        server.sendHeader("Cache-Control", "no-cache, no-store, must-revalidate");
        server.send_P(200, "text/html; charset=utf-8", LOGIN_HTML);
        return;
    }
    server.send_P(200, "text/html; charset=utf-8", INDEX_HTML);
}

void handleLogin() {
    if (!server.hasArg("plain")) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"缺少登录信息\"}");
        return;
    }
    JsonDocument doc;
    if (deserializeJson(doc, server.arg("plain"))) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"无效请求\"}");
        return;
    }
    const char* user = doc["user"] | "";
    const char* pass = doc["pass"] | "";
    String expectedPass = getAuthPass();

    if (!constantTimeEquals(user, WEB_AUTH_USER) || !constantTimeEquals(pass, expectedPass.c_str())) {
        server.send(401, "application/json", "{\"ok\":false,\"error\":\"账号或密码错误\"}");
        return;
    }

    char token[33] = "";
    rememberClientSession(server.client().remoteIP(), token);
    String cookie = String("sid=") + token + "; Path=/; Max-Age=86400; HttpOnly; SameSite=Lax";
    server.sendHeader("Set-Cookie", cookie, true);
    server.send(200, "application/json", "{\"ok\":true}");
}

void handleLogout() {
    IPAddress remoteIp = server.client().remoteIP();
    String sid = extractCookieSid();
    for (auto& s : authSessions) {
        if (!s.active) continue;
        if (s.ip == remoteIp || (sid.length() == 32 && constantTimeEquals(sid.c_str(), s.token))) {
            s.active = false;
            s.token[0] = '\0';
        }
    }
    server.sendHeader("Set-Cookie", "sid=; Path=/; Max-Age=0; HttpOnly; SameSite=Lax", true);
    server.send(200, "application/json", "{\"ok\":true}");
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
        c["ledEnabled"]         = gState.config.ledEnabled;
        c["ledMode"]            = static_cast<uint8_t>(gState.config.ledMode);
        char colorHex[8];
        snprintf(colorHex, sizeof(colorHex), "#%06lx",
                 static_cast<unsigned long>(gState.config.ledColor & 0xFFFFFFU));
        c["ledColor"]           = colorHex;
        c["tempColdC"]          = gState.config.tempColdC;
        c["tempHotC"]           = gState.config.tempHotC;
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

    float curCold = 10.0f, curHot = 28.0f;
    if (gState.lock()) {
        curCold = gState.config.tempColdC;
        curHot = gState.config.tempHotC;
        gState.unlock();
    }
    float nextCold = constrain(doc["tempColdC"] | curCold, -20.0f, 35.0f);
    float nextHot  = constrain(doc["tempHotC"] | curHot, 0.0f, 50.0f);
    if (nextHot <= nextCold) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"高温红灯阈值必须高于低温蓝灯阈值\"}");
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
        cfg.ledEnabled         = doc["ledEnabled"] | cfg.ledEnabled;
        cfg.ledMode            = static_cast<LedMode>(constrain(doc["ledMode"] | static_cast<int>(cfg.ledMode), 0, 2));
        if (doc["ledColor"].is<const char*>()) {
            cfg.ledColor = parseHexColor(doc["ledColor"].as<const char*>(), cfg.ledColor);
        }
        cfg.tempColdC          = nextCold;
        cfg.tempHotC           = nextHot;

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

    if (webPassChanged) {
        clearAllSessions();
        if (otaStarted) {
            // ArduinoOTA 内部仅在首次初始化且密码为空时接受 setPassword()，
            // 立即停止旧 OTA 服务并触发重启以应用新密码
            ArduinoOTA.end();
            otaStarted = false;
            wifiReconnectRequested = true;
        }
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
        otaAuthorized = isSessionAuthenticated();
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

    const char* headerKeys[] = {"Cookie"};
    server.collectHeaders(headerKeys, 1);

    server.on("/", HTTP_GET, handleRoot);
    server.on("/api/login", HTTP_POST, handleLogin);
    server.on("/api/logout", HTTP_POST, handleLogout);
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
