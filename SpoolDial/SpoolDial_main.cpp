// SpoolDial - M5Stack Dial v1.1 spool station
// Reads and writes OpenSpool NFC tags (the format multiACE / ACE 2 Pro reads)
// and weighs spools on an M5Stack Mini Scales unit.
//
// Hardware
//   Dial v1.1 (K130-V11)        built-in RFID reader, encoder, touch screen
//   RFID 2 Unit (U031-B)        optional, Port A (red, I2C 0x28) - the reader in the station wall
//   Mini Scales Unit (U177)     optional, Port B (or Port A through a hub), I2C 0x26
//
// Controls
//   Home: TYPE, BRAND, COLOR (+ SPOOL # when Spoolman is on), NEW (spool) and WRITE
//     turn the dial or tap to highlight; press the dial or tap again to open / read / write
//   One dial click = one step; spinning fast skips ahead in the colour ring and long lists
//   Lists and the colour ring: turn or tap to move, press or tap the middle to choose
//     hold the dial (or tap the title) to go back
//   Hold the dial on the home screen: Settings (Wi-Fi, Spoolman, phone setup, batch mode)
//   BATCH button at the top of the home screen: batch mode on/off
//   Tap the weight: zero the scale.  Hold the weight 1.5 s: save this brand's empty spool
//   Spoolman: set the spool # on screen (or NEW to create it); reading a tag that carries a
//     spool # links it; writing a tag also sends the scale weight to that spool
//
// Reading: put a tagged spool on a reader and its material/colour/brand are loaded
// so you can check or change them, then press to (re)write.

#define FW_VERSION "1.9.20"      // 1.x = beta; 2.0.0 = first release candidate; "2.1.0-beta.1" etc = betas after that
#define UPDATE_REPO "aaronzandman/SpoolDial"     // GitHub repo whose releases carry SpoolDial.bin
#include "spooldial.h"
extern const char kFwVersion[] = FW_VERSION;      // for the other .cpp files (see spooldial.h)
extern const char kUpdateRepo[] = UPDATE_REPO;

// ---------------------------------------------------------------- data (user-editable lists)
// Everything the user can change lives in Cfg (below) and is stored as JSON in NVS. NVS is not
// touched by over-the-air updates, so settings survive them; missing keys fall back to defaults.

const Swatch BUILTIN_SW[] = {      // exact values from the U1 "Filament Details" screen, in its order
  {0xFFFFFF, "White"},       {0xE0E0E0, "Light gray"},  {0x8C9099, "Gray"},        {0x000000, "Black"},
  {0x6F4C2F, "Brown"},       {0xFEE5A5, "Cream"},       {0xF4C032, "Amber"},       {0xF8F81C, "Yellow"},
  {0xBEC9A5, "Sage"},        {0x2D9E59, "Green"},       {0x39FF14, "Neon green"},  {0x1B5E20, "Dark green"},
  {0x8BD5EE, "Light blue"},  {0x4DB6AC, "Teal"},        {0x1E88E5, "Blue"},        {0x003776, "Navy"},
  {0x6C5BB1, "Violet"},      {0x8E24AA, "Purple"},      {0xD81B60, "Raspberry"},   {0xF55A7C, "Pink"},
  {0xE72F1D, "Red"},         {0xF3D6E5, "Light pink"},  {0xF78E0E, "Orange"},      {0xE65100, "Dark orange"},
};
extern const int N_BUILTIN_SW = sizeof(BUILTIN_SW) / sizeof(BUILTIN_SW[0]);

const Material DEF_MATS[] = {
  {"PLA", 190, 220}, {"PLA+", 200, 230}, {"PLA-CF", 200, 230}, {"PETG", 220, 250},
  {"PETG-CF", 230, 260}, {"ABS", 240, 270}, {"ASA", 240, 270}, {"TPU", 210, 230},
  {"PA", 260, 290}, {"PA-CF", 260, 290}, {"PC", 260, 290}, {"PVA", 190, 210}, {"HIPS", 220, 250},
};
// Typical empty 1 kg spool per brand, from SpoolmanDB (Nov 2026). Editable per brand.

