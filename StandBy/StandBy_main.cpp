// SpoolDial 2.0 - "Please stand by"
//
// SpoolDial is still in beta. Until the first real release is ready, the release channel carries
// this placeholder: an animated TV test card that says so, with a few channels to flip through.
//
//   turn the dial ..... change channel (3 = test card, 4 = colour bars, 7 = Circle Pong, ...)
//   press / tap ....... the note about the beta (on the test card); channel actions elsewhere
//   hold 1 s .......... settings: Auto update, Beta updates
//
// Turning Beta updates on installs the newest SpoolDial beta straight away. It shares the Dial's
// saved settings and Wi-Fi with the full firmware (same NVS namespace, same "cfg" JSON), so nothing
// is lost going back and forth.
#include <Arduino.h>
#include <M5Dial.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <Update.h>
#include "ca_bundle.h"
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef DEFAULT_WIFI_SSID
#define DEFAULT_WIFI_SSID ""
#define DEFAULT_WIFI_PASS ""
#endif

#define FW_VERSION "2.0.1"
#define UPDATE_REPO "aaronzandman/SpoolDial"

static M5Canvas cv(&M5Dial.Display);
static Preferences prefs;
struct Cfg { bool autoUpdate = true, beta = false, sound = true, rot180 = false; int bright = 160, vol = 128; };
static Cfg cfg;

// ------------------------------------------------------------------ settings (shared with SpoolDial)
static void loadCfg() {
  String s = prefs.getString("cfg", "");
  JsonDocument d; if (!s.length() || deserializeJson(d, s)) return;
  cfg.autoUpdate = d["autoUpdate"] | true; cfg.beta = d["beta"] | false;
  cfg.bright = constrain((int)(d["screen"]["bright"] | 160), 5, 255); cfg.rot180 = d["screen"]["rot180"] | false;
  cfg.sound = d["sound"]["on"] | true; cfg.vol = constrain((int)(d["sound"]["vol"] | 128), 0, 255);
}
static void saveCfg() {                         // only touch our two keys; everything else is kept as is
  String s = prefs.getString("cfg", "");
  JsonDocument d; if (s.length()) deserializeJson(d, s);
  if (!d.is<JsonObject>()) d.to<JsonObject>();
  d["autoUpdate"] = cfg.autoUpdate; d["beta"] = cfg.beta;
  String o; serializeJson(d, o); prefs.putString("cfg", o);
}
static void tone(int f, int ms) { if (cfg.sound) M5Dial.Speaker.tone(f, ms); }

// ------------------------------------------------------------------ versions and updates
static long long verKey(String v) {               // "v2.0.0" > "v2.0.0-beta.4" > "v1.9.9"
  v.trim(); if (v.startsWith("v") || v.startsWith("V")) v.remove(0, 1);
  int dash = v.indexOf('-'); String core = dash >= 0 ? v.substring(0, dash) : v;
  int a = core.toInt(); int p = core.indexOf('.'); int b = p >= 0 ? core.substring(p + 1).toInt() : 0;
  int q = p >= 0 ? core.indexOf('.', p + 1) : -1; int c = q >= 0 ? core.substring(q + 1).toInt() : 0;
  int pre = 999;
  if (dash >= 0) { String t = v.substring(dash + 1); int k = t.length(); while (k > 0 && isDigit(t[k - 1])) k--; pre = t.substring(k).toInt(); if (pre > 998) pre = 998; }
  return ((a * 1000LL + b) * 1000LL + c) * 1000LL + pre;
}
// Ask the GitHub API and parse the reply as it streams in, keeping only the fields in `filter`:
// the release list is ~40 KB, too big to hold in memory next to the screen buffer.
static bool ghJson(const String& path, JsonDocument& filter, JsonDocument& d, String& err) {
  NetworkClientSecure cl; cl.setCACertBundle(CA_BUNDLE, CA_BUNDLE_LEN); cl.setTimeout(15);
  HTTPClient h; h.setTimeout(15000); h.setUserAgent("SpoolDial/" FW_VERSION);
  h.useHTTP10(true);                               // plain body, no chunk markers in the stream
  if (!h.begin(cl, String("https://api.github.com/repos/" UPDATE_REPO) + path)) { err = "Update check failed"; return false; }
  int code = h.GET();
  if (code != 200) { err = code == 404 ? "Nothing published yet" : "Update check error " + String(code); h.end(); return false; }
  DeserializationError e = deserializeJson(d, h.getStream(), DeserializationOption::Filter(filter));
  h.end();
  if (e) { err = String("Update info unreadable (") + e.c_str() + ")"; return false; }
  return true;
}
// beta: newest pre-release; release: GitHub's latest (never a pre-release)
static bool checkChannel(bool beta, String& tag, String& url, String& err) {
  tag = ""; url = "";
  if (!beta) {
    JsonDocument f; f["tag_name"] = true; f["assets"][0]["name"] = true; f["assets"][0]["browser_download_url"] = true;
    JsonDocument d; if (!ghJson("/releases/latest", f, d, err)) return false;
    tag = String((const char*)(d["tag_name"] | ""));
    for (JsonObject a : d["assets"].as<JsonArray>())
      if (String((const char*)(a["name"] | "")) == "SpoolDial.bin") url = String((const char*)(a["browser_download_url"] | ""));
  } else {
    JsonDocument f; f[0]["tag_name"] = true; f[0]["draft"] = true; f[0]["prerelease"] = true;
    f[0]["assets"][0]["name"] = true; f[0]["assets"][0]["browser_download_url"] = true;
    JsonDocument d; if (!ghJson("/releases?per_page=8", f, d, err)) return false;
    long long best = -1;
    for (JsonObject rel : d.as<JsonArray>()) {
      if ((rel["draft"] | false) || !(rel["prerelease"] | false)) continue;
      String t = String((const char*)(rel["tag_name"] | "")), u;
      for (JsonObject a : rel["assets"].as<JsonArray>())
        if (String((const char*)(a["name"] | "")) == "SpoolDial.bin") u = String((const char*)(a["browser_download_url"] | ""));
      if (t.length() && u.length() && verKey(t) > best) { best = verKey(t); tag = t; url = u; }
    }
    if (best < 0) { err = "No beta published yet"; return false; }
  }
  if (!tag.length() || !url.length()) { err = "Release has no SpoolDial.bin"; return false; }
  return true;
}

