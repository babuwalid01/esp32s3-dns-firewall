// SPDX-License-Identifier: MPL-2.0
#include <WiFi.h>
#include <WiFiUdp.h>
#include <DNSServer.h>
#include <WebServer.h>
#include <Wire.h>
#include <RtcDS3231.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <esp_ota_ops.h>
#include <time.h>
#include <Preferences.h>

Preferences preferences;
WebServer server(80);
DNSServer portalDnsServer;

// Captive Portal AP Credentials
const char* apSsid     = "DNS-Firewall-Setup";
const char* apPassword = ""; // Open AP for easy captive portal entry

// Saved STA Wi-Fi Credentials (Loaded from Preferences)
String savedWifiSsid = "";
String savedWifiPass = "";
bool portalActive    = false;
bool wifiConnectAttempted = false;
unsigned long portalStartTime = 0;
const unsigned long WIFI_CONNECT_TIMEOUT = 15000;

// Network Coder Version Details
const char* DEV_VERSION = "S3.26.12.07-WEB";
const char* MFG_DATE    = "26-12-07";
const char* DEVELOPER   = "Walid Ul Islam";

// ==================== I2C BUS SETTINGS ====================
#define I2C_SDA_PIN 8
#define I2C_SCL_PIN 9

// RTC DS3231 Setup
RtcDS3231<TwoWire> Rtc(Wire);
bool rtcValid = false;

// OLED Display SSD1306 Setup (128x64 Pixel, Address 0x3C)
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_RESET -1
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
bool oledAvailable = false;
unsigned long lastOledUpdate = 0;
const unsigned long OLED_UPDATE_INTERVAL = 1000;

// Pixel Shifting Variables (Left/Right Burn-in Protection every 2 minutes)
int pixelShiftX = 0;
unsigned long lastPixelShiftTime = 0;
const unsigned long PIXEL_SHIFT_INTERVAL = 120000; // 2 minutes

// ==================== 4-BUTTON NAVIGATION PINS (GPIO 4 - 7) ====================
// External 10kΩ pull-up resistors to 3.3V, button switches GPIO to GND (Active LOW)
#define BTN_OK_PIN   4   // OK / SELECT (Long Press > 2s on Clear Cache)
#define BTN_UP_PIN   5   // UP / NEXT / SCROLL
#define BTN_DOWN_PIN 6   // DOWN / PREV / SCROLL
#define BTN_BACK_PIN 7   // BACK / HOME

int currentScreen = 0;
bool isQuickMenuOpen = false;
int quickMenuCursor = 0;
int setupCursorPos = 0;

// Configurable Variables
int nightStartHour = 22;

// Button Debounce & Long Press Variables
unsigned long lastDebounceTime = 0;
const unsigned long debounceDelay = 50;
bool lastOkState = HIGH;
unsigned long okPressStartTime = 0;
bool okButtonLongPressHandled = false;

bool lastUpState = HIGH;
bool lastDownState = HIGH;
bool lastBackState = HIGH;

const uint16_t DNS_PORT = 53;
const char* upstreamDNS = "1.1.1.3";

WiFiUDP dnsServer;
uint8_t* packetBuffer = NULL;

// GPIO Pin Configurations (GPIO 13 / Fan logic removed & freed)
#define LED_RTC_STATUS    2
#define MIDNIGHT_PIN      10
#define BUZZER_PIN        14
#define LED_HEARTBEAT     15
#define LED_DNS           16
#define LED_BLOCK         17
#define NIGHT_PIN         18
#define LED_WIFI_SEARCH   38
#define LED_WIFI_STABLE   39

// Persistent Counters (Saved via Preferences)
unsigned long totalRequests = 0;
unsigned long allowedRequests = 0;
unsigned long blockedRequests = 0;

unsigned long lastHeartbeat = 0;
bool heartbeatState = false;
bool rtcLedState = false;

unsigned long midnightPinOffTime = 0;
bool midnightTriggeredToday = false;

unsigned long lastWifiSearchBlink = 0;
bool wifiSearchLedState = false;

unsigned long dnsLedOffTime = 0;
unsigned long blockLedOffTime = 0;
const unsigned long LED_FLASH_DURATION = 60;

unsigned long lastWifiReconnectAttempt = 0;
const unsigned long RECONNECT_INTERVAL = 5000;

// Custom Domain Blocklist (User-Configured)
// Add your own domains to block below in lowercase (e.g., "ads.example.com").
// Keep entries empty or add custom hostnames as needed for your local network.
const char* const blacklist[] PROGMEM = {
  // "ads.example.com",
  // "tracker.example.net"
};
const int blacklistCount = sizeof(blacklist) / sizeof(blacklist[0]);

// Function Prototypes
void sendInstantBlock(IPAddress clientIP, uint16_t clientPort, uint8_t* buffer, int size);
void triggerBuzzer(int count, int delayMs);
void handleWifiStateLEDs();
void startCaptivePortal();
void stopCaptivePortal();
void ensureWiFiConnection();
void handleNightMode();
void handleMidnightPin();
void handleLEDTimers();
void handleRTCStatusLED();
void updateOLEDDisplay();
String getFormattedOledTime();
String getActiveIpString();
void handleButtonNavigation();
void syncNtpTimeAndRtc();
void loadSettingsFromFlash();
void saveSettingsToFlash();
void clearQueryCache();
void rebootDevice();
void setupWebServer();
String htmlEscape(const String& s);

// ==================== SYSTEM REBOOT HANDLER ====================
void rebootDevice() {
  saveSettingsToFlash();
  triggerBuzzer(2, 80);
  delay(150);
  ESP.restart();
}