const BrandDef DEF_BRANDS[] = {
  {"Generic", 0}, {"Snapmaker", 154}, {"Anycubic", 127}, {"Bambu", 250}, {"Elegoo", 154}, {"eSun", 170},
  {"Polymaker", 140}, {"Sunlu", 189}, {"Overture", 155}, {"Jayo", 120}, {"Creality", 120}, {"Kingroon", 142},
};

Cfg cfg;

// working lists (built from cfg; Spoolman can replace brands/materials while connected)
std::vector<Swatch> SWATCHES;
std::vector<Material> MATERIALS;
std::vector<String> BRANDS;

String normBrand(const String& b) {            // "Bambu Lab" -> "bambulab"; "Bambu" counts as Bambu Lab
  String o; for (char c : b) if (isalnum((unsigned char)c)) o += (char)tolower((unsigned char)c);
  if (o == "bambu") o = "bambulab";
  return o;
}
void cfgDefaults() {
  cfg = Cfg();
  for (auto& m : DEF_MATS) cfg.mats.push_back(m);
  for (auto& b : DEF_BRANDS) { cfg.brands.push_back(b.name); cfg.tares.push_back(b.tare); }
  cfg.locations = { "Drybox", "Shelf", "ACE slot 1", "ACE slot 2", "ACE slot 3", "ACE slot 4" };
}
void buildLists() {
  SWATCHES.clear();
  for (int i = 0; i < N_BUILTIN_SW; i++) {
    bool hid = false; for (auto h : cfg.hideCol) if (h == BUILTIN_SW[i].rgb) hid = true;
    if (!hid) SWATCHES.push_back(BUILTIN_SW[i]);
  }
  for (auto& c : cfg.custCol) SWATCHES.push_back(c);
  if (!cfg.colorOrder.empty()) {                         // user order first, anything not listed keeps its place after
    std::vector<Swatch> o;
    for (auto rgb : cfg.colorOrder) for (auto& sw : SWATCHES) if (sw.rgb == rgb) { o.push_back(sw); break; }
    for (auto& sw : SWATCHES) { bool in = false; for (auto& x : o) if (x.rgb == sw.rgb) in = true; if (!in) o.push_back(sw); }
    SWATCHES = o;
  }
  if (SWATCHES.empty()) SWATCHES.push_back(BUILTIN_SW[0]);
  MATERIALS = cfg.mats; if (MATERIALS.empty()) MATERIALS.push_back(DEF_MATS[0]);
  BRANDS = cfg.brands; if (BRANDS.empty()) BRANDS.push_back("Generic");
  for (size_t i = 0; i < brandCatalogCount(); i++) {  // then every other brand SpoolmanDB knows (weights built in)
    const char* name = brandCatalogName(i);
    bool have = false; String n = normBrand(name);
    for (auto& b : BRANDS) if (normBrand(b) == n) { have = true; break; }
    if (!have) BRANDS.push_back(name);
  }
}

// current selection
int selSwatch = 9;          // -1 = custom colour from a tag
uint32_t selRgb = 0x2D9E59;
int selMat = 0;             // -1 = custom material from a tag
String selMatName = "PLA";
int selBrand = 0;           // -1 = custom brand from a tag
int selSpool = -1;          // Spoolman spool id, -1 = none
float smTare = 0;             // empty-spool weight from Spoolman for selSpool (0 = unknown)
String selBrandName = "Generic";
uint32_t lastActivity = 0;
bool batch = false;

// ---------------------------------------------------------------- hardware
   // Port A (red)
      // Port B (black)

Rc522 rfidInt(RFID_ADDR, &M5.In_I2C);        // built-in reader under the screen
Rc522 rfidExt(RFID_ADDR, &M5.Ex_I2C);        // RFID 2 Unit on Port A
bool hasExt = false;
static uint8_t intVer = 0;
uint32_t seenUntil = 0;      // a tag answered (shown as a dot even if it can't be read)