static void directMsg(const String& l1, const String& l2, uint16_t c1 = TFT_WHITE) {
  auto& D = M5Dial.Display;
  D.fillScreen(TFT_BLACK); D.setTextDatum(middle_center);
  D.setFont(&fonts::FreeSansBold9pt7b); D.setTextColor(c1, TFT_BLACK); D.drawString(l1, 120, 90);
  D.setFont(&fonts::Font2); D.setTextColor(0x9CF3, TFT_BLACK); D.drawString(l2, 120, 116);
}
static void progress(int pct) {
  auto& D = M5Dial.Display;
  D.drawRoundRect(40, 136, 160, 14, 7, 0x4208); D.fillRoundRect(42, 138, max(8, 156 * pct / 100), 10, 5, TFT_GREENYELLOW);
  D.setFont(&fonts::Font2); D.setTextColor(0x9CF3, TFT_BLACK); D.setTextDatum(middle_center);
  D.fillRect(90, 158, 60, 16, TFT_BLACK); D.drawString(String(pct) + " %", 120, 166);
}
// GitHub answers the asset URL with a redirect to another host: follow it by hand, then stream the
// file into the spare app slot.
static bool downloadOnce(const String& url0, String& err) {
  String url = url0;
  for (int hop = 0; hop < 4; hop++) {
    NetworkClientSecure cl; cl.setCACertBundle(CA_BUNDLE, CA_BUNDLE_LEN); cl.setTimeout(20);
    HTTPClient h; h.useHTTP10(true); h.setTimeout(20000); h.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    h.setUserAgent("SpoolDial/" FW_VERSION);
    const char* keys[] = { "Location" }; h.collectHeaders(keys, 1);
    if (!h.begin(cl, url)) { err = "bad URL"; return false; }
    int code = h.GET();
    if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
      url = h.header("Location"); h.end(); if (!url.length()) { err = "redirect without a location"; return false; } continue;
    }
    if (code != 200) { err = "HTTP " + String(code); h.end(); return false; }
    int len = h.getSize();
    if (len <= 0) { err = "unknown file size"; h.end(); return false; }
    if (!Update.begin(len)) { err = String("no room: ") + Update.errorString(); h.end(); return false; }
    NetworkClient* st = h.getStreamPtr();
    static uint8_t buf[8192];
    int got = 0, lastPct = -1; uint32_t lastData = millis();
    while (got < len) {
      int av = st->available();
      if (av > 0) {
        int n = st->readBytes(buf, min(av, (int)sizeof buf));
        if (n > 0) {
          if (Update.write(buf, n) != (size_t)n) { err = String("write: ") + Update.errorString(); Update.abort(); h.end(); return false; }
          got += n; lastData = millis();
          int pct = (int)(100LL * got / len); if (pct >= lastPct + 2 || pct == 100) { lastPct = pct; progress(pct); }
        }
      } else {
        if (!st->connected() || millis() - lastData > 20000) { err = "download stopped"; Update.abort(); h.end(); return false; }
        delay(1);
      }
    }
    h.end();
    if (!Update.end(true)) { err = String("verify: ") + Update.errorString(); return false; }
    return true;
  }
  err = "too many redirects"; return false;
}
// Check one channel and install what it offers. force: install even if it is not newer than 2.0.0
// (going to a beta always is). Returns false with err set if nothing was installed.
static bool updateFrom(bool beta, bool force, bool show, String& err) {
  if (WiFi.status() != WL_CONNECTED) { err = "Wi-Fi not connected"; return false; }
  if (show) directMsg(beta ? "Finding the newest beta..." : "Checking for updates...", "one moment");
  String tag, url;
  if (!checkChannel(beta, tag, url, err)) return false;
  if (!force && verKey(tag) <= verKey(FW_VERSION)) { err = "Up to date (v" FW_VERSION ")"; return false; }
  cv.deleteSprite();                              // memory for the TLS download
  directMsg("Installing " + tag, "keep the Dial powered"); progress(0); tone(2400, 60);
  for (int attempt = 1; attempt <= 3; attempt++) {
    if (downloadOnce(url, err)) { directMsg("Installed " + tag, "restarting...", TFT_GREENYELLOW); progress(100); tone(3200, 120); delay(1200); ESP.restart(); }
    err = "try " + String(attempt) + ": " + err; delay(1500);
  }
  directMsg("Update failed", err.substring(0, 34), TFT_ORANGE); tone(500, 300); delay(6000);
  if (!cv.createSprite(240, 240)) ESP.restart();
  return false;
}

