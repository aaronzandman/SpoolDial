#include "spooldial.h"

// ---------------------------------------------------------------- UI
#define smOn (cfg.smOn)
#define smUrl (cfg.smUrl)
// Home: big rows (Type, Brand, Colour, and Spool when Spoolman is on), READ / WRITE, BATCH.
// Turn the dial or tap to highlight, press the dial or tap the highlighted item to open it.
// Lists: turn or tap to move, press or tap the middle to choose. Hold the dial = back.
// Hold the dial on the home screen = Settings.

UiMode ui = UI_HOME;
static int homeCur = 0;
static int pickCursor = 0;
static int colorPrev = -1;                 // colour bead last drawn (-1 = full redraw needed)
uint32_t lastInput = 0;
long encLast = 0;
bool screenAsleep = false; bool screenDim = false;

static const uint16_t C_ROW = 0x18E3, C_HI = 0x1A7F, C_DIM = 0x8410;

static void textFit(const String& s, int maxw, const lgfx::IFont* big, const lgfx::IFont* small) {
  canvas.setFont(big);
  if (canvas.textWidth(s) > maxw) canvas.setFont(small);
}

// ---- sounds (Settings > Sound)
void sndUi(int f, int ms) { if (cfg.sound && cfg.clkTouch) M5Dial.Speaker.tone(f, ms); }
static void sndTick() { if (cfg.sound && cfg.clkDial) M5Dial.Speaker.tone(6000, 6); }
void applySound() { M5Dial.Speaker.setVolume(cfg.vol); }
void applyScreen() {
  M5Dial.Display.setRotation(cfg.rot180 ? 2 : 0);
  M5Dial.Display.setBrightness(cfg.bright); screenDim = screenAsleep = false;
  colorPrev = -1; needDraw = true;
}

// ---- weight in the chosen unit, net of the empty spool. Works with or without Spoolman:
// empty-spool weight = the brand selected on the Dial (brand list / learned), else the linked Spoolman spool's.
float curTare() { float b = tareFor(selBrand); return b > 0 ? b : (selSpool >= 0 && smTare > 0 ? smTare : 0); }
String fmtWeight() {
  if (scaleBus == SB_NONE) return "";
  if (!scaleOk) return "scale ?";
  if (grams < 10) return "scale empty";
  float t = curTare();
  float net = t > 0 ? max(0.0f, grams - t) : grams;
  const char* tag = t > 0 ? "net" : "gross";     // gross: no empty-spool weight known for this brand
  char b[32];
  if (cfg.unit == 2 && t > 0) {
    float full = selSpool >= 0 && smInitial > 0 ? smInitial : cfg.fullNet;
    snprintf(b, sizeof b, "%d %% left", (int)roundf(100.0f * net / max(1.0f, full)));
  } else if (cfg.unit == 1) snprintf(b, sizeof b, "%.2f kg %s", net / 1000.0f, tag);
  else snprintf(b, sizeof b, "%d g %s", (int)roundf(net), tag);
  return b;
}

// ---- home layout (3 or 4 rows)
static int nRows() { return smOn ? 4 : 3; }
static void rowGeom(int i, int& x, int& y, int& w, int& h) {
  if (nRows() == 4) { x = 26; w = 188; h = 31; y = 56 + i * 34; }
  else { x = 28; w = 184; h = 38; y = 60 + i * 43; }
}
static int nBtn() { return smOn ? 3 : 2; }                      // NEW, WRITE, and LABEL when Spoolman is on
static int batchIdx() { return nRows() + nBtn(); }               // the BATCH button at the top
static void btnGeom(int k, int& x, int& y, int& w, int& h) {     // k 0 = NEW (spool), 1 = WRITE, 2 = LABEL
  y = nRows() == 4 ? 194 : 192; h = 28;
  if (nBtn() == 3) { w = 40; x = 56 + k * 44; }                  // three narrower buttons inside the round screen
  else { w = 62; x = k == 0 ? 56 : 122; }
}
// Wi-Fi symbol: green = connected, yellow = connecting / trying a network, red = problem
static uint32_t wifiDownSince = 0;
            // warm yellow (255,204,0): clearly not green
uint16_t wifiColor() {
  wl_status_t st = WiFi.status();
  if (st == WL_CONNECTED) { wifiDownSince = 0; return TFT_GREEN; }
  if (wifiTrying) return WIFI_YELLOW;
  if (!wifiSsid.length() || st == WL_CONNECT_FAILED || st == WL_NO_SSID_AVAIL) return TFT_RED;
  if (!wifiDownSince) wifiDownSince = millis();
  return millis() - wifiDownSince > 30000 ? TFT_RED : WIFI_YELLOW;
}
static void drawWifiIcon(int x, int y, uint16_t col) {   // (x, y) = bottom point of the fan
  canvas.fillCircle(x, y - 1, 2, col);
  for (int r = 4; r <= 10; r += 3) canvas.fillArc(x, y, r, r - 2, 225, 315, col);
}
// Spoolman symbol (a spool): green = connected and nothing waiting, flashing yellow = connecting,
// busy or weights waiting to upload, solid red = Spoolman reports an error or has been unreachable 2 min
uint16_t smColor() {
  if (!wifiUp()) return smHealth == 2 ? TFT_RED : WIFI_YELLOW;
  if (smHealth == 2 && !smBusy()) return TFT_RED;
  if (smHealth == 0 || smBusy() || !offQ.empty()) return WIFI_YELLOW;
  return TFT_GREEN;
}
static void drawSpoolIcon(int x, int y, uint16_t col) {  // spool seen from the side: rim, three windows, hub
  canvas.fillCircle(x, y, 9, col); canvas.fillCircle(x, y, 7, TFT_BLACK);
  for (int k = 0; k < 3; k++) canvas.fillArc(x, y, 6, 4, k * 120 - 35, k * 120 + 35, col);
  canvas.fillCircle(x, y, 2, col); canvas.drawPixel(x, y, TFT_BLACK);
}
static void drawNetBadge() {
  bool blinkOn = (millis() / 500) % 2 == 0;
  uint16_t wc = wifiColor();
  if (wc != WIFI_YELLOW || blinkOn) drawWifiIcon(66, 32, wc);          // left of the BATCH button
  if (smOn) { uint16_t sc = smColor(); if (sc != WIFI_YELLOW || blinkOn) drawSpoolIcon(174, 25, sc); }   // right of it
}
static String spoolLabel() { return smBusy() ? String("...") : selSpool >= 0 ? "#" + String(selSpool) + (smNeedsLabel ? " label" : "") : String("none"); }

void drawHome() {
  canvas.fillSprite(TFT_BLACK);
  canvas.setTextDatum(middle_center);
  ReaderState* p = presentReader();
  {                                                      // BATCH button (top)
    bool hi = homeCur == batchIdx();
    canvas.fillRoundRect(120 - 42, 12, 84, 22, 11, batch ? TFT_ORANGE : (hi ? C_HI : C_ROW));
    if (hi) canvas.drawRoundRect(120 - 43, 11, 86, 24, 12, TFT_WHITE);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(batch ? TFT_BLACK : (hi ? TFT_WHITE : C_DIM));
    canvas.drawString(batch ? "BATCH ON" : "BATCH OFF", 120, 23);
  }
  if (millis() < seenUntil) canvas.fillCircle(120, 4, 3, TFT_GREENYELLOW);
  drawNetBadge();
  if (millis() < statusUntil) {
    canvas.setTextColor(c565(statusColor)); canvas.setFont(&fonts::Font2);
    canvas.drawString(statusText, 120, 44);
  } else {
    String w = fmtWeight();
    if (w.length()) {                              // scale fitted: the weight is the headline, always
      canvas.setFont(&fonts::FreeSansBold9pt7b);
      bool gross = w.endsWith("gross");
      canvas.setTextColor(w.startsWith("scale") ? C_DIM : gross ? 0xFE60 : TFT_WHITE);
      canvas.drawString(w, 120, 45);
      if (p) {                                     // tag on the reader: green dot left of the weight
        int tw = canvas.textWidth(w);
        canvas.fillCircle(120 - tw / 2 - 9, 45, 4, TFT_GREENYELLOW);
      }
    } else {
      canvas.setFont(&fonts::Font2); canvas.setTextColor(p ? TFT_GREENYELLOW : C_DIM);
      canvas.drawString(p ? "TAG READY" : "PLACE TAG", 120, 44);
    }
  }
  const char* lab[4] = { "TYPE", "BRAND", "COLOR", "SPOOL" };
  for (int i = 0; i < nRows(); i++) {
    int x, y, w, h; rowGeom(i, x, y, w, h);
    bool hi = (i == homeCur);
    canvas.fillRoundRect(x, y, w, h, 12, hi ? C_HI : C_ROW);
    if (hi) canvas.drawRoundRect(x - 1, y - 1, w + 2, h + 2, 13, TFT_WHITE);
    canvas.setTextDatum(middle_left); canvas.setFont(&fonts::Font0);
    canvas.setTextColor(hi ? TFT_WHITE : C_DIM);
    canvas.drawString(lab[i], x + 10, y + h / 2);
    canvas.setTextDatum(middle_right); canvas.setTextColor(TFT_WHITE);
    if (i == 2) {
      int cx = x + w - 20, cy = y + h / 2, r = h / 2 - 6;
      canvas.fillCircle(cx, cy, r, c565(selRgb));
      canvas.drawCircle(cx, cy, r, lum(selRgb) < 0.15f ? 0x7BEF : TFT_BLACK);
      String nm = colorName(selRgb);
      textFit(nm, w - 80, &fonts::FreeSansBold9pt7b, &fonts::Font2);
      canvas.drawString(nm, cx - r - 6, cy + 1);
    } else {
      String v = i == 0 ? selMatName : i == 1 ? selBrandName : spoolLabel();
      textFit(v, w - 56, h > 34 ? &fonts::FreeSansBold12pt7b : &fonts::FreeSansBold9pt7b, &fonts::FreeSansBold9pt7b);
      canvas.drawString(v, x + w - 12, y + h / 2 + 1);
    }
  }
  static const char* BTN[3] = { "NEW", "WRITE", "LABEL" };
  for (int k = 0; k < nBtn(); k++) {
    int x, y, w, h; btnGeom(k, x, y, w, h);
    bool hi = (homeCur == nRows() + k);
    canvas.fillRoundRect(x, y, w, h, h / 2, hi ? (k ? 0x2589 : C_HI) : C_ROW);
    if (hi) canvas.drawRoundRect(x - 1, y - 1, w + 2, h + 2, h / 2 + 1, TFT_WHITE);
    canvas.setTextDatum(middle_center); if (nBtn() == 3) canvas.setFont(&fonts::Font2); else canvas.setFont(&fonts::FreeSansBold9pt7b);
    canvas.setTextColor(hi ? TFT_WHITE : C_DIM);
    canvas.drawString(BTN[k], x + w / 2, y + h / 2 + 1);
  }
  if (millis() < flashUntil) for (int k = 0; k < 3; k++) canvas.drawCircle(120, 120, 118 - k, c565(flashColor));
  canvas.pushSprite(0, 0);
}
static int homeHit(int tx, int ty) {
  for (int i = 0; i < nRows(); i++) {
    int x, y, w, h; rowGeom(i, x, y, w, h);
    if (tx >= x - 6 && tx <= x + w + 6 && ty >= y - 2 && ty <= y + h + 2) return i;
  }
  for (int k = 0; k < nBtn(); k++) {
    int x, y, w, h; btnGeom(k, x, y, w, h);
    if (tx >= x - 2 && tx <= x + w + 4 && ty >= y - 3 && ty <= y + h + 10) return nRows() + k;
  }
  return -1;
}

