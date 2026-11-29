// ESP32 + SSD1306 OLED live crypto ticker with a web settings page
// - Open the ESP32's address in a browser (shown on the screen at startup, or http://crypto.local)
// - Choose the change period (15m, 1h, 4h, 12h, 24h, 7d)
// - Add or remove coins
// Settings are saved on the ESP32 and survive power-off.
// Prices come from Binance's public API (no key needed) and refresh every 5 seconds.
//
// Libraries (Library Manager): Adafruit SSD1306, Adafruit GFX Library, ArduinoJson (by Benoit Blanchon)
//
// Wi-Fi setup (no code needed), phone stays on its normal Wi-Fi:
// - Install Espressif's free "EspTouch" app (Android / iPhone).
// - On first power-up (or after "Change Wi-Fi"), the screen says "Open EspTouch app".
//   With the phone on the home Wi-Fi (2.4 GHz), open the app, type the Wi-Fi password, tap Confirm.
// - To reset Wi-Fi without the website: hold the BOOT button for 5 seconds while it's running.
// Wiring: GND->GND, VDD->3V3, SCK->GPIO22, SDA->GPIO21

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// ---------- Change these ----------
// Your Wi-Fi: connects directly, like before. Leave both empty ("") for units you sell,
// then the buyer sets up Wi-Fi with the EspTouch app instead.
const char* WIFI_SSID = "Your_wifi";
const char* WIFI_PASS = "your_wifi_password";

const unsigned long FETCH_INTERVAL = 5000;  // refresh prices every 5 s
const int DEFAULT_PAGE_SECONDS = 4;         // default time per coin (changeable on the website)
// -----------------------------------

#define MAX_COINS 12
#define WEB_PORT 80

struct Coin {
  char symbol[12];  // e.g. "BTC"
  char pair[16];    // e.g. "BTCUSDT"
  float price;
  float change;
  bool valid;
};

Coin coins[MAX_COINS];
int numCoins = 0;

struct WindowOption {
  const char* value;  // Binance windowSize
  const char* label;  // shown to the user
};
WindowOption windows[] = {
  {"15m", "15m"}, {"1h", "1h"}, {"4h", "4h"}, {"12h", "12h"}, {"1d", "24h"}, {"7d", "7d"},
};
const int NUM_WINDOWS = sizeof(windows) / sizeof(windows[0]);
String windowSize = "1d";
int pageSeconds = 4;  // how long each coin stays on screen

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);

WebServer server(WEB_PORT);
Preferences prefs;

// Forward declarations (functions used before they're defined below)
void checkResetButton();
void drawSetupScreen();
void drawInfoPage();
void drawCoinPage(int i);
void forgetWiFiAndRestart();
void showMessage(const String& line1, const String& line2 = "", const String& line3 = "");

unsigned long lastFetch = 0;
unsigned long lastPage = 0;
bool forceFetch = true;
bool fetchedOnce = false;
bool lastFetchOk = false;
int page = 0;
String flashMessage;
bool showInfo = true;              // show the dashboard address on screen
bool waitingForFirstVisit = true;  // hide it automatically on the first web visit after boot

// ---------- Settings ----------

const char* windowLabel() {
  for (int i = 0; i < NUM_WINDOWS; i++)
    if (windowSize == windows[i].value) return windows[i].label;
  return windowSize.c_str();
}

void addCoinLocal(const String& sym) {
  if (numCoins >= MAX_COINS) return;
  Coin& c = coins[numCoins];
  strncpy(c.symbol, sym.c_str(), sizeof(c.symbol) - 1);
  c.symbol[sizeof(c.symbol) - 1] = '\0';
  snprintf(c.pair, sizeof(c.pair), "%sUSDT", c.symbol);
  c.price = 0;
  c.change = 0;
  c.valid = false;
  numCoins++;
}

void saveSettings() {
  String list;
  for (int i = 0; i < numCoins; i++) {
    list += coins[i].symbol;
    if (i < numCoins - 1) list += ",";
  }
  prefs.putString("coins", list);
  prefs.putString("window", windowSize);
  prefs.putInt("pagesec", pageSeconds);
}

void loadSettings() {
  prefs.begin("ticker", false);
  String list = prefs.getString("coins", "BTC,ETH,SOL,BNB,XRP");
  windowSize = prefs.getString("window", "1d");
  pageSeconds = constrain(prefs.getInt("pagesec", DEFAULT_PAGE_SECONDS), 2, 60);
  int start = 0;
  while (true) {
    int comma = list.indexOf(',', start);
    String s = (comma < 0) ? list.substring(start) : list.substring(start, comma);
    s.trim();
    if (s.length()) addCoinLocal(s);
    if (comma < 0) break;
    start = comma + 1;
  }
}