// ------------------------------------------------------------------ input
static long encLast = 0, encAcc = 0; static uint32_t encMoved = 0;
static int encRaw() { long e = M5Dial.Encoder.read(); long d = e - encLast; encLast = e; return (int)d; }
static int detents(int raw) {                     // 4 counts a detent (2 on some units)
  uint32_t now = millis();
  if (raw) { encAcc += raw; encMoved = now; }
  int st = 0;
  if (abs(encAcc) >= 4) { st = encAcc / 4; encAcc -= st * 4; }
  else if (encAcc && now - encMoved > 80) { if (abs(encAcc) >= 2) st = encAcc > 0 ? 1 : -1; encAcc = 0; }
  return st;
}

// ------------------------------------------------------------------ drawing helpers
static const uint16_t G_BG = 0x8C71, G_LIGHT = 0xC618, G_LINE = 0x6B6D, G_DARK = 0x2945;
static void outlinedText(const String& s, int x, int y, uint16_t fg, uint16_t bg, int o = 2) {
  cv.setTextColor(bg);
  for (int dx = -o; dx <= o; dx++) for (int dy = -o; dy <= o; dy++) if (dx || dy) cv.drawString(s, x + dx, y + dy);
  cv.setTextColor(fg); cv.drawString(s, x, y);
}
// SpoolDial's own mascot: a filament spool, front view (rim, filament, hub with three windows)
static void drawSpool(int x, int y, int r, float ang, uint16_t fil) {
  cv.fillCircle(x, y, r, G_DARK); cv.fillCircle(x, y, r * 82 / 100, fil);
  cv.fillCircle(x, y, r * 45 / 100, G_DARK);
  for (int k = 0; k < 3; k++) {
    float a = ang + k * 2.0944f;
    cv.fillCircle(x + cosf(a) * r * 0.27f, y + sinf(a) * r * 0.27f, max(1, r * 11 / 100), G_LIGHT);
  }
  cv.fillCircle(x, y, max(1, r / 10), G_LIGHT);
}
static void drawNoise(int n) {
  for (int i = 0; i < n; i++) { uint8_t g = random(256); cv.fillRect(random(240), random(240), 2, 1, cv.color565(g, g, g)); }
}