// ---- settings model: groups of items

static const char* GROUP_NAMES[G_COUNT] = { "Wi-Fi", "Spoolman", "Screen", "Sound", "Tags", "Scale", "Updates", "Device" };
static const Item G_ITEMS[G_COUNT][9] = {
  { {"Network", K_ACTION}, {"Password", K_ACTION}, {"Status", K_INFO}, {"Web page", K_INFO}, {"Phone setup", K_ACTION} },
  { {"Spoolman", K_TOGGLE}, {"Address", K_ACTION}, {"Test connection", K_ACTION}, {"Send weight on write", K_TOGGLE},
    {"Use Spoolman lists", K_TOGGLE}, {"Use Spoolman weights", K_TOGGLE}, {"Queued weights", K_INFO}, {"Flag new for label", K_TOGGLE} },
  { {"Brightness", K_NUM}, {"Dim after", K_NUM}, {"Dimmed level", K_NUM}, {"Screen off after", K_NUM}, {"Rotate 180", K_TOGGLE} },
  { {"Sound", K_TOGGLE}, {"Volume", K_NUM}, {"Dial clicks", K_TOGGLE}, {"Touch sounds", K_TOGGLE}, {"Tag sounds", K_TOGGLE} },
  { {"Auto-read tags", K_TOGGLE}, {"Reading replaces selection", K_TOGGLE}, {"Write weight", K_TOGGLE},
    {"Write spool #", K_TOGGLE}, {"Write temperatures", K_TOGGLE}, {"Protect written tags", K_TOGGLE}, {"Batch mode", K_TOGGLE}, {"Auto-weigh", K_TOGGLE},
    {"Copy a tag", K_ACTION} },
  { {"Units", K_CHOICE}, {"Zero scale", K_ACTION}, {"Full spool (g)", K_NUM}, {"Calibrate", K_INFO}, {"Auto-zero", K_TOGGLE} },
  { {"Auto update", K_TOGGLE}, {"Beta updates", K_TOGGLE}, {"Check now", K_ACTION}, {"Version", K_INFO} },
  { {"Name", K_ACTION}, {"Lists, backup, security", K_INFO}, {"Restart", K_ACTION}, {"Factory reset", K_ACTION} },
};
static const int G_COUNTS[G_COUNT] = { 5, 8, 5, 5, 9, 5, 4, 4 };
static int curGroup = 0;

static String onOff(bool b) { return b ? "On" : "Off"; }
static String secs(int s) { return s <= 0 ? String("never") : s < 120 ? String(s) + " s" : String(s / 60) + " min"; }
static String itemValue(int g, int i) {
  switch (g) {
    case G_WIFI: switch (i) {
      case 0: return wifiTrying ? "trying " + trySsid : (wifiSsid.length() ? wifiSsid : "not set");
      case 1: return wifiPass.length() ? "set" : "not set";
      case 2: return wifiUp() ? WiFi.localIP().toString() : "connecting...";
      case 3: return "http://" + hostName() + ".local";
      case 4: return "start"; } break;
    case G_SPOOLMAN: switch (i) {
      case 0: return onOff(smOn); case 1: { String u = smUrl; u.replace("http://", ""); return u.length() ? u : "not set"; }
      case 2: return smBusy() ? "testing..." : smReachable ? "reachable" : "tap to test";
      case 3: return onOff(cfg.smAutoSend); case 4: return onOff(cfg.smLists); case 5: return onOff(cfg.smTares);
      case 6: return String(offQ.size()); case 7: return onOff(cfg.smLabel); } break;
    case G_SCREEN: switch (i) {
      case 0: return String(cfg.bright); case 1: return secs(cfg.dimAfter); case 2: return String(cfg.dimLevel);
      case 3: return secs(cfg.offAfter); case 4: return onOff(cfg.rot180); } break;
    case G_SOUND: switch (i) {
      case 0: return onOff(cfg.sound); case 1: return String(cfg.vol); case 2: return onOff(cfg.clkDial);
      case 3: return onOff(cfg.clkTouch); case 4: return onOff(cfg.sndTag); } break;
    case G_TAGS: switch (i) {
      case 0: return onOff(cfg.autoRead); case 1: return cfg.readReplace ? "Yes" : "Only show";
      case 2: return onOff(cfg.wWeight); case 3: return onOff(cfg.wSpool); case 4: return onOff(cfg.wTemps);
      case 5: return onOff(cfg.protect); case 6: return onOff(cfg.batch); case 7: return onOff(cfg.autoWeigh); case 8: return "start"; } break;
    case G_SCALE: switch (i) {
      case 0: return cfg.unit == 0 ? "grams" : cfg.unit == 1 ? "kg" : "% left";
      case 1: return "tap to zero"; case 2: return String(cfg.fullNet); case 3: return "on the web page"; case 4: return onOff(cfg.autoZero); } break;
    case G_UPDATES: switch (i) { case 0: return cfg.autoUpdate ? "Daily" : "Off"; case 1: return onOff(cfg.beta); case 2: return "tap to check"; case 3: return verLabel(); } break;
    case G_DEVICE: switch (i) { case 0: return cfg.name; case 1: return "on the web page"; case 2: return ""; case 3: return "erases all settings"; } break;
  }
  return "";
}
// numeric items: pointer, min, max, step
static bool numItem(int g, int i, int*& v, int& lo, int& hi, int& st) {
  if (g == G_SCREEN && i == 0) { v = &cfg.bright; lo = 10; hi = 255; st = 5; return true; }
  if (g == G_SCREEN && i == 1) { v = &cfg.dimAfter; lo = 0; hi = 1800; st = 15; return true; }
  if (g == G_SCREEN && i == 2) { v = &cfg.dimLevel; lo = 0; hi = 255; st = 5; return true; }
  if (g == G_SCREEN && i == 3) { v = &cfg.offAfter; lo = 0; hi = 7200; st = 60; return true; }
  if (g == G_SOUND && i == 1) { v = &cfg.vol; lo = 0; hi = 255; st = 8; return true; }
  if (g == G_SCALE && i == 2) { v = &cfg.fullNet; lo = 100; hi = 5000; st = 50; return true; }
  return false;
}

// ---- generic vertical list (type, brand, settings, Wi-Fi scan, spool menu, spool/location lists)

String scanSsid[MAX_SCAN]; int scanN = -1;     // -1 = scanning

static TextTarget textTarget = T_PASS;
static String textBuf;
static const char* TXT_SYMS = ".-_:/@!#$%&*+=?";

static const char* SPOOL_ACTS[SA_COUNT] = { "Type a spool #", "Recent spools", "Matching spools", "Re-weigh now", "Empty spool",
                                            "Set location", "Archive spool", "New spool", "Label", "Unlink" };
static std::vector<int> listIds; static std::vector<String> listLabels;   // spool picker
static int adjOrig = 0;

