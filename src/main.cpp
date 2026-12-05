// GIF-Schlüsselanhänger – Waveshare ESP32-S3-LCD-1.69
//
// Bedienung (BOOT-Knopf):
//   kurz drücken  -> nächstes GIF   (im Upload-Modus: Info-Screen ein/aus)
//   lang drücken  -> Upload-Modus (WLAN) an/aus
//
// Upload-Modus: Ist ein Heim-WLAN gespeichert, verbindet sich der Anhänger damit
// (Seite: http://keychain.local oder die IP auf dem Display). Sonst / wenn das
// Heim-WLAN nicht erreichbar ist: eigenes WLAN "GIF-Keychain", Seite öffnet sich
// automatisch (sonst http://192.168.4.1). GIFs werden im Browser auf 240x280
// umgerechnet und landen im Flash (LittleFS). Im Heim-WLAN gibt es zusätzlich
// eine GIF-Suche (GIPHY).

#include <Arduino.h>
#include <WiFi.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <ESPAsyncWebServer.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <Arduino_GFX_Library.h>
#include <AnimatedGIF.h>
#include <vector>
#include <algorithm>
#include "web_page.h"

// Neuere GFX-Library-Versionen haben BLACK/WHITE umbenannt
#ifndef BLACK
#define BLACK 0x0000
#endif
#ifndef WHITE
#define WHITE 0xFFFF
#endif

// ---------- Einstellungen ----------
#define AP_SSID        "GIF-Keychain"
#define AP_PASS        "gifgifgif"          // mind. 8 Zeichen
#define BRIGHTNESS     200                  // 0..255
#define WIFI_TIMEOUT   (10UL * 60 * 1000)   // WLAN aus nach 10 min ohne Nutzung
#define MAX_GIF_BYTES  (4 * 1024 * 1024)
#define LONG_PRESS_MS  1200
#define HOSTNAME       "keychain"           // -> http://keychain.local
#define STA_TIMEOUT_MS 12000                // so lange wird das Heim-WLAN versucht

// ---------- Pins (ESP32-S3-LCD-1.69) ----------
#define LCD_DC    4
#define LCD_CS    5
#define LCD_SCK   6
#define LCD_MOSI  7
#define LCD_RST   8
#define LCD_BL    15
#define SYS_EN    41   // hält die Akku-Versorgung an. Alte Board-Version (V1): 35
#define BTN_BOOT  0

static const int W = 240, H = 280;

Arduino_DataBus *bus = new Arduino_ESP32SPI(LCD_DC, LCD_CS, LCD_SCK, LCD_MOSI, GFX_NOT_DEFINED);
Arduino_GFX *gfx = new Arduino_ST7789(bus, LCD_RST, 0 /*Rotation*/, true /*IPS*/, W, H, 0, 20, 0, 20);

AnimatedGIF gif;
uint16_t *fb = nullptr;          // Framebuffer 240x280 RGB565 (PSRAM)
uint8_t *gifData = nullptr;      // aktuelles GIF komplett im PSRAM
bool gifOpen = false;
uint32_t nextFrameAt = 0;

std::vector<String> files;
int cur = -1;
Preferences prefs;

DNSServer dns;
AsyncWebServer server(80);
bool wifiOn = false, serverStarted = false;
bool staMode = false;      // true = im Heim-WLAN, false = eigenes WLAN (AP)
bool staFailed = false;    // Heim-WLAN gespeichert, aber nicht erreicht
uint32_t reconnectAt = 0;
volatile uint32_t lastActivity = 0;

enum Screen { SCR_NONE, SCR_GIF, SCR_INFO, SCR_EMPTY };
Screen screen = SCR_NONE;

// zwischen Webserver-Task und loop() geteilt
SemaphoreHandle_t mtx;
String cmdShow, cmdDelete;
char curName[40] = "";
String cfgSsid, cfgPass, cfgGiphy;   // RAM-Kopie der Einstellungen
bool pendWifi = false, pendKey = false;

File uploadFile;
String uploadErr, uploadName;

// ---------- Hilfsfunktionen ----------
static void touch() { lastActivity = millis(); }

static String safeName(const String &in) {
  String s;
  String base = in;
  if (base.endsWith(".gif") || base.endsWith(".GIF")) base.remove(base.length() - 4);
  for (size_t i = 0; i < base.length() && s.length() < 20; i++) {
    char c = base[i];
    if (isalnum((unsigned char)c) || c == '_' || c == '-') s += c;
  }
  if (s.isEmpty()) s = "gif";
  return s + ".gif";
}