// channel 3: the test card
static void drawTestCard(uint32_t ms) {
  cv.fillSprite(G_BG);
  for (int i = 0; i <= 240; i += 30) { cv.drawFastVLine(i, 0, 240, G_LINE); cv.drawFastHLine(0, i, 240, G_LINE); }
  cv.fillCircle(120, 120, 102, G_LIGHT);
  for (int r = 100; r <= 103; r++) cv.drawCircle(120, 120, r, TFT_BLACK);
  for (int k = 0; k < 8; k++) {                   // spokes between the rings
    float a = k * 0.7854f + 0.3927f;
    cv.drawLine(120 + cosf(a) * 60, 120 + sinf(a) * 60, 120 + cosf(a) * 99, 120 + sinf(a) * 99, TFT_BLACK);
  }
  for (int k = 0; k < 72; k++) {                  // tick ring
    float a = k * 0.08727f; int l = k % 6 ? 4 : 9;
    cv.drawLine(120 + cosf(a) * (99 - l), 120 + sinf(a) * (99 - l), 120 + cosf(a) * 99, 120 + sinf(a) * 99, G_DARK);
  }
  static const uint16_t sh[8] = { 0x2104, 0x4208, 0x630C, 0x8410, 0xA514, 0xC618, 0xE71C, 0xFFFF };
  float rot = (ms % 8000) * 360.0f / 8000.0f;    // the centre wheel turns slowly
  for (int k = 0; k < 8; k++) cv.fillArc(120, 120, 56, 14, rot + k * 45, rot + k * 45 + 45, sh[k]);
  cv.drawCircle(120, 120, 57, TFT_BLACK); cv.drawCircle(120, 120, 58, TFT_BLACK);
  cv.fillCircle(120, 120, 13, TFT_BLACK); cv.fillCircle(120, 120, 9, G_LIGHT); cv.fillCircle(120, 120, 3, TFT_BLACK);
  for (int y = 24; y < 216; y += 8) cv.drawFastVLine(36, y, 4, G_DARK), cv.drawFastVLine(204, y, 4, G_DARK);
  for (int i = 0; i < 6; i++) { int w = 110 - i * 18; cv.fillRect(120 - w / 2, 170 + i * 5, w, 3, TFT_BLACK); }
  drawSpool(120, 40, 17, ms * 0.002f, 0xFD20);
  cv.setTextDatum(middle_center); cv.setFont(&fonts::FreeSansBold12pt7b);
  outlinedText("PLEASE", 120, 101, TFT_WHITE, TFT_BLACK); outlinedText("STAND BY", 120, 139, TFT_WHITE, TFT_BLACK);
  cv.setFont(&fonts::Font0); cv.setTextColor(G_DARK); cv.drawString("SPOOLDIAL 2.0", 120, 214);
  // old-TV feel: a bright scan band drifting down and a little snow
  int sy = (int)((ms / 7) % 300) - 30;
  for (int k = 0; k < 3; k++) cv.drawFastHLine(0, sy + k, 240, 0xE71C);
  drawNoise(120);
}
static void drawBars(uint32_t ms) {               // channel 4: colour bars
  static const uint16_t top[7] = { 0xBDF7, 0xBDE0, 0x05F7, 0x05E0, 0xB817, 0xB800, 0x0017 };
  static const uint16_t mid[7] = { 0x0017, 0x0000, 0xB817, 0x0000, 0x05F7, 0x0000, 0xBDF7 };
  for (int i = 0; i < 7; i++) { int x = i * 240 / 7, w = (i + 1) * 240 / 7 - x; cv.fillRect(x, 0, w, 150, top[i]); cv.fillRect(x, 150, w, 20, mid[i]); }
  cv.fillRect(0, 170, 240, 70, TFT_BLACK);
  for (int i = 0; i < 4; i++) cv.fillRect(40 + i * 42, 175, 30, 20, i == 1 ? TFT_WHITE : i == 2 ? 0x2104 : 0x0010);
  cv.setTextDatum(middle_center); cv.setFont(&fonts::Font2); cv.setTextColor(TFT_WHITE);
  cv.drawString("SPOOLDIAL TEST SIGNAL", 120, 208); cv.setTextColor(0x8410); cv.drawString("press for tone", 120, 224);
}
static const char* FORECAST[][3] = {
  { "Today: 100% chance", "of stringing.", "Carry a heat gun." },
  { "Humidity: high.", "Your nylon already", "knows." },
  { "Light warping early,", "clearing to a perfect", "first layer by noon." },
  { "Spaghetti advisory", "in effect until", "further notice." },
  { "Mild elephant's foot", "near the bed. Stay", "safe out there." },
};
static int fcIdx = 0;
static void drawForecast(uint32_t ms) {           // channel 9
  cv.fillSprite(0x0010); cv.setTextDatum(middle_center);
  cv.setFont(&fonts::FreeSansBold9pt7b); cv.setTextColor(TFT_YELLOW); cv.drawString("FILAMENT FORECAST", 120, 62);
  drawSpool(120, 96, 14, ms * 0.004f, 0x07FF);
  cv.setFont(&fonts::Font2); cv.setTextColor(TFT_WHITE);
  for (int i = 0; i < 3; i++) cv.drawString(FORECAST[fcIdx][i], 120, 130 + i * 18);
  cv.setTextColor(0x8410); cv.drawString("press for the next one", 120, 196);
}
static void drawInfomercial(uint32_t ms) {        // channel 11
  cv.fillSprite(0x780F); cv.setTextDatum(middle_center);
  cv.setFont(&fonts::FreeSansBold9pt7b); cv.setTextColor(TFT_WHITE);
  cv.drawString("Tired of mystery", 120, 70); cv.drawString("spools?", 120, 92);
  drawSpool(120, 128, 18, ms * 0.006f, 0xFFE0);
  if ((ms / 500) % 2) { cv.setFont(&fonts::FreeSansBold12pt7b); cv.setTextColor(TFT_YELLOW); cv.drawString("COMING SOON", 120, 170); }
  cv.setFont(&fonts::Font2); cv.setTextColor(0xE71C); cv.drawString("SpoolDial 2.0 - operators standing by", 120, 198);
}
static void drawAnswer(uint32_t ms) {             // channel 42
  cv.fillSprite(TFT_BLACK); cv.setTextDatum(middle_center);
  cv.setFont(&fonts::Font7); cv.setTextColor(0x07E0); cv.drawString("42", 120, 100);
  cv.setFont(&fonts::Font2); cv.setTextColor(TFT_WHITE);
  cv.drawString("The answer. The question:", 120, 150); cv.drawString("how much filament is left?", 120, 168);
}
static void drawEnd(uint32_t ms) {                // channel 99
  cv.fillSprite(TFT_BLACK); cv.setTextDatum(middle_center);
  cv.setFont(&fonts::FreeSansBold9pt7b); cv.setTextColor(TFT_ORANGE); cv.drawString("End of the dial!", 120, 96);
  cv.setFont(&fonts::Font2); cv.setTextColor(TFT_WHITE); cv.drawString("You turned it all the way.", 120, 124);
  cv.drawString("Now go print something.", 120, 142);
}
static void drawNoSignal(uint32_t ms) {
  cv.fillSprite(TFT_BLACK); drawNoise(2600);
  cv.setTextDatum(middle_center); cv.setFont(&fonts::FreeSansBold9pt7b); outlinedText("NO SIGNAL", 120, 120, TFT_WHITE, TFT_BLACK, 1);
}