static int listCount() {
  switch (ui) {
    case UI_PICK_MAT: return NMAT;
    case UI_PICK_BRAND: return NBRAND;
    case UI_SETTINGS: return G_COUNT + 1;
    case UI_SETGRP: return G_COUNTS[curGroup] + 1;
    case UI_SCAN: return scanN < 0 ? 1 : scanN + 1;
    case UI_SPOOLMENU: return SA_COUNT;
    case UI_SPOOLLIST: return max(1, (int)listIds.size());
    case UI_LOCLIST: return max(1, (int)cfg.locations.size());
    case UI_NEWSPOOL: return nRecent + 1 + (reuseTagIdx() >= 0 ? 1 : 0);
    case UI_NEWREVIEW: return 5;
    case UI_EMPTY: return 6;
    case UI_TEXT: return textTarget == T_SPOOL ? 2 + 10 : 3 + 26 + 26 + 10 + (int)strlen(TXT_SYMS);
    default: return 1;
  }
}
// ---- Empty spool: weigh it, then save the brand's empty weight, archive the spool and/or erase its tag
static bool emSave = true, emArch = true, emErase = false;
static String emSummary() {
  String s;
  if (emSave) s += "weight";
  if (emArch && selSpool >= 0) s += String(s.length() ? ", " : "") + "archive";
  if (emErase) s += String(s.length() ? ", " : "") + "erase tag";
  return s.length() ? s : String("nothing ticked");
}
static void goHome();
static void emptyChoose(int i) {
  switch (i) {
    case 0: needDraw = true; return;
    case 1: emSave = !emSave; break;
    case 2: if (selSpool < 0 || !smOn) { setStatus(smOn ? "No spool linked" : "Spoolman is off", 0xFFC040); return; } emArch = !emArch; break;
    case 3: emErase = !emErase; break;
    case 4: {
      bool arch = emArch && selSpool >= 0 && smOn;
      if (!emSave && !arch && !emErase) { setStatus("Tick something first", 0xFFC040); sndUi(800, 120); return; }
      bool weighed = scaleBus != SB_NONE && scaleOk && grams >= 5;
      if ((emSave || arch) && !weighed) { setStatus("Put the empty spool on the scale", 0xFFC040); sndUi(800, 150); return; }
      if (emErase) {
        ReaderState* p = presentReader();
        if (!p) { setStatus("Put the tag on the reader", 0xFFC040); sndUi(800, 150); return; }
        String err;
        if (!eraseTag(*p, err)) { setStatus(err, 0xFF5050); flash(0xFF3030); tagSnd(500, 300); return; }
        logLine("Tag " + p->uid + " erased");
      }
      int g = (int)roundf(grams);
      if (emSave && weighed && selBrandName.length() && !selBrandName.equalsIgnoreCase("Generic")) setTare(selBrand, g);
      int mode = (emSave ? 1 : 0) | (arch ? 2 : 0) | (emErase ? 4 : 0);
      bool toSm = smOn && ((emSave && weighed) || selSpool >= 0);
      goHome();
      if (toSm && smQueue(J_EMPTY, selSpool, "", mode)) setStatus("Saving...", 0x60C0FF);
      else setStatus(emErase && !emSave && !arch ? String("Tag erased") : String(g) + " g saved for " + selBrandName, 0x40E060);
      sndUi(2600, 80);
      return;
    }
    default: goHome(); return;
  }
  sndUi(3200, 30); needDraw = true;
}
static String tokenName(int i) {
  if (textTarget == T_SPOOL) return i == 0 ? String("OK") : i == 1 ? String("DEL") : String((char)('0' + i - 2));
  if (i == 0) return "OK"; if (i == 1) return "DEL"; if (i == 2) return "SPACE";
  i -= 3; if (i < 26) return String((char)('a' + i)); i -= 26; if (i < 26) return String((char)('A' + i));
  i -= 26; if (i < 10) return String((char)('0' + i)); i -= 10; return String(TXT_SYMS[i]);
}
static String listName(int i) {
  switch (ui) {
    case UI_PICK_MAT: return MATERIALS[i].name;
    case UI_PICK_BRAND: return BRANDS[i];
    case UI_SETTINGS: return i < G_COUNT ? String(GROUP_NAMES[i]) : String("Back");
    case UI_SETGRP: return i < G_COUNTS[curGroup] ? String(G_ITEMS[curGroup][i].name) : String("Back");
    case UI_SCAN: return scanN < 0 ? String("Scanning...") : i < scanN ? scanSsid[i] : String("Type a name...");
    case UI_SPOOLMENU: return SPOOL_ACTS[i];
    case UI_SPOOLLIST: return listIds.empty() ? String("No spools found") : listLabels[i];
    case UI_LOCLIST: return cfg.locations.empty() ? String("No locations (web page)") : cfg.locations[i];
    case UI_NEWSPOOL:
      if (reuseTagIdx() >= 0) { if (i == 0) return "Reuse tag on reader"; i--; }
      if (i < nRecent) return recentTags[i].mat + " " + colorName(strtoul(recentTags[i].col.c_str(), nullptr, 16));
      return "Current selection";
    case UI_NEWREVIEW: { static const char* R[] = { "Type", "Brand", "Colour", "Create spool", "Cancel" }; return R[i]; }
    case UI_EMPTY:
      switch (i) {
        case 0: return "Empty weight";
        case 1: return "Save as " + selBrandName + " empty";
        case 2: return selSpool >= 0 ? "Archive spool #" + String(selSpool) : String("Archive spool");
        case 3: return "Erase the tag";
        case 4: return "Do it";
        default: return "Cancel";
      }
    default: return "";
  }
}
static String listSub(int i) {
  if (ui == UI_SETGRP && i < G_COUNTS[curGroup]) return itemValue(curGroup, i);
  if (ui == UI_PICK_MAT && MATERIALS[i].tmin > 0) return String(MATERIALS[i].tmin) + "-" + String(MATERIALS[i].tmax) + " C";
  if (ui == UI_SPOOLMENU && i == SA_REWEIGH) return fmtWeight();
  if (ui == UI_SPOOLMENU && i == SA_EMPTY) return "weigh it: brand weight, archive";
  if (ui == UI_EMPTY) {
    switch (i) {
      case 0: return (scaleBus != SB_NONE && scaleOk && grams >= 5) ? String((int)roundf(grams)) + " g on the scale" : String("put the empty spool on");
      case 1: { float t = tareForName(selBrandName); return String(emSave ? "Yes" : "No") + (t > 0 ? "  (now " + String((int)roundf(t)) + " g)" : String("")); }
      case 2: return selSpool < 0 ? String("no spool linked") : String(emArch ? "Yes" : "No");
      case 3: return emErase ? String("Yes - tag on the reader") : String("No - reusable tags only");
      case 4: return emSummary();
    }
  }
  if (ui == UI_SPOOLMENU && i == SA_LABEL) return selSpool < 0 ? String("") : smNeedsLabel ? String("needed - tap when printed") : String("printed - tap to flag");
  if (ui == UI_NEWSPOOL) {
    int rt = reuseTagIdx();
    if (rt >= 0) {
      if (i == 0) { const TagInfo& t = recentTags[rt]; return t.mat + " " + colorName(strtoul(t.col.c_str(), nullptr, 16)) + (t.smId >= 0 ? ", was #" + String(t.smId) : String("")); }
      i--;
    }
    if (i < nRecent) return recentTags[i].brand + (recentTags[i].smId >= 0 ? "  spool #" + String(recentTags[i].smId) : String(""));
    return selMatName + " " + colorName(selRgb) + ", " + selBrandName;
  }
  if (ui == UI_NEWREVIEW) {
    if (i == 0) return selMatName; if (i == 1) return selBrandName; if (i == 2) return colorName(selRgb);
    if (i == 3) {
      String w = (scaleBus != SB_NONE && scaleOk && grams >= 10 && curTare() > 0) ? String((int)roundf(max(0.0f, grams - curTare()))) + " g net" : String("no weight");
      if (reuseOld >= 0) return w + (reuseOldArchived ? String(", tag") : ", archive #" + String(reuseOld));   // short: fits the round screen
      return w + (presentReader() ? ", write tag" : "");
    }
  }
  if (ui == UI_PICK_BRAND) {
    float t = tareForName(BRANDS[i]);
    if (t <= 0) return String("empty spool: not set");
    if (scaleBus != SB_NONE && scaleOk && grams >= 10) return "empty " + String((int)roundf(t)) + " g = " + String((int)roundf(max(0.0f, grams - t))) + " g net";
    return "empty spool " + String((int)roundf(t)) + " g";
  }
  return "";
}
static int listCurrent() { return ui == UI_PICK_MAT ? selMat : ui == UI_PICK_BRAND ? selBrand : -1; }
static String listTitle() {
  switch (ui) {
    case UI_PICK_MAT: return "<  TYPE"; case UI_PICK_BRAND: return "<  BRAND"; case UI_SETTINGS: return "<  SETTINGS";
    case UI_SETGRP: { String g = GROUP_NAMES[curGroup]; g.toUpperCase(); return "<  " + g; }
    case UI_SCAN: return "<  WI-FI NETWORK";
    case UI_SPOOLMENU: return selSpool >= 0 ? "<  SPOOL #" + String(selSpool) : String("<  SPOOL");
    case UI_SPOOLLIST: return "<  PICK A SPOOL"; case UI_LOCLIST: return "<  LOCATION";
    case UI_NEWSPOOL: return "<  NEW SPOOL FROM"; case UI_NEWREVIEW: return reuseOld >= 0 ? "<  REUSE TAG" : "<  NEW SPOOL";
    case UI_EMPTY: return "<  EMPTY SPOOL";
    default: return "";
  }
}

void drawList() {
  canvas.fillSprite(TFT_BLACK);
  canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::Font2); canvas.setTextColor(C_DIM);
  canvas.drawString(listTitle(), 120, 28);
  int n = listCount(), cur = listCurrent(), cy = 120;
  for (int k = -1; k <= 1; k++) {
    if (n < 2 && k) continue;
    if (n == 2 && k == -1) continue;
    int i = ((pickCursor + k) % n + n) % n;
    int y = cy + k * 50;
    String nm = listName(i), sub = listSub(i);
    if (k == 0) {
      canvas.fillRoundRect(30, y - 24, 180, 48, 16, C_HI);
      canvas.drawRoundRect(29, y - 25, 182, 50, 17, TFT_WHITE);
      canvas.setTextColor(TFT_WHITE);
      if (sub.length()) {
        textFit(nm, 160, &fonts::FreeSansBold9pt7b, &fonts::Font2); canvas.drawString(nm, 120, y - 8);
        canvas.setFont(&fonts::Font2); canvas.setTextColor(0xDEFB);
        String sv = sub; while (sv.length() > 3 && canvas.textWidth(sv) > 160) sv.remove(sv.length() - 1);
        canvas.drawString(sv, 120, y + 12);
      } else { textFit(nm, 160, &fonts::FreeSansBold12pt7b, &fonts::FreeSansBold9pt7b); canvas.drawString(nm, 120, y + 1); }
    } else {
      canvas.fillRoundRect(44, y - 18, 152, 36, 12, C_ROW);
      textFit(nm, 136, &fonts::FreeSans9pt7b, &fonts::Font2);
      String sv = nm; while (sv.length() > 3 && canvas.textWidth(sv) > 136) sv.remove(sv.length() - 1);
      canvas.setTextColor(0xC618);
      canvas.drawString(sv, 120, y + 1);
    }
    if (i == cur) canvas.fillCircle(k == 0 ? 44 : 56, y, 3, TFT_GREENYELLOW);
  }
  canvas.setFont(&fonts::Font0); canvas.setTextColor(C_DIM);
  canvas.drawString(String(pickCursor + 1) + " / " + n, 120, 196);
  canvas.drawString("press or tap middle to choose", 120, 210);
  canvas.pushSprite(0, 0);
}

// ---- text entry: characters scroll LEFT / RIGHT
static String textTitle() {
  switch (textTarget) { case T_PASS: return "<  WI-FI PASSWORD"; case T_SMURL: return "<  SPOOLMAN ADDRESS";
    case T_SSID: return "<  NETWORK NAME"; case T_SPOOL: return "<  SPOOL #"; case T_NAME: return "<  DEVICE NAME"; }
  return "";
}
void drawText() {
  canvas.fillSprite(TFT_BLACK);
  canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::Font2); canvas.setTextColor(C_DIM);
  canvas.drawString(textTitle(), 120, 30);
  canvas.drawRoundRect(24, 50, 192, 30, 8, 0x4208);
  String v = textBuf; canvas.setFont(&fonts::FreeSans9pt7b);
  while (v.length() && canvas.textWidth(v) > 176) v.remove(0, 1);
  canvas.setTextColor(TFT_WHITE); canvas.drawString(v + "_", 120, 65);
  int n = listCount(), cy = 132;
  for (int k = -2; k <= 2; k++) {
    int i = ((pickCursor + k) % n + n) % n;
    String t = tokenName(i);
    if (k == 0) {
      canvas.fillRoundRect(84, cy - 28, 72, 56, 16, C_HI); canvas.drawRoundRect(83, cy - 29, 74, 58, 17, TFT_WHITE);
      canvas.setTextColor(TFT_WHITE); textFit(t, 64, &fonts::FreeSansBold18pt7b, &fonts::FreeSansBold9pt7b);
      canvas.drawString(t, 120, cy + 1);
    } else {
      int x = 120 + (abs(k) == 1 ? 66 : 101) * (k > 0 ? 1 : -1);
      int w = abs(k) == 1 ? 46 : 26;
      canvas.fillRoundRect(x - w / 2, cy - 20, w, 40, 10, C_ROW);
      canvas.setTextColor(abs(k) == 1 ? 0xC618 : 0x7BEF);
      textFit(t, w - 4, abs(k) == 1 ? (const lgfx::IFont*)&fonts::FreeSansBold9pt7b : (const lgfx::IFont*)&fonts::Font2, &fonts::Font0);
      canvas.drawString(t, x, cy + 1);
    }
  }
  canvas.setFont(&fonts::Font0); canvas.setTextColor(C_DIM);
  canvas.drawString("turn or tap left / right", 120, 186);
  canvas.drawString("press or tap middle: add   OK: done", 120, 200);
  canvas.pushSprite(0, 0);
}