static String jsonStr(const String &s) {
  String o = "\"";
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if ((uint8_t)c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
    else o += c;
  }
  return o + "\"";
}

static size_t freeBytes() { return LittleFS.totalBytes() - LittleFS.usedBytes(); }

static void scanFiles() {
  files.clear();
  File dir = LittleFS.open("/g");
  if (dir) {
    File f = dir.openNextFile();
    while (f) {
      String n = f.name();
      if (!f.isDirectory() && n.endsWith(".gif")) files.push_back(n);
      f.close();
      f = dir.openNextFile();
    }
    dir.close();
  }
  std::sort(files.begin(), files.end());
}

static int indexOf(const String &n) {
  for (size_t i = 0; i < files.size(); i++) if (files[i] == n) return (int)i;
  return -1;
}

static void setCurName(const String &n) {
  xSemaphoreTake(mtx, portMAX_DELAY);
  strlcpy(curName, n.c_str(), sizeof(curName));
  xSemaphoreGive(mtx);
}

// ---------- GIF ----------
void GIFDraw(GIFDRAW *d) {
  int y = d->iY + d->y;
  if (y < 0 || y >= H) return;
  uint16_t *pal = d->pPalette;
  uint8_t *s = d->pPixels;
  uint16_t *row = fb + y * W;
  int x0 = d->iX, w = d->iWidth;
  if (x0 >= W) return;
  if (x0 + w > W) w = W - x0;
  if (d->ucHasTransparency) {
    uint8_t t = d->ucTransparent;
    for (int i = 0; i < w; i++) if (s[i] != t) row[x0 + i] = pal[s[i]];
  } else {
    for (int i = 0; i < w; i++) row[x0 + i] = pal[s[i]];
  }
}

static void closeGif() {
  if (gifOpen) { gif.close(); gifOpen = false; }
  if (gifData) { free(gifData); gifData = nullptr; }
}

static bool openGif(int i) {
  closeGif();
  if (i < 0 || i >= (int)files.size()) return false;
  File f = LittleFS.open("/g/" + files[i], "r");
  if (!f) return false;
  size_t sz = f.size();
  if (sz == 0 || sz > MAX_GIF_BYTES) { f.close(); return false; }
  gifData = (uint8_t *)ps_malloc(sz);
  if (!gifData) { f.close(); return false; }
  size_t rd = f.read(gifData, sz);
  f.close();
  if (rd != sz || !gif.open(gifData, (int)sz, GIFDraw)) { closeGif(); return false; }
  gifOpen = true;
  cur = i;
  setCurName(files[i]);
  if (prefs.getString("last", "") != files[i]) prefs.putString("last", files[i]);
  memset(fb, 0, W * H * 2);
  nextFrameAt = 0;
  return true;
}

// öffnet ab Index `start` (inklusive) das nächste GIF, das sich öffnen lässt
static bool openFrom(int start) {
  int n = files.size();
  for (int k = 0; k < n; k++) {
    if (openGif(((start + k) % n + n) % n)) return true;
  }
  cur = -1;
  setCurName("");
  return false;
}

static void nextGif() {
  if (files.empty()) return;
  openFrom(cur + 1);
  screen = SCR_NONE;
}

static void stepGif() {
  if ((int32_t)(millis() - nextFrameAt) < 0) return;
  int delayMs = 0;
  int r = gif.playFrame(false, &delayMs);
  if (r < 0) {                      // kaputtes GIF -> überspringen
    closeGif();
    openFrom(cur + 1);
    return;
  }
  gfx->draw16bitRGBBitmap(0, 0, fb, W, H);
  screen = SCR_GIF;
  if (delayMs < 20) delayMs = 20;
  nextFrameAt = millis() + delayMs;
  if (r == 0) gif.reset();          // Ende -> von vorne
}