// channel 7: Circle Pong - keep the ball inside the ring with the paddle on the dial
static bool pPlaying = false, pOver = false; static float pBx, pBy, pVx, pVy, pPad = 90; static int pScore = 0, pBest = 0;
static const float P_R = 106, P_HALF = 24;
static void pongStart() {
  pBx = 120; pBy = 120; float a = random(360) * 0.01745f; pVx = cosf(a) * 95; pVy = sinf(a) * 95;
  pScore = 0; pPlaying = true; pOver = false; tone(1800, 40);
}
static void pongStep(float dt, int raw) {
  pPad += raw * 4.5f; while (pPad < 0) pPad += 360; while (pPad >= 360) pPad -= 360;
  if (!pPlaying) return;
  pBx += pVx * dt; pBy += pVy * dt;
  float dx = pBx - 120, dy = pBy - 120, d = sqrtf(dx * dx + dy * dy);
  if (d >= P_R - 5) {
    float a = atan2f(dy, dx) * 57.2958f; if (a < 0) a += 360;
    float diff = a - pPad; while (diff > 180) diff -= 360; while (diff < -180) diff += 360;
    if (fabsf(diff) <= P_HALF + 4) {
      float nx = dx / d, ny = dy / d, dot = pVx * nx + pVy * ny;
      if (dot > 0) {
        pVx -= 2 * dot * nx; pVy -= 2 * dot * ny;
        float sp = sqrtf(pVx * pVx + pVy * pVy) * 1.05f, tw = diff * 0.02f;   // edge hits send it off at an angle
        float va = atan2f(pVy, pVx) + tw; pVx = cosf(va) * sp; pVy = sinf(va) * sp;
        pScore++; tone(1400 + min(pScore, 30) * 40, 30);
      }
      pBx = 120 + nx * (P_R - 6); pBy = 120 + ny * (P_R - 6);
    } else if (d > P_R + 8) {
      pPlaying = false; pOver = true; tone(300, 300);
      if (pScore > pBest) { pBest = pScore; prefs.putInt("pongbest", pBest); }
    }
  }
}
static void drawPong(uint32_t ms) {
  cv.fillSprite(TFT_BLACK);
  cv.drawCircle(120, 120, (int)P_R + 10, 0x2104);
  cv.setTextDatum(middle_center);
  if (pPlaying || pOver) { cv.setFont(&fonts::Font7); cv.setTextColor(0x18C3); cv.drawString(String(pScore), 120, 120); }
  cv.fillArc(120, 120, (int)P_R + 9, (int)P_R + 3, pPad - P_HALF, pPad + P_HALF, 0x07E0);
  if (pPlaying) cv.fillCircle((int)pBx, (int)pBy, 5, TFT_WHITE);
  cv.setFont(&fonts::FreeSansBold9pt7b);
  if (!pPlaying && !pOver) {
    cv.setTextColor(0x07E0); cv.drawString("CIRCLE PONG", 120, 92);
    cv.setFont(&fonts::Font2); cv.setTextColor(TFT_WHITE); cv.drawString("press to play", 120, 122);
    cv.setTextColor(0x8410); cv.drawString("turn the dial to move", 120, 142); cv.drawString("best " + String(pBest), 120, 162);
  } else if (pOver) {
    cv.setTextColor(TFT_ORANGE); cv.drawString("GAME OVER", 120, 78);
    cv.setFont(&fonts::Font2); cv.setTextColor(TFT_WHITE); cv.drawString("best " + String(pBest), 120, 160);
    cv.setTextColor(0x8410); cv.drawString("press to play again", 120, 178);
  }
}