// Drive the antenna harder: small 25 mm tags need every bit of field.
static void boostRf(Rc522& r) {
  r.PCD_WriteRegister(Rc522::GsNReg, 0xF8);    // max n-driver conductance (CW)
  r.PCD_WriteRegister(Rc522::CWGsPReg, 0x3F);  // max p-driver conductance (CW)
}

ScaleBus scaleBus = SB_NONE;
int curSda = -1; int curScl = -1;

Preferences prefs;
uint32_t lastChange = 0; bool dirty = false;
M5Canvas canvas(&M5Dial.Display);
uint16_t ringLut[360];

static float smooth01(float x) { x = x < 0 ? 0 : (x > 1 ? 1 : x); return x * x * (3 - 2 * x); }
static void buildRing() {
  const float seg = 360.0f / NSW;
  for (int a = 0; a < 360; a++) {
    float pos = a / seg;
    int i = (int)floorf(pos) % NSW, j = (i + 1) % NSW;
    float t = smooth01(((pos - floorf(pos)) - 0.35f) / 0.30f);   // solid 70%, blend 30%
    uint32_t c0 = SWATCHES[i].rgb, c1 = SWATCHES[j].rgb;
    // blend in linear-ish light so the transitions don't go muddy
    auto ch = [&](int sh) {
      float x0 = ((c0 >> sh) & 0xFF) / 255.0f, x1 = ((c1 >> sh) & 0xFF) / 255.0f;
      float v = sqrtf(x0 * x0 * (1 - t) + x1 * x1 * t);
      return (uint8_t)roundf(v * 255);
    };
    ringLut[a] = M5Dial.Display.color565(ch(16), ch(8), ch(0));
  }
}

// ---------------------------------------------------------------- main
#define smOn (cfg.smOn)
#define smUrl (cfg.smUrl)
void setup() {
  auto cfg5 = M5.config();
  M5Dial.begin(cfg5, true, false);
  M5Dial.BtnA.setHoldThresh(1000);
  Serial.begin(115200);
  prefs.begin("spooldial", false);
  {
    String note = prefs.getString("bootNote", "");   // why SpoolDial restarted itself, if it did
    if (note.length()) prefs.remove("bootNote");
    int rr = (int)esp_reset_reason();
    logLine("SpoolDial v" FW_VERSION " starting (reset reason " + String(rr) + (note.length() ? ", " + note : rr == ESP_RST_PANIC ? ", after a crash" : String("")) + ")");
    if (prefs.getUChar("updRetry", 0)) { prefs.remove("updRetry"); updRetryBoot = true; }
  }
  loadCfg();
  loadSel();
  loadNet();
  loadOffQ();
  canvas.setColorDepth(16);
  canvas.createSprite(240, 240);
  applyScreen(); applySound();
  buildRing();

  canvas.fillSprite(TFT_BLACK);
  canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::FreeSansBold12pt7b); canvas.setTextColor(TFT_WHITE);
  canvas.drawString(cfg.name, 120, 105);
  canvas.setFont(&fonts::Font2); canvas.setTextColor(TFT_DARKGREY);
  canvas.drawString(verLabel(), 120, 135);
  if (prefs.getString("lastfw", "") != FW_VERSION) {        // first start after an update: say so
    String prev = prefs.getString("lastfw", "");
    if (prev.length()) { canvas.setTextColor(TFT_GREENYELLOW); canvas.drawString("updated from v" + prev, 120, 156); }
    prefs.putString("lastfw", FW_VERSION);
  }
  canvas.pushSprite(0, 0);

  rfidInt.begin();
  rfidInt.PCD_SetAntennaGain(Rc522::RxGain_max);
  intVer = rfidInt.PCD_ReadRegister(Rc522::VersionReg);
  boostRf(rfidInt);
  detectHardware();
  if (hasExt) {
    exPortA();
    rfidExt.begin();
    rfidExt.PCD_SetAntennaGain(Rc522::RxGain_max);
    boostRf(rfidExt);
    rd[0].enabled = true;
  }
  WiFi.setHostname(hostName().c_str());
  netApply();
  WiFi.setSleep(false);                    // USB powered: no Wi-Fi power saving (faster web page and downloads)
  webStart();
  xTaskCreatePinnedToCore(smTask, "spoolman", 12288, nullptr, 1, nullptr, 0);
  encLast = M5Dial.Encoder.read();
  lastActivity = millis();
  char vb[48];
  if (intVer == 0x00 || intVer == 0xFF) snprintf(vb, sizeof vb, "Dial reader NOT FOUND (%02X)", intVer);
  else snprintf(vb, sizeof vb, "Reader OK%s%s", hasExt ? " +Port A" : "", scaleBus != SB_NONE ? " +scale" : "");
  setStatus(vb, (intVer == 0x00 || intVer == 0xFF) ? 0xFF5050 : 0xA0A0A0, 5000);
  bootCradle = prefs.getFloat("cradle", 0);
  if (scaleBus != SB_NONE) { ui = UI_ZERO; zeroAskUntil = millis() + 120000; needDraw = true; }   // zero (by itself if the cradle is empty)
  sndUi(2500, 40);
}