// ---------- Bildschirme ----------
static void drawInfo() {
  gfx->fillScreen(BLACK);
  gfx->setTextColor(0xA4DF);
  gfx->setTextSize(3);
  gfx->setCursor(12, 30);  gfx->println("Upload");
  gfx->setTextColor(WHITE);
  gfx->setTextSize(2);
  if (staMode) {
    String ssid;
    xSemaphoreTake(mtx, portMAX_DELAY); ssid = cfgSsid; xSemaphoreGive(mtx);
    gfx->setCursor(12, 80);  gfx->print("Heim-WLAN:");
    gfx->setCursor(12, 100); gfx->print(ssid.substring(0, 18));
    gfx->setCursor(12, 130); gfx->print("Seite:");
    gfx->setCursor(12, 150); gfx->print(HOSTNAME ".local");
    gfx->setCursor(12, 180); gfx->print("oder:");
    gfx->setCursor(12, 200); gfx->print(WiFi.localIP().toString());
  } else {
    if (staFailed) {
      gfx->setTextSize(1);
      gfx->setTextColor(0xFD20);
      gfx->setCursor(12, 62); gfx->print("Heim-WLAN nicht erreicht");
      gfx->setTextSize(2);
      gfx->setTextColor(WHITE);
    }
    gfx->setCursor(12, 80);  gfx->print("WLAN:");
    gfx->setCursor(12, 100); gfx->print(AP_SSID);
    gfx->setCursor(12, 130); gfx->print("Passwort:");
    gfx->setCursor(12, 150); gfx->print(AP_PASS);
    gfx->setCursor(12, 180); gfx->print("Seite:");
    gfx->setCursor(12, 200); gfx->print("192.168.4.1");
  }
  gfx->setTextSize(1);
  gfx->setTextColor(0x8410);
  gfx->setCursor(12, 235);
  gfx->printf("%d GIFs, %.1f MB frei", (int)files.size(), freeBytes() / 1048576.0);
  gfx->setCursor(12, 250); gfx->print("BOOT lang = WLAN aus");
  screen = SCR_INFO;
}

static void drawEmpty() {
  gfx->fillScreen(BLACK);
  gfx->setTextColor(WHITE);
  gfx->setTextSize(2);
  gfx->setCursor(12, 100); gfx->print("Noch keine GIFs");
  gfx->setTextSize(1);
  gfx->setCursor(12, 135); gfx->print("BOOT lang druecken,");
  gfx->setCursor(12, 150); gfx->print("dann mit dem WLAN verbinden.");
  screen = SCR_EMPTY;
}

static void drawConnecting(const String &ssid) {
  gfx->fillScreen(BLACK);
  gfx->setTextColor(WHITE);
  gfx->setTextSize(2);
  gfx->setCursor(12, 100); gfx->print("Verbinde mit");
  gfx->setCursor(12, 125); gfx->print(ssid.substring(0, 18));
  gfx->setTextSize(1);
  gfx->setTextColor(0x8410);
  gfx->setCursor(12, 160); gfx->print("Heim-WLAN ...");
  screen = SCR_INFO;
}

// ---------- WLAN ----------
// Versucht das gespeicherte Heim-WLAN. true = verbunden.
static bool tryStation() {
  String ssid, pass;
  xSemaphoreTake(mtx, portMAX_DELAY); ssid = cfgSsid; pass = cfgPass; xSemaphoreGive(mtx);
  if (ssid.isEmpty()) return false;
  drawConnecting(ssid);
  WiFi.setHostname(HOSTNAME);
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid.c_str(), pass.c_str());
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < STA_TIMEOUT_MS) delay(50);
  if (WiFi.status() != WL_CONNECTED) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    delay(100);
    return false;
  }
  if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", 80);
  return true;
}

static void startWifi() {
  if (wifiOn) return;
  staMode = tryStation();
  if (!staMode) {
    xSemaphoreTake(mtx, portMAX_DELAY); staFailed = cfgSsid.length() > 0; xSemaphoreGive(mtx);
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID, AP_PASS);
    delay(100);
    dns.start(53, "*", WiFi.softAPIP());
  } else {
    staFailed = false;
  }
  if (!serverStarted) { server.begin(); serverStarted = true; }
  wifiOn = true;
  touch();
  drawInfo();
}

static void stopWifi() {
  if (!wifiOn) return;
  if (staMode) {
    MDNS.end();
    WiFi.disconnect(true);
  } else {
    dns.stop();
    WiFi.softAPdisconnect(true);
  }
  WiFi.mode(WIFI_OFF);
  wifiOn = false;
  staMode = false;
  screen = SCR_NONE;
  nextFrameAt = 0;
}