// ------------------------------------------------------------------ screens and state
enum Mode { M_TV, M_SET, M_CONFIRM };
static Mode mode = M_TV;
static int chan = 3, setCur = 0;
static uint32_t staticUntil = 0, osdUntil = 0, popupUntil = 0, rollStart = 0, rollUntil = 0, msgUntil = 0, nextCheck = 0;
static String msg;
static int tapCount = 0; static uint32_t tapFirst = 0;
static bool confirmBetaOn = true;

static void drawPopup() {
  cv.fillRoundRect(18, 58, 204, 128, 14, 0x10A2); cv.drawRoundRect(18, 58, 204, 128, 14, TFT_ORANGE);
  cv.setTextDatum(middle_center); cv.setFont(&fonts::FreeSansBold9pt7b); cv.setTextColor(TFT_ORANGE);
  cv.drawString("SpoolDial is in beta", 120, 78);
  cv.setFont(&fonts::Font2); cv.setTextColor(TFT_WHITE);
  cv.drawString("The first release (2.0) is", 120, 102); cv.drawString("still on its way. To use", 120, 119);
  cv.drawString("SpoolDial now, hold the dial", 120, 136); cv.drawString("and turn on Beta updates.", 120, 153);
  cv.setTextColor(0x8410); cv.drawString("press to close", 120, 172);
}
static void drawRoll(uint32_t ms) {               // easter egg: a spool rolls across the bottom
  float t = (ms - rollStart) / 2500.0f; int x = -25 + (int)(t * 290);
  int y = 196 - (int)(fabsf(sinf(t * 18)) * 10);
  drawSpool(x, y, 20, x / 20.0f, 0xF81F);
}
static String wifiLine() {
  if (WiFi.status() == WL_CONNECTED) return "Wi-Fi " + WiFi.localIP().toString();
  return prefs.getString("ssid", DEFAULT_WIFI_SSID).length() ? "Wi-Fi connecting..." : "no Wi-Fi saved";
}
static void drawSettings() {
  cv.fillSprite(TFT_BLACK); cv.setTextDatum(middle_center);
  cv.setFont(&fonts::FreeSansBold9pt7b); cv.setTextColor(TFT_WHITE); cv.drawString("Settings", 120, 44);
  const char* names[3] = { "Auto update", "Beta updates", "Back" };
  String vals[3] = { cfg.autoUpdate ? "Daily" : "Off", cfg.beta ? "On" : "Off", "" };
  for (int i = 0; i < 3; i++) {
    int y = 84 + i * 34; bool sel = i == setCur;
    if (sel) cv.fillRoundRect(26, y - 14, 188, 28, 10, 0x2945);
    cv.setFont(&fonts::FreeSans9pt7b); cv.setTextColor(sel ? TFT_WHITE : 0xAD55);
    if (vals[i].length()) {
      cv.setTextDatum(middle_left); cv.drawString(names[i], 38, y);
      cv.setTextDatum(middle_right); cv.setTextColor(vals[i] == "On" || vals[i] == "Daily" ? 0x07E0 : 0x8410); cv.drawString(vals[i], 202, y);
    } else { cv.setTextDatum(middle_center); cv.drawString(names[i], 120, y); }
  }
  cv.setTextDatum(middle_center); cv.setFont(&fonts::Font2); cv.setTextColor(0x8410);
  cv.drawString("v" FW_VERSION "  " + wifiLine(), 120, 192);
  cv.drawString("hold to go back", 120, 210);
}
static void drawConfirm() {
  cv.fillSprite(TFT_BLACK); cv.setTextDatum(middle_center);
  cv.setFont(&fonts::FreeSansBold9pt7b); cv.setTextColor(TFT_ORANGE);
  cv.drawString(confirmBetaOn ? "Use beta updates?" : "Leave beta?", 120, 52);
  cv.setFont(&fonts::Font2); cv.setTextColor(TFT_WHITE);
  if (confirmBetaOn) {
    cv.drawString("Betas are test versions and", 120, 80); cv.drawString("may have bugs. SpoolDial will", 120, 98);
    cv.drawString("install the newest beta now.", 120, 116); cv.drawString("You can turn beta off anytime.", 120, 134);
  } else {
    cv.drawString("Beta updates turn off and", 120, 89); cv.drawString("this Dial stays on 2.0.", 120, 107);
  }
  cv.setTextColor(0x8410); cv.drawString("press or tap to confirm", 120, 168); cv.drawString("hold the dial to cancel", 120, 188);
}