void markCurrentOtaValid() {
  const esp_partition_t* runningPart = esp_ota_get_running_partition();
  const esp_partition_t* factoryPart = esp_partition_find_first(
      ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
  if (runningPart != NULL && factoryPart != NULL && runningPart->address != factoryPart->address) {
    esp_ota_mark_app_valid_cancel_rollback();
  }
}

String htmlEscape(const String& s) {
  String out = s;
  out.replace("&", "&amp;");
  out.replace("<", "&lt;");
  out.replace(">", "&gt;");
  out.replace("\"", "&quot;");
  return out;
}

// ==================== CAPTIVE PORTAL WI-FI SETUP PAGE ====================
const char PORTAL_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Wi-Fi Setup Portal</title>
<style>
  body{font-family:system-ui,-apple-system,sans-serif;background:#0f172a;color:#e2e8f0;margin:0;padding:16px}
  .wrap{max-width:480px;margin:0 auto}
  .card{background:#1e293b;border:1px solid #334155;border-radius:12px;padding:18px}
  h1{font-size:1.2rem;margin:0 0 6px;color:#f8fafc}
  .sub{font-size:0.85rem;color:#94a3b8;margin-bottom:14px}
  label{display:block;font-size:0.85rem;color:#cbd5e1;margin:10px 0 6px}
  select,input{width:100%;box-sizing:border-box;background:#0f172a;color:#f8fafc;border:1px solid #475569;border-radius:8px;padding:10px;font-size:0.95rem}
  .row{display:flex;gap:10px;margin-top:14px}
  button{flex:1;background:#1d4ed8;color:#fff;border:1px solid #3b82f6;border-radius:8px;padding:10px 12px;font-size:0.95rem;cursor:pointer}
  button.sec{background:#0f172a;border-color:#475569;color:#e2e8f0}
  .msg{margin-top:12px;font-size:0.85rem;color:#4ade80}
</style>
</head>
<body>
<div class="wrap">
  <div class="card">
    <h1>DNS Firewall Wi-Fi Setup</h1>
    <div class="sub">Select a nearby Wi-Fi network, enter password, and save.</div>

    <label for="netList">Nearby Wi-Fi Networks</label>
    <select id="netList" onchange="pickNet()">
      <option value="">Scanning...</option>
    </select>

    <label for="ssidInput">Wi-Fi SSID</label>
    <input id="ssidInput" type="text" placeholder="Enter or select Wi-Fi name">

    <label for="passInput">Wi-Fi Password</label>
    <input id="passInput" type="password" placeholder="Enter Wi-Fi password">

    <div class="row">
      <button class="sec" type="button" onclick="scanWifi()">Rescan</button>
      <button type="button" onclick="saveWifi()">Save & Connect</button>
    </div>
    <div class="msg" id="statusMsg"></div>
  </div>
</div>
<script>
async function scanWifi(){
  document.getElementById('statusMsg').textContent='Scanning nearby networks...';
  try{
    const r=await fetch('/api/scan');
    const list=await r.json();
    const sel=document.getElementById('netList');
    sel.innerHTML='<option value="">-- Choose Wi-Fi --</option>';
    list.forEach(n=>{
      const opt=document.createElement('option');
      opt.value=n.ssid;
      opt.textContent=n.ssid+' ('+n.rssi+' dBm)'+(n.open?' [Open]':'');
      sel.appendChild(opt);
    });
    document.getElementById('statusMsg').textContent='Scan complete.';
  }catch(e){
    document.getElementById('statusMsg').textContent='Scan failed. Enter SSID manually.';
  }
}
function pickNet(){
  const v=document.getElementById('netList').value;
  if(v) document.getElementById('ssidInput').value=v;
}
async function saveWifi(){
  const ssid=document.getElementById('ssidInput').value.trim();
  const pass=document.getElementById('passInput').value;
  if(!ssid){
    document.getElementById('statusMsg').textContent='Please enter a Wi-Fi SSID.';
    return;
  }
  document.getElementById('statusMsg').textContent='Saving and connecting...';
  const body='ssid='+encodeURIComponent(ssid)+'&pass='+encodeURIComponent(pass);
  const r=await fetch('/api/wifi',{
    method:'POST',
    headers:{'Content-Type':'application/x-www-form-urlencoded'},
    body
  });
  const d=await r.json();
  document.getElementById('statusMsg').textContent=d.msg||'Saved. Connecting...';
}
scanWifi();
</script>
</body>
</html>
)rawliteral";

// ==================== LIGHTWEIGHT CARD WEB INTERFACE ====================
const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>DNS Firewall Control</title>
<style>
  body{font-family:system-ui,-apple-system,sans-serif;background:#0f172a;color:#e2e8f0;margin:0;padding:16px}
  .wrap{max-width:820px;margin:0 auto}
  h1{font-size:1.25rem;margin:0 0 14px;color:#f8fafc}
  .section-title{font-size:0.85rem;text-transform:uppercase;letter-spacing:0.04em;color:#94a3b8;margin:14px 0 8px}
  .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(175px,1fr));gap:12px;margin-bottom:14px}
  .info-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(145px,1fr));gap:10px;margin-bottom:14px}
  .card{background:#1e293b;border:1px solid #334155;border-radius:10px;padding:14px}
  .info-card{background:#1e293b;border:1px solid #334155;border-radius:10px;padding:12px}
  .label{font-size:0.8rem;color:#94a3b8;margin-bottom:6px}
  .val{font-size:1.55rem;font-weight:700;color:#38bdf8}
  .info-val{font-size:0.98rem;font-weight:700;color:#f8fafc;word-break:break-word}
  .val.blk{color:#f87171}
  .val.ok{color:#4ade80}
  .val.mem{color:#c084fc}
  .val.psram{color:#fbbf24}
  .val.fls{color:#2dd4bf}
  .sub{font-size:0.75rem;color:#94a3b8;margin-top:4px}
  .panel{background:#1e293b;border:1px solid #334155;border-radius:10px;padding:16px;margin-top:12px}
  .row{display:flex;flex-wrap:wrap;align-items:center;justify-content:space-between;gap:10px;padding:10px 0;border-bottom:1px solid #334155}
  .row:last-child{border-bottom:none;padding-bottom:0}
  select,button{background:#0f172a;color:#f8fafc;border:1px solid #475569;border-radius:7px;padding:8px 12px;font-size:0.9rem;cursor:pointer}
  button:hover{border-color:#94a3b8}
  .btn-warn{background:#7f1d1d;border-color:#dc2626}
  .btn-primary{background:#1d4ed8;border-color:#3b82f6}
</style>
</head>
<body>
<div class="wrap">
  <h1>DNS Firewall Dashboard</h1>

  <div class="info-grid">
    <div class="info-card">
      <div class="label">Time</div>
      <div class="info-val" id="sysTime">--:--</div>
    </div>
    <div class="info-card">
      <div class="label">CPU Temp</div>
      <div class="info-val" id="sysTemp">--.-C</div>
    </div>
    <div class="info-card">
      <div class="label">Wi-Fi Name</div>
      <div class="info-val" id="sysSsid">--</div>
    </div>
    <div class="info-card">
      <div class="label">IP Address</div>
      <div class="info-val" id="sysIp">0.0.0.0</div>
    </div>
    <div class="info-card">
      <div class="label">Version</div>
      <div class="info-val" id="sysVer">--</div>
    </div>
  </div>

  <div class="grid">
    <div class="card">
      <div class="label">Blocked Queries</div>
      <div class="val blk" id="blk">0</div>
    </div>
    <div class="card">
      <div class="label">Total Queries</div>
      <div class="val" id="tot">0</div>
    </div>
    <div class="card">
      <div class="label">Allowed Queries</div>
      <div class="val ok" id="alw">0</div>
    </div>
  </div>

  <div class="section-title">Memory Usage</div>
  <div class="grid">
    <div class="card">
      <div class="label">RAM / SRAM</div>
      <div class="val mem" id="ramPct">0%</div>
      <div class="sub" id="ramSub">0 / 0 KB</div>
    </div>
    <div class="card">
      <div class="label">PSRAM</div>
      <div class="val psram" id="psramPct">0%</div>
      <div class="sub" id="psramSub">0 / 0 MB</div>
    </div>
    <div class="card">
      <div class="label">Flash Memory</div>
      <div class="val fls" id="flashPct">0%</div>
      <div class="sub" id="flashSub">0 / 0 MB</div>
    </div>
  </div>

  <div class="panel">
    <div class="row">
      <div><strong>NTP Time Sync</strong><div class="label">Sync RTC with NTP server</div></div>
      <button class="btn-primary" onclick="callApi('/api/ntp','POST')">Sync Time Now</button>
    </div>

    <div class="row">
      <div><strong>Night Mode Start</strong><div class="label">Active until 5:00 AM</div></div>
      <div>
        <select id="nightSel">
          <option value="22">10:00 PM</option>
          <option value="23">11:00 PM</option>
          <option value="0">12:00 AM</option>
        </select>
        <button onclick="saveNight()">Save</button>
      </div>
    </div>

    <div class="row">
      <div><strong>Wi-Fi Portal</strong><div class="label">Open setup portal to change Wi-Fi</div></div>
      <button onclick="callApi('/api/portal','POST')">Open Portal</button>
    </div>

    <div class="row">
      <div><strong>Query Counters</strong><div class="label">Reset Total, Allowed & Blocked counts</div></div>
      <button onclick="callApi('/api/clear','POST')">Clear Count</button>
    </div>

    <div class="row">
      <div><strong>Reboot</strong><div class="label">Save settings and restart ESP32-S3</div></div>
      <button class="btn-warn" onclick="rebootSystem()">Reboot</button>
    </div>
  </div>
</div>
<script>
async function refreshStats(){
  try{
    const r=await fetch('/api/stats');
    const d=await r.json();
    document.getElementById('sysTime').textContent=d.time;
    document.getElementById('sysTemp').textContent=d.temp.toFixed(1)+'C';
    document.getElementById('sysSsid').textContent=d.ssid;
    document.getElementById('sysIp').textContent=d.ip;
    document.getElementById('sysVer').textContent=d.ver;

    document.getElementById('blk').textContent=d.blocked;
    document.getElementById('tot').textContent=d.total;
    document.getElementById('alw').textContent=d.allowed;

    document.getElementById('ramPct').textContent=d.ramPct.toFixed(1)+'%';
    document.getElementById('ramSub').textContent=d.ramUsedKB+' / '+d.ramTotalKB+' KB';

    document.getElementById('psramPct').textContent=d.psramPct.toFixed(1)+'%';
    document.getElementById('psramSub').textContent=d.psramUsedMB+' / '+d.psramTotalMB+' MB';

    document.getElementById('flashPct').textContent=d.flashPct.toFixed(1)+'%';
    document.getElementById('flashSub').textContent=d.flashUsedMB+' / '+d.flashTotalMB+' MB';

    document.getElementById('nightSel').value=String(d.nightHour);
  }catch(e){}
}
async function callApi(url,method){
  await fetch(url,{method});
  refreshStats();
}
async function saveNight(){
  const hr=document.getElementById('nightSel').value;
  await fetch('/api/night?hour='+encodeURIComponent(hr),{method:'POST'});
  refreshStats();
}
async function rebootSystem(){
  if(confirm('Save settings and reboot ESP32-S3 now?')){
    await fetch('/api/reboot',{method:'POST'});
  }
}
refreshStats();
setInterval(refreshStats,2000);
</script>
</body>
</html>
)rawliteral";

void setupWebServer() {
  server.on("/", HTTP_GET, []() {
    if (portalActive && WiFi.status() != WL_CONNECTED) {
      server.send_P(200, "text/html", PORTAL_HTML);
    } else {
      server.send_P(200, "text/html", INDEX_HTML);
    }
  });

  server.on("/setup", HTTP_GET, []() {
    server.send_P(200, "text/html", PORTAL_HTML);
  });

  // Captive portal OS probe handlers
  server.onNotFound([]() {
    if (portalActive && WiFi.status() != WL_CONNECTED) {
      server.sendHeader("Location", "http://192.168.4.1/", true);
      server.send(302, "text/plain", "");
    } else {
      server.send(404, "text/plain", "Not Found");
    }
  });

  server.on("/api/scan", HTTP_GET, []() {
    int n = WiFi.scanNetworks(false, true);
    String json = "[";
    for (int i = 0; i < n; i++) {
      if (i > 0) json += ",";
      json += "{\"ssid\":\"" + htmlEscape(WiFi.SSID(i)) + "\",";
      json += "\"rssi\":" + String(WiFi.RSSI(i)) + ",";
      json += "\"open\":" + String(WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "true" : "false") + "}";
    }
    json += "]";
    WiFi.scanDelete();
    server.send(200, "application/json", json);
  });

  server.on("/api/wifi", HTTP_POST, []() {
    if (server.hasArg("ssid")) {
      String newSsid = server.arg("ssid");
      String newPass = server.hasArg("pass") ? server.arg("pass") : "";
      newSsid.trim();
      if (newSsid.length() > 0) {
        savedWifiSsid = newSsid;
        savedWifiPass = newPass;
        saveSettingsToFlash();
        triggerBuzzer(2, 60);

        WiFi.begin(savedWifiSsid.c_str(), savedWifiPass.c_str());
        wifiConnectAttempted = true;
        portalStartTime = millis();

        server.send(200, "application/json", "{\"ok\":true,\"msg\":\"Saved. Connecting to " + htmlEscape(savedWifiSsid) + "...\"}");
        return;
      }
    }
    server.send(200, "application/json", "{\"ok\":false,\"msg\":\"Invalid SSID.\"}");
  });

  server.on("/api/portal", HTTP_POST, []() {
    startCaptivePortal();
    server.send(200, "application/json", "{\"ok\":true}");
  });

  server.on("/api/stats", HTTP_GET, []() {
    uint32_t ramTotal = ESP.getHeapSize();
    uint32_t ramFree  = ESP.getFreeHeap();
    uint32_t ramUsed  = (ramTotal >= ramFree) ? (ramTotal - ramFree) : 0;
    float ramPct      = (ramTotal > 0) ? ((float)ramUsed / ramTotal) * 100.0f : 0.0f;

    uint32_t psramTotal = ESP.getPsramSize();
    uint32_t psramFree  = ESP.getFreePsram();
    uint32_t psramUsed  = (psramTotal >= psramFree) ? (psramTotal - psramFree) : 0;
    float psramPct      = (psramTotal > 0) ? ((float)psramUsed / psramTotal) * 100.0f : 0.0f;

    uint32_t flashTotal = ESP.getFlashChipSize();
    uint32_t flashUsed  = ESP.getSketchSize();
    float flashPct      = (flashTotal > 0) ? ((float)flashUsed / flashTotal) * 100.0f : 0.0f;

    String activeSsid = (WiFi.status() == WL_CONNECTED) ? WiFi.SSID() : (portalActive ? String(apSsid) : "Disconnected");

    String json = "{";
    json += "\"total\":" + String(totalRequests) + ",";
    json += "\"allowed\":" + String(allowedRequests) + ",";
    json += "\"blocked\":" + String(blockedRequests) + ",";
    json += "\"ramPct\":" + String(ramPct, 1) + ",";
    json += "\"ramUsedKB\":" + String(ramUsed / 1024) + ",";
    json += "\"ramTotalKB\":" + String(ramTotal / 1024) + ",";
    json += "\"psramPct\":" + String(psramPct, 1) + ",";
    json += "\"psramUsedMB\":" + String(psramUsed / (1024 * 1024)) + ",";
    json += "\"psramTotalMB\":" + String(psramTotal / (1024 * 1024)) + ",";
    json += "\"flashPct\":" + String(flashPct, 1) + ",";
    json += "\"flashUsedMB\":" + String(flashUsed / (1024 * 1024)) + ",";
    json += "\"flashTotalMB\":" + String(flashTotal / (1024 * 1024)) + ",";
    json += "\"nightHour\":" + String(nightStartHour) + ",";
    json += "\"temp\":" + String(temperatureRead(), 1) + ",";
    json += "\"time\":\"" + getFormattedOledTime() + "\",";
    json += "\"ssid\":\"" + htmlEscape(activeSsid) + "\",";
    json += "\"ip\":\"" + getActiveIpString() + "\",";
    json += "\"ver\":\"" + String(DEV_VERSION) + "\"";
    json += "}";
    server.send(200, "application/json", json);
  });

  server.on("/api/ntp", HTTP_POST, []() {
    syncNtpTimeAndRtc();
    server.send(200, "application/json", "{\"ok\":true}");
  });

  server.on("/api/night", HTTP_POST, []() {
    if (server.hasArg("hour")) {
      int h = server.arg("hour").toInt();
      if (h == 22 || h == 23 || h == 0) {
        nightStartHour = h;
        saveSettingsToFlash();
        triggerBuzzer(2, 40);
      }
    }
    server.send(200, "application/json", "{\"ok\":true}");
  });

  server.on("/api/clear", HTTP_POST, []() {
    clearQueryCache();
    triggerBuzzer(3, 60);
    server.send(200, "application/json", "{\"ok\":true}");
  });

  server.on("/api/reboot", HTTP_POST, []() {
    server.send(200, "application/json", "{\"ok\":true}");
    delay(100);
    rebootDevice();
  });

  server.begin();
}

void startCaptivePortal() {
  if (!portalActive) {
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP(apSsid, apPassword);
    portalDnsServer.start(DNS_PORT, "*", WiFi.softAPIP());
    portalActive = true;
    portalStartTime = millis();
  }
}

void stopCaptivePortal() {
  if (portalActive) {
    portalDnsServer.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_STA);
    portalActive = false;
  }
}

String getActiveIpString() {
  if (WiFi.status() == WL_CONNECTED) {
    return WiFi.localIP().toString();
  }
  if (portalActive) {
    return WiFi.softAPIP().toString();
  }
  return "0.0.0.0";
}

void setup() {
  Serial.begin(115200);
  markCurrentOtaValid();

  preferences.begin("firewall", false);
  loadSettingsFromFlash();

  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);

  Rtc.Begin();
  if (!Rtc.GetIsRunning()) {
    Rtc.SetIsRunning(true);
  }

  if (display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    oledAvailable = true;
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(0, 20);
    display.println("DNS Firewall Booting...");
    display.display();
  }

  pinMode(LED_RTC_STATUS, OUTPUT);
  pinMode(MIDNIGHT_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(LED_HEARTBEAT, OUTPUT);
  pinMode(LED_DNS, OUTPUT);
  pinMode(LED_BLOCK, OUTPUT);
  pinMode(NIGHT_PIN, OUTPUT);
  pinMode(LED_WIFI_SEARCH, OUTPUT);
  pinMode(LED_WIFI_STABLE, OUTPUT);

  // External 10kΩ pull-up ব্যবহৃত হলে INPUT ব্যবহার করা যায়
  pinMode(BTN_UP_PIN, INPUT);
  pinMode(BTN_DOWN_PIN, INPUT);
  pinMode(BTN_BACK_PIN, INPUT);
  pinMode(BTN_OK_PIN, INPUT);

  digitalWrite(LED_RTC_STATUS, LOW);
  digitalWrite(MIDNIGHT_PIN, LOW);
  digitalWrite(NIGHT_PIN, HIGH);
  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(LED_HEARTBEAT, LOW);
  digitalWrite(LED_DNS, LOW);
  digitalWrite(LED_BLOCK, LOW);
  digitalWrite(LED_WIFI_STABLE, LOW);
  digitalWrite(LED_WIFI_SEARCH, HIGH);

  if (psramInit()) {
    packetBuffer = (uint8_t*) heap_caps_malloc(512, MALLOC_CAP_SPIRAM);
    if (packetBuffer == NULL) {
      packetBuffer = (uint8_t*) malloc(512);
    }
  } else {
    packetBuffer = (uint8_t*) malloc(512);
  }

  triggerBuzzer(2, 80);

  WiFi.setAutoReconnect(true);
  WiFi.setSleep(false);

  if (savedWifiSsid.length() > 0) {
    WiFi.mode(WIFI_STA);
    WiFi.begin(savedWifiSsid.c_str(), savedWifiPass.c_str());
    wifiConnectAttempted = true;
    portalStartTime = millis();
  } else {
    startCaptivePortal();
  }

  lastWifiReconnectAttempt = millis();

  dnsServer.begin(DNS_PORT);
  setupWebServer();
}

void loop() {
  unsigned long currentMillis = millis();

  ensureWiFiConnection();
  if (portalActive && WiFi.status() != WL_CONNECTED) {
    portalDnsServer.processNextRequest();
  }
  server.handleClient();

  handleWifiStateLEDs();
  handleNightMode();
  handleMidnightPin();
  handleLEDTimers();
  handleRTCStatusLED();
  handleButtonNavigation();
  updateOLEDDisplay();

  static unsigned long lastAutoSave = 0;
  if (currentMillis - lastAutoSave >= 600000) {
    lastAutoSave = currentMillis;
    saveSettingsToFlash();
  }

  if (currentMillis - lastHeartbeat >= 500) {
    lastHeartbeat = currentMillis;
    heartbeatState = !heartbeatState;
    digitalWrite(LED_HEARTBEAT, heartbeatState);
  }

  // Run DNS Firewall packet filtering when connected to STA Wi-Fi and portal is off
  if (WiFi.status() == WL_CONNECTED && !portalActive) {
    int packetSize = dnsServer.parsePacket();
    if (packetSize >= 12 && packetBuffer != NULL) {
      IPAddress clientIP = dnsServer.remoteIP();
      uint16_t clientPort = dnsServer.remotePort();

      dnsServer.read(packetBuffer, 512);
      totalRequests++;

      digitalWrite(LED_DNS, HIGH);
      dnsLedOffTime = currentMillis + LED_FLASH_DURATION;

      char domain[128] = {0};
      int domainPos = 0;
      int i = 12;

      while (i < packetSize && packetBuffer[i] != 0 && domainPos < 126) {
        int len = packetBuffer[i++];
        for (int j = 0; j < len && i < packetSize && domainPos < 126; j++) {
          char c = (char)packetBuffer[i++];
          if (c >= 'A' && c <= 'Z') c += 32;
          domain[domainPos++] = c;
        }
        domain[domainPos++] = '.';
      }
      if (domainPos > 0) domain[domainPos - 1] = '\0';

      bool isBlocked = false;

      if (strlen(domain) > 0 && blacklistCount > 0) {
        for (int b = 0; b < blacklistCount; b++) {
          char tempBuf[150];
          strcpy_P(tempBuf, (char*)pgm_read_ptr(&(blacklist[b])));

          int dLen = strlen(domain);
          int tLen = strlen(tempBuf);

          if (dLen == tLen) {
            if (strcmp(domain, tempBuf) == 0) {
              isBlocked = true;
              break;
            }
          } else if (dLen > tLen) {
            if (domain[dLen - tLen - 1] == '.' && strcmp(domain + dLen - tLen, tempBuf) == 0) {
              isBlocked = true;
              break;
            }
          }
        }
      }

      if (isBlocked) {
        blockedRequests++;
        sendInstantBlock(clientIP, clientPort, packetBuffer, packetSize);

        digitalWrite(LED_BLOCK, HIGH);
        blockLedOffTime = currentMillis + LED_FLASH_DURATION;
      } else {
        allowedRequests++;

        WiFiUDP directUpstream;
        if (directUpstream.beginPacket(upstreamDNS, 53)) {
          directUpstream.write(packetBuffer, packetSize);
          directUpstream.endPacket();

          unsigned long startWait = millis();
          while (millis() - startWait < 300) {
            int replySize = directUpstream.parsePacket();
            if (replySize >= 12) {
              uint8_t replyBuffer[512];
              directUpstream.read(replyBuffer, 512);

              dnsServer.beginPacket(clientIP, clientPort);
              dnsServer.write(replyBuffer, replySize);
              dnsServer.endPacket();
              break;
            }
            delay(1);
          }
        }
      }
    }
  }
}

// ==================== ফ্লাশ মেমোরি লোড, সেভ ও ক্যাশ ক্লিয়ার ফাংশন ====================
void loadSettingsFromFlash() {
  nightStartHour   = preferences.getInt("nightHour", 22);
  totalRequests    = preferences.getULong("totReq", 0);
  allowedRequests  = preferences.getULong("allowReq", 0);
  blockedRequests  = preferences.getULong("blkReq", 0);
  savedWifiSsid    = preferences.getString("wifiSsid", "");
  savedWifiPass    = preferences.getString("wifiPass", "");
}

void saveSettingsToFlash() {
  preferences.putInt("nightHour", nightStartHour);
  preferences.putULong("totReq", totalRequests);
  preferences.putULong("allowReq", allowedRequests);
  preferences.putULong("blkReq", blockedRequests);
  preferences.putString("wifiSsid", savedWifiSsid);
  preferences.putString("wifiPass", savedWifiPass);
}

void clearQueryCache() {
  totalRequests = 0;
  allowedRequests = 0;
  blockedRequests = 0;

  preferences.putULong("totReq", 0);
  preferences.putULong("allowReq", 0);
  preferences.putULong("blkReq", 0);

  if (packetBuffer != NULL) {
    memset(packetBuffer, 0, 512);
  }
}

// ==================== 4-BUTTON NAVIGATION & LONG PRESS LOGIC ====================
void handleButtonNavigation() {
  unsigned long currentMillis = millis();

  int upRead   = digitalRead(BTN_UP_PIN);
  int downRead = digitalRead(BTN_DOWN_PIN);
  int backRead = digitalRead(BTN_BACK_PIN);
  int okRead   = digitalRead(BTN_OK_PIN);

  // --- OK বাটনের লং প্রেস (২ সেকেন্ড): Setup মেনুতে '3. Clear Cache' সিলেক্ট থাকলে ক্লিয়ার করবে (রিস্টার্ট ছাড়া) ---
  if (okRead == LOW) {
    if (lastOkState == HIGH) {
      okPressStartTime = currentMillis;
      okButtonLongPressHandled = false;
    } else if (!okButtonLongPressHandled && (currentMillis - okPressStartTime >= 2000)) {
      if (currentScreen == 3 && setupCursorPos == 2) {
        clearQueryCache();
        triggerBuzzer(3, 60);
      } else {
        saveSettingsToFlash();
        triggerBuzzer(2, 60);
      }
      okButtonLongPressHandled = true;
    }
  } else {
    if (lastOkState == LOW && !okButtonLongPressHandled) {
      if (currentMillis - lastDebounceTime >= debounceDelay) {
        lastDebounceTime = currentMillis;
        if (isQuickMenuOpen) {
          if (quickMenuCursor == 0) currentScreen = 1;
          else if (quickMenuCursor == 1) currentScreen = 2;
          else if (quickMenuCursor == 2) { currentScreen = 3; setupCursorPos = 0; }
          else if (quickMenuCursor == 3) currentScreen = 4;
          isQuickMenuOpen = false;
        }
        else if (currentScreen == 0) {
          isQuickMenuOpen = true;
          quickMenuCursor = 0;
        }
        else if (currentScreen == 3) {
          if (setupCursorPos == 0) {
            syncNtpTimeAndRtc();
          } else if (setupCursorPos == 1) {
            if (nightStartHour == 22) nightStartHour = 23;
            else if (nightStartHour == 23) nightStartHour = 0;
            else nightStartHour = 22;
            saveSettingsToFlash();
            triggerBuzzer(2, 40);
          }
        } else {
          currentScreen = 3;
          setupCursorPos = 0;
        }
        triggerBuzzer(1, 40);
      }
    }
  }
  lastOkState = okRead;

  if (currentMillis - lastDebounceTime < debounceDelay) return;

  // --- BACK BUTTON ---
  if (backRead == LOW && lastBackState == HIGH) {
    lastDebounceTime = currentMillis;
    if (isQuickMenuOpen) {
      isQuickMenuOpen = false;
    } else {
      currentScreen = 0;
    }
    triggerBuzzer(1, 30);
  }
  lastBackState = backRead;

  // --- UP BUTTON ---
  if (upRead == LOW && lastUpState == HIGH) {
    lastDebounceTime = currentMillis;
    if (isQuickMenuOpen) {
      quickMenuCursor = (quickMenuCursor - 1 + 4) % 4;
    } else if (currentScreen == 3) {
      setupCursorPos = (setupCursorPos - 1 + 3) % 3;
    } else {
      currentScreen = (currentScreen + 1) % 5;
    }
    triggerBuzzer(1, 30);
  }
  lastUpState = upRead;

  // --- DOWN BUTTON ---
  if (downRead == LOW && lastDownState == HIGH) {
    lastDebounceTime = currentMillis;
    if (isQuickMenuOpen) {
      quickMenuCursor = (quickMenuCursor + 1) % 4;
    } else if (currentScreen == 3) {
      setupCursorPos = (setupCursorPos + 1) % 3;
    } else {
      currentScreen = (currentScreen - 1 + 5) % 5;
    }
    triggerBuzzer(1, 30);
  }
  lastDownState = downRead;
}

void syncNtpTimeAndRtc() {
  if (WiFi.status() == WL_CONNECTED) {
    configTime(21600, 0, "time.google.com", "pool.ntp.org");
    struct tm timeinfo;
    if (getLocalTime(&timeinfo, 3000)) {
      RtcDateTime ntpTime(timeinfo.tm_year + 1900, timeinfo.tm_mon + 1, timeinfo.tm_mday, timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
      Rtc.SetDateTime(ntpTime);
      triggerBuzzer(3, 50);
    } else {
      triggerBuzzer(1, 200);
    }
  }
}

// ==================== OLED DISPLAY & PIXEL SHIFTING HANDLER ====================
void updateOLEDDisplay() {
  if (!oledAvailable) return;

  unsigned long currentMillis = millis();

  // প্রতি ২ মিনিট পরপর বাম-ডানে (0 <-> 3 px) পিক্সেল শিফট
  if (currentMillis - lastPixelShiftTime >= PIXEL_SHIFT_INTERVAL) {
    lastPixelShiftTime = currentMillis;
    pixelShiftX = (pixelShiftX == 0) ? 3 : 0;
  }

  if (currentMillis - lastOledUpdate < OLED_UPDATE_INTERVAL) return;
  lastOledUpdate = currentMillis;

  String wifiStatusStr = (WiFi.status() == WL_CONNECTED) ? (String(WiFi.RSSI()) + "dBm") : (portalActive ? "PORTAL" : "OFF");
  String oledTime = getFormattedOledTime();

  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  if (isQuickMenuOpen) {
    display.setCursor(pixelShiftX, 0);  display.println("---SCREEN SELECTOR---");
    display.setCursor(pixelShiftX, 12); display.print((quickMenuCursor == 0) ? "> 1. Time & Date" : "  1. Time & Date");
    display.setCursor(pixelShiftX, 24); display.print((quickMenuCursor == 1) ? "> 2. Traffic Stats" : "  2. Traffic Stats");
    display.setCursor(pixelShiftX, 36); display.print((quickMenuCursor == 2) ? "> 3. Setup Menu" : "  3. Setup Menu");
    display.setCursor(pixelShiftX, 48); display.print((quickMenuCursor == 3) ? "> 4. System Info" : "  4. System Info");
  }
  else if (currentScreen == 0) {
    uint32_t totalRam = ESP.getHeapSize();
    uint32_t freeRam = ESP.getFreeHeap();
    float ramUsage = (totalRam > 0) ? ((float)(totalRam - freeRam) / totalRam) * 100.0 : 0.0;

    uint32_t totalPsram = ESP.getPsramSize();
    uint32_t freePsram = ESP.getFreePsram();
    float psramUsage = (totalPsram > 0) ? ((float)(totalPsram - freePsram) / totalPsram) * 100.0 : 0.0;

    uint32_t flashSize = ESP.getFlashChipSize();
    uint32_t sketchSize = ESP.getSketchSize();
    float flashUsage = (flashSize > 0) ? ((float)sketchSize / flashSize) * 100.0 : 0.0;

    float cpuTemp = temperatureRead();

    display.setCursor(pixelShiftX, 0);
    display.print("WiFi:"); display.print(wifiStatusStr); display.print(" "); display.println(oledTime);

    display.setCursor(pixelShiftX, 13);
    display.print("RAM:"); display.print(ramUsage, 0);
    display.print("% PSR:"); display.print(psramUsage, 0); display.println("%");

    display.setCursor(pixelShiftX, 26);
    display.print("Flash: "); display.print(flashUsage, 1); display.println("%");

    display.setCursor(pixelShiftX, 39);
    display.print("CPU Temp: "); display.print(cpuTemp, 1); display.println("C");

    display.setCursor(pixelShiftX, 52);
    display.print("Blk Req: "); display.println(blockedRequests);
  }
  else if (currentScreen == 1) {
    RtcDateTime now = Rtc.GetDateTime();
    char dateBuf[16];
    if (now.IsValid()) {
      snprintf(dateBuf, sizeof(dateBuf), "%02d-%02d-%04d", now.Day(), now.Month(), now.Year());
    } else {
      strcpy(dateBuf, "00-00-2001");
    }

    display.setCursor(pixelShiftX, 0);  display.println("---TIME & DATE---");
    display.setCursor(pixelShiftX, 14); display.print("Date: "); display.println(dateBuf);
    display.setCursor(pixelShiftX, 28); display.print("Time: "); display.println(oledTime);
    display.setCursor(pixelShiftX, 42); display.print("RTC:  "); display.println(now.IsValid() ? "Active" : "Invalid");
    display.setCursor(pixelShiftX, 54); display.println("Loc: Satkhira, BD");
  }
  else if (currentScreen == 2) {
    display.setCursor(pixelShiftX, 0);  display.println("---TRAFFIC STATS---");
    display.setCursor(pixelShiftX, 14); display.print("Total Q:   "); display.println(totalRequests);
    display.setCursor(pixelShiftX, 28); display.print("Allowed:   "); display.println(allowedRequests);
    display.setCursor(pixelShiftX, 42); display.print("Blocked:   "); display.println(blockedRequests);
    display.setCursor(pixelShiftX, 54); display.println("Status: Firewall ON");
  }
  else if (currentScreen == 3) {
    display.setCursor(pixelShiftX, 0);  display.println("---SYSTEM SETUP---");
    display.setCursor(pixelShiftX, 14); display.print((setupCursorPos == 0) ? "> 1. NTP Time Sync" : "  1. NTP Time Sync");

    char nightStr[28];
    int displayStartHour = (nightStartHour == 0) ? 12 : (nightStartHour > 12 ? nightStartHour - 12 : nightStartHour);
    String amPmStr = (nightStartHour >= 12) ? "PM" : "AM";
    snprintf(nightStr, sizeof(nightStr), "  2. Night:%02d %s", displayStartHour, amPmStr.c_str());
    if (setupCursorPos == 1) nightStr[0] = '>';
    display.setCursor(pixelShiftX, 28); display.println(nightStr);

    display.setCursor(pixelShiftX, 42);
    display.print((setupCursorPos == 2) ? "> 3. Clear Cache" : "  3. Clear Cache");

    display.setCursor(pixelShiftX, 54);
    display.println("Hold OK 2s to Clear");
  }
  else if (currentScreen == 4) {
    uint32_t totalRamKB = ESP.getHeapSize() / 1024;
    uint32_t totalPsramMB = ESP.getPsramSize() / (1024 * 1024);
    uint32_t flashMB = ESP.getFlashChipSize() / (1024 * 1024);

    display.setCursor(pixelShiftX, 0);  display.println("---SYSTEM INFO---");
    display.setCursor(pixelShiftX, 11); display.print("RAM:"); display.print(totalRamKB);
    display.print("K PSR:"); display.print(totalPsramMB); display.println("M");

    display.setCursor(pixelShiftX, 22); display.print("Flash:"); display.print(flashMB);
    display.println("MB S3-Dual");

    display.setCursor(pixelShiftX, 36); display.print("Dev: "); display.println(DEVELOPER);
    display.setCursor(pixelShiftX, 48); display.print("Ver: "); display.println(DEV_VERSION);
  }

  display.display();
}

String getFormattedOledTime() {
  RtcDateTime now = Rtc.GetDateTime();
  if (!now.IsValid()) {
    return "00:00 AM";
  }
  char timeBuffer[12];
  int hour12 = now.Hour();
  String ampm = (hour12 >= 12) ? "PM" : "AM";
  if (hour12 > 12) hour12 -= 12;
  if (hour12 == 0) hour12 = 12;

  snprintf(timeBuffer, sizeof(timeBuffer), "%02d:%02d %s", hour12, now.Minute(), ampm.c_str());
  return String(timeBuffer);
}

void handleMidnightPin() {
  unsigned long currentMillis = millis();
  if (midnightPinOffTime > 0 && currentMillis >= midnightPinOffTime) {
    digitalWrite(MIDNIGHT_PIN, LOW);
    midnightPinOffTime = 0;
  }
  RtcDateTime now = Rtc.GetDateTime();
  if (now.IsValid()) {
    if (now.Hour() == 0 && now.Minute() == 1 && now.Second() == 0) {
      if (!midnightTriggeredToday) {
        digitalWrite(MIDNIGHT_PIN, HIGH);
        midnightPinOffTime = currentMillis + 500;
        midnightTriggeredToday = true;
      }
    } else {
      midnightTriggeredToday = false;
    }
  }
}

void handleRTCStatusLED() {
  RtcDateTime now = Rtc.GetDateTime();
  rtcValid = now.IsValid();
  if (rtcValid) {
    static uint8_t lastSecond = 255;
    uint8_t currentSecond = now.Second();
    if (currentSecond != lastSecond) {
      lastSecond = currentSecond;
      rtcLedState = !rtcLedState;
      digitalWrite(LED_RTC_STATUS, rtcLedState ? HIGH : LOW);
    }
  } else {
    digitalWrite(LED_RTC_STATUS, LOW);
    rtcLedState = false;
  }
}

void handleLEDTimers() {
  unsigned long currentMillis = millis();
  if (dnsLedOffTime > 0 && currentMillis >= dnsLedOffTime) {
    digitalWrite(LED_DNS, LOW);
    dnsLedOffTime = 0;
  }
  if (blockLedOffTime > 0 && currentMillis >= blockLedOffTime) {
    digitalWrite(LED_BLOCK, LOW);
    blockLedOffTime = 0;
  }
}

void ensureWiFiConnection() {
  unsigned long currentMillis = millis();

  if (WiFi.status() == WL_CONNECTED) {
    if (portalActive) {
      stopCaptivePortal();
    }
    return;
  }

  if (savedWifiSsid.length() == 0) {
    if (!portalActive) {
      startCaptivePortal();
    }
    return;
  }

  if (wifiConnectAttempted && (currentMillis - portalStartTime >= WIFI_CONNECT_TIMEOUT)) {
    if (!portalActive) {
      startCaptivePortal();
    }
  }

  if (currentMillis - lastWifiReconnectAttempt >= RECONNECT_INTERVAL) {
    lastWifiReconnectAttempt = currentMillis;
    WiFi.begin(savedWifiSsid.c_str(), savedWifiPass.c_str());
  }
}

void handleNightMode() {
  RtcDateTime now = Rtc.GetDateTime();
  if (now.IsValid()) {
    int currentMins = (now.Hour() * 60) + now.Minute();
    int nightStartMins = nightStartHour * 60;
    int nightEndMins = 300; // ভোর ৫:০০টা (5 * 60 = 300 মিনিট)

    bool isNightTime = false;
    if (nightStartHour == 0) {
      isNightTime = (currentMins < nightEndMins);
    } else if (nightStartHour <= 5) {
      isNightTime = (currentMins >= nightStartMins && currentMins < nightEndMins);
    } else {
      isNightTime = (currentMins >= nightStartMins || currentMins < nightEndMins);
    }

    if (isNightTime) {
      digitalWrite(NIGHT_PIN, LOW);
    } else {
      digitalWrite(NIGHT_PIN, HIGH);
    }
  } else {
    digitalWrite(NIGHT_PIN, HIGH);
  }
}

void handleWifiStateLEDs() {
  unsigned long currentMillis = millis();
  if (WiFi.status() == WL_CONNECTED) {
    digitalWrite(LED_WIFI_SEARCH, LOW);
    digitalWrite(LED_WIFI_STABLE, HIGH);
  } else {
    digitalWrite(LED_WIFI_STABLE, LOW);
    if (currentMillis - lastWifiSearchBlink >= 250) {
      lastWifiSearchBlink = currentMillis;
      wifiSearchLedState = !wifiSearchLedState;
      digitalWrite(LED_WIFI_SEARCH, wifiSearchLedState);
    }
  }
}

void triggerBuzzer(int count, int delayMs) {
  for (int i = 0; i < count; i++) {
    digitalWrite(BUZZER_PIN, HIGH);
    delay(delayMs);
    digitalWrite(BUZZER_PIN, LOW);
    delay(delayMs);
  }
}

// ==================== DNS INSTANT BLOCK WITH TTL (15s / 0x0000000F) ====================
void sendInstantBlock(IPAddress clientIP, uint16_t clientPort, uint8_t* buffer, int size) {
  buffer[2] = 0x81; buffer[3] = 0x80;
  buffer[6] = 0x00; buffer[7] = 0x01;

  int p = size;
  buffer[p++] = 0xC0; buffer[p++] = 0x0C;
  buffer[p++] = 0x00; buffer[p++] = 0x01;
  buffer[p++] = 0x00; buffer[p++] = 0x01;

  buffer[p++] = 0x00;
  buffer[p++] = 0x00;
  buffer[p++] = 0x00;
  buffer[p++] = 0x0F;

  buffer[p++] = 0x00; buffer[p++] = 0x04;
  buffer[p++] = 0; buffer[p++] = 0; buffer[p++] = 0; buffer[p++] = 0;

  dnsServer.beginPacket(clientIP, clientPort);
  dnsServer.write(buffer, p);
  dnsServer.endPacket();
}