// ---- numeric adjust: big value, turn to change, press to keep, hold to cancel
void drawAdjust() {
  int* v; int lo, hi, st; numItem(curGroup, pickCursor, v, lo, hi, st);
  canvas.fillSprite(TFT_BLACK); canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::Font2); canvas.setTextColor(C_DIM);
  canvas.drawString(G_ITEMS[curGroup][pickCursor].name, 120, 60);
  canvas.setFont(&fonts::FreeSansBold24pt7b); canvas.setTextColor(TFT_WHITE);
  String s = (curGroup == G_SCREEN && (pickCursor == 1 || pickCursor == 3)) ? secs(*v) : String(*v);
  textFit(s, 200, &fonts::FreeSansBold24pt7b, &fonts::FreeSansBold12pt7b);
  canvas.drawString(s, 120, 118);
  int w = 160 * (*v - lo) / max(1, hi - lo);
  canvas.drawRoundRect(40, 150, 160, 10, 5, 0x4208); canvas.fillRoundRect(40, 150, max(10, w), 10, 5, TFT_GREENYELLOW);
  canvas.setFont(&fonts::Font0); canvas.setTextColor(C_DIM);
  canvas.drawString("turn to change - press to keep", 120, 182);
  canvas.drawString("hold to cancel", 120, 196);
  canvas.pushSprite(0, 0);
}

static String confirmText, confirmNote; static void (*confirmFn)() = nullptr; static UiMode confirmBack = UI_HOME;
void drawConfirm() {
  canvas.fillSprite(TFT_BLACK); canvas.setTextDatum(middle_center);
  int y = 100;
  if (confirmNote.length()) {                    // longer explanation: title higher, note lines ('|' = new line)
    canvas.setFont(&fonts::FreeSansBold9pt7b); canvas.setTextColor(TFT_ORANGE); canvas.drawString(confirmText, 120, 52);
    canvas.setFont(&fonts::Font2); canvas.setTextColor(TFT_WHITE);
    int ly = 80, st = 0;
    while (st <= (int)confirmNote.length()) {
      int e = confirmNote.indexOf('|', st); if (e < 0) e = confirmNote.length();
      canvas.drawString(confirmNote.substring(st, e), 120, ly); ly += 18; st = e + 1;
    }
    y = ly + 4;
  } else { canvas.setFont(&fonts::FreeSansBold9pt7b); canvas.setTextColor(TFT_ORANGE); canvas.drawString(confirmText, 120, y); }
  canvas.setFont(&fonts::Font2); canvas.setTextColor(C_DIM);
  canvas.drawString("press or tap to confirm", 120, y + 35 - (confirmNote.length() ? 20 : 0));
  canvas.drawString("hold the dial to cancel", 120, y + 55 - (confirmNote.length() ? 20 : 0));
  canvas.pushSprite(0, 0);
}
// ---- colour ring: full draw on entry; after that only the old bead, the new bead and the
// centre are repainted and pushed, so stepping through colours is instant.
static void ringPatch(int idx) {                 // repaint the ring under a bead
  float a0 = idx * (360.0f / NSW);
  for (int a = (int)a0 - 9; a <= (int)a0 + 9; a++) { int aa = (a + 360) % 360;
    canvas.fillArc(120, 120, 98, 119, aa - 90 - 0.6f, aa - 90 + 1.6f, ringLut[aa]); }
}
static void beadXY(int idx, int& x, int& y) {
  float ang = (-90 + idx * (360.0f / NSW)) * DEG_TO_RAD;
  x = 120 + roundf(cosf(ang) * 108.5f); y = 120 + roundf(sinf(ang) * 108.5f);
}
static void pushRect(int x, int y, int w, int h) {
  M5Dial.Display.setClipRect(x, y, w, h); canvas.pushSprite(0, 0); M5Dial.Display.clearClipRect();
}
void drawColor() {
  const int cx = 120, cy = 120;
  bool full = colorPrev < 0;
  int bx, by;
  if (full) {
    canvas.fillSprite(TFT_BLACK);
    for (int a = 0; a < 360; a++) canvas.fillArc(cx, cy, 98, 119, a - 90 - 0.6f, a - 90 + 1.6f, ringLut[a]);
  } else if (colorPrev != pickCursor) {
    beadXY(colorPrev, bx, by);
    canvas.fillCircle(bx, by, 14, TFT_BLACK);            // the bead pokes past the ring on both sides: clear it all
    ringPatch(colorPrev);
    pushRect(bx - 15, by - 15, 31, 31);
  }
  beadXY(pickCursor, bx, by);
  canvas.fillCircle(bx, by, 13, TFT_WHITE);
  canvas.fillCircle(bx, by, 10, c565(SWATCHES[pickCursor].rgb));
  if (!full) pushRect(bx - 15, by - 15, 31, 31);
  colorPrev = pickCursor;
  canvas.fillCircle(cx, cy, 66, TFT_BLACK);
  uint32_t rgb = SWATCHES[pickCursor].rgb;
  canvas.fillCircle(cx, cy, 62, c565(rgb));
  canvas.drawCircle(cx, cy, 62, lum(rgb) < 0.15f ? 0x7BEF : 0x0000);
  uint16_t tc = lum(rgb) > 0.55f ? TFT_BLACK : TFT_WHITE;
  canvas.setTextDatum(middle_center); canvas.setTextColor(tc);
  textFit(SWATCHES[pickCursor].name, 112, &fonts::FreeSansBold12pt7b, &fonts::FreeSansBold9pt7b);
  canvas.drawString(SWATCHES[pickCursor].name, cx, cy - 6);
  canvas.setFont(&fonts::Font0);
  canvas.drawString("#" + hex6(rgb), cx, cy + 16);
  canvas.drawString("tap to choose", cx, cy + 32);
  if (full) canvas.pushSprite(0, 0); else pushRect(cx - 67, cy - 67, 135, 135);
}

// ---- phone setup screen
void drawAp() {
  canvas.fillSprite(TFT_BLACK);
  canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::FreeSansBold9pt7b); canvas.setTextColor(TFT_WHITE);
  canvas.drawString("Phone setup", 120, 40);
  canvas.setFont(&fonts::Font2); canvas.setTextColor(C_DIM);
  canvas.drawString("1. Join this Wi-Fi", 120, 70);
  canvas.setFont(&fonts::FreeSansBold9pt7b); canvas.setTextColor(TFT_CYAN);
  canvas.drawString(apName, 120, 90);
  canvas.setFont(&fonts::Font2); canvas.setTextColor(C_DIM);
  canvas.drawString(String("password: ") + cfg.apPass, 120, 110);
  canvas.drawString("2. Open in a browser", 120, 136);
  canvas.setFont(&fonts::FreeSansBold9pt7b); canvas.setTextColor(TFT_CYAN);
  canvas.drawString("192.168.4.1", 120, 156);
  canvas.setFont(&fonts::Font0); canvas.setTextColor(C_DIM);
  canvas.drawString(String("clients: ") + WiFi.softAPgetStationNum(), 120, 180);
  canvas.drawString("press or tap to finish", 120, 200);
  canvas.pushSprite(0, 0);
}

// ---- navigation
static UiMode pickBack = UI_HOME; static int reviewCur = 3;   // pickers opened from the NEW review return there
static void goHome() { ui = UI_HOME; needDraw = true; pickBack = UI_HOME; }
static void openList(UiMode m, int cursor) { ui = m; pickCursor = cursor; needDraw = true; colorPrev = -1; sndUi(4200, 15); }
static void pickDone() { if (pickBack == UI_NEWREVIEW) { pickBack = UI_HOME; openList(UI_NEWREVIEW, reviewCur); } else goHome(); }
static void openNewSpool() { if (nRecent) openList(UI_NEWSPOOL, 0); else openList(UI_NEWREVIEW, 3); }
static void openPicker(UiMode m) {
  if (m == UI_PICK_COLOR) openList(m, selSwatch >= 0 ? selSwatch : nearestSwatch(selRgb));
  else { ui = m; int c = listCurrent(); openList(m, c >= 0 ? c : 0); }
}
static void openText(TextTarget t, const String& start) {
  textTarget = t; textBuf = start; openList(UI_TEXT, t == T_SPOOL ? 2 : 3);
}
static void openScan() {
  scanN = -1;
  WiFi.scanDelete(); WiFi.scanNetworks(true);
  openList(UI_SCAN, 0);
}
static void openGroup(int g, int cursor = 0) { curGroup = g; openList(UI_SETGRP, cursor); }
static void askConfirm(const String& t, void (*fn)(), UiMode back, const String& note = "") { confirmText = t; confirmNote = note; confirmFn = fn; confirmBack = back; ui = UI_CONFIRM; needDraw = true; }

AutoWeigh aw;
static SmResult reuseFrom;
static void reuseGo() { TagInfo t; t.ok = true; t.mat = reuseFrom.mat; t.col = reuseFrom.col; t.brand = reuseFrom.brand; applyTag(t);
  reuseOld = reuseFrom.id; reuseOldArchived = reuseFrom.archived;
  selSpool = -1; smNeedsLabel = false; dirty = true; lastChange = millis(); openList(UI_NEWREVIEW, 3); }
void openReuse(const SmResult& r) {
  reuseFrom = r; aw.armed = false; logLine("Tag of spool #" + String(r.id) + (r.archived ? " (archived)" : " (empty)") + " - offer reuse");
  askConfirm("Reuse this tag?", reuseGo, UI_HOME,
             "It belongs to spool #" + String(r.id) + ",|" + String(r.archived ? "which is archived." : "which is empty.") + "|Press: new spool, same filament|Hold: leave it");
  sndUi(1200, 120);
}
void openSpoolList(const SmResult& r) {
  listIds = r.ids; listLabels = r.labels;
  if (listIds.empty()) { setStatus("No spools found", 0xFFC040); goHome(); return; }
  openList(UI_SPOOLLIST, 0);
}
static void backFromList() {
  switch (ui) {
    case UI_SETGRP: openList(UI_SETTINGS, curGroup); break;
    case UI_SCAN: openGroup(G_WIFI, 0); break;
    case UI_TEXT:
      if (textTarget == T_SPOOL) openList(UI_SPOOLMENU, SA_NUMBER);
      else if (textTarget == T_NAME) openGroup(G_DEVICE, 0);
      else if (textTarget == T_SMURL) openGroup(G_SPOOLMAN, 1);
      else openGroup(G_WIFI, textTarget == T_PASS ? 1 : 0);
      break;
    case UI_SPOOLLIST: case UI_LOCLIST: openList(UI_SPOOLMENU, 0); break;
    case UI_EMPTY: openList(UI_SPOOLMENU, SA_EMPTY); break;
    case UI_PICK_MAT: case UI_PICK_BRAND: pickDone(); break;
    case UI_NEWREVIEW: reuseOld = -1; reuseOldArchived = false; if (nRecent) openList(UI_NEWSPOOL, 0); else goHome(); break;
    default: goHome();
  }
  sndUi(1800, 20);
}