static void setChannel(int c) {
  if (c < 2) c = 99; if (c > 99) c = 2;
  chan = c; staticUntil = millis() + 280; osdUntil = millis() + 1800; tone(160, 25);
  if (chan == 9) fcIdx = random(sizeof FORECAST / sizeof FORECAST[0]);
  if (chan != 7) { pPlaying = false; pOver = false; }
}
static void showMsg(const String& m) { msg = m; msgUntil = millis() + 5000; }

static void handleTv(int raw, bool click, bool tap) {
  bool inGame = chan == 7 && pPlaying;
  if (popupUntil > millis()) {                       // the note: any press closes it
    if (click || tap) { popupUntil = 0; tone(2400, 20); }
    detents(raw); return;
  }
  if (!inGame) { int st = detents(raw); if (st) setChannel(chan + st); }
  if (!(click || tap)) return;
  switch (chan) {
    case 3:
      if (tap) {                                     // easter egg: five quick taps
        uint32_t now = millis(); if (now - tapFirst > 2000) { tapFirst = now; tapCount = 0; }
        if (++tapCount >= 5) { tapCount = 0; rollStart = now; rollUntil = now + 2500; tone(900, 60); tone(1200, 60); return; }
      }
      popupUntil = millis() + 15000; tone(2400, 20); break;
    case 4: tone(1000, 400); break;
    case 7: if (!pPlaying) pongStart(); break;
    case 9: fcIdx = (fcIdx + 1) % (sizeof FORECAST / sizeof FORECAST[0]); tone(2000, 20); break;
    default: popupUntil = millis() + 15000; tone(2400, 20); break;
  }
}
static void handleSettings(int raw, bool click, bool tap) {
  int st = detents(raw); if (st) { setCur = constrain(setCur + st, 0, 2); tone(3000, 8); }
  if (!(click || tap)) return;
  tone(3200, 30);
  if (setCur == 0) { cfg.autoUpdate = !cfg.autoUpdate; saveCfg(); }
  else if (setCur == 1) { confirmBetaOn = !cfg.beta; mode = M_CONFIRM; }
  else mode = M_TV;
}
static void handleConfirm(bool click, bool tap) {
  if (!(click || tap)) return;
  tone(3200, 30);
  if (!confirmBetaOn) { cfg.beta = false; saveCfg(); mode = M_SET; showMsg("Beta updates off"); return; }
  cfg.beta = true; saveCfg();
  String err;
  if (!updateFrom(true, true, true, err)) { mode = M_SET; showMsg(err + " - retries daily"); msgUntil = millis() + 12000; }
}