// Keeps only letters/digits, uppercase, and strips a trailing "USDT"
String cleanSymbol(String s) {
  s.toUpperCase();
  String out;
  for (unsigned int i = 0; i < s.length(); i++)
    if (isalnum((unsigned char)s[i])) out += s[i];
  if (out.endsWith("USDT") && out.length() > 4) out = out.substring(0, out.length() - 4);
  if (out.length() > 10) out = out.substring(0, 10);
  return out;
}

// ---------- Network ----------

void showMessage(const String& line1, const String& line2, const String& line3) {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 12);
  display.println(line1);
  display.setCursor(0, 28);
  display.println(line2);
  display.setCursor(0, 44);
  display.println(line3);
  display.display();
}

void printAddress() {
  Serial.print("WiFi connected, dashboard: http://");
  Serial.print(WiFi.localIP());
  Serial.printf(":%d\n", WEB_PORT);
}

// ---------- Wi-Fi setup with the EspTouch app (SmartConfig) ----------

// Waits for Wi-Fi details from the EspTouch app, saves them, then continues
void runSmartConfig(bool hasSavedNetwork) {
  WiFi.disconnect();
  WiFi.mode(WIFI_STA);
  WiFi.beginSmartConfig();
  drawSetupScreen();
  Serial.println("Waiting for Wi-Fi details from the EspTouch app...");

  unsigned long start = millis();
  while (!WiFi.smartConfigDone()) {
    delay(200);
    checkResetButton();
    // If a network was saved before (e.g. router was just off), retry it every 3 minutes
    if (hasSavedNetwork && millis() - start > 180000) ESP.restart();
  }

  showMessage("Got WiFi details!", "Connecting...");
  for (int i = 0; i < 60 && WiFi.status() != WL_CONNECTED; i++) delay(500);
  if (WiFi.status() != WL_CONNECTED) {
    showMessage("Couldn't connect.", "Check the password", "and try again.");
    delay(3000);
    ESP.restart();
  }
  prefs.putString("wssid", WiFi.SSID());
  prefs.putString("wpass", WiFi.psk());
  WiFi.stopSmartConfig();
  WiFi.setAutoReconnect(true);
  printAddress();
}

// Connects with the saved Wi-Fi, or waits for setup from the EspTouch app
void setupWiFi() {
  String ssid = prefs.getString("wssid", "");
  String pass = prefs.getString("wpass", "");
  if (ssid.length() == 0 && strlen(WIFI_SSID) > 0) {  // Wi-Fi written in the code
    ssid = WIFI_SSID;
    pass = WIFI_PASS;
  }
  if (ssid.length()) {
    showMessage("Connecting WiFi...", ssid);
    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid.c_str(), pass.c_str());
    for (int i = 0; i < 40 && WiFi.status() != WL_CONNECTED; i++) delay(500);
    if (WiFi.status() == WL_CONNECTED) {
      WiFi.setAutoReconnect(true);
      printAddress();
      return;
    }
    Serial.println("Saved WiFi didn't connect, starting EspTouch setup");
  }
  runSmartConfig(ssid.length() > 0);
}

// Used before each price update: just waits briefly if Wi-Fi dropped
bool connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  WiFi.reconnect();
  for (int i = 0; i < 10 && WiFi.status() != WL_CONNECTED; i++) delay(500);
  return WiFi.status() == WL_CONNECTED;
}

void forgetWiFiAndRestart() {
  showMessage("Forgetting WiFi...", "Restarting into", "setup mode");
  prefs.remove("wssid");
  prefs.remove("wpass");
  delay(1000);
  ESP.restart();
}

int httpsGet(const String& url, String& body) {
  WiFiClientSecure client;
  client.setInsecure();  // public price data, no certificate check needed
  HTTPClient http;
  http.setTimeout(4000);
  if (!http.begin(client, url)) return -1;
  int code = http.GET();
  if (code == 200) body = http.getString();
  http.end();
  return code;
}

bool symbolExists(const String& sym) {
  String body;
  return httpsGet("https://api.binance.com/api/v3/ticker/price?symbol=" + sym + "USDT", body) == 200;
}