// ---------- Webserver ----------
static void onUpload(AsyncWebServerRequest *r, const String &filename, size_t index, uint8_t *data, size_t len, bool final) {
  touch();
  if (index == 0) {
    uploadErr = "";
    uploadName = safeName(filename);
    if (r->contentLength() > MAX_GIF_BYTES) uploadErr = "Datei zu gross (max. 4 MB)";
    else if (r->contentLength() + 16384 > freeBytes()) uploadErr = "Speicher voll";
    else {
      if (LittleFS.exists("/g/.tmp")) LittleFS.remove("/g/.tmp");
      uploadFile = LittleFS.open("/g/.tmp", "w");
      if (!uploadFile) uploadErr = "Kann Datei nicht anlegen";
    }
  }
  if (uploadErr.length()) return;
  if (len && uploadFile.write(data, len) != len) {
    uploadErr = "Schreibfehler (Speicher voll?)";
    uploadFile.close();
    LittleFS.remove("/g/.tmp");
    return;
  }
  if (final) {
    uploadFile.close();
    String dst = "/g/" + uploadName;
    if (LittleFS.exists(dst)) LittleFS.remove(dst);
    if (!LittleFS.rename("/g/.tmp", dst)) { uploadErr = "Umbenennen fehlgeschlagen"; return; }
    xSemaphoreTake(mtx, portMAX_DELAY);
    cmdShow = uploadName;
    xSemaphoreGive(mtx);
  }
}