// ------------------------------------------------------------------ main
void setup() {
  auto c = M5.config();
  M5Dial.begin(c, true, false);
  M5Dial.BtnA.setHoldThresh(1000);
  prefs.begin("spooldial", false);
  loadCfg(); pBest = prefs.getInt("pongbest", 0);
  M5Dial.Display.setRotation(cfg.rot180 ? 2 : 0); M5Dial.Display.setBrightness(cfg.bright);
  M5Dial.Speaker.setVolume(cfg.vol);
  cv.setColorDepth(16); cv.createSprite(240, 240);
  String ss = prefs.getString("ssid", DEFAULT_WIFI_SSID), pw = prefs.getString("pass", DEFAULT_WIFI_PASS);
  WiFi.mode(WIFI_STA); WiFi.setSleep(false);
  if (ss.length()) WiFi.begin(ss.c_str(), pw.c_str());
  if (prefs.getString("lastfw", "") != FW_VERSION) prefs.putString("lastfw", FW_VERSION);
  encLast = M5Dial.Encoder.read();
  randomSeed(esp_random());
  popupUntil = millis() + 12000;                    // say what this is straight away
  nextCheck = millis() + 30000;                     // first update check once Wi-Fi has had time
  tone(2500, 40);
}

void loop() {
  M5Dial.update();
  uint32_t now = millis();
  static uint32_t last = now; float dt = min(0.05f, (now - last) / 1000.0f); last = now;
  auto t = M5Dial.Touch.getDetail();
  bool click = M5Dial.BtnA.wasClicked(), tap = t.wasClicked(), hold = M5Dial.BtnA.wasHold();
  int raw = encRaw();

  if (hold) {                                       // hold: settings (or back out of them)
    tone(1800, 30);
    if (mode == M_TV) { mode = M_SET; setCur = 0; popupUntil = 0; } else if (mode == M_CONFIRM) mode = M_SET; else mode = M_TV;
    encAcc = 0; raw = 0; click = tap = false;
  }
  if (mode == M_TV) handleTv(raw, click, tap);
  else if (mode == M_SET) handleSettings(raw, click, tap);
  else { detents(raw); handleConfirm(click, tap); }
  if (chan == 7 && mode == M_TV && popupUntil <= now) pongStep(dt, pPlaying ? raw : 0);

  // daily update check: release channel installs only newer; beta channel always moves to the beta
  if (cfg.autoUpdate && (int32_t)(now - nextCheck) > 0 && mode == M_TV && !(chan == 7 && pPlaying)) {
    nextCheck = now + 24UL * 3600UL * 1000UL;
    String err;
    if (WiFi.status() != WL_CONNECTED) nextCheck = now + 60000;
    else updateFrom(cfg.beta, cfg.beta, false, err);
  }

  if (mode == M_SET) drawSettings();
  else if (mode == M_CONFIRM) drawConfirm();
  else if (now < staticUntil) drawNoSignal(now);
  else {
    switch (chan) {
      case 3: drawTestCard(now); break;
      case 4: drawBars(now); break;
      case 7: drawPong(now); break;
      case 9: drawForecast(now); break;
      case 11: drawInfomercial(now); break;
      case 42: drawAnswer(now); break;
      case 99: drawEnd(now); break;
      default: drawNoSignal(now); break;
    }
    if (now < rollUntil) drawRoll(now);
    if (now < osdUntil) {
      char b[8]; snprintf(b, sizeof b, "CH %02d", chan);
      cv.setTextDatum(middle_center); cv.setFont(&fonts::Font4); outlinedText(b, 120, 30, 0x07E0, TFT_BLACK, 1);
    }
    if (popupUntil > now) drawPopup();
  }
  if (msgUntil > now) {
    cv.setTextDatum(middle_center); cv.setFont(&fonts::Font2);
    cv.fillRoundRect(22, 196, 196, 36, 8, 0x2945); cv.setTextColor(TFT_WHITE);
    cv.drawString(msg.substring(0, 30), 120, 206); if (msg.length() > 30) cv.drawString(msg.substring(30, 60), 120, 222);
  }
  // vertical-hold roll now and then (test card only)
  static uint32_t rollAt = now + 20000;
  int off = 0;
  if (mode == M_TV && chan == 3 && popupUntil <= now) {
    if ((int32_t)(now - rollAt) > 0) { uint32_t e = now - rollAt; if (e < 900) off = (int)(e * 240 / 900); else rollAt = now + 15000 + random(20000); }
  }
  if (off) { cv.pushSprite(0, off); cv.pushSprite(0, off - 240); } else cv.pushSprite(0, 0);
  delay(16);
}