bool fetchPrices() {
  if (numCoins == 0) return true;
  if (!connectWiFi()) return false;

  String url = "https://api.binance.com/api/v3/ticker?windowSize=" + windowSize + "&symbols=%5B";
  for (int i = 0; i < numCoins; i++) {
    url += "%22";
    url += coins[i].pair;
    url += "%22";
    if (i < numCoins - 1) url += ",";
  }
  url += "%5D";

  String body;
  int code = httpsGet(url, body);
  if (code != 200) {
    Serial.printf("HTTP error: %d\n", code);
    return false;
  }

  JsonDocument doc;
  if (deserializeJson(doc, body)) {
    Serial.println("JSON error");
    return false;
  }

  for (JsonObject item : doc.as<JsonArray>()) {
    const char* sym = item["symbol"];
    if (!sym) continue;
    for (int i = 0; i < numCoins; i++) {
      if (strcmp(sym, coins[i].pair) == 0) {
        coins[i].price = atof(item["lastPrice"] | "0");
        coins[i].change = atof(item["priceChangePercent"] | "0");
        coins[i].valid = true;
      }
    }
  }
  return true;
}

// ---------- Screen ----------

void formatPrice(float p, char* out, size_t size) {
  if (p >= 1000) {
    char digits[16];
    snprintf(digits, sizeof(digits), "%ld", lroundf(p));
    int len = strlen(digits);
    size_t j = 0;
    out[j++] = '$';
    for (int i = 0; i < len && j < size - 2; i++) {
      out[j++] = digits[i];
      int remaining = len - 1 - i;
      if (remaining > 0 && remaining % 3 == 0) out[j++] = ',';
    }
    out[j] = '\0';
  } else if (p >= 1) {
    snprintf(out, size, "$%.2f", p);
  } else if (p >= 0.01) {
    snprintf(out, size, "$%.4f", p);
  } else {
    snprintf(out, size, "$%.8f", p);
  }
}

void drawArrow(bool up, int x, int y, int s) {
  if (up) display.fillTriangle(x, y + s, x + s / 2, y, x + s, y + s, SSD1306_WHITE);
  else    display.fillTriangle(x, y, x + s, y, x + s / 2, y + s, SSD1306_WHITE);
}

// Wi-Fi setup screen
void drawSetupScreen() {
  showMessage("WiFi setup:", "Open EspTouch app,", "enter WiFi password");
}

// Info page: where to open the dashboard
void drawInfoPage() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 2);
  display.print("Dashboard:");
  if (WiFi.status() != WL_CONNECTED) {
    display.setCursor(0, 24);
    display.print("WiFi not connected");
  } else {
    display.setCursor(0, 18);
    display.print("http://");
    display.print(WiFi.localIP().toString());
    display.setCursor(0, 32);
    display.print("Port: ");
    display.print(WEB_PORT);
    display.setCursor(0, 46);
    display.print("or crypto.local");
  }
  display.display();
}

int totalPages() { return numCoins > 0 ? numCoins : 1; }

void drawCoinPage(int i) {
  if (showInfo) {
    drawInfoPage();
    return;
  }
  if (i >= numCoins) i = 0;
  if (numCoins == 0) {
    showMessage("No coins yet.", "Add some at:", WiFi.localIP().toString());
    return;
  }
  Coin& c = coins[i];
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);

  display.setTextSize(2);
  display.setCursor(0, 0);
  display.print(c.symbol);

  if (!c.valid) {
    display.setTextSize(1);
    display.setCursor(0, 30);
    display.print(fetchedOnce ? "No data, retrying" : "Loading...");
    display.display();
    return;
  }

  drawArrow(c.change >= 0, 110, 0, 16);

  char priceText[24];
  formatPrice(c.price, priceText, sizeof(priceText));
  int16_t x1, y1;
  uint16_t w, h;
  display.setTextSize(2);
  display.getTextBounds(priceText, 0, 0, &x1, &y1, &w, &h);
  if (w > SCREEN_WIDTH) display.setTextSize(1);
  display.setCursor(0, 24);
  display.print(priceText);

  char changeText[24];
  snprintf(changeText, sizeof(changeText), "%+.2f%% %s", c.change, windowLabel());
  display.setTextSize(1);
  display.setCursor(0, 48);
  display.print(changeText);

  // Live indicator: filled = last update worked
  if (lastFetchOk) display.fillCircle(100, 6, 2, SSD1306_WHITE);
  else             display.drawCircle(100, 6, 2, SSD1306_WHITE);

  for (int k = 0; k < numCoins; k++) {
    int dx = SCREEN_WIDTH - (numCoins - k) * 7;
    if (k == i) display.fillCircle(dx, 60, 2, SSD1306_WHITE);
    else        display.drawCircle(dx, 60, 2, SSD1306_WHITE);
  }
  display.display();
}