static void setupRoutes() {
  server.on("/", HTTP_GET, [](AsyncWebServerRequest *r) {
    touch();
    r->send(200, "text/html; charset=utf-8", (const uint8_t *)INDEX_HTML, strlen(INDEX_HTML));
  });

  server.on("/api/list", HTTP_GET, [](AsyncWebServerRequest *r) {
    touch();
    String cn;
    xSemaphoreTake(mtx, portMAX_DELAY); cn = curName; xSemaphoreGive(mtx);
    String j = "{\"total\":" + String(LittleFS.totalBytes()) + ",\"free\":" + String(freeBytes()) +
               ",\"current\":\"" + cn + "\",\"files\":[";
    std::vector<std::pair<String, size_t>> list;
    File dir = LittleFS.open("/g");
    if (dir) {
      File f = dir.openNextFile();
      while (f) {
        String n = f.name();
        if (!f.isDirectory() && n.endsWith(".gif")) list.push_back({n, f.size()});
        f.close();
        f = dir.openNextFile();
      }
      dir.close();
    }
    std::sort(list.begin(), list.end());
    for (size_t i = 0; i < list.size(); i++) {
      if (i) j += ",";
      j += "{\"name\":\"" + list[i].first + "\",\"size\":" + String(list[i].second) + "}";
    }
    j += "]}";
    r->send(200, "application/json", j);
  });

  server.on("/api/show", HTTP_POST, [](AsyncWebServerRequest *r) {
    touch();
    if (!r->hasParam("name")) { r->send(400, "text/plain", "name fehlt"); return; }
    String n = safeName(r->getParam("name")->value());
    xSemaphoreTake(mtx, portMAX_DELAY); cmdShow = n; xSemaphoreGive(mtx);
    r->send(200, "text/plain", "ok");
  });

  server.on("/api/delete", HTTP_POST, [](AsyncWebServerRequest *r) {
    touch();
    if (!r->hasParam("name")) { r->send(400, "text/plain", "name fehlt"); return; }
    String n = safeName(r->getParam("name")->value());
    xSemaphoreTake(mtx, portMAX_DELAY); cmdDelete = n; xSemaphoreGive(mtx);
    r->send(200, "text/plain", "ok");
  });

  // --- WLAN-Einstellungen ---
  server.on("/api/wifi", HTTP_GET, [](AsyncWebServerRequest *r) {
    touch();
    String ssid, key;
    xSemaphoreTake(mtx, portMAX_DELAY); ssid = cfgSsid; key = cfgGiphy; xSemaphoreGive(mtx);
    String ip = staMode ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
    String j = "{\"mode\":\"" + String(staMode ? "sta" : "ap") + "\",\"ssid\":" + jsonStr(ssid) +
               ",\"ip\":\"" + ip + "\",\"host\":\"" HOSTNAME ".local\",\"giphy\":" + jsonStr(key) + "}";
    r->send(200, "application/json", j);
  });

  server.on("/api/wifi", HTTP_POST, [](AsyncWebServerRequest *r) {
    touch();
    if (!r->hasParam("ssid", true)) { r->send(400, "text/plain", "WLAN-Name fehlt"); return; }
    String s = r->getParam("ssid", true)->value();
    s.trim();
    String p = r->hasParam("pass", true) ? r->getParam("pass", true)->value() : "";
    if (s.isEmpty() || s.length() > 32) { r->send(400, "text/plain", "WLAN-Name ungueltig"); return; }
    if (p.length() > 63 || (p.length() > 0 && p.length() < 8)) { r->send(400, "text/plain", "Passwort muss 8-63 Zeichen haben"); return; }
    xSemaphoreTake(mtx, portMAX_DELAY); cfgSsid = s; cfgPass = p; pendWifi = true; xSemaphoreGive(mtx);
    r->send(200, "text/plain", "ok");
  });

  server.on("/api/forget", HTTP_POST, [](AsyncWebServerRequest *r) {
    touch();
    xSemaphoreTake(mtx, portMAX_DELAY); cfgSsid = ""; cfgPass = ""; pendWifi = true; xSemaphoreGive(mtx);
    r->send(200, "text/plain", "ok");
  });

  // WLAN-Netze in der Nähe (asynchron: erst "scanning", beim nächsten Abruf die Liste)
  server.on("/api/scan", HTTP_GET, [](AsyncWebServerRequest *r) {
    touch();
    int n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) { r->send(200, "application/json", "{\"scanning\":true}"); return; }
    if (n < 0) { WiFi.scanNetworks(true); r->send(200, "application/json", "{\"scanning\":true}"); return; }
    std::vector<std::pair<int, String>> v;
    for (int i = 0; i < n; i++) {
      String s = WiFi.SSID(i);
      if (s.isEmpty() || s == AP_SSID) continue;
      bool dup = false;
      for (auto &e : v) if (e.second == s) { dup = true; break; }
      if (!dup) v.push_back({WiFi.RSSI(i), s});
    }
    WiFi.scanDelete();
    std::sort(v.begin(), v.end(), [](const std::pair<int, String> &a, const std::pair<int, String> &b) { return a.first > b.first; });
    String j = "{\"list\":[";
    for (size_t i = 0; i < v.size() && i < 15; i++) { if (i) j += ","; j += jsonStr(v[i].second); }
    j += "]}";
    r->send(200, "application/json", j);
  });

  // GIPHY-API-Key (wird auf dem Anhänger gespeichert, damit jedes Handy ihn hat)
  server.on("/api/giphy", HTTP_POST, [](AsyncWebServerRequest *r) {
    touch();
    String k = r->hasParam("key", true) ? r->getParam("key", true)->value() : "";
    k.trim();
    if (k.length() > 64) { r->send(400, "text/plain", "Key zu lang"); return; }
    for (size_t i = 0; i < k.length(); i++)
      if (!isalnum((unsigned char)k[i])) { r->send(400, "text/plain", "Key ungueltig"); return; }
    xSemaphoreTake(mtx, portMAX_DELAY); cfgGiphy = k; pendKey = true; xSemaphoreGive(mtx);
    r->send(200, "text/plain", "ok");
  });

  server.on("/api/upload", HTTP_POST,
    [](AsyncWebServerRequest *r) {
      if (uploadErr.length()) r->send(507, "text/plain", uploadErr);
      else r->send(200, "text/plain", "ok");
    },
    onUpload);

  server.serveStatic("/g/", LittleFS, "/g/").setCacheControl("max-age=30");

  // Captive Portal: alles andere auf die Startseite umleiten
  server.onNotFound([](AsyncWebServerRequest *r) {
    touch();
    if (staMode) r->send(404, "text/plain", "Nicht gefunden");
    else r->redirect("http://192.168.4.1/");
  });
}