void writeNow() {
  ReaderState* p = presentReader();
  if (!p) { setStatus("No tag on a reader", 0xFFC040); sndUi(800, 150); return; }
  if (p->r == &rfidExt) exPortA();
  if (!selectAgain(*p)) { setStatus("Tag moved - try again", 0xFFC040); sndUi(800, 150); return; }
  if (cfg.protect && !(protectUid == p->uid && millis() < protectUntil)) {   // protect: already written? ask again
    TagInfo t = readTag(*p->r);
    if (t.ok) {
      protectUid = p->uid; protectUntil = millis() + 5000;
      setStatus("Tag has data - press WRITE again to overwrite", 0xFFC040, 5000); sndUi(900, 120);
      p->r->PICC_HaltA(); return;
    }
    if (!selectAgain(*p)) { setStatus("Tag moved - try again", 0xFFC040); return; }
  }
  protectUntil = 0;
  doWrite(*p); p->r->PICC_HaltA();
  if (lastWriteOk) {
    lastTagUid = p->uid;
    if (smOn && selSpool >= 0) {
      if (cfg.smAutoSend && scaleBus != SB_NONE && scaleOk && grams > 5) smQueue(J_MEASURE, selSpool, "", 0, true);
      if (cfg.smTagField) pendingTag = selSpool;          // remember the tag ID on the spool (queued next)
    }
  }
}
// ---- auto-weigh: a tag was read and the weight has settled -> weight onto that tag and to Spoolman.
// Once per placement; the tag keeps its own material / colour / brand / temperatures.
int stableRef = INT_MIN; uint32_t stableSince = 0;   // scale steady (within 2 g) since
static bool writeTagData(Rc522& r, const TagInfo& t, int wg, int sid, String& err) {
  if (!isNtag(r)) { err = "Not an NTAG tag"; return false; }
  int cap = ccBytes(r);
  if (cap <= 0) { err = cap < 0 ? "Read failed - hold still" : "Tag not NDEF formatted"; return false; }
  uint8_t data[220];
  int n = encodeOpenSpool(data, min(cap, (int)sizeof data), t.mat, t.col, t.brand, t.tmin, t.tmax, wg, sid);
  if (n < 0 && sid >= 0) n = encodeOpenSpool(data, min(cap, (int)sizeof data), t.mat, t.col, t.brand, t.tmin, t.tmax, wg, -1);
  if (n < 0) { err = "Tag too small"; return false; }
  for (int off = 0; off < n; off += 4)
    if (r.MIFARE_Ultralight_Write(4 + off / 4, data + off, 4) != Rc522::STATUS_OK) { err = "Write failed - hold still"; return false; }
  uint8_t back[224]; int vl = min(((n + 15) / 16) * 16, (int)sizeof back);
  if (!readPages(r, 4, back, vl)) { err = "Verify read failed"; return false; }
  TagInfo v = decodeOpenSpool(back, vl);
  if (!v.ok || v.weightG != wg) { err = "Verify failed"; return false; }
  return true;
}
float awTare() {                     // empty-spool weight for the tag on the reader
  TagInfo t = aw.t;
  if (t.smId >= 0 && t.smId == staleSpool) t.smId = -1;   // the tag's spool is gone from Spoolman: use the selected one
  int sid = t.smId >= 0 ? t.smId : (selSpool >= 0 && lastTagUid == aw.uid ? selSpool : -1);
  float tare = (t.brand.length() == 0 || t.brand.equalsIgnoreCase(selBrandName)) ? curTare() : tareForName(t.brand);
  if (tare <= 0 && sid >= 0 && sid == selSpool && smTare > 0) tare = smTare;
  return tare;
}
// The cradle must hold at least this much before a weight counts: 20 g, and half the empty spool (capped
// at 100 g) - so a spool resting half off the cradle isn't filed as nearly empty.
float awPadBar(float tare) { return max(20.0f, min(100.0f, 0.5f * tare)); }

static void awForceGo() { ReaderState* p = presentReader(); if (p && p->uid == aw.uid) { aw.force = true; autoWeighNow(*p); } }
void autoWeighNow(ReaderState& p) {
  TagInfo t = aw.t;
  if (t.smId >= 0 && t.smId == staleSpool) t.smId = -1;   // the tag's spool is gone from Spoolman: use the selected one
  int sid = t.smId >= 0 ? t.smId : (selSpool >= 0 && lastTagUid == aw.uid ? selSpool : -1);
  float tare = awTare();
  bool force = aw.force; aw.force = false;
  String what;
  if (tare > 0 && grams > tare + 2) {
    int wg = (int)roundf(grams - tare);
    // filament only ever leaves a spool: clearly heavier than last time means a refill, a bag or another spool - ask
    int prev = t.weightG >= 0 ? t.weightG : (sid >= 0 && sid == selSpool && smRemaining >= 0 ? (int)roundf(smRemaining) : -1);
    if (!force && prev >= 0 && wg > prev + 5) {
      logLine("Auto-weigh held: " + String(wg) + " g now, " + String(prev) + " g before");
      askConfirm("Heavier than before", awForceGo, UI_HOME,
                 "Was " + String(prev) + " g, now " + String(wg) + " g.|A refill, a bag or|another spool?|Save " + String(wg) + " g anyway?");
      sndUi(1200, 120); return;
    }
    if (t.readOnly || !cfg.wWeight) what = String(wg) + " g";   // Snapmaker tags can't be rewritten
    else if (t.weightG < 0 || abs(wg - t.weightG) >= 2) {      // only rewrite when the weight really changed
      if (p.r == &rfidExt) exPortA();
      String err;
      if (selectAgain(p) && writeTagData(*p.r, t, wg, t.smId >= 0 ? t.smId : (cfg.wSpool ? sid : -1), err)) what = String(wg) + " g: tag";
      else what = "tag: " + (err.length() ? err : String("moved"));
      p.r->PICC_HaltA();
      aw.t.weightG = wg;
    } else what = String(wg) + " g: tag ok";
  } else if (tare <= 0) what = "set " + (t.brand.length() ? t.brand : String("brand")) + " empty wt";
  if (smOn && sid >= 0 && smQueue(J_MEASURE, sid, "", 0, true)) what += (what.length() ? " + " : "") + String("#") + String(sid);
  // short enough for the status line (~24 characters fit across the top of the round screen)
  if (what.length()) { setStatus("Weighed " + what, what.indexOf("tag:") >= 0 || tare <= 0 ? 0xFFC040 : 0x40E060, 5000); tagSnd(2600, 60); }
}

void handleTagData(const TagInfo& t, const String& uid, bool manual) {
  lastTagUid = uid; lastActivity = millis();
  if (t.ok && cfg.autoWeigh && scaleBus != SB_NONE && !batch) { aw.armed = true; aw.uid = uid; aw.t = t; aw.at = millis(); }
  if (!t.ok) { setStatus(t.err + "  (" + uid.substring(0, 8) + ")", 0xFFC040, 4000); flash(0xFFC040, 400); tagSnd(1200, 80); return; }
  { TagInfo r = t; r.uid = uid; if (r.smId < 0 && selSpool >= 0 && lastTagUid == uid) r.smId = selSpool; rememberTag(r); }
  logLine("Tag " + uid + ": " + t.mat + " " + t.brand + " #" + t.col + (t.note.length() ? " (" + t.note + ")" : "") + (t.readOnly ? " [read-only]" : "")
          + (t.weightG >= 0 ? " " + String(t.weightG) + " g" : "") + (t.smId >= 0 ? " spool #" + String(t.smId) : ""));
  String info = t.mat + " " + colorName(t.col.length() == 6 ? strtoul(t.col.c_str(), nullptr, 16) : selRgb) + (t.brand.length() ? " " + t.brand : "");
  if (cfg.readReplace || manual) {
    applyTag(t); dirty = true; lastChange = millis();
    if (t.smId >= 0) onTagSpoolId(t.smId);
    else if (smOn && cfg.smTagField && wifiUp()) smQueue(J_FINDTAG, -1, uid, 0, true);   // find the spool by tag ID
    setStatus("Tag: " + info + (t.weightG >= 0 ? "  " + String(t.weightG) + " g" : ""), 0x60C0FF, 4000);
  } else setStatus("On tag: " + info + (t.smId >= 0 ? "  #" + String(t.smId) : ""), 0x60C0FF, 6000);
  flash(0x60C0FF, 400); tagSnd(2000, 60);
}
// NEW: a fresh spool in Spoolman from the current Type / Brand / Colour (+ weight when on the scale).
// When it's created and a tag is on the reader, the tag is written straight away with the new spool #.
static void newSpoolGo() {
  if (smQueue(J_CREATE, -1, presentReader() ? presentReader()->uid : lastTagUid)) {
    newSpoolWrite = presentReader() != nullptr;
    setStatus("Creating spool in Spoolman...", 0x60C0FF, 8000);
  }
}
static void openNewSpool();                 // UI section: recent spools list / review screen
static void newSpool() {
  if (!smOn) { setStatus("NEW makes a Spoolman spool - turn Spoolman on", 0xFFC040, 4000); sndUi(800, 120); return; }
  openNewSpool();
}
void readNow() {
  ReaderState* p = presentReader();
  if (!p) { setStatus("No tag on a reader", 0xFFC040); sndUi(800, 150); return; }
  if (p->r == &rfidExt) exPortA();
  if (!selectAgain(*p)) { setStatus("Tag moved - try again", 0xFFC040); sndUi(800, 150); return; }
  TagInfo t = readTag(*p->r);
  p->r->PICC_HaltA();
  handleTagData(t, p->uid, true);
}

static void textOk() {
  switch (textTarget) {
    case T_PASS: {
      String ss = pendingSsid.length() ? pendingSsid : wifiSsid; pendingSsid = "";
      wifiTry(ss, textBuf); setStatus("Trying " + ss + " (20 s)...", 0x60C0FF, 20000); goHome(); break;
    }
    case T_SSID: pendingSsid = textBuf; openText(T_PASS, ""); break;
    case T_SMURL: smUrl = textBuf; saveCfg(); smQueue(J_PING); openGroup(G_SPOOLMAN, 1); break;
    case T_NAME: { String n = textBuf; n.trim(); if (n.length()) { cfg.name = n; saveCfg(); setStatus("Name saved - restart to apply everywhere", 0x40E060); } openGroup(G_DEVICE, 0); break; }
    case T_SPOOL:
      if (textBuf.length()) { selSpool = textBuf.toInt(); smTare = 0; dirty = true; lastChange = millis(); smQueue(J_FETCH, selSpool); }
      goHome(); break;
  }
}

void doRestart() { saveSel(); delay(200); ESP.restart(); }
void doFactory() { prefs.clear(); delay(200); ESP.restart(); }