// ---------- Web page ----------

const char PAGE_HTML[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>Crypto Ticker</title>
<style>
:root{--bg:#0f1115;--card:#171a21;--hover:#21252e;--line:#262a33;--text:#e8eaed;--muted:#8b919c;--up:#22c55e;--down:#ef4444;--accent:#6366f1}
*{box-sizing:border-box}
html,body{margin:0;background:var(--bg);color:var(--text);font-family:system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
.wrap{max-width:1100px;margin:0 auto;padding:20px 16px 70px}
header{display:flex;align-items:center;justify-content:space-between;gap:12px;flex-wrap:wrap;margin-bottom:18px}
h1{font-size:22px;margin:0}
.status{font-size:13px;color:var(--muted);display:flex;align-items:center;gap:6px}
.dot{width:8px;height:8px;border-radius:50%;background:var(--up)}.dot.off{background:var(--down)}
.grid{display:grid;gap:14px;grid-template-columns:1fr}
@media(min-width:860px){.grid{grid-template-columns:1.5fr 1fr;align-items:start}}
.col{display:grid;gap:14px;min-width:0}
.card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:16px;min-width:0}
.card h2{font-size:12px;text-transform:uppercase;letter-spacing:.07em;color:var(--muted);margin:0 0 12px;font-weight:600}
.pills{display:flex;flex-wrap:wrap;gap:8px}
.pill{border:1px solid var(--line);background:transparent;color:var(--text);padding:8px 15px;border-radius:999px;font-size:14px;cursor:pointer}
.pill.on{background:var(--accent);border-color:var(--accent);color:#fff}
.row{display:flex;align-items:center;justify-content:space-between;gap:12px}
.sub{font-size:13px;color:var(--muted)}
.switch{position:relative;width:46px;height:26px;flex:none}
.switch input{opacity:0;width:0;height:0}
.slider{position:absolute;inset:0;background:#2a2f3a;border-radius:26px;cursor:pointer;transition:.2s}
.slider:before{content:"";position:absolute;width:20px;height:20px;left:3px;top:3px;background:#fff;border-radius:50%;transition:.2s}
.switch input:checked+.slider{background:var(--accent)}
.switch input:checked+.slider:before{transform:translateX(20px)}
.coins{display:grid;grid-template-columns:1fr}
@media(min-width:560px) and (max-width:859px){.coins{grid-template-columns:1fr 1fr;column-gap:20px}}
.coin{display:flex;align-items:center;gap:12px;padding:12px 0;border-top:1px solid var(--line);min-width:0}
.logo{width:38px;height:38px;border-radius:50%;flex:none}
.logo.sm{width:26px;height:26px}
.badge{display:flex;align-items:center;justify-content:center;background:#2a2f3a;font-size:11px;font-weight:700;color:var(--text)}
.info{flex:1;min-width:0}
.sym{font-weight:700}
.name{font-size:13px;color:var(--muted);white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.right{text-align:right;flex:none}
.price{font-weight:600;font-variant-numeric:tabular-nums}
.chg{display:inline-block;margin-top:4px;font-size:12px;font-weight:600;padding:2px 8px;border-radius:999px;font-variant-numeric:tabular-nums;white-space:nowrap}
.chg.up{color:var(--up);background:rgba(34,197,94,.13)}.chg.down{color:var(--down);background:rgba(239,68,68,.13)}
.rm{background:none;border:none;color:var(--muted);font-size:22px;line-height:1;cursor:pointer;padding:4px 8px;border-radius:8px;flex:none}
.rm:hover{color:var(--down);background:rgba(239,68,68,.1)}
.add{display:flex;gap:8px}
.btn{background:var(--accent);color:#fff;border:none;border-radius:10px;padding:11px 18px;font-size:15px;font-weight:600;cursor:pointer;flex:none}
.btn:disabled{opacity:.45;cursor:default}
.btn.danger{background:transparent;border:1px solid var(--down);color:var(--down)}
input[type=text]{width:100%;background:var(--bg);color:var(--text);border:1px solid var(--line);border-radius:10px;padding:11px 12px;font-size:15px}
.picker{position:relative;flex:1;min-width:0}
.pick-btn{width:100%;display:flex;align-items:center;gap:10px;background:var(--bg);color:var(--text);border:1px solid var(--line);border-radius:10px;padding:7px 12px;font-size:15px;cursor:pointer;min-height:44px;text-align:left}
.pick-btn .lbl{flex:1;min-width:0;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.chev{color:var(--muted)}
.menu{display:none;position:absolute;top:calc(100% + 6px);left:0;right:0;background:var(--card);border:1px solid var(--line);border-radius:12px;padding:8px;z-index:20;box-shadow:0 12px 30px rgba(0,0,0,.45)}
.menu.open{display:block}
.opts{max-height:280px;overflow-y:auto;margin-top:8px}
.opt{display:flex;align-items:center;gap:10px;padding:8px;border-radius:8px;cursor:pointer}
.opt:hover,.opt.sel{background:var(--hover)}
.opt .nm{flex:1;min-width:0;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.opt .tk{color:var(--muted);font-size:13px}
.none{color:var(--muted);font-size:14px;padding:8px}
details{margin-top:12px;color:var(--muted);font-size:14px}summary{cursor:pointer;margin-bottom:10px}
.empty,.hint{color:var(--muted);font-size:13px}.hint{margin-top:10px}
.range{display:flex;align-items:center;gap:14px}
input[type=range]{flex:1;accent-color:var(--accent);height:28px}
.secs{font-weight:700;font-size:18px;min-width:48px;text-align:right;font-variant-numeric:tabular-nums}
.toast{position:fixed;left:50%;bottom:calc(22px + env(safe-area-inset-bottom,0px));transform:translateX(-50%);background:#222733;border:1px solid var(--line);padding:10px 16px;border-radius:10px;font-size:14px;opacity:0;transition:opacity .2s;pointer-events:none;max-width:90%;z-index:30}
.toast.show{opacity:1}.toast.err{border-color:var(--down)}
@media(max-width:420px){.wrap{padding:14px 10px 70px}.card{padding:14px}.logo{width:32px;height:32px}.coin{gap:10px}.btn{padding:11px 14px}}
</style></head><body><div class="wrap">
<header><h1>Crypto Ticker</h1><div class="status"><span class="dot" id="dot"></span><span id="status">Connecting…</span></div></header>
<div class="grid">
<div class="col">
<div class="card"><h2>Your coins</h2><div class="coins" id="coins"><div class="empty">Loading…</div></div></div>
<div class="card"><h2>Add a coin</h2>
<div class="add">
<div class="picker" id="picker">
<button type="button" class="pick-btn" id="pickBtn"><span class="lbl" id="pickLabel">Choose a coin</span><span class="chev">▾</span></button>
<div class="menu" id="menu"><input type="text" id="search" placeholder="Search coins" autocomplete="off"><div class="opts" id="opts"></div></div>
</div>
<button class="btn" id="addBtn">Add</button>
</div>
<details><summary>Coin not in the list?</summary>
<div class="add"><input type="text" id="custom" placeholder="Symbol, e.g. FET" maxlength="10"><button class="btn" id="addCustom">Add</button></div>
</details>
<div class="hint" id="limit"></div>
</div>
</div>
<div class="col">
<div class="card"><h2>Change period</h2><div class="pills" id="periods"></div></div>
<div class="card"><h2>Time per coin on screen</h2>
<div class="range"><input type="range" id="timer" min="2" max="30" step="1" value="4"><span class="secs" id="timerVal">4 s</span></div>
<div class="hint">How long each coin stays on the OLED before switching.</div>
</div>
<div class="card"><h2>Wi-Fi</h2><div class="row"><div><b id="ssid">…</b><div class="sub">Connected network</div></div>
<button class="btn danger" id="wifiBtn">Change Wi-Fi</button></div></div>
<div class="card"><div class="row"><div><b>Show address on screen</b><div class="sub">Keeps the dashboard address on the OLED</div></div>
<label class="switch"><input type="checkbox" id="info"><span class="slider"></span></label></div></div>
</div>
</div>
</div>
<div class="toast" id="toast"></div>

<script>
const LIST=[["BTC","Bitcoin"],["ETH","Ethereum"],["BNB","BNB"],["SOL","Solana"],["XRP","XRP"],["DOGE","Dogecoin"],["ADA","Cardano"],["TRX","TRON"],["AVAX","Avalanche"],["LINK","Chainlink"],["DOT","Polkadot"],["TON","Toncoin"],["LTC","Litecoin"],["BCH","Bitcoin Cash"],["SHIB","Shiba Inu"],["UNI","Uniswap"],["ATOM","Cosmos"],["XLM","Stellar"],["NEAR","NEAR Protocol"],["APT","Aptos"],["ARB","Arbitrum"],["OP","Optimism"],["FIL","Filecoin"],["ETC","Ethereum Classic"],["ICP","Internet Computer"],["PEPE","Pepe"],["SUI","Sui"],["INJ","Injective"],["AAVE","Aave"],["POL","Polygon"]];
const NAMES=Object.fromEntries(LIST);
const $=id=>document.getElementById(id);
let state=null,coinKey="",avail=[],selected=null;

function fmtPrice(p){
  if(!p)return "…";
  if(p>=1000)return "$"+p.toLocaleString("en-US",{maximumFractionDigits:0});
  if(p>=1)return "$"+p.toFixed(2);
  return "$"+p.toFixed(Math.min(10,3-Math.floor(Math.log10(p))));
}
function badge(s,cls){const d=document.createElement("div");d.className="logo badge "+(cls||"");d.textContent=s.slice(0,3);return d}
function logo(s,cls){
  const i=new Image();i.className="logo "+(cls||"");i.alt="";i.loading="lazy";
  i.src="https://cdn.jsdelivr.net/gh/spothq/cryptocurrency-icons@master/32/color/"+s.toLowerCase()+".png";
  i.onerror=()=>i.replaceWith(badge(s,cls));return i;
}
function toast(msg,ok){const t=$("toast");t.textContent=msg;t.className="toast show"+(ok?"":" err");clearTimeout(t._h);t._h=setTimeout(()=>t.className="toast",2600)}
async function api(path){const r=await fetch(path);return r.json()}
async function act(path){
  try{const r=await api(path);toast(r.msg,r.ok)}catch(e){toast("Can't reach the ESP32",false)}
  load();setTimeout(load,1500);
}

/* ---- coin picker with icons ---- */
function setPickLabel(){
  const lbl=$("pickLabel");lbl.innerHTML="";
  if(!selected){lbl.textContent=avail.length?"Choose a coin":"All listed coins added";return}
  const wrap=document.createElement("span");wrap.style.cssText="display:flex;align-items:center;gap:10px;min-width:0";
  const t=document.createElement("span");t.className="lbl";t.textContent=NAMES[selected]+" ("+selected+")";
  wrap.append(logo(selected,"sm"),t);lbl.appendChild(wrap);
}
function renderOpts(){
  const q=$("search").value.trim().toLowerCase();
  const box=$("opts");box.innerHTML="";
  const list=avail.filter(([s,n])=>!q||s.toLowerCase().includes(q)||n.toLowerCase().includes(q));
  if(!list.length){box.innerHTML='<div class="none">No matching coins</div>';return}
  list.forEach(([s,n])=>{
    const o=document.createElement("div");o.className="opt"+(s===selected?" sel":"");
    const nm=document.createElement("span");nm.className="nm";nm.textContent=n;
    const tk=document.createElement("span");tk.className="tk";tk.textContent=s;
    o.append(logo(s,"sm"),nm,tk);
    o.onclick=()=>{selected=s;setPickLabel();closeMenu()};
    box.appendChild(o);
  });
}
function openMenu(){if(!avail.length)return;$("menu").classList.add("open");$("search").value="";renderOpts();$("search").focus()}
function closeMenu(){$("menu").classList.remove("open")}
$("pickBtn").onclick=()=>$("menu").classList.contains("open")?closeMenu():openMenu();
$("search").oninput=renderOpts;
document.addEventListener("click",e=>{if(!$("picker").contains(e.target))closeMenu()});
document.addEventListener("keydown",e=>{if(e.key==="Escape")closeMenu()});

/* ---- render ---- */
function render(){
  $("dot").className="dot"+(state.ok?"":" off");
  $("status").textContent=state.ok?(state.age>=0?"Live · "+state.age+"s ago":"Live"):"Update failed";

  $("periods").innerHTML="";
  state.windows.forEach(w=>{
    const b=document.createElement("button");b.className="pill"+(w.v===state.window?" on":"");b.textContent=w.l;
    b.onclick=()=>act("/api/window?w="+w.v);$("periods").appendChild(b);
  });

  const key=state.coins.map(c=>c.s).join(",");
  const box=$("coins");
  if(key!==coinKey){
    coinKey=key;box.innerHTML="";
    if(!state.coins.length)box.innerHTML='<div class="empty">No coins yet. Add one below.</div>';
    state.coins.forEach((c,idx)=>{
      const row=document.createElement("div");row.className="coin";
      row.appendChild(logo(c.s));
      const info=document.createElement("div");info.className="info";
      info.innerHTML='<div class="sym">'+c.s+'</div><div class="name">'+(NAMES[c.s]||c.s)+'</div>';
      const right=document.createElement("div");right.className="right";
      right.innerHTML='<div class="price" id="p_'+c.s+'"></div><span class="chg" id="c_'+c.s+'"></span>';
      const rm=document.createElement("button");rm.className="rm";rm.title="Remove";rm.setAttribute("aria-label","Remove "+c.s);rm.textContent="×";
      rm.onclick=()=>act("/api/remove?sym="+c.s);
      row.append(info,right,rm);box.appendChild(row);
    });
    [...box.children].forEach((r,i)=>{if(i<2&&window.matchMedia("(min-width:560px) and (max-width:859px)").matches)r.style.borderTop="none";else if(i===0)r.style.borderTop="none"});
  }
  const label=(state.windows.find(w=>w.v===state.window)||{}).l||"";
  state.coins.forEach(c=>{
    $("p_"+c.s).textContent=c.v?fmtPrice(c.p):"…";
    const el=$("c_"+c.s);
    if(c.v){el.className="chg "+(c.c>=0?"up":"down");el.textContent=(c.c>=0?"▲ +":"▼ ")+c.c.toFixed(2)+"% "+label}
    else{el.className="chg";el.textContent=""}
  });

  const have=new Set(state.coins.map(c=>c.s));
  avail=LIST.filter(([s])=>!have.has(s));
  if(!selected||have.has(selected))selected=avail.length?avail[0][0]:null;
  setPickLabel();
  if($("menu").classList.contains("open"))renderOpts();

  const full=state.coins.length>=state.max;
  $("addBtn").disabled=full||!selected;$("addCustom").disabled=full;
  $("limit").textContent=state.coins.length+" of "+state.max+" coins"+(full?" · remove one to add more":"");
  $("info").checked=state.showInfo;
  $("ssid").textContent=state.ssid||"Not connected";
  if(document.activeElement!==$("timer")){$("timer").value=state.timer;$("timerVal").textContent=state.timer+" s"}
}

async function load(){
  try{state=await api("/api/state");render()}
  catch(e){$("dot").className="dot off";$("status").textContent="Can't reach the ESP32"}
}

$("addBtn").onclick=()=>{if(selected)act("/api/add?sym="+selected)};
$("addCustom").onclick=()=>{const s=$("custom").value.trim();if(s){act("/api/add?sym="+encodeURIComponent(s));$("custom").value=""}};
$("custom").onkeydown=e=>{if(e.key==="Enter")$("addCustom").click()};
$("wifiBtn").onclick=()=>{
  if(confirm("Forget this Wi-Fi and restart into setup mode?\nThen use the EspTouch app to send the new Wi-Fi details."))act("/api/forgetwifi");
};
$("info").onchange=e=>act("/api/info?on="+(e.target.checked?1:0));
$("timer").oninput=e=>$("timerVal").textContent=e.target.value+" s";
$("timer").onchange=e=>{act("/api/timer?s="+e.target.value);e.target.blur()};
load();setInterval(load,3000);
</script></body></html>)HTML";

void sendResult(bool ok, const String& msg) {
  JsonDocument doc;
  doc["ok"] = ok;
  doc["msg"] = msg;
  String out;
  serializeJson(doc, out);
  server.send(200, "application/json", out);
}

void handleRoot() {
  // First visit after boot: the address isn't needed on screen anymore
  if (waitingForFirstVisit) {
    waitingForFirstVisit = false;
    showInfo = false;
    drawCoinPage(page);
    lastPage = millis();
  }
  server.send(200, "text/html", PAGE_HTML);
}

void handleState() {
  JsonDocument doc;
  doc["window"] = windowSize;
  doc["showInfo"] = showInfo;
  doc["ok"] = lastFetchOk;
  doc["max"] = MAX_COINS;
  doc["timer"] = pageSeconds;
  doc["ssid"] = WiFi.SSID();
  doc["age"] = fetchedOnce ? (long)((millis() - lastFetch) / 1000) : -1;
  JsonArray w = doc["windows"].to<JsonArray>();
  for (int i = 0; i < NUM_WINDOWS; i++) {
    JsonObject o = w.add<JsonObject>();
    o["v"] = windows[i].value;
    o["l"] = windows[i].label;
  }
  JsonArray arr = doc["coins"].to<JsonArray>();
  for (int i = 0; i < numCoins; i++) {
    JsonObject o = arr.add<JsonObject>();
    o["s"] = coins[i].symbol;
    o["p"] = coins[i].price;
    o["c"] = coins[i].change;
    o["v"] = coins[i].valid;
  }
  String out;
  serializeJson(doc, out);
  server.send(200, "application/json", out);
}

void handleAdd() {
  String sym = cleanSymbol(server.arg("sym"));
  if (sym.length() == 0) return sendResult(false, "Please choose a coin.");
  if (numCoins >= MAX_COINS) return sendResult(false, "List is full. Remove a coin first.");
  for (int i = 0; i < numCoins; i++)
    if (sym == coins[i].symbol) return sendResult(false, sym + " is already in your list.");
  if (!symbolExists(sym)) return sendResult(false, sym + "/USDT isn't available on Binance.");
  addCoinLocal(sym);
  saveSettings();
  forceFetch = true;
  sendResult(true, sym + " added.");
}

void handleRemove() {
  String sym = cleanSymbol(server.arg("sym"));
  for (int i = 0; i < numCoins; i++) {
    if (sym == coins[i].symbol) {
      for (int k = i; k < numCoins - 1; k++) coins[k] = coins[k + 1];
      numCoins--;
      saveSettings();
      if (page >= totalPages()) page = 0;
      drawCoinPage(page);
      return sendResult(true, sym + " removed.");
    }
  }
  sendResult(false, sym + " isn't in your list.");
}

void handleWindow() {
  String w = server.arg("w");
  for (int i = 0; i < NUM_WINDOWS; i++) {
    if (w == windows[i].value) {
      windowSize = w;
      saveSettings();
      for (int k = 0; k < numCoins; k++) coins[k].valid = false;
      forceFetch = true;
      return sendResult(true, String("Showing change over ") + windows[i].label + ".");
    }
  }
  sendResult(false, "Unknown period.");
}

void handleTimer() {
  int sec = server.arg("s").toInt();
  if (sec < 2 || sec > 60) return sendResult(false, "Choose between 2 and 60 seconds.");
  pageSeconds = sec;
  saveSettings();
  lastPage = millis();
  sendResult(true, "Each coin now shows for " + String(sec) + " s.");
}

void handleForgetWiFi() {
  sendResult(true, "Restarting into Wi-Fi setup. Use the EspTouch app.");
  delay(500);
  forgetWiFiAndRestart();
}

void handleInfo() {
  showInfo = server.arg("on") == "1";
  drawCoinPage(page);
  lastPage = millis();
  sendResult(true, showInfo ? "Screen shows the dashboard address." : "Screen is back to prices.");
}

// ---------- Main ----------

void setup() {
  Serial.begin(115200);
  Wire.begin(21, 22);
  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.println("OLED not found");
    while (true) delay(1000);
  }
  showMessage("Crypto ticker", "Starting...");
  loadSettings();
  pinMode(0, INPUT_PULLUP);  // BOOT button

  setupWiFi();
  MDNS.begin("crypto");
  drawInfoPage();  // stays until you open the dashboard

  server.on("/", handleRoot);
  server.on("/api/state", handleState);
  server.on("/api/add", handleAdd);
  server.on("/api/remove", handleRemove);
  server.on("/api/window", handleWindow);
  server.on("/api/info", handleInfo);
  server.on("/api/timer", handleTimer);
  server.on("/api/forgetwifi", handleForgetWiFi);
  server.begin();
}

// Hold BOOT (GPIO0) for 5 seconds to reset Wi-Fi
void checkResetButton() {
  static unsigned long pressedSince = 0;
  if (digitalRead(0) == LOW) {
    if (pressedSince == 0) pressedSince = millis();
    if (millis() - pressedSince > 5000) forgetWiFiAndRestart();
  } else {
    pressedSince = 0;
  }
}

void loop() {
  server.handleClient();
  checkResetButton();

  if (forceFetch || millis() - lastFetch >= FETCH_INTERVAL) {
    if (!fetchedOnce && !showInfo) showMessage("Getting prices...");
    lastFetchOk = fetchPrices();
    fetchedOnce = true;
    forceFetch = false;
    lastFetch = millis();
    drawCoinPage(page);
  }

  if (!showInfo && millis() - lastPage >= (unsigned long)pageSeconds * 1000UL) {
    page = (page + 1) % totalPages();
    drawCoinPage(page);
    lastPage = millis();
  }
}