// Befehle vom Webserver im Haupt-Task ausführen (Dateizugriff + Display nur hier)
static void processCommands() {
  String show, del;
  xSemaphoreTake(mtx, portMAX_DELAY);
  show = cmdShow; del = cmdDelete; cmdShow = ""; cmdDelete = "";
  xSemaphoreGive(mtx);

  if (del.length()) {
    bool wasCurrent = (cur >= 0 && cur < (int)files.size() && files[cur] == del);
    if (wasCurrent) closeGif();
    LittleFS.remove("/g/" + del);
    int oldCur = cur;
    scanFiles();
    if (wasCurrent) {
      if (files.empty()) { cur = -1; setCurName(""); }
      else openFrom(oldCur);          // nächstes an derselben Position
    } else if (gifOpen) {
      cur = indexOf(String(curName));
    }
    if (screen == SCR_INFO) drawInfo();
    else screen = SCR_NONE;
  }
  // Einstellungen speichern (Preferences nur im Haupt-Task benutzen)
  bool pw, pk;
  String s, p, k;
  xSemaphoreTake(mtx, portMAX_DELAY);
  pw = pendWifi; pk = pendKey; pendWifi = pendKey = false;
  s = cfgSsid; p = cfgPass; k = cfgGiphy;
  xSemaphoreGive(mtx);
  if (pk) prefs.putString("giphy", k);
  if (pw) {
    prefs.putString("ssid", s);
    prefs.putString("pass", p);
    // neu verbinden, kurz warten, damit die Antwort noch beim Handy ankommt
    if (wifiOn && (staMode || s.length())) reconnectAt = millis() + 1500;
    else if (s.isEmpty()) staFailed = false;
  }
  if (reconnectAt && (int32_t)(millis() - reconnectAt) >= 0) {
    reconnectAt = 0;
    stopWifi();
    startWifi();
  }

  if (show.length()) {
    scanFiles();
    int i = indexOf(show);
    if (i >= 0 && openGif(i)) screen = SCR_NONE;   // Info-Screen verlassen, GIF zeigen
  }
}

// ---------- Knopf ----------
static void handleButton() {
  static bool last = HIGH, longDone = false;
  static uint32_t downAt = 0;
  bool v = digitalRead(BTN_BOOT);
  uint32_t now = millis();
  if (v == LOW && last == HIGH) { downAt = now; longDone = false; }
  if (v == LOW && !longDone && now - downAt > LONG_PRESS_MS) {
    longDone = true;
    if (wifiOn) stopWifi(); else startWifi();
  }
  if (v == HIGH && last == LOW && !longDone && now - downAt > 40) {
    if (screen == SCR_INFO) { screen = SCR_NONE; nextFrameAt = 0; }
    else if (wifiOn) drawInfo();
    else nextGif();
  }
  last = v;
}

// ---------- Setup / Loop ----------
void setup() {
  pinMode(SYS_EN, OUTPUT);
  digitalWrite(SYS_EN, HIGH);        // Akku-Versorgung halten
  pinMode(BTN_BOOT, INPUT_PULLUP);
  Serial.begin(115200);
  mtx = xSemaphoreCreateMutex();

  fb = (uint16_t *)ps_malloc(W * H * 2);
  if (!fb) fb = (uint16_t *)malloc(W * H * 2);

  gfx->begin(80000000);
  gfx->fillScreen(BLACK);
  pinMode(LCD_BL, OUTPUT);
  analogWrite(LCD_BL, BRIGHTNESS);

  gfx->setTextColor(WHITE);
  gfx->setTextSize(2);
  gfx->setCursor(12, 120);
  gfx->print("Starte...");

  if (!LittleFS.begin(true)) {      // formatiert beim allerersten Start (dauert kurz)
    gfx->fillScreen(BLACK);
    gfx->setCursor(12, 120);
    gfx->print("Flash-Fehler");
    while (true) delay(1000);
  }
  if (!LittleFS.exists("/g")) LittleFS.mkdir("/g");

  gif.begin(GIF_PALETTE_RGB565_LE);
  prefs.begin("keychain", false);
  cfgSsid = prefs.getString("ssid", "");
  cfgPass = prefs.getString("pass", "");
  cfgGiphy = prefs.getString("giphy", "");
  setupRoutes();

  scanFiles();
  int i = indexOf(prefs.getString("last", ""));
  if (!files.empty()) openFrom(i < 0 ? 0 : i);
  gfx->fillScreen(BLACK);
  if (files.empty()) startWifi();   // erster Start: direkt Upload-Modus
}

void loop() {
  handleButton();
  processCommands();

  if (wifiOn) {
    if (!staMode) {
      dns.processNextRequest();
      if (WiFi.softAPgetStationNum() > 0) touch();
    }
    if (millis() - lastActivity > WIFI_TIMEOUT) stopWifi();
  }

  if (screen != SCR_INFO) {
    static uint32_t lastTry = 0;
    if (!gifOpen && !files.empty() && millis() - lastTry > 2000) {
      lastTry = millis();
      openFrom(cur < 0 ? 0 : cur);
    }
    if (gifOpen) stepGif();
    else if (screen != SCR_EMPTY) drawEmpty();
  }
  delay(1);
}