static void activateItem(int g, int i) {
  int* v; int lo, hi, st;
  if (numItem(g, i, v, lo, hi, st)) { adjOrig = *v; pickCursor = i; ui = UI_ADJUST; needDraw = true; return; }
  switch (g) {
    case G_WIFI:
      if (i == 0) { openScan(); return; } if (i == 1) { openText(T_PASS, ""); return; }
      if (i == 4) { apStart(); ui = UI_AP; needDraw = true; sndUi(3000, 40); return; }
      break;
    case G_SPOOLMAN:
      if (i == 0) { smOn = !smOn; saveCfg(); if (smOn) smQueue(J_PING); homeCur = 0; }
      if (i == 1) { openText(T_SMURL, smUrl); return; }
      if (i == 2) { if (smQueue(J_PING)) setStatus("Testing Spoolman...", 0x60C0FF); }
      if (i == 3) { cfg.smAutoSend = !cfg.smAutoSend; saveCfg(); }
      if (i == 4) { cfg.smLists = !cfg.smLists; saveCfg(); if (cfg.smLists) smQueue(J_LISTS); else { buildLists(); resolveSel(); } }
      if (i == 5) { cfg.smTares = !cfg.smTares; saveCfg(); if (cfg.smTares) smQueue(J_LISTS); }
      if (i == 6 && !offQ.empty()) smQueue(J_FLUSH);
      if (i == 7) { cfg.smLabel = !cfg.smLabel; saveCfg(); }
      break;
    case G_SCREEN: if (i == 4) { cfg.rot180 = !cfg.rot180; saveCfg(); applyScreen(); } break;
    case G_SOUND:
      if (i == 0) cfg.sound = !cfg.sound; if (i == 2) cfg.clkDial = !cfg.clkDial;
      if (i == 3) cfg.clkTouch = !cfg.clkTouch; if (i == 4) cfg.sndTag = !cfg.sndTag; saveCfg(); break;
    case G_TAGS:
      if (i == 0) cfg.autoRead = !cfg.autoRead; if (i == 1) cfg.readReplace = !cfg.readReplace;
      if (i == 2) cfg.wWeight = !cfg.wWeight; if (i == 3) cfg.wSpool = !cfg.wSpool; if (i == 4) cfg.wTemps = !cfg.wTemps;
      if (i == 8) { startCopy(); return; }
      if (i == 5) cfg.protect = !cfg.protect; if (i == 6) cfg.batch = !cfg.batch; if (i == 7) cfg.autoWeigh = !cfg.autoWeigh; saveCfg(); break;
    case G_SCALE:
      if (i == 0) { cfg.unit = (cfg.unit + 1) % 3; saveCfg(); }
      if (i == 1 && scaleBus != SB_NONE) { zeroScale(); setStatus("Scale zeroed", 0xFFFFFF, 1500); }
      if (i == 4) { cfg.autoZero = !cfg.autoZero; saveCfg(); }
      break;
    case G_UPDATES:
      if (i == 0) { cfg.autoUpdate = !cfg.autoUpdate; saveCfg(); }
      if (i == 1 && !cfg.beta) {                   // turning beta on: explain the risk first
        askConfirm("Use beta updates?", []() { cfg.beta = true; saveCfg(); updQueue(true, true); goHome(); }, UI_SETGRP,
                   "Betas are test versions and|may have bugs. SpoolDial will|install the newest beta now.|You can turn beta off anytime.");
        return;
      }
      if (i == 1) {                                // turning beta off: say what happens, then go to the release
        askConfirm("Leave beta?", []() { cfg.beta = false; saveCfg(); updQueue(true, true); goHome(); }, UI_SETGRP,
                   "SpoolDial will install the|newest release now. Until 2.0|is ready that is a 'Please|stand by' screen.");
        return;
      }
      if (i == 2) { updQueue(true); goHome(); return; }
      break;
    case G_DEVICE:
      if (i == 0) { openText(T_NAME, cfg.name); return; }
      if (i == 2) { askConfirm("Restart SpoolDial?", doRestart, UI_SETGRP); return; }
      if (i == 3) { askConfirm("Erase ALL settings?", doFactory, UI_SETGRP); return; }
      break;
  }
  sndUi(3200, 30); needDraw = true;
}

static void spoolAction(int a) {
  switch (a) {
    case SA_NUMBER: openText(T_SPOOL, selSpool >= 0 ? String(selSpool) : String("")); return;
    case SA_RECENT: if (smQueue(J_LIST, -1, "", 0)) setStatus("Loading spools...", 0x60C0FF); goHome(); return;
    case SA_MATCH: if (smQueue(J_LIST, -1, "", 1)) setStatus("Loading spools...", 0x60C0FF); goHome(); return;
    case SA_REWEIGH:
      if (selSpool < 0) { setStatus("Link a spool first", 0xFFC040); goHome(); return; }
      if (scaleBus == SB_NONE || !scaleOk) { setStatus("No scale reading", 0xFFC040); goHome(); return; }
      smQueue(J_MEASURE, selSpool); goHome(); return;
    case SA_EMPTY:
      if (scaleBus == SB_NONE) { setStatus("No scale", 0xFFC040); goHome(); return; }
      emSave = true; emArch = selSpool >= 0 && smOn; emErase = false; openList(UI_EMPTY, 0); return;
    case SA_LOCATION:
      if (selSpool < 0) { setStatus("Link a spool first", 0xFFC040); goHome(); return; }
      openList(UI_LOCLIST, 0); return;
    case SA_ARCHIVE:
      if (selSpool < 0) { setStatus("Link a spool first", 0xFFC040); goHome(); return; }
      askConfirm("Archive spool #" + String(selSpool) + "?", []() { smQueue(J_ARCHIVE, selSpool); goHome(); }, UI_SPOOLMENU); return;
    case SA_NEW: goHome(); newSpool(); return;
    case SA_LABEL:
      if (selSpool < 0) { setStatus("No spool linked", 0xFFC040); goHome(); return; }
      if (smQueue(J_LABEL, selSpool, "", smNeedsLabel ? 0 : 1)) setStatus("Saving...", 0x60C0FF); goHome(); return;
    case SA_UNLINK: selSpool = -1; smTare = 0; smInitial = 0; smNeedsLabel = false; dirty = true; lastChange = millis(); goHome(); return;
  }
}

static void chooseList() {
  int i = pickCursor;
  switch (ui) {
    case UI_PICK_MAT: selMat = i; selMatName = MATERIALS[i].name; dirty = true; lastChange = millis(); pickDone(); sndUi(3200, 30); return;
    case UI_PICK_BRAND: selBrand = i; selBrandName = BRANDS[i]; dirty = true; lastChange = millis(); pickDone(); sndUi(3200, 30); return;
    case UI_NEWSPOOL: {                                 // copy a recent spool's details (or the reused tag's), then review
      int rt = reuseTagIdx(); reuseOld = -1; reuseOldArchived = false;
      if (rt >= 0) {
        if (i == 0) {                                   // reuse: same filament, the old spool gets archived
          const TagInfo& t = recentTags[rt]; applyTag(t);
          reuseOld = t.smId >= 0 ? t.smId : (selSpool >= 0 && lastTagUid == t.uid ? selSpool : -1);
          if (reuseOld < 0) reuseOld = -2;              // tag not linked to a spool: just rewrite it
          selSpool = -1; smNeedsLabel = false; dirty = true; lastChange = millis();
          openList(UI_NEWREVIEW, 3); return;
        }
        i--;
      }
      if (i < nRecent) { applyTag(recentTags[i]); dirty = true; lastChange = millis(); }
      openList(UI_NEWREVIEW, 3); return;
    }
    case UI_NEWREVIEW:
      if (i <= 2) { pickBack = UI_NEWREVIEW; reviewCur = i; openPicker(i == 0 ? UI_PICK_MAT : i == 1 ? UI_PICK_BRAND : UI_PICK_COLOR); return; }
      {
        int old = reuseOld; bool arch = reuseOldArchived; reuseOld = -1; reuseOldArchived = false;
        goHome();
        if (i == 3) { pendingReuseArchive = (old >= 0 && !arch) ? old : -1; newSpoolGo(); }
      }
      return;
    case UI_SETTINGS: if (i < G_COUNT) openGroup(i); else goHome(); return;
    case UI_SETGRP: if (i < G_COUNTS[curGroup]) activateItem(curGroup, i); else openList(UI_SETTINGS, curGroup); return;
    case UI_SCAN:
      if (scanN < 0) return;
      if (i < scanN) { pendingSsid = scanSsid[i]; openText(T_PASS, ""); }
      else openText(T_SSID, "");
      return;
    case UI_SPOOLMENU: spoolAction(i); return;
    case UI_EMPTY: emptyChoose(i); return;
    case UI_SPOOLLIST:
      if (!listIds.empty()) { selSpool = listIds[i]; smTare = 0; dirty = true; lastChange = millis(); smQueue(J_FETCH, selSpool); }
      goHome(); return;
    case UI_LOCLIST:
      if (!cfg.locations.empty()) smQueue(J_SETLOC, selSpool, cfg.locations[i]);
      goHome(); return;
    default: return;
  }
}
static void textAdd() {
  String t = tokenName(pickCursor);
  if (t == "OK") { textOk(); return; }
  if (t == "DEL") { if (textBuf.length()) textBuf.remove(textBuf.length() - 1); }
  else if (t == "SPACE") textBuf += ' ';
  else if (textBuf.length() < 63) textBuf += t;
  sndUi(5000, 10); needDraw = true;
}

// ---- input
static uint32_t touchStart = 0; static int touchX = 0, touchY = 0; static bool touchLong = false;

// One detent = exactly one step. The Dial's encoder gives 4 counts per detent on most units;
// if it keeps settling at 2, it switches to 2. Turning fast skips ahead (accel = true).
static int encCpd = 4, encHalf = 0; static long encAcc = 0; static uint32_t encMoved = 0, encLastStep = 0;
static int encSteps(bool accel = false) {
  long e = M5Dial.Encoder.read();
  uint32_t now = millis();
  if (e != encLast) { encAcc += e - encLast; encLast = e; encMoved = now; }
  int st = 0;
  if (abs(encAcc) >= encCpd) { st = encAcc / encCpd; encAcc -= (long)st * encCpd; }
  else if (encAcc && now - encMoved > 70) {
    if (abs(encAcc) >= 2) { st = encAcc > 0 ? 1 : -1; if (encCpd == 4 && ++encHalf >= 3) encCpd = 2; }
    encAcc = 0;
  }
  if (!st) return 0;
  uint32_t dt = now - encLastStep; encLastStep = now;
  if (accel) st *= dt < 25 ? 4 : dt < 50 ? 2 : 1;
  lastInput = now; sndTick(); needDraw = true;
  return st;
}