// screen dimming / sleep: any input wakes it (that input is not used for anything else)
static bool screenWake() {
  auto t = M5Dial.Touch.getDetail();
  bool input = M5Dial.Encoder.read() != encLast || t.isPressed() || t.wasReleased() || M5Dial.BtnA.isPressed() || M5Dial.BtnA.wasReleased();
  uint32_t now = millis();
  if (input) {
    lastActivity = now;
    if (screenAsleep || screenDim) {
      bool wasAsleep = screenAsleep;
      M5Dial.Display.setBrightness(cfg.bright); screenAsleep = screenDim = false; needDraw = true;
      if (wasAsleep) { encLast = M5Dial.Encoder.read(); return true; }   // swallow the waking input
    }
    return false;
  }
  uint32_t idle = (now - lastActivity) / 1000;
  if (cfg.offAfter > 0 && idle >= (uint32_t)cfg.offAfter && !screenAsleep) { M5Dial.Display.setBrightness(0); screenAsleep = true; }
  else if (cfg.dimAfter > 0 && idle >= (uint32_t)cfg.dimAfter && !screenDim && !screenAsleep) { M5Dial.Display.setBrightness(min(cfg.dimLevel, cfg.bright)); screenDim = true; }
  return false;
}

void loop() {
  M5Dial.update();
  if (ui == UI_UPDATING) { smPoll(); delay(20); return; }   // download running in the worker task
  bool swallow = screenWake();
  if (!swallow) switch (ui) {
    case UI_HOME: handleHome(); break;
    case UI_PICK_COLOR: handleColor(); break;
    case UI_AP: handleAp(); break;
    case UI_TEXT: handleText(); break;
    case UI_ADJUST: handleAdjust(); break;
    case UI_CONFIRM: handleConfirm(); break;
    case UI_ZERO: handleZero(); break;
    case UI_COPY: handleCopy(); break;
    default: handleList(); break;
  }
  if (web) web->handleClient();
  if (webRestart) { delay(300); doRestart(); }
  if (webFactory) { delay(300); doFactory(); }
  {
    uint32_t now = millis();
    static uint32_t lastMem = 0;                         // memory every hour, to spot leaks over a long run
    if (now - lastMem >= 3600000UL) { lastMem = now; logLine("Memory " + String(ESP.getFreeHeap() / 1024) + "k free, largest block " + String(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) / 1024) + "k"); }
    static bool retryQueued = false;                     // the check that failed before the restart (once: updRetryBoot stays set)
    if (updRetryBoot && !retryQueued && wifiUp() && now > 15000 && updQueue(true)) retryQueued = true;
    // planned restart: after 12 h running, at the first 30 quiet minutes, with nothing waiting to upload
    if (now > 12UL * 3600UL * 1000UL && now - lastActivity > 30UL * 60UL * 1000UL && ui == UI_HOME && offQ.empty() && !smBusy() && !resReady) {
      logLine("Planned restart after " + String(now / 3600000UL) + " h running");
      prefs.putString("bootNote", "planned restart after " + String(now / 3600000UL) + " h");
      doRestart();
    }
  }
  static uint32_t nextUpd = 60000;                       // first check a minute after start, then daily
  if (cfg.autoUpdate && wifiUp() && (int32_t)(millis() - nextUpd) > 0) { if (updQueue(false)) nextUpd = millis() + 24UL * 3600UL * 1000UL; }
  if (usingDefaultWifi && wifiUp()) { usingDefaultWifi = false; prefs.putString("ssid", wifiSsid); prefs.putString("pass", wifiPass); }
  if (webWifiChange) { webWifiChange = false; wifiTry(webNewSsid, webNewPass); setStatus("Trying " + webNewSsid + " (20 s)...", 0x60C0FF, 20000); }
  wifiTryPoll([](const String& m, uint32_t c) { setStatus(m, c, 6000); sndUi(c == 0x40E060 ? 2600 : 600, 120); });
  smPoll();
  // follow-up Spoolman jobs, one at a time
  if (smOn && !jobPending && !resReady && wifiUp()) {
    if (pendingFetch >= 0) { if (smQueue(J_FETCH, pendingFetch, "", 1, true)) pendingFetch = -1; }
    else if (pendingTag >= 0 && lastTagUid.length()) { if (smQueue(J_SETTAG, pendingTag, lastTagUid, 0, true)) pendingTag = -1; }
    else if (pendingArchive >= 0) { if (smQueue(J_ARCHIVE, pendingArchive, "", 0, true)) pendingArchive = -1; }
    else if (pendingOpened >= 0) { if (smQueue(J_SETLOC, pendingOpened, "Opened", 0, true)) pendingOpened = -1; }
    else if (!offQ.empty() && smReachable) { static uint32_t lastFlush = 0; if (millis() - lastFlush > 30000) { lastFlush = millis(); smQueue(J_FLUSH, -1, "", 0, true); } }
  }

  static uint32_t lastPoll = 0, lastScale = 0, lastTick = 0, lastNet = 0;
  // the Mini Scales can start later than the Dial: keep looking for it for 15 s after power-up
  static uint32_t lastProbe = 0;
  if (scaleBus == SB_NONE && millis() < 15000 && millis() - lastProbe > 1000) {
    lastProbe = millis(); probeScale();
    if (scaleBus != SB_NONE) { logLine("Scale found late"); if (ui == UI_HOME) { ui = UI_ZERO; zeroAskUntil = millis() + 120000; needDraw = true; } }
  }
  static int which = 0, lastG = INT_MIN;
  static bool lastStatus = false, lastFlash = false, lastSeen = false, lastUp = false;
  uint32_t now = millis();
  bool busy = now - lastInput < 600;                      // never block the UI while the user is turning/tapping
  if ((ui == UI_HOME || ui == UI_COPY) && !busy && now - lastPoll > 200) { lastPoll = now; pollReader(rd[which]); which ^= 1; }
  if (scaleBus != SB_NONE && !busy && now - lastScale > 400) {
    lastScale = now;
    bool ok = readScale(); exPortA();
    int g = (int)roundf(grams);
    if (ok != scaleOk || g != lastG) { scaleOk = ok; if (abs(g - lastG) > 20) lastActivity = now; lastG = g; if (ui == UI_HOME || ui == UI_ZERO || ui == UI_PICK_BRAND || ui == UI_EMPTY) needDraw = true;
      if (ui == UI_HOME && abs(g - stableRef) > 5 && millis() < statusUntil && !jobPending) statusUntil = 0; }   // weight moving: show it live, not an old message
    if (!ok || abs(g - stableRef) > 2) { stableRef = g; stableSince = now; }
  }
  if (aw.armed && ui == UI_HOME && !busy && !jobPending) {
    ReaderState* p = presentReader();
    if (!p || p->uid != aw.uid) aw.armed = false;                    // tag taken away before it settled
    else if (scaleOk && grams > awPadBar(awTare()) && now - stableSince >= 3000 && now - aw.at >= 1500) { aw.armed = false; autoWeighNow(*p); }
  }
  // auto-zero: an empty cradle (no tag) that has sat still for 10 s reading a few grams gets zeroed quietly
  static uint32_t lastAutoZero = 0;
  if (cfg.autoZero && scaleBus != SB_NONE && scaleOk && ui == UI_HOME && !busy && !presentReader()
      && fabsf(grams) >= 0.5f && fabsf(grams) < 8.0f && stableRef != INT_MIN && now - stableSince >= 10000 && now - lastAutoZero >= 30000) {
    lastAutoZero = now; logLine("Auto-zero (" + String(grams, 1) + " g drift)"); zeroScale(); needDraw = true;
  }
  if (ui == UI_SCAN && scanN < 0) {
    int k = WiFi.scanComplete();
    if (k >= 0) { scanN = min(k, MAX_SCAN); for (int i = 0; i < scanN; i++) scanSsid[i] = WiFi.SSID(i); WiFi.scanDelete(); needDraw = true; }
    else if (k == WIFI_SCAN_FAILED) { scanN = 0; needDraw = true; }
  }
  if (now - lastNet > 1000) {
    lastNet = now;
    bool up = wifiUp();
    if (up != lastUp) {
      lastUp = up; needDraw = true;
      logLine(up ? "Wi-Fi connected to " + WiFi.SSID() + ", " + WiFi.localIP().toString() : String("Wi-Fi lost"));
      if (up) { MDNS.end(); if (MDNS.begin(hostName().c_str())) MDNS.addService("http", "tcp", 80);
                if (smOn) { smQueue(J_PING, -1, "", 0, true); if (cfg.smLists || cfg.smTares) pendingLists = true; } }
    }
    if (ui == UI_AP || ui == UI_SETGRP) needDraw = true;
    static uint16_t lastWc = 0; uint16_t wc = wifiColor(); if (wc != lastWc) { lastWc = wc; needDraw = true; }
  }
  if (pendingLists && smOn && !jobPending && !resReady && wifiUp()) { if (smQueue(J_LISTS, -1, "", 0, true)) pendingLists = false; }
  static uint32_t lastBlink = 0;
  if (ui == UI_HOME && now - lastBlink >= 500 && (wifiColor() == WIFI_YELLOW || (smOn && smColor() == WIFI_YELLOW))) { lastBlink = now; needDraw = true; }
  static uint16_t lastSc = 0; if (smOn && ui == UI_HOME) { uint16_t sc = smColor(); if (sc != lastSc) { lastSc = sc; needDraw = true; } }
  bool st = now < statusUntil, fl = now < flashUntil, se = now < seenUntil;
  if (st != lastStatus || fl != lastFlash || se != lastSeen) { lastStatus = st; lastFlash = fl; lastSeen = se; needDraw = true; }
  if (dirty && now - lastChange > 3000) { saveSel(); dirty = false; }
  if (needDraw && !screenAsleep && now - lastTick > 16) {
    lastTick = now; needDraw = false;
    switch (ui) {
      case UI_HOME: drawHome(); break;
      case UI_PICK_COLOR: drawColor(); break;
      case UI_AP: drawAp(); break;
      case UI_TEXT: drawText(); break;
      case UI_ADJUST: drawAdjust(); break;
      case UI_CONFIRM: drawConfirm(); break;
      case UI_ZERO: drawZero(); break;
      case UI_COPY: drawCopy(); break;
      default: drawList(); break;
    }
  }
}