void handleHome() {
  int n = batchIdx() + 1;                  // rows, NEW, WRITE, (LABEL), BATCH
  if (homeCur >= n) homeCur = 0;
  int d = encSteps();
  if (d) homeCur = ((homeCur + d) % n + n) % n;
  if (M5Dial.BtnA.wasHold()) { lastInput = millis(); openList(UI_SETTINGS, 0); return; }
  if (M5Dial.BtnA.wasClicked()) { lastInput = millis(); goto activate; }
  {
    auto t = M5Dial.Touch.getDetail();
    if (t.wasPressed()) { touchStart = millis(); touchX = t.x; touchY = t.y; touchLong = false; lastInput = millis(); }
    if (t.isPressed() && !touchLong && touchY >= 36 && touchY < 54 && scaleBus != SB_NONE && millis() - touchStart > 1500) {
      touchLong = true;
      if (selBrandName.length() && scaleOk && grams > 5) {
        setTare(selBrand, grams);
        setStatus(String("Empty ") + selBrandName + " spool = " + (int)roundf(grams) + " g", 0x40E060);
        sndUi(2600, 120);
      } else { setStatus("Put an empty spool on", 0xFFC040); sndUi(800, 150); }
    }
    if (!(t.wasReleased() && !touchLong)) return;
    if (touchY >= 36 && touchY < 54) { if (scaleBus != SB_NONE) { zeroScale(); setStatus("Scale zeroed", 0xFFFFFF, 1500); sndUi(2000, 50); } return; }
    int i = touchY < 36 ? batchIdx() : homeHit(touchX, touchY);
    if (i < 0) return;
    if (i != homeCur) { homeCur = i; sndUi(5000, 10); needDraw = true; return; }   // first tap highlights
  }
activate:
  if (homeCur == batchIdx()) {
    cfg.batch = !cfg.batch; saveCfg(); needDraw = true;
    setStatus(batch ? "Batch ON: new tags are written" : "Batch OFF", batch ? 0xFFA040 : 0xFFFFFF);
    sndUi(batch ? 3000 : 1500, 120);
  }
  else if (homeCur == nRows()) newSpool();
  else if (homeCur == nRows() + 1) writeNow();
  else if (nBtn() == 3 && homeCur == nRows() + 2) {               // LABEL: SpoolScan prints the spool's label
    if (selSpool < 0) { setStatus("Pick a spool first", 0xFFC040); sndUi(800, 120); }
    else if (smQueue(J_LABEL, selSpool, "", 2)) { setStatus("Asking for label #" + String(selSpool) + "...", 0x60C0FF); sndUi(2600, 60); }
  }
  else if (homeCur == 0) openPicker(UI_PICK_MAT);
  else if (homeCur == 1) openPicker(UI_PICK_BRAND);
  else if (homeCur == 2) openPicker(UI_PICK_COLOR);
  else openList(UI_SPOOLMENU, 0);
}

void handleList() {
  int n = listCount();
  int d = encSteps(n > 12);
  if (d) pickCursor = ((pickCursor + d) % n + n) % n;
  if (M5Dial.BtnA.wasHold()) { backFromList(); return; }
  if (M5Dial.BtnA.wasClicked()) { chooseList(); return; }
  auto t = M5Dial.Touch.getDetail();
  if (t.wasPressed()) lastInput = millis();
  if (t.wasReleased()) {
    lastInput = millis();
    if (t.y < 46) { backFromList(); return; }
    if (abs(t.y - 120) <= 26) { chooseList(); return; }
    if (t.y < 94 && t.y > 52) pickCursor = (pickCursor - 1 + n) % n;
    else if (t.y > 146 && t.y < 188) pickCursor = (pickCursor + 1) % n;
    else return;
    sndUi(5000, 10); needDraw = true;
  }
  if (millis() - lastInput > 30000) goHome();
}

void handleText() {
  int n = listCount();
  int d = encSteps(true);
  if (d) pickCursor = ((pickCursor + d) % n + n) % n;
  if (M5Dial.BtnA.wasHold()) { backFromList(); return; }
  if (M5Dial.BtnA.wasClicked()) { textAdd(); return; }
  auto t = M5Dial.Touch.getDetail();
  if (t.wasPressed()) lastInput = millis();
  if (t.wasReleased()) {
    lastInput = millis();
    if (t.y < 44) { backFromList(); return; }
    if (t.y < 100 || t.y > 170) return;
    if (abs(t.x - 120) <= 38) { textAdd(); return; }
    int step = t.x < 120 ? (t.x < 40 ? -2 : -1) : (t.x > 200 ? 2 : 1);
    pickCursor = ((pickCursor + step) % n + n) % n; sndUi(5000, 10); needDraw = true;
  }
}

void handleAdjust() {
  int* v; int lo, hi, st; numItem(curGroup, pickCursor, v, lo, hi, st);
  int d = encSteps(true);
  if (d) { *v = constrain(*v + d * st, lo, hi);
    if (curGroup == G_SCREEN && pickCursor == 0) M5Dial.Display.setBrightness(cfg.bright);
    if (curGroup == G_SOUND && pickCursor == 1) applySound(); }
  auto t = M5Dial.Touch.getDetail();
  if (M5Dial.BtnA.wasHold()) { *v = adjOrig; applyScreen(); applySound(); openGroup(curGroup, pickCursor); return; }
  if (M5Dial.BtnA.wasClicked() || t.wasReleased()) { saveCfg(); applyScreen(); applySound(); sndUi(3200, 30); openGroup(curGroup, pickCursor); }
}

// ---- copy a tag: read one tag (the original), then write the same spool details to each next tag put on the reader.
// The screen says what it's doing; press (or tap) when done, turn the dial to read a different original.
static int copyStage = 0;                   // 1 = waiting for the original, 2 = writing copies
static TagInfo copySrc; static String copySrcUid, copyLastUid, copyMsg, copyProtUid; static int copyCount = 0;
static uint32_t copyMsgCol = 0xFFFFFF, copyProtUntil = 0;
static void copySay(const String& m, uint32_t col) { copyMsg = m; copyMsgCol = col; needDraw = true; }
void startCopy() {
  copyStage = 1; copyCount = 0; copySrcUid = ""; copyLastUid = ""; copySrc = TagInfo();
  copySay("Put the tag to copy on the reader", 0xFFFFFF); ui = UI_COPY; lastInput = millis(); needDraw = true;
  logLine("Copy mode: waiting for the original tag");
}
void copyOnTag(ReaderState& s) {
  if (copyStage == 1) {
    TagInfo t = readTag(*s.r);
    if (!t.ok) { copySay("No spool details on that tag - try another", 0xFF5050); tagSnd(600, 150); return; }
    copySrc = t; copySrcUid = s.uid; copyStage = 2; copyLastUid = "";
    logLine("Copy: original " + s.uid + " " + t.mat + " " + t.brand + " #" + t.col + (t.smId >= 0 ? " spool #" + String(t.smId) : ""));
    copySay("Got it. Take it off, put a new tag on", 0x40E060); tagSnd(2600, 60); return;
  }
  if (copyStage != 2) return;
  if (s.uid == copySrcUid) { copySay("That's the original - use a new tag", 0xFFC040); tagSnd(900, 80); return; }
  if (s.uid == copyLastUid) { copySay("Already copied - put the next tag on", 0xFFC040); return; }
  TagInfo cur = readTag(*s.r);                // protect: a tag with other spool details needs a second placing
  bool same = cur.ok && cur.mat == copySrc.mat && cur.col == copySrc.col && cur.brand == copySrc.brand && cur.smId == copySrc.smId;
  if (cfg.protect && cur.ok && !same && !(copyProtUid == s.uid && millis() < copyProtUntil)) {
    copyProtUid = s.uid; copyProtUntil = millis() + 15000;
    copySay("Tag has other data - lift & place again to overwrite", 0xFFC040); tagSnd(900, 120); return;
  }
  if (!selectAgain(s)) { copySay("Tag moved - lift & place again", 0xFFC040); s.present = false; return; }
  copySay("Writing...", 0x60C0FF); drawCopy();
  String err;
  if (writeTagData(*s.r, copySrc, copySrc.weightG, copySrc.smId, err)) {
    copyCount++; copyLastUid = s.uid; copyProtUid = "";
    logLine("Copy: written to " + s.uid + " (" + String(copyCount) + ")");
    copySay("Copied! Put the next tag on", 0x40E060); tagSnd(3000, 80);
  } else { copySay(err + " - lift & place again", 0xFF5050); tagSnd(600, 150); s.present = false; }
}
void drawCopy() {
  canvas.fillSprite(TFT_BLACK); canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::FreeSansBold9pt7b); canvas.setTextColor(TFT_ORANGE);
  canvas.drawString(copyStage == 1 ? "COPY: 1. ORIGINAL" : "COPY: 2. NEW TAGS", 120, 34);
  if (copyStage == 2) {                       // what is being copied
    uint32_t rgb = copySrc.col.length() == 6 ? hexToRgb(copySrc.col) : 0x808080;
    canvas.fillCircle(52, 76, 13, c565(rgb)); canvas.drawCircle(52, 76, 14, C_DIM);
    canvas.setTextDatum(middle_left); canvas.setFont(&fonts::FreeSansBold9pt7b); canvas.setTextColor(TFT_WHITE);
    canvas.drawString(copySrc.mat + " " + colorName(rgb), 74, 68);
    canvas.setFont(&fonts::Font2); canvas.setTextColor(C_DIM);
    String sub = copySrc.brand;
    if (copySrc.weightG >= 0) sub += (sub.length() ? "  " : "") + String(copySrc.weightG) + " g";
    if (copySrc.smId >= 0) sub += (sub.length() ? "  " : "") + String("#") + String(copySrc.smId);
    canvas.drawString(sub, 74, 88); canvas.setTextDatum(middle_center);
  } else {
    canvas.drawCircle(120, 80, 22, C_DIM); canvas.drawCircle(120, 80, 14, C_DIM);   // a tag, waiting
  }
  canvas.setFont(&fonts::FreeSansBold12pt7b); canvas.setTextColor(TFT_WHITE);
  canvas.drawString(copyStage == 2 ? String(copyCount) + (copyCount == 1 ? " copy" : " copies") : String("Waiting"), 120, 124);
  canvas.setFont(&fonts::Font2); canvas.setTextColor(c565(copyMsgCol));
  String m = copyMsg; int cut = m.length() > 26 ? m.lastIndexOf(' ', 26) : -1;
  if (cut > 0) { canvas.drawString(m.substring(0, cut), 120, 154); canvas.drawString(m.substring(cut + 1), 120, 171); }
  else canvas.drawString(m, 120, 160);
  canvas.setTextColor(C_DIM);
  canvas.drawString(copyStage == 2 ? "press: done  turn: new original" : "press: cancel", 120, 200);
  canvas.pushSprite(0, 0);
}
void handleCopy() {
  int d = encSteps();
  if (d && copyStage == 2) { copyStage = 1; copySrcUid = ""; copySay("Put the tag to copy on the reader", 0xFFFFFF); sndUi(1800, 20);
    for (auto& r : rd) { r.present = false; r.uid = ""; } }   // the tag already on the reader is read again as the original
  auto t = M5Dial.Touch.getDetail();
  if (t.wasPressed()) lastInput = millis();
  if (M5Dial.BtnA.wasClicked() || M5Dial.BtnA.wasHold() || (t.wasReleased() && abs(t.x - 120) < 70 && t.y > 100 && t.y < 190)) {
    if (copyCount) setStatus("Copied to " + String(copyCount) + (copyCount == 1 ? " tag" : " tags"), 0x40E060, 4000);
    logLine("Copy mode: done, " + String(copyCount) + " copies");
    copyStage = 0; ui = UI_HOME; needDraw = true; sndUi(2000, 40);
    for (auto& r : rd) { r.present = false; r.uid = ""; }   // so the last tag on the reader is read normally
  }
}

// ---- start-up: clear the scale, then zero it
uint32_t zeroAskUntil = 0;
void drawZero() {
  canvas.fillSprite(TFT_BLACK); canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::FreeSansBold9pt7b); canvas.setTextColor(TFT_ORANGE); canvas.drawString("Zero the scale", 120, 58);
  canvas.setFont(&fonts::Font2); canvas.setTextColor(TFT_WHITE);
  canvas.drawString("Take everything off the", 120, 88); canvas.drawString("cradle (no spool), then", 120, 106);
  canvas.drawString("press or tap to zero.", 120, 124);
  canvas.setFont(&fonts::FreeSansBold9pt7b); canvas.setTextColor(scaleOk ? 0x9CF3 : TFT_RED);
  canvas.drawString(scaleOk ? "now " + String((int)roundf(grams)) + " g" : "scale ?", 120, 154);
  canvas.setFont(&fonts::Font2); canvas.setTextColor(C_DIM);
  canvas.drawString("hold the dial to skip", 120, 184);
  canvas.pushSprite(0, 0);
}
void handleZero() {
  encSteps();
  auto t = M5Dial.Touch.getDetail();
  // zero by itself once the reading has been steady for 2 s: already ~0, or the same empty cradle as last time
  if (scaleOk && stableRef != INT_MIN && millis() - stableSince >= 2000 && millis() > 4000) {
    if (fabsf(grams) < 8.0f) { zeroedSinceBoot = true; ui = UI_HOME; needDraw = true; setStatus("Scale ready", 0x40E060, 3000); return; }
    float tol = max(25.0f, bootCradle * 0.10f);
    if (bootCradle > 0 && fabsf(grams - bootCradle) <= tol) {
      logLine("Boot zero: cradle " + String(grams, 1) + " g (remembered " + String(bootCradle, 1) + " g)");
      zeroScale(); stableRef = INT_MIN; ui = UI_HOME; needDraw = true;
      setStatus("Scale zeroed", 0x40E060, 3000); sndUi(2600, 60); return;
    }
  }
  if (M5Dial.BtnA.wasHold() || millis() > zeroAskUntil) { ui = UI_HOME; needDraw = true; setStatus("Scale not zeroed", 0xFFC040, 3000); return; }
  if (M5Dial.BtnA.wasClicked() || t.wasReleased()) {
    zeroScale(); stableRef = INT_MIN; ui = UI_HOME; needDraw = true;
    setStatus("Scale zeroed", 0x40E060, 3000); sndUi(2600, 60);
  }
}

void handleConfirm() {
  encSteps();
  auto t = M5Dial.Touch.getDetail();
  if (M5Dial.BtnA.wasHold()) { ui = confirmBack; needDraw = true; return; }
  if (M5Dial.BtnA.wasClicked() || t.wasReleased()) { if (confirmFn) confirmFn(); if (ui == UI_CONFIRM) { ui = confirmBack; needDraw = true; } }
}

void handleColor() {
  int d = encSteps(true);
  if (d) pickCursor = ((pickCursor + d) % NSW + NSW) % NSW;
  auto choose = [&]() { selSwatch = pickCursor; selRgb = SWATCHES[pickCursor].rgb; dirty = true; lastChange = millis(); pickDone(); sndUi(3200, 30); };
  if (M5Dial.BtnA.wasHold()) { pickDone(); sndUi(1800, 20); return; }
  if (M5Dial.BtnA.wasClicked()) { choose(); return; }
  auto t = M5Dial.Touch.getDetail();
  if (t.wasPressed()) lastInput = millis();
  if (t.wasReleased()) {
    lastInput = millis();
    float dx = t.x - 120, dy = t.y - 120, r = sqrtf(dx * dx + dy * dy);
    if (r < 64) { choose(); return; }
    if (r >= 90) {
      float a = atan2f(dy, dx) * RAD_TO_DEG + 90; if (a < 0) a += 360;
      pickCursor = (int)roundf(a / (360.0f / NSW)) % NSW; sndUi(5000, 10); needDraw = true;
    } else { pickDone(); sndUi(1800, 20); }
  }
  if (millis() - lastInput > 30000) goHome();
}

void handleAp() {
  encSteps();
  auto t = M5Dial.Touch.getDetail();
  if (M5Dial.BtnA.wasClicked() || M5Dial.BtnA.wasHold() || t.wasReleased()) {
    apStop(); openGroup(G_WIFI, 4); setStatus("Phone setup closed", 0xFFFFFF);
  }
}
// ---- install a firmware update (blocking, with a progress screen; restarts when done)
void drawUpd(const String& l1, const String& l2, int pct) {
  canvas.fillSprite(TFT_BLACK); canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::FreeSansBold9pt7b); canvas.setTextColor(TFT_WHITE); canvas.drawString(l1, 120, 90);
  canvas.setFont(&fonts::Font2); canvas.setTextColor(C_DIM); canvas.drawString(l2, 120, 116);
  if (pct >= 0) { canvas.drawRoundRect(40, 136, 160, 14, 7, 0x4208); canvas.fillRoundRect(42, 138, max(8, 156 * pct / 100), 10, 5, TFT_GREENYELLOW);
    canvas.drawString(String(pct) + " %", 120, 166); }
  canvas.pushSprite(0, 0);
}
// The download runs in the worker task (bigger stack), with the screen buffer freed and the web
// server stopped first, so the TLS connection has plenty of memory. Up to 3 attempts.
static volatile bool updating = false;
static void drawUpdDirect(const String& l1, const String& l2) {
  auto& D = M5Dial.Display;
  D.fillScreen(TFT_BLACK); D.setTextDatum(middle_center);
  D.setFont(&fonts::FreeSansBold9pt7b); D.setTextColor(TFT_WHITE, TFT_BLACK); D.drawString(l1, 120, 90);
  D.setFont(&fonts::Font2); D.setTextColor(C_DIM, TFT_BLACK); D.drawString(l2, 120, 116);
}
static void updProgress(int pct) {
  auto& D = M5Dial.Display;
  D.drawRoundRect(40, 136, 160, 14, 7, 0x4208); D.fillRoundRect(42, 138, max(8, 156 * pct / 100), 10, 5, TFT_GREENYELLOW);
  D.setFont(&fonts::Font2); D.setTextColor(C_DIM, TFT_BLACK); D.setTextDatum(middle_center);
  D.fillRect(90, 158, 60, 16, TFT_BLACK); D.drawString(String(pct) + " %", 120, 166);
}
void installUpdate(const String& ver, const String& url) {
  updating = true; ui = UI_UPDATING;
  if (web) web->stop();
  MDNS.end();
  canvas.deleteSprite();                                 // frees 115 KB for the TLS download
  M5Dial.Display.setBrightness(cfg.bright); screenAsleep = screenDim = false;
  drawUpdDirect("Updating to " + ver, "keep the Dial powered");
  updProgress(0);
  beep(2400, 60);
  job = SmJob(); job.type = J_INSTALL; job.str = url; job.mat = ver;
  jobPending = true;
}
// Download without HTTPUpdate: GitHub answers the asset URL with a redirect to another host, and
// following that inside one HTTPClient fails on this core. So: 1) ask github.com for the redirect,
// 2) open the real file with a fresh connection and stream it into the OTA partition.
static String memInfo() { return "heap " + String(ESP.getFreeHeap() / 1024) + "k/" + String(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) / 1024) + "k"; }
static bool downloadOnce(const String& url0, String& err) {
  String url = url0;
  for (int hop = 0; hop < 4; hop++) {                    // resolve redirects by hand
    NetworkClientSecure cl; cl.setCACertBundle(CA_BUNDLE, CA_BUNDLE_LEN); cl.setTimeout(20);
    HTTPClient h; h.useHTTP10(true); h.setTimeout(20000); h.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    h.setUserAgent(String("SpoolDial/") + FW_VERSION);
    const char* keys[] = { "Location" }; h.collectHeaders(keys, 1);
    if (!h.begin(cl, url)) { err = "bad URL"; return false; }
    int code = h.GET();
    if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
      url = h.header("Location"); h.end();
      if (!url.length()) { err = "redirect without a location"; return false; }
      continue;
    }
    if (code != 200) { err = "HTTP " + String(code) + " " + HTTPClient::errorToString(code) + " (hop " + String(hop) + ", " + memInfo() + ")"; h.end(); return false; }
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
          int pct = (int)(100LL * got / len); if (pct >= lastPct + 2 || pct == 100) { lastPct = pct; updProgress(pct); }
        }
      } else {
        if (!st->connected() || millis() - lastData > 20000) { err = "download stopped at " + String(got) + "/" + String(len); Update.abort(); h.end(); return false; }
        vTaskDelay(1);
      }
    }
    h.end();
    if (!Update.end(true)) { err = String("verify: ") + Update.errorString(); return false; }
    return true;
  }
  err = "too many redirects"; return false;
}
void runInstall(const SmJob& j, SmResult& r) {
  WiFi.setSleep(false);                                  // Wi-Fi power saving cuts download speed several times over
  for (int attempt = 1; attempt <= 3; attempt++) {
    if (downloadOnce(j.str, r.err)) { r.ok = true; return; }
    r.err = "try " + String(attempt) + ": " + r.err;
    vTaskDelay(pdMS_TO_TICKS(1500));
  }
}
void installDone(const SmResult& r) {
  if (r.ok) { prefs.remove("upderr"); drawUpdDirect("Updated to " + job.mat, "restarting..."); updProgress(100); beep(3200, 120); delay(1200); ESP.restart(); }
  updating = false;
  prefs.putString("upderr", r.err);                      // also shown on the web page
  drawUpdDirect("Update failed", "details below");        // straight to the screen, readable even if memory is short
  { auto& D = M5Dial.Display; D.setFont(&fonts::Font0); D.setTextColor(TFT_ORANGE, TFT_BLACK); D.setTextDatum(top_left);
    String e = r.err; int y = 132; while (e.length() && y < 200) { String l = e.substring(0, 30); e.remove(0, 30); D.drawString(l, 30, y); y += 11; } }
  beep(500, 300);
  delay(10000);
  if (!canvas.createSprite(240, 240)) ESP.restart();     // not enough memory back: a restart sorts it out
  if (web) web->begin();
  ui = UI_HOME; colorPrev = -1;
  setStatus("Update failed: " + r.err, 0xFF5050, 15000);
  beep(500, 300); needDraw = true;
}

