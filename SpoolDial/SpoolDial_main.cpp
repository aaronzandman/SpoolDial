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

#include <Arduino.h>
#include <M5Dial.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <ESPmDNS.h>
#include <NetworkClientSecure.h>
#include <HTTPUpdate.h>
#include <Update.h>
#include <vector>
#include "ca_bundle.h"
#define DEFAULT_WIFI_SSID ""                 // no built-in network: set it with Phone setup
#define DEFAULT_WIFI_PASS ""
#include "Rc522.h"
#include "brand_catalog.h"                   // empty-spool weights of 76 brands (SpoolmanDB, MIT)
#include <mbedtls/md.h>                      // HMAC-SHA256 for Snapmaker tag keys

#define FW_VERSION "1.9.16"      // 1.x = beta; 2.0.0 = first release candidate; "2.1.0-beta.1" etc = betas after that
#define UPDATE_REPO "aaronzandman/SpoolDial"     // GitHub repo whose releases carry SpoolDial.bin

// ---------------------------------------------------------------- data (user-editable lists)
// Everything the user can change lives in Cfg (below) and is stored as JSON in NVS. NVS is not
// touched by over-the-air updates, so settings survive them; missing keys fall back to defaults.
struct Swatch { uint32_t rgb; String name; };
static const Swatch BUILTIN_SW[] = {      // exact values from the U1 "Filament Details" screen, in its order
  {0xFFFFFF, "White"},       {0xE0E0E0, "Light gray"},  {0x8C9099, "Gray"},        {0x000000, "Black"},
  {0x6F4C2F, "Brown"},       {0xFEE5A5, "Cream"},       {0xF4C032, "Amber"},       {0xF8F81C, "Yellow"},
  {0xBEC9A5, "Sage"},        {0x2D9E59, "Green"},       {0x39FF14, "Neon green"},  {0x1B5E20, "Dark green"},
  {0x8BD5EE, "Light blue"},  {0x4DB6AC, "Teal"},        {0x1E88E5, "Blue"},        {0x003776, "Navy"},
  {0x6C5BB1, "Violet"},      {0x8E24AA, "Purple"},      {0xD81B60, "Raspberry"},   {0xF55A7C, "Pink"},
  {0xE72F1D, "Red"},         {0xF3D6E5, "Light pink"},  {0xF78E0E, "Orange"},      {0xE65100, "Dark orange"},
};
static const int N_BUILTIN_SW = sizeof(BUILTIN_SW) / sizeof(BUILTIN_SW[0]);

struct Material { String name; int tmin; int tmax; };
static const Material DEF_MATS[] = {
  {"PLA", 190, 220}, {"PLA+", 200, 230}, {"PLA-CF", 200, 230}, {"PETG", 220, 250},
  {"PETG-CF", 230, 260}, {"ABS", 240, 270}, {"ASA", 240, 270}, {"TPU", 210, 230},
  {"PA", 260, 290}, {"PA-CF", 260, 290}, {"PC", 260, 290}, {"PVA", 190, 210}, {"HIPS", 220, 250},
};
// Typical empty 1 kg spool per brand, from SpoolmanDB (Nov 2026). Editable per brand.
struct BrandDef { const char* name; float tare; };
static const BrandDef DEF_BRANDS[] = {
  {"Generic", 0}, {"Snapmaker", 154}, {"Anycubic", 127}, {"Bambu", 250}, {"Elegoo", 154}, {"eSun", 170},
  {"Polymaker", 140}, {"Sunlu", 189}, {"Overture", 155}, {"Jayo", 120}, {"Creality", 120}, {"Kingroon", 142},
};

struct Cfg {
  String name = "SpoolDial";
  // screen
  int bright = 160, dimLevel = 25, dimAfter = 60, offAfter = 900; bool rot180 = false;
  // sound
  bool sound = true; int vol = 128; bool clkDial = true, clkTouch = true, sndTag = true;
  // defaults
  bool startDefaults = false; String defMat = "PLA", defBrand = "Generic"; uint32_t defRgb = 0x2D9E59;
  bool readReplace = true;
  bool autoZero = true;                     // quietly zero small drift on an empty cradle
  // tags
  bool autoRead = true, autoWeigh = true, wWeight = true, wSpool = true, wTemps = true, protect = false, batch = false;
  // scale
  int unit = 0; float cal = 1.0f; int fullNet = 1000;       // unit: 0 g, 1 kg, 2 %
  // spoolman
  bool smOn = false; String smUrl = "http://"; bool smAutoSend = true, smArchivedNew = false, smTagField = true;
  bool smLists = false, smTares = false; String smLocation = ""; int smMismatch = 50, smArchiveBelow = 0;
  bool smLabel = true;                      // new spools are flagged "needs label" in Spoolman
  // updates / security
  bool autoUpdate = true; bool beta = false; String webPass = "", apPass = "spooldial";
  // lists
  std::vector<Material> mats; std::vector<String> brands; std::vector<float> tares;   // tares[i] for brands[i]
  std::vector<uint32_t> hideCol; std::vector<Swatch> custCol; std::vector<String> locations;
  std::vector<uint32_t> colorOrder;                       // the user's order of the colours (empty = default)
};
static Cfg cfg;

// working lists (built from cfg; Spoolman can replace brands/materials while connected)
static std::vector<Swatch> SWATCHES;
static std::vector<Material> MATERIALS;
static std::vector<String> BRANDS;
#define NSW ((int)SWATCHES.size())
#define NMAT ((int)MATERIALS.size())
#define NBRAND ((int)BRANDS.size())

static String normBrand(const String& b) {            // "Bambu Lab" -> "bambulab"; "Bambu" counts as Bambu Lab
  String o; for (char c : b) if (isalnum((unsigned char)c)) o += (char)tolower((unsigned char)c);
  if (o == "bambu") o = "bambulab";
  return o;
}
static void cfgDefaults() {
  cfg = Cfg();
  for (auto& m : DEF_MATS) cfg.mats.push_back(m);
  for (auto& b : DEF_BRANDS) { cfg.brands.push_back(b.name); cfg.tares.push_back(b.tare); }
  cfg.locations = { "Drybox", "Shelf", "ACE slot 1", "ACE slot 2", "ACE slot 3", "ACE slot 4" };
}
static void buildLists() {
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
  for (auto& c : BRAND_CATALOG) {                       // then every other brand SpoolmanDB knows (weights built in)
    bool have = false; String n = normBrand(c.name);
    for (auto& b : BRANDS) if (normBrand(b) == n) { have = true; break; }
    if (!have) BRANDS.push_back(c.name);
  }
}

// current selection
static int      selSwatch = 9;          // -1 = custom colour from a tag
static uint32_t selRgb = 0x2D9E59;
static int      selMat = 0;             // -1 = custom material from a tag
static String   selMatName = "PLA";
static int      selBrand = 0;           // -1 = custom brand from a tag
static int      selSpool = -1;          // Spoolman spool id, -1 = none
static float    smTare = 0;             // empty-spool weight from Spoolman for selSpool (0 = unknown)
static String   selBrandName = "Generic";
static uint32_t lastActivity = 0;
static bool     batch = false;

// ---------------------------------------------------------------- hardware
static const int PA_SDA = 13, PA_SCL = 15;   // Port A (red)
static const int PB_P1 = 1,  PB_P2 = 2;      // Port B (black)
static const uint8_t SCALE_ADDR = 0x26, RFID_ADDR = 0x28;

Rc522 rfidInt(RFID_ADDR, &M5.In_I2C);        // built-in reader under the screen
Rc522 rfidExt(RFID_ADDR, &M5.Ex_I2C);        // RFID 2 Unit on Port A
static bool hasExt = false;
static uint8_t intVer = 0;
static uint32_t seenUntil = 0;      // a tag answered (shown as a dot even if it can't be read)

// Drive the antenna harder: small 25 mm tags need every bit of field.
static void boostRf(Rc522& r) {
  r.PCD_WriteRegister(Rc522::GsNReg, 0xF8);    // max n-driver conductance (CW)
  r.PCD_WriteRegister(Rc522::CWGsPReg, 0x3F);  // max p-driver conductance (CW)
}

enum ScaleBus { SB_NONE, SB_A, SB_B12, SB_B21 };
static ScaleBus scaleBus = SB_NONE;
static int curSda = -1, curScl = -1;

static Preferences prefs;
static uint32_t lastChange = 0; static bool dirty = false;
static M5Canvas canvas(&M5Dial.Display);
static uint16_t ringLut[360];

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

// ---------------------------------------------------------------- helpers
static uint16_t c565(uint32_t rgb) { return M5Dial.Display.color565((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF); }
static float lum(uint32_t rgb) {
  return (0.299f * ((rgb >> 16) & 0xFF) + 0.587f * ((rgb >> 8) & 0xFF) + 0.114f * (rgb & 0xFF)) / 255.0f;
}
static String hex6(uint32_t rgb) { char b[8]; snprintf(b, sizeof b, "%06X", (unsigned)(rgb & 0xFFFFFF)); return String(b); }

static int nearestSwatch(uint32_t rgb) {
  int best = 0; long bd = LONG_MAX;
  for (int i = 0; i < NSW; i++) {
    long dr = (long)((rgb >> 16) & 0xFF) - ((SWATCHES[i].rgb >> 16) & 0xFF);
    long dg = (long)((rgb >> 8) & 0xFF) - ((SWATCHES[i].rgb >> 8) & 0xFF);
    long db = (long)(rgb & 0xFF) - (SWATCHES[i].rgb & 0xFF);
    long d = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
    if (d < bd) { bd = d; best = i; }
  }
  return best;
}

static String colorName(uint32_t rgb) {
  for (int i = 0; i < NSW; i++) if (SWATCHES[i].rgb == rgb) return SWATCHES[i].name;
  float r = ((rgb >> 16) & 0xFF) / 255.f, g = ((rgb >> 8) & 0xFF) / 255.f, b = (rgb & 0xFF) / 255.f;
  float mx = max(r, max(g, b)), mn = min(r, min(g, b)), l = (mx + mn) / 2, d = mx - mn;
  float sat = d == 0 ? 0 : d / (1 - fabsf(2 * l - 1));
  float hue = 0;
  if (d) {
    if (mx == r) hue = 60 * fmodf((g - b) / d, 6);
    else if (mx == g) hue = 60 * ((b - r) / d + 2);
    else hue = 60 * ((r - g) / d + 4);
    if (hue < 0) hue += 360;
  }
  if (l < 0.1) return "Black";
  if (l > 0.93) return "White";
  if (sat < 0.15) return l < 0.35 ? "Dark gray" : (l > 0.7 ? "Light gray" : "Gray");
  String k;
  if (hue < 15 || hue >= 345) k = "red";
  else if (hue < 40) k = l < 0.35 ? "brown" : "orange";
  else if (hue < 68) k = l < 0.3 ? "brown" : "yellow";
  else if (hue < 165) k = "green";
  else if (hue < 195) k = "turquoise";
  else if (hue < 255) k = "blue";
  else if (hue < 290) k = "purple";
  else k = "pink";
  if ((k == "orange" || k == "yellow") && l > 0.72 && sat < 0.6) k = "beige";
  if (k == "red" && l > 0.65) k = "pink";
  String cap = k; cap.setCharAt(0, toupper(cap[0]));
  if (k == "brown" || k == "beige") return cap;
  if (l < 0.3) return "Dark " + k;
  if (l > 0.72 && k != "pink") return "Light " + k;
  return cap;
}

static void beep(int f, int ms) { if (cfg.sound && cfg.clkTouch) M5Dial.Speaker.tone(f, ms); }
static void tagSnd(int f, int ms) { if (cfg.sound && cfg.sndTag) M5Dial.Speaker.tone(f, ms); }

// status line
static String statusText = "";
static uint32_t statusColor = 0xFFFFFF;
static uint32_t statusUntil = 0;
static uint32_t flashColor = 0, flashUntil = 0;
static bool needDraw = true;              // redraw only when something changed
// live log: the last LOG_N lines, shown on the web page (Live log) and on the serial port
#define LOG_N 80
static String logBuf[LOG_N]; static int logHead = 0, logCount = 0; static uint32_t logSeq = 0;
static void logLine(const String& m) {
  uint32_t t = millis() / 1000; char ts[16];
  snprintf(ts, sizeof ts, "%02lu:%02lu:%02lu ", (unsigned long)(t / 3600), (unsigned long)(t / 60 % 60), (unsigned long)(t % 60));
  logBuf[logHead] = String(ts) + m; logHead = (logHead + 1) % LOG_N; if (logCount < LOG_N) logCount++; logSeq++;
  Serial.println(logBuf[(logHead + LOG_N - 1) % LOG_N]);
}
static void setStatus(const String& s, uint32_t col, uint32_t ms = 3000) {
  if (s != statusText || millis() >= statusUntil) logLine(s);
  statusText = s; statusColor = col; statusUntil = millis() + ms; needDraw = true;
}
static void flash(uint32_t col, uint32_t ms = 700) { flashColor = col; flashUntil = millis() + ms; needDraw = true; }

// ---------------------------------------------------------------- I2C / scale
static bool exUse(int sda, int scl) {
  if (sda == curSda && scl == curScl) return true;
  M5.Ex_I2C.release();
  bool ok = M5.Ex_I2C.begin(I2C_NUM_0, sda, scl);
  curSda = sda; curScl = scl;
  return ok;
}
static bool exPortA() { return exUse(PA_SDA, PA_SCL); }
static bool scaleSelect() {
  switch (scaleBus) {
    case SB_A:   return exUse(PA_SDA, PA_SCL);
    case SB_B12: return exUse(PB_P1, PB_P2);
    case SB_B21: return exUse(PB_P2, PB_P1);
    default: return false;
  }
}
static bool probe(uint8_t addr) { return M5.Ex_I2C.scanID(addr, 100000); }

static void probeScale() {
  if (probe(SCALE_ADDR)) scaleBus = SB_A;
  else if (exUse(PB_P1, PB_P2) && probe(SCALE_ADDR)) scaleBus = SB_B12;
  else if (exUse(PB_P2, PB_P1) && probe(SCALE_ADDR)) scaleBus = SB_B21;
  else scaleBus = SB_NONE;
  exPortA();
}
static void detectHardware() {
  exPortA();
  hasExt = probe(RFID_ADDR);
  if (probe(SCALE_ADDR)) scaleBus = SB_A;
  else if (exUse(PB_P1, PB_P2) && probe(SCALE_ADDR)) scaleBus = SB_B12;
  else if (exUse(PB_P2, PB_P1) && probe(SCALE_ADDR)) scaleBus = SB_B21;
  else scaleBus = SB_NONE;
  exPortA();
}
static bool scaleOk = false;
static float grams = 0, gramsRaw = 0;     // grams = raw * calibration factor
static bool readScale() {
  if (scaleBus == SB_NONE || !scaleSelect()) return false;
  uint8_t d[4];
  bool ok = M5.Ex_I2C.readRegister(SCALE_ADDR, 0x10, d, 4, 400000);
  if (ok) { float f; memcpy(&f, d, 4); if (isfinite(f)) { gramsRaw = f; grams = f * cfg.cal; } else ok = false; }
  return ok;
}
// Boot zero: the Mini Scales starts each power-up reading the empty cradle's weight. The first zero after
// power-up remembers that reading ("cradle"), so the next boot can zero by itself when it sees the same weight.
static float bootCradle = 0;              // remembered empty-cradle reading at power-up (0 = not known yet)
static bool zeroedSinceBoot = false;
static void zeroScale() {
  if (scaleBus == SB_NONE || !scaleSelect()) return;
  if (!zeroedSinceBoot && scaleOk && fabsf(grams) > 8.0f && fabsf(grams) < 3000.0f) {
    bootCradle = grams; prefs.putFloat("cradle", grams);
  }
  zeroedSinceBoot = true;
  uint8_t one = 1;
  M5.Ex_I2C.writeRegister(SCALE_ADDR, 0x50, &one, 1, 400000);
}

// empty-spool weights, by brand name (user table; Spoolman's vendor weights when that option is on)
static void saveCfg(); static float curTare();
static std::vector<String> smVendorName; static std::vector<float> smVendorTare;
static float catalogTare(const String& b) {
  String n = normBrand(b); if (!n.length()) return 0;
  for (auto& c : BRAND_CATALOG) if (normBrand(c.name) == n) return c.g;
  return 0;
}
static float tareForName(const String& b) {
  if (cfg.smTares) for (size_t i = 0; i < smVendorName.size(); i++) if (smVendorName[i].equalsIgnoreCase(b) && smVendorTare[i] > 0) return smVendorTare[i];
  for (size_t i = 0; i < cfg.brands.size(); i++) if (cfg.brands[i].equalsIgnoreCase(b) && cfg.tares[i] > 0) return cfg.tares[i];
  return catalogTare(b);                             // not set by the user: the usual weight from SpoolmanDB
}
static float tareFor(int) { return tareForName(selBrandName); }
static bool tareIsLearned(int) { return tareForName(selBrandName) > 0; }
static void setTare(int, float g) {
  for (size_t i = 0; i < cfg.brands.size(); i++) if (cfg.brands[i].equalsIgnoreCase(selBrandName)) { cfg.tares[i] = g; saveCfg(); return; }
  cfg.brands.push_back(selBrandName); cfg.tares.push_back(g); saveCfg();
}
// ---------------------------------------------------------------- NFC / OpenSpool
static int lastWrittenG = -1;
struct TagInfo { bool ok; String mat, col, brand; String uid; String err; int weightG = -1; int smId = -1; int tmin = 0, tmax = 0; bool readOnly = false; String note; };

static String uidStr(const Rc522::Uid& u) {
  String s; char b[4];
  for (byte i = 0; i < u.size; i++) { snprintf(b, sizeof b, "%02X", u.uidByte[i]); s += b; }
  return s;
}

// read user pages 4.. into buf (len bytes, multiple of 16)
static bool readPages(Rc522& r, int first, uint8_t* buf, int len) {
  for (int off = 0; off < len; off += 16) {
    byte tmp[18]; byte sz = sizeof tmp;
    if (r.MIFARE_Read(first + off / 4, tmp, &sz) != Rc522::STATUS_OK) return false;
    memcpy(buf + off, tmp, 16);
  }
  return true;
}

static int ccBytes(Rc522& r) {        // NDEF data area from the capability container
  byte tmp[18]; byte sz = sizeof tmp;
  if (r.MIFARE_Read(3, tmp, &sz) != Rc522::STATUS_OK) return -1;
  if (tmp[0] != 0xE1) return 0;
  return tmp[2] * 8;
}

static TagInfo decodeOpenSpool(const uint8_t* d, int n) {
  TagInfo t; t.ok = false;
  int i = 0;
  while (i < n) {
    uint8_t ty = d[i];
    if (ty == 0x00) { i++; continue; }
    if (ty == 0x03) break;
    if (ty == 0xFE) { t.err = "Empty tag"; return t; }
    if ((ty == 0x01 || ty == 0x02) && i + 1 < n) { i += 2 + d[i + 1]; continue; }
    t.err = "Not OpenSpool"; return t;
  }
  if (i + 2 >= n) { t.err = "Empty tag"; return t; }
  int ln = d[i + 1], p = i + 2;
  if (ln == 0xFF) { ln = (d[i + 2] << 8) | d[i + 3]; p = i + 4; }
  if (ln == 0) { t.err = "Empty tag"; return t; }
  if (p + ln > n) { t.err = "Tag data cut off"; return t; }
  const uint8_t* m = d + p;
  uint8_t hdr = m[0], tl = m[1];
  uint32_t pl; int off;
  if (hdr & 0x10) { pl = m[2]; off = 3; } else { pl = (m[2] << 24) | (m[3] << 16) | (m[4] << 8) | m[5]; off = 6; }
  if ((int)(off + tl + pl) > ln) { t.err = "Tag data cut off"; return t; }
  if (tl != 16 || memcmp(m + off, "application/json", 16) != 0) { t.err = "Not OpenSpool"; return t; }
  off += tl;
  JsonDocument j;
  if (deserializeJson(j, (const char*)(m + off), pl)) { t.err = "Bad tag data"; return t; }
  String proto = j["protocol"] | "";
  proto.toLowerCase();
  if (proto != "openspool") { t.err = "Not OpenSpool"; return t; }
  t.mat = String((const char*)(j["type"] | "")); t.mat.trim();
  t.col = String((const char*)(j["color_hex"] | "")); t.col.replace("#", ""); t.col.toUpperCase();
  t.brand = String((const char*)(j["brand"] | "")); t.brand.trim();
  if (!j["weight_g"].isNull()) t.weightG = j["weight_g"].as<int>();   // SpoolDial extras (others ignore them)
  if (!j["spoolman_id"].isNull()) t.smId = j["spoolman_id"].as<int>();
  auto num = [](JsonVariant v) { return v.is<const char*>() ? String(v.as<const char*>()).toInt() : v.as<int>(); };
  t.tmin = num(j["min_temp"]); t.tmax = num(j["max_temp"]);
  t.ok = true;
  return t;
}

static int encodeOpenSpool(uint8_t* out, int cap, const String& mat, const String& col,
                           const String& brand, int tmin, int tmax, int weightG = -1, int smId = -1) {
  JsonDocument j;
  j["protocol"] = "openspool"; j["version"] = "1.0";
  j["type"] = mat; j["color_hex"] = col; j["brand"] = brand;
  if (tmin > 0) j["min_temp"] = String(tmin);
  if (tmax > 0) j["max_temp"] = String(tmax);
  if (weightG >= 0) j["weight_g"] = weightG;
  if (smId >= 0) j["spoolman_id"] = smId;
  char payload[200];
  size_t pl = serializeJson(j, payload, sizeof payload);
  const char* typ = "application/json";
  int recLen = 3 + 16 + pl;
  int n = 0;
  if (recLen >= 0xFF || pl > 255) return -1;
  int total = 2 + recLen + 1;
  total = (total + 3) & ~3;
  if (total > cap) return -1;
  memset(out, 0, total);
  out[n++] = 0x03; out[n++] = recLen;
  out[n++] = 0xD2; out[n++] = 16; out[n++] = pl;
  memcpy(out + n, typ, 16); n += 16;
  memcpy(out + n, payload, pl); n += pl;
  out[n++] = 0xFE;
  return total;
}

// is it an NTAG / Ultralight-type tag (SAK 0x00)?
static bool isNtag(Rc522& r) { return r.uid.sak == 0x00; }

// Snapmaker U1 factory spools: MIFARE Classic 1K. Each sector's key A is derived from the 4-byte UID
// with HKDF-SHA256 (salt "Snapmaker_qwertyuiop[,.;]", info "key_a_<sector>"), first 6 bytes.
// Read-only here: the data is signed by Snapmaker, so it can't be rewritten.
static void hmac256(const uint8_t* key, size_t kl, const uint8_t* msg, size_t ml, uint8_t out[32]) {
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, kl, msg, ml, out);
}
static void snapKeyA(const uint8_t uid[4], int sector, uint8_t key[6]) {
  static const char SALT[] = "Snapmaker_qwertyuiop[,.;]";
  uint8_t prk[32], okm[32], info[16];
  hmac256((const uint8_t*)SALT, sizeof SALT - 1, uid, 4, prk);
  int n = snprintf((char*)info, sizeof info - 1, "key_a_%d", sector); info[n++] = 0x01;
  hmac256(prk, 32, info, n, okm);
  memcpy(key, okm, 6);
}
static const char* snapMain(int v) { static const char* M[] = { "", "PLA", "PETG", "ABS", "TPU", "PVA" }; return v >= 1 && v <= 5 ? M[v] : ""; }
static const char* snapSub(int v) {
  static const char* S[] = { "", "Basic", "Matte", "SnapSpeed", "Silk", "Support", "HF", "95A", "95A HF" };
  return v >= 1 && v <= 8 ? S[v] : "";
}
static TagInfo readSnapmaker(Rc522& r) {
  TagInfo t; t.ok = false; t.uid = uidStr(r.uid); t.readOnly = true;
  if (r.uid.size != 4) { t.err = "Unknown MIFARE tag"; return t; }
  uint8_t d[192]; memset(d, 0, sizeof d);              // sectors 0-2, data blocks only (trailers left 0)
  bool ok = true;
  for (int sec = 0; sec < 3 && ok; sec++) {
    Rc522::MIFARE_Key k; snapKeyA(r.uid.uidByte, sec, k.keyByte);
    if (r.PCD_Authenticate(Rc522::PICC_CMD_MF_AUTH_KEY_A, sec * 4 + 3, &k, &r.uid) != Rc522::STATUS_OK) { ok = false; break; }
    for (int b = 0; b < 3; b++) {
      byte tmp[18]; byte sz = sizeof tmp;
      if (r.MIFARE_Read(sec * 4 + b, tmp, &sz) != Rc522::STATUS_OK) { ok = false; break; }
      memcpy(d + sec * 64 + b * 16, tmp, 16);
    }
  }
  r.PCD_StopCrypto1();
  if (!ok) { t.err = "MIFARE tag, not a Snapmaker spool (or moved)"; return t; }
  auto u16 = [&](int o) { return (int)(d[o] | (d[o + 1] << 8)); };
  char vendor[17] = {0}; memcpy(vendor, d + 16, 16);
  const char* mainT = snapMain(u16(66));
  if (!*mainT) { t.err = "Snapmaker tag: unknown material " + String(u16(66)); return t; }
  t.mat = mainT; t.brand = vendor[0] ? String(vendor) : String("Snapmaker");
  char hx[7]; snprintf(hx, sizeof hx, "%02X%02X%02X", d[80], d[81], d[82]); t.col = hx;
  t.tmax = u16(148); t.tmin = u16(150);
  if (t.tmin > t.tmax) { int x = t.tmin; t.tmin = t.tmax; t.tmax = x; }
  const char* sub = snapSub(u16(68));
  t.note = String(sub) + (u16(130) > 0 ? String(*sub ? ", " : "") + String(u16(130)) + " g spool" : String(""));
  t.ok = true;                                          // weight on the tag is the full spool, not what is left: not used
  return t;
}

static TagInfo readTag(Rc522& r) {
  TagInfo t; t.ok = false; t.uid = uidStr(r.uid);
  if (r.uid.sak == 0x08 || r.uid.sak == 0x18) return readSnapmaker(r);   // MIFARE Classic: Snapmaker factory spool
  if (!isNtag(r)) { t.err = "Not an NTAG tag"; return t; }
  // read only as far as the NDEF message goes (NTAG213 has just 144 bytes)
  uint8_t buf[256];
  if (!readPages(r, 4, buf, 16)) { t.err = "Read failed - hold still"; return t; }
  int need = 16;
  for (int i = 0; i < 12; i++) {
    if (buf[i] == 0x00) continue;
    if (buf[i] == 0x03) {
      int len = buf[i + 1], hdr = 2;
      if (len == 0xFF) { len = (buf[i + 2] << 8) | buf[i + 3]; hdr = 4; }
      need = i + hdr + len + 1;
    }
    break;
  }
  need = ((min(need, (int)sizeof buf) + 15) / 16) * 16;
  if (need > 16 && !readPages(r, 8, buf + 16, need - 16)) { t.err = "Read failed - hold still"; return t; }
  TagInfo d = decodeOpenSpool(buf, need);
  d.uid = t.uid;
  return d;
}

static String curMatTemps(int& tmin, int& tmax) {
  tmin = tmax = 0;
  if (selMat >= 0 && cfg.wTemps) { tmin = MATERIALS[selMat].tmin; tmax = MATERIALS[selMat].tmax; }
  return selMatName;
}

static bool writeTag(Rc522& r, String& err) {
  if (!isNtag(r)) { err = "Not an NTAG tag"; return false; }
  int cap = ccBytes(r);
  if (cap < 0) { err = "Read failed - hold still"; return false; }
  if (cap == 0) { err = "Tag not NDEF formatted"; return false; }
  int tmin, tmax;
  String mat = curMatTemps(tmin, tmax);
  uint8_t data[220];
  // remaining filament, when a spool is on the scale and we know its empty weight
  int wg = -1;
  float t0 = curTare();
  if (cfg.wWeight && scaleBus != SB_NONE && scaleOk && t0 > 0 && grams > t0 + 2) wg = (int)roundf(grams - t0);
  int sid = cfg.wSpool ? selSpool : -1;
  lastWrittenG = wg;
  int n = encodeOpenSpool(data, min(cap, (int)sizeof data), mat, hex6(selRgb), selBrandName, tmin, tmax, wg, sid);
  if (n < 0 && wg >= 0) {   // NTAG213 is tight: drop the weight, then the Spoolman id, before giving up
    lastWrittenG = -1;
    n = encodeOpenSpool(data, min(cap, (int)sizeof data), mat, hex6(selRgb), selBrandName, tmin, tmax, -1, sid);
  }
  if (n < 0 && sid >= 0)
    n = encodeOpenSpool(data, min(cap, (int)sizeof data), mat, hex6(selRgb), selBrandName, tmin, tmax);
  if (n < 0) { err = "Tag too small"; return false; }
  for (int off = 0; off < n; off += 4) {
    if (r.MIFARE_Ultralight_Write(4 + off / 4, data + off, 4) != Rc522::STATUS_OK) {
      err = "Write failed - hold still"; return false;
    }
  }
  // verify
  uint8_t back[224]; int vl = ((n + 15) / 16) * 16;
  if (vl > (int)sizeof back) vl = sizeof back;
  if (!readPages(r, 4, back, vl)) { err = "Verify read failed"; return false; }
  TagInfo v = decodeOpenSpool(back, vl);
  if (!v.ok || v.mat != mat || v.col != hex6(selRgb)) { err = "Verify failed"; return false; }
  return true;
}

// presence tracking per reader
struct ReaderState { Rc522* r; bool present; String uid; int misses; bool enabled; };
static ReaderState rd[2] = { {&rfidExt, false, "", 0, false}, {&rfidInt, false, "", 0, true} };

static void applyTag(const TagInfo& t) {
  // material
  selMat = -1; selMatName = t.mat.length() ? t.mat : "PLA";
  for (int i = 0; i < NMAT; i++) if (t.mat.equalsIgnoreCase(MATERIALS[i].name)) { selMat = i; selMatName = MATERIALS[i].name; }
  // colour
  if (t.col.length() == 6) {
    selRgb = strtoul(t.col.c_str(), nullptr, 16);
    selSwatch = -1;
    for (int i = 0; i < NSW; i++) if (SWATCHES[i].rgb == selRgb) selSwatch = i;
  }
  // brand
  selBrand = -1; selBrandName = t.brand.length() ? t.brand : "Generic";
  for (int i = 0; i < NBRAND; i++) if (t.brand.equalsIgnoreCase(BRANDS[i])) { selBrand = i; selBrandName = BRANDS[i]; }
}

// the last three different spools read (newest first) - NEW offers them as a starting point
static TagInfo recentTags[3]; static int nRecent = 0;
// reusing a tag: the spool it belonged to (archived when the new spool is made, unless it already is)
static int reuseOld = -1; static bool reuseOldArchived = false;
static void rememberTag(const TagInfo& t) {
  if (!t.ok) return;
  int at = nRecent;                                     // already in the list? move it to the front
  for (int i = 0; i < nRecent; i++) if (recentTags[i].uid == t.uid) { at = i; break; }
  if (at == nRecent && nRecent < 3) nRecent++;
  if (at >= 3) at = 2;
  for (int i = at; i > 0; i--) recentTags[i] = recentTags[i - 1];
  recentTags[0] = t;
}

static bool lastWriteOk = false;
static void doWrite(ReaderState& s) {
  String err;
  bool ok = writeTag(*s.r, err);
  lastWriteOk = ok;
  if (ok) {
    setStatus("Written  " + selMatName + " " + colorName(selRgb) +
              (lastWrittenG >= 0 ? "  " + String(lastWrittenG) + " g" : ""), 0x40E060);
    flash(0x40E060); tagSnd(2400, 60); delay(70); tagSnd(3200, 90);
  } else {
    setStatus(err, 0xFF5050);
    flash(0xFF3030); tagSnd(500, 300);
  }
}

static bool selectAgain(ReaderState& s) {   // wake a halted tag and select it
  byte atqa[2]; byte sz = 2;
  uint8_t st = s.r->PICC_WakeupA(atqa, &sz);
  if (st != Rc522::STATUS_OK && st != Rc522::STATUS_COLLISION) return false;
  if (!s.r->PICC_ReadCardSerial()) return false;
  return uidStr(s.r->uid) == s.uid;
}

static void onTagSpoolId(int id);        // Spoolman link (defined in the network section)
static void handleTagData(const TagInfo& t, const String& uid, bool manual);   // UI section

static void pollReader(ReaderState& s) {
  if (!s.enabled) return;
  if (s.r == &rfidExt) exPortA();
  if (s.present) {
    if (selectAgain(s)) { s.misses = 0; s.r->PICC_HaltA(); }
    else if (++s.misses >= 3) { s.present = false; s.uid = ""; needDraw = true; }
    return;
  }
  if (!s.r->PICC_IsNewCardPresent()) return;
  seenUntil = millis() + 600; needDraw = true;
  if (!s.r->PICC_ReadCardSerial()) {
    setStatus("Tag seen - hold it flat & closer", 0xFFC040, 1500);
    return;
  }
  s.present = true; s.misses = 0; s.uid = uidStr(s.r->uid); needDraw = true;
  lastActivity = millis();
  if (batch) {
    doWrite(s);
  } else if (cfg.autoRead) {
    TagInfo t = readTag(*s.r);
    handleTagData(t, s.uid, false);
  } else setStatus("Tag on reader - press READ", 0x60C0FF, 3000);
  s.r->PICC_HaltA();
}

static ReaderState* presentReader() {
  for (auto& s : rd) if (s.enabled && s.present) return &s;
  return nullptr;
}
static int reuseTagIdx() {                  // the tag on the reader, if it holds a spool's details (-1 = none)
  ReaderState* p = presentReader(); if (!p) return -1;
  for (int i = 0; i < nRecent; i++) if (recentTags[i].uid == p->uid) return i;
  return -1;
}

// ---------------------------------------------------------------- persistence
// cfg -> JSON. Passwords are left out of backups (withSecrets = false).
static void cfgToJson(JsonDocument& d, bool withSecrets) {
  d["fw"] = FW_VERSION; d["name"] = cfg.name;
  JsonObject s = d["screen"].to<JsonObject>(); s["bright"] = cfg.bright; s["dimLevel"] = cfg.dimLevel;
  s["dimAfter"] = cfg.dimAfter; s["offAfter"] = cfg.offAfter; s["rot180"] = cfg.rot180;
  JsonObject a = d["sound"].to<JsonObject>(); a["on"] = cfg.sound; a["vol"] = cfg.vol;
  a["dial"] = cfg.clkDial; a["touch"] = cfg.clkTouch; a["tag"] = cfg.sndTag;
  JsonObject df = d["defaults"].to<JsonObject>(); df["useAtStart"] = cfg.startDefaults; df["mat"] = cfg.defMat;
  df["brand"] = cfg.defBrand; df["color"] = hex6(cfg.defRgb); df["readReplaces"] = cfg.readReplace;
  JsonObject t = d["tags"].to<JsonObject>(); t["autoRead"] = cfg.autoRead; t["autoWeigh"] = cfg.autoWeigh; t["weight"] = cfg.wWeight;
  t["spool"] = cfg.wSpool; t["temps"] = cfg.wTemps; t["protect"] = cfg.protect; t["batch"] = cfg.batch;
  JsonObject sc = d["scale"].to<JsonObject>(); sc["unit"] = cfg.unit; sc["cal"] = cfg.cal; sc["fullNet"] = cfg.fullNet; sc["autoZero"] = cfg.autoZero;
  JsonObject sm = d["spoolman"].to<JsonObject>(); sm["on"] = cfg.smOn; sm["url"] = cfg.smUrl;
  sm["autoSend"] = cfg.smAutoSend; sm["archivedNew"] = cfg.smArchivedNew; sm["tagField"] = cfg.smTagField; sm["labelFlag"] = cfg.smLabel;
  sm["lists"] = cfg.smLists; sm["tares"] = cfg.smTares; sm["location"] = cfg.smLocation;
  sm["mismatch"] = cfg.smMismatch; sm["archiveBelow"] = cfg.smArchiveBelow;
  d["autoUpdate"] = cfg.autoUpdate; d["beta"] = cfg.beta;
  if (withSecrets) { d["webPass"] = cfg.webPass; d["apPass"] = cfg.apPass; }
  JsonArray m = d["materials"].to<JsonArray>();
  for (auto& x : cfg.mats) { JsonObject o = m.add<JsonObject>(); o["name"] = x.name; o["tmin"] = x.tmin; o["tmax"] = x.tmax; }
  JsonArray b = d["brands"].to<JsonArray>();
  for (size_t i = 0; i < cfg.brands.size(); i++) { JsonObject o = b.add<JsonObject>(); o["name"] = cfg.brands[i]; o["spool_g"] = cfg.tares[i]; }
  JsonArray h = d["hiddenColors"].to<JsonArray>(); for (auto c : cfg.hideCol) h.add(hex6(c));
  JsonArray cc = d["customColors"].to<JsonArray>();
  for (auto& c : cfg.custCol) { JsonObject o = cc.add<JsonObject>(); o["hex"] = hex6(c.rgb); o["name"] = c.name; }
  JsonArray l = d["locations"].to<JsonArray>(); for (auto& x : cfg.locations) l.add(x);
  JsonArray co = d["colorOrder"].to<JsonArray>(); for (auto c : cfg.colorOrder) co.add(hex6(c));
}
template <typename T> static void getIf(JsonVariantConst v, T& dst) { if (!v.isNull()) dst = v.as<T>(); }
static uint32_t hexToRgb(const String& h) { String x = h; x.replace("#", ""); return strtoul(x.c_str(), nullptr, 16) & 0xFFFFFF; }
static void cfgFromJson(JsonVariantConst d) {      // partial updates allowed: only keys present change
  getIf(d["name"], cfg.name);
  JsonVariantConst s = d["screen"]; getIf(s["bright"], cfg.bright); getIf(s["dimLevel"], cfg.dimLevel);
  getIf(s["dimAfter"], cfg.dimAfter); getIf(s["offAfter"], cfg.offAfter); getIf(s["rot180"], cfg.rot180);
  JsonVariantConst a = d["sound"]; getIf(a["on"], cfg.sound); getIf(a["vol"], cfg.vol);
  getIf(a["dial"], cfg.clkDial); getIf(a["touch"], cfg.clkTouch); getIf(a["tag"], cfg.sndTag);
  JsonVariantConst df = d["defaults"]; getIf(df["useAtStart"], cfg.startDefaults); getIf(df["mat"], cfg.defMat);
  getIf(df["brand"], cfg.defBrand); if (!df["color"].isNull()) cfg.defRgb = hexToRgb(df["color"].as<String>());
  getIf(df["readReplaces"], cfg.readReplace);
  JsonVariantConst t = d["tags"]; getIf(t["autoRead"], cfg.autoRead); getIf(t["autoWeigh"], cfg.autoWeigh); getIf(t["weight"], cfg.wWeight);
  getIf(t["spool"], cfg.wSpool); getIf(t["temps"], cfg.wTemps); getIf(t["protect"], cfg.protect); getIf(t["batch"], cfg.batch);
  JsonVariantConst sc = d["scale"]; getIf(sc["unit"], cfg.unit); getIf(sc["cal"], cfg.cal); getIf(sc["fullNet"], cfg.fullNet); getIf(sc["autoZero"], cfg.autoZero);
  JsonVariantConst sm = d["spoolman"]; getIf(sm["on"], cfg.smOn); getIf(sm["url"], cfg.smUrl);
  getIf(sm["autoSend"], cfg.smAutoSend); getIf(sm["archivedNew"], cfg.smArchivedNew); getIf(sm["tagField"], cfg.smTagField); getIf(sm["labelFlag"], cfg.smLabel);
  getIf(sm["lists"], cfg.smLists); getIf(sm["tares"], cfg.smTares); getIf(sm["location"], cfg.smLocation);
  getIf(sm["mismatch"], cfg.smMismatch); getIf(sm["archiveBelow"], cfg.smArchiveBelow);
  getIf(d["autoUpdate"], cfg.autoUpdate); getIf(d["beta"], cfg.beta);
  if (!d["webPass"].isNull()) cfg.webPass = d["webPass"].as<String>();
  if (!d["apPass"].isNull() && d["apPass"].as<String>().length() >= 8) cfg.apPass = d["apPass"].as<String>();
  if (d["materials"].is<JsonArrayConst>()) { cfg.mats.clear();
    for (JsonVariantConst o : d["materials"].as<JsonArrayConst>()) { String n = o["name"] | ""; n.trim();
      if (n.length()) cfg.mats.push_back({ n, o["tmin"] | 0, o["tmax"] | 0 }); } }
  if (d["brands"].is<JsonArrayConst>()) { cfg.brands.clear(); cfg.tares.clear();
    for (JsonVariantConst o : d["brands"].as<JsonArrayConst>()) { String n = o["name"] | ""; n.trim();
      if (n.length()) { cfg.brands.push_back(n); cfg.tares.push_back(o["spool_g"] | 0.0f); } } }
  if (d["hiddenColors"].is<JsonArrayConst>()) { cfg.hideCol.clear();
    for (JsonVariantConst v : d["hiddenColors"].as<JsonArrayConst>()) cfg.hideCol.push_back(hexToRgb(v.as<String>())); }
  if (d["customColors"].is<JsonArrayConst>()) { cfg.custCol.clear();
    for (JsonVariantConst o : d["customColors"].as<JsonArrayConst>()) { String hx = o["hex"] | ""; String n = o["name"] | "";
      if (hx.length() >= 6) cfg.custCol.push_back({ hexToRgb(hx), n.length() ? n : "#" + hx }); } }
  if (d["colorOrder"].is<JsonArrayConst>()) { cfg.colorOrder.clear();
    for (JsonVariantConst v : d["colorOrder"].as<JsonArrayConst>()) cfg.colorOrder.push_back(hexToRgb(v.as<String>())); }
  if (d["locations"].is<JsonArrayConst>()) { cfg.locations.clear();
    for (JsonVariantConst v : d["locations"].as<JsonArrayConst>()) { String x = v.as<String>(); x.trim(); if (x.length()) cfg.locations.push_back(x); } }
  cfg.bright = constrain(cfg.bright, 5, 255); cfg.dimLevel = constrain(cfg.dimLevel, 0, 255); cfg.vol = constrain(cfg.vol, 0, 255);
  if (cfg.cal <= 0.01f || cfg.cal > 100) cfg.cal = 1; if (cfg.fullNet < 1) cfg.fullNet = 1000;
}
static void saveCfg() {
  JsonDocument d; cfgToJson(d, true);
  String s; serializeJson(d, s); prefs.putString("cfg", s);
}
static void loadCfg() {
  cfgDefaults();
  String s = prefs.getString("cfg", "");
  if (s.length()) { JsonDocument d; if (!deserializeJson(d, s)) cfgFromJson(d.as<JsonVariantConst>()); }
  else {                                   // first start on this firmware: carry over older settings
    cfg.smOn = prefs.getBool("sm", false); cfg.smUrl = prefs.getString("smurl", "http://");
    cfg.autoUpdate = prefs.getBool("autoupd", true); cfg.batch = prefs.getBool("batch", false);
    for (size_t i = 0; i < cfg.brands.size(); i++) { char k[8]; snprintf(k, sizeof k, "t%d", (int)i);
      float g = prefs.getFloat(k, 0); if (g > 0) cfg.tares[i] = g; }
    saveCfg();
  }
  buildLists();
}

static void resolveSel() {               // indices into the working lists, from the names/values
  selMat = -1; for (int i = 0; i < NMAT; i++) if (MATERIALS[i].name.equalsIgnoreCase(selMatName)) selMat = i;
  selBrand = -1; for (int i = 0; i < NBRAND; i++) if (BRANDS[i].equalsIgnoreCase(selBrandName)) selBrand = i;
  selSwatch = -1; for (int i = 0; i < NSW; i++) if (SWATCHES[i].rgb == selRgb) selSwatch = i;
}
static void saveSel() {
  prefs.putUInt("rgb", selRgb); prefs.putString("matn", selMatName); prefs.putString("brn", selBrandName);
  prefs.putInt("spool", selSpool); prefs.putFloat("smtare", smTare);
}
static void loadSel() {
  if (cfg.startDefaults) { selMatName = cfg.defMat; selBrandName = cfg.defBrand; selRgb = cfg.defRgb; selSpool = -1; smTare = 0; }
  else {
    selRgb = prefs.getUInt("rgb", cfg.defRgb); selMatName = prefs.getString("matn", cfg.defMat);
    selBrandName = prefs.getString("brn", cfg.defBrand);
    selSpool = prefs.getInt("spool", -1); smTare = prefs.getFloat("smtare", 0);
  }
  resolveSel();
}
// ---------------------------------------------------------------- network: Wi-Fi + Spoolman
// Settings live in NVS. Wi-Fi joins in the background; every Spoolman request runs in its own
// FreeRTOS task on core 0, so the screen and the dial never wait for the network.
static bool   wifiOn = true;                   // Wi-Fi is always on
#define smOn (cfg.smOn)
#define smUrl (cfg.smUrl)
static String wifiSsid = "", wifiPass = "";
static bool   apMode = false;
static String apName;
static WebServer* web = nullptr;
static bool   smReachable = false;

static const char* DEF_SSID = DEFAULT_WIFI_SSID;      // none built in
static const char* DEF_PASS = DEFAULT_WIFI_PASS;
static bool usingDefaultWifi = false;
static void loadNet() {
  wifiOn = true; wifiSsid = prefs.getString("ssid", ""); wifiPass = prefs.getString("pass", "");
  if (!wifiSsid.length()) { wifiSsid = DEF_SSID; wifiPass = DEF_PASS; usingDefaultWifi = wifiSsid.length() > 0; }
}
static void saveNet() {
  prefs.putString("ssid", wifiSsid); prefs.putString("pass", wifiPass); saveCfg();
}
static bool wifiUp() { return WiFi.status() == WL_CONNECTED; }

// Switching networks: try the new one for 20 s. If it connects, it replaces the old one (the old
// one is forgotten). If not, go back to the old network. The result is kept as a note for the
// screen and the web page.
static bool   wifiTrying = false;
static String trySsid, tryPass, oldSsid, oldPass, netNote;
static uint32_t tryUntil = 0;
static String pendingSsid;                       // picked on the Dial, waiting for its password
static void wifiTry(const String& ssid, String pass) {
  if (!ssid.length()) return;
  if (!pass.length() && ssid == wifiSsid) pass = wifiPass;
  oldSsid = wifiSsid; oldPass = wifiPass; trySsid = ssid; tryPass = pass;
  wifiTrying = true; tryUntil = millis() + 20000;
  netNote = "Trying " + ssid + "...";
  WiFi.disconnect(); WiFi.mode(WiFi.getMode() == WIFI_AP_STA || WiFi.getMode() == WIFI_AP ? WIFI_AP_STA : WIFI_STA);
  WiFi.begin(trySsid.c_str(), tryPass.c_str());
}
static void wifiTryPoll(void (*status)(const String&, uint32_t)) {
  if (!wifiTrying) return;
  if (wifiUp() && WiFi.SSID() == trySsid) {
    wifiTrying = false; wifiSsid = trySsid; wifiPass = tryPass;
    prefs.putString("ssid", wifiSsid); prefs.putString("pass", wifiPass);
    netNote = "Joined " + wifiSsid + " (" + WiFi.localIP().toString() + "). " +
              (oldSsid.length() && oldSsid != wifiSsid ? oldSsid + " was removed." : "");
    status("Joined " + wifiSsid, 0x40E060);
  } else if ((int32_t)(millis() - tryUntil) > 0) {
    wifiTrying = false;
    netNote = "Could not join " + trySsid + " - back on " + oldSsid + ". Check the password and try again.";
    WiFi.disconnect(); WiFi.begin(oldSsid.c_str(), oldPass.c_str());
    status("Couldn't join " + trySsid + " - back on " + oldSsid, 0xFF5050);
  }
}

static void netApply() {                 // (re)start Wi-Fi to match the settings
  WiFi.persistent(false);
  bool sta = wifiOn && wifiSsid.length();
  if (apMode) WiFi.mode(sta ? WIFI_AP_STA : WIFI_AP);
  else WiFi.mode(sta ? WIFI_STA : WIFI_OFF);
  if (sta) { WiFi.setAutoReconnect(true); WiFi.begin(wifiSsid.c_str(), wifiPass.c_str()); }
}

// ---- Spoolman worker
// One job at a time runs in its own FreeRTOS task on core 0; the main loop picks up the result.
enum JobType { J_NONE, J_FETCH, J_MEASURE, J_CREATE, J_PING, J_UPDCHECK, J_LIST, J_FINDTAG, J_SETTAG,
               J_SETLOC, J_ARCHIVE, J_LISTS, J_FLUSH, J_INSTALL, J_LABEL };
struct SmJob { JobType type = J_NONE; int id = -1; float gross = 0; float tare = 0; String mat, brand, col, colName, str;
               int mode = 0; std::vector<std::pair<int, float>> pend; };
struct SmResult { JobType type = J_NONE; bool ok = false; String err; int id = -1; String mat, brand, col, location; bool archived = false, needsLabel = false;
                  float tare = 0; float remaining = -1, initial = 0; String newVer, binUrl; bool forced = false; int mode = 0;
                  std::vector<int> ids; std::vector<String> labels;                  // spool list
                  std::vector<String> vNames; std::vector<float> vTares; std::vector<String> mats;   // Spoolman lists
                  std::vector<std::pair<int, float>> failed; int done = 0; bool unreachable = false; };
static SmJob job; static SmResult res;
static void runInstall(const SmJob& j, SmResult& r); static void installDone(const SmResult& r);
static volatile bool jobPending = false, resReady = false;
static const char* TAG_FIELD = "spooldial_tag";
static const char* LABEL_FIELD = "spooldial_label";       // boolean custom field: label still to print
static int pendingArchive = -1, pendingFetch = -1, pendingTag = -1, pendingReuseArchive = -1;   // follow-up jobs, queued when the worker is free
static bool pendingLists = false;

static String smBase() { String u = smUrl; u.trim(); while (u.endsWith("/")) u.remove(u.length() - 1);
  if (!u.startsWith("http")) u = "http://" + u; return u + "/api/v1"; }

static int smHttp(const char* method, const String& path, const String& body, JsonDocument& out) {
  HTTPClient h; h.setTimeout(4000); h.setConnectTimeout(3000);
  if (!h.begin(smBase() + path)) return -1;
  if (body.length()) h.addHeader("Content-Type", "application/json");
  int code = h.sendRequest(method, body);
  if (code > 0) {
    String r = h.getString();
    out.clear();
    if (r.length()) deserializeJson(out, r);
  }
  h.end();
  return code;
}

static String urlEnc(const String& v) {
  String o; char b[4];
  for (size_t i = 0; i < v.length(); i++) { char c = v[i];
    if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' || c == '~') o += c;
    else { snprintf(b, sizeof b, "%%%02X", (uint8_t)c); o += b; } }
  return o;
}

static float densityFor(const String& m) {
  String u = m; u.toUpperCase();
  if (u.startsWith("PETG")) return 1.27; if (u.startsWith("ABS")) return 1.04; if (u.startsWith("ASA")) return 1.07;
  if (u.startsWith("TPU")) return 1.21; if (u.startsWith("PA")) return 1.14; if (u.startsWith("PC")) return 1.20;
  if (u.startsWith("PVA")) return 1.23; if (u.startsWith("HIPS")) return 1.04; return 1.24;
}

static void readSpool(JsonDocument& d, SmResult& r) {
  r.id = d["id"] | -1;
  r.mat = String((const char*)(d["filament"]["material"] | ""));
  r.brand = String((const char*)(d["filament"]["vendor"]["name"] | ""));
  r.col = String((const char*)(d["filament"]["color_hex"] | "")); r.col.replace("#", ""); r.col.toUpperCase();
  {                                                     // empty spool: the spool's own, else its filament's, else the vendor's
    float a = d["spool_weight"] | 0.0f, b = d["filament"]["spool_weight"] | 0.0f, c = d["filament"]["vendor"]["empty_spool_weight"] | 0.0f;
    r.tare = a > 0 ? a : b > 0 ? b : c > 0 ? c : 0.0f;
  }
  r.remaining = d["remaining_weight"] | -1.0f;
  r.initial = d["initial_weight"] | (d["filament"]["weight"] | 0.0f);
  r.location = String((const char*)(d["location"] | ""));
  r.archived = d["archived"] | false;
  r.needsLabel = String((const char*)(d["extra"][LABEL_FIELD] | "")) == "true";
}

// ---- firmware updates from GitHub releases (tag vX.Y.Z with an asset named SpoolDial.bin)
// Two channels:
//   release (default): the newest GitHub release that is not marked pre-release, from 2.0.0 up
//   beta (opt-in):     the newest GitHub pre-release (all 1.x from 1.9.0, and x.y.z-beta.n after 2.0)
static long long verKey(String v) {               // "v1.2.3" > "v1.2.3-beta.4" > "v1.2.2"
  v.trim(); if (v.startsWith("v") || v.startsWith("V")) v.remove(0, 1);
  int dash = v.indexOf('-'); String core = dash >= 0 ? v.substring(0, dash) : v;
  int a = core.toInt(); int p = core.indexOf('.'); int b = p >= 0 ? core.substring(p + 1).toInt() : 0;
  int q = p >= 0 ? core.indexOf('.', p + 1) : -1; int c = q >= 0 ? core.substring(q + 1).toInt() : 0;
  int pre = 999;                                  // a final release sorts after its own betas
  if (dash >= 0) { String t = v.substring(dash + 1); int k = t.length(); while (k > 0 && isDigit(t[k - 1])) k--; pre = t.substring(k).toInt(); if (pre > 998) pre = 998; }
  return ((a * 1000LL + b) * 1000LL + c) * 1000LL + pre;
}
static String bareVer(String v) { v.trim(); if (v.startsWith("v") || v.startsWith("V")) v.remove(0, 1); return v; }
static bool isBetaVer(const String& v) { String b = bareVer(v); return b.toInt() < 2 || b.indexOf('-') >= 0; }
static String verLabel() { return String("v" FW_VERSION) + (isBetaVer(FW_VERSION) ? " beta" : ""); }

// Ask the GitHub API and scan the reply as it streams in, keeping only the string values of the
// keys asked for. Nothing big is held in memory (the replies are 5-50 KB; the Dial may not have
// that much free in one piece while the screen and TLS are up).
struct GhVal { int key; String val; };
static bool ghScan(const String& path, const char* const* keys, int nkeys, std::vector<GhVal>& out, String& err) {
  out.clear();
  NetworkClientSecure cl; cl.setCACertBundle(CA_BUNDLE, CA_BUNDLE_LEN); cl.setTimeout(15);
  HTTPClient h; h.setTimeout(15000); h.setUserAgent("SpoolDial/" FW_VERSION);
  h.useHTTP10(true);                               // plain body, no chunk markers in the stream
  if (!h.begin(cl, String("https://api.github.com/repos/" UPDATE_REPO) + path)) { err = "Update check failed"; return false; }
  int code = h.GET();
  if (code != 200) { err = code == 404 ? "Nothing published yet" : "Update check error " + String(code); h.end(); return false; }
  String pat[6]; for (int k = 0; k < nkeys && k < 6; k++) pat[k] = String("\"") + keys[k] + "\":\"";
  NetworkClient* st = h.getStreamPtr();
  int len = h.getSize(), got = 0, cap = -1; uint32_t last = millis();
  char win[48]; int wn = 0; String cur; char buf[256];
  while (len < 0 || got < len) {
    int av = st->available();
    if (av <= 0) {
      if (!st->connected()) break;
      if (millis() - last > 15000) { err = "reply stopped at " + String(got); h.end(); return false; }
      delay(2); continue;
    }
    int n = st->readBytes(buf, min(av, (int)sizeof buf)); if (n <= 0) continue;
    got += n; last = millis();
    for (int i = 0; i < n; i++) {
      char c = buf[i];
      if (cap >= 0) {                              // inside a wanted value
        if (c == '"') { out.push_back({ cap, cur }); cur = ""; cap = -1; wn = 0; }
        else if (cur.length() < 300) cur += c;
        continue;
      }
      if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;   // JSON whitespace
      if (wn == (int)sizeof win) { memmove(win, win + 1, sizeof win - 1); wn--; }
      win[wn++] = c;
      for (int k = 0; k < nkeys && k < 6; k++) {
        int pl = pat[k].length();
        if (wn >= pl && memcmp(win + wn - pl, pat[k].c_str(), pl) == 0) { cap = k; cur = ""; break; }
      }
    }
  }
  h.end();
  if (len > 0 && got < len) { err = "reply cut at " + String(got) + "/" + String(len); return false; }
  return true;
}
// One release: its tag and the SpoolDial.bin download link.
static bool ghRelease(const String& path, String& tag, String& url, String& err) {
  static const char* const K[] = { "tag_name", "browser_download_url" };
  std::vector<GhVal> v; if (!ghScan(path, K, 2, v, err)) return false;
  tag = ""; url = "";
  for (auto& x : v) {
    if (x.key == 0 && !tag.length()) tag = x.val;
    if (x.key == 1 && x.val.endsWith("/SpoolDial.bin")) url = x.val;
  }
  if (!tag.length()) { err = "Update info unreadable"; return false; }
  if (!url.length()) { err = tag + " has no SpoolDial.bin"; return false; }
  return true;
}
// Newest beta from the tag list (GitHub lists 2.x releases first, which can hide the betas).
static bool ghNewestBeta(String& tag, String& url, String& err) {
  static const char* const K[] = { "name" };
  std::vector<GhVal> v; if (!ghScan("/tags?per_page=100", K, 1, v, err)) return false;
  long long best = -1; String t;
  for (auto& x : v) {
    String b = x.val; if (b.startsWith("v")) b.remove(0, 1);
    if (!b.length() || !(b.toInt() < 2 || b.indexOf('-') >= 0)) continue;
    if (verKey(x.val) > best) { best = verKey(x.val); t = x.val; }
  }
  if (best < 0) { err = "No beta published yet"; return false; }
  return ghRelease("/releases/tags/" + t, tag, url, err);
}
static void checkUpdate(SmResult& r, bool beta) {
  if (!beta) {                                     // release channel: GitHub's "latest" never returns a pre-release
    if (!ghRelease("/releases/latest", r.newVer, r.binUrl, r.err)) {
      if (r.err.startsWith("Nothing published")) r.err = "No release candidate yet";
      r.newVer = ""; return;
    }
    // the early 1.x builds were published as normal releases; they are betas, never a release candidate
    if (isBetaVer(r.newVer)) { r.newVer = ""; r.binUrl = ""; r.err = "No release candidate yet"; return; }
  } else {
    if (!ghNewestBeta(r.newVer, r.binUrl, r.err)) { r.newVer = ""; return; }
  }
  r.ok = r.newVer.length() > 0;
  if (!r.ok) r.err = "Update info unreadable";
}

static String netErr(int code, const char* what) {
  return code < 0 ? String("Spoolman not reachable") : String("Spoolman ") + what + " error " + String(code);
}
static bool smEnsureTagField() {          // custom spool field that holds the tag's own ID
  static bool ok = false; if (ok) return true;
  JsonDocument d; int code = smHttp("GET", "/field/spool", "", d);
  if (code == 200) for (JsonObject f : d.as<JsonArray>()) if (String((const char*)(f["key"] | "")) == TAG_FIELD) { ok = true; return true; }
  code = smHttp("POST", String("/field/spool/") + TAG_FIELD, "{\"name\":\"SpoolDial tag\",\"field_type\":\"text\"}", d);
  ok = code == 200; return ok;
}
static bool smEnsureLabelField() {        // custom spool field "Needs label" (yes/no) - filter on it in Spoolman
  static bool ok = false; if (ok) return true;
  JsonDocument d; int code = smHttp("GET", "/field/spool", "", d);
  if (code == 200) for (JsonObject f : d.as<JsonArray>()) if (String((const char*)(f["key"] | "")) == LABEL_FIELD) { ok = true; return true; }
  code = smHttp("POST", String("/field/spool/") + LABEL_FIELD, "{\"name\":\"Needs label\",\"field_type\":\"boolean\",\"default_value\":\"false\"}", d);
  ok = code == 200; return ok;
}
// a reused tag: take its ID off every other spool (archived ones too), so it only ever points at one spool
static void smFreeTag(const String& uid, int keepId) {
  if (!uid.length() || !smEnsureTagField()) return;
  HTTPClient h; h.setTimeout(8000); h.setConnectTimeout(3000); h.useHTTP10(true);
  if (!h.begin(smBase() + "/spool?allow_archived=true&limit=1000")) return;
  if (h.GET() != 200) { h.end(); return; }
  JsonDocument f; f[0]["id"] = true; f[0]["extra"][TAG_FIELD] = true;
  JsonDocument d; DeserializationError e = deserializeJson(d, h.getStream(), DeserializationOption::Filter(f)); h.end();
  if (e) return;
  String want = "\"" + uid + "\""; std::vector<int> old;
  for (JsonObject sp : d.as<JsonArray>()) if (String((const char*)(sp["extra"][TAG_FIELD] | "")) == want && (int)(sp["id"] | -1) != keepId) old.push_back(sp["id"] | -1);
  JsonDocument q; q["extra"][TAG_FIELD] = "\"\""; String b; serializeJson(q, b);
  for (int id : old) { JsonDocument r; smHttp("PATCH", "/spool/" + String(id), b, r); logLine("Tag " + uid + " freed from spool #" + String(id)); }
}
static String spoolEntryLabel(JsonObject s) {
  String l = "#" + String((int)(s["id"] | 0)) + " " + String((const char*)(s["filament"]["material"] | ""));
  String n = String((const char*)(s["filament"]["name"] | "")); if (n.length()) l += " " + n;
  float rem = s["remaining_weight"] | -1.0f; if (rem >= 0) l += " " + String((int)roundf(rem)) + "g";
  return l;
}

static void runJob(const SmJob& j, SmResult& r) {
  r = SmResult(); r.type = j.type; r.forced = j.id >= 1 && j.type == J_UPDCHECK; r.mode = j.mode; r.id = j.id;
  if (!wifiUp()) { r.err = "Wi-Fi not connected"; r.unreachable = true; return; }
  if (j.type == J_UPDCHECK) { checkUpdate(r, j.mode == 1); return; }
  if (j.type == J_INSTALL) { runInstall(j, r); return; }
  JsonDocument d; int code;
  switch (j.type) {
    case J_PING:
      code = smHttp("GET", "/info", "", d);
      r.ok = code == 200; if (!r.ok) { r.err = netErr(code, "info"); r.unreachable = code < 0; }
      return;
    case J_FETCH:
      code = smHttp("GET", "/spool/" + String(j.id), "", d);
      if (code == 200) { readSpool(d, r); r.ok = true; }
      else { r.err = code == 404 ? "Spool #" + String(j.id) + " not found" : netErr(code, "spool"); r.unreachable = code < 0; }
      return;
    case J_MEASURE: {
      String b = "{\"weight\":" + String(j.gross, 1) + "}";
      code = smHttp("PUT", "/spool/" + String(j.id) + "/measure", b, d);
      if (code == 404 || code == 405) {                     // older Spoolman: set remaining directly
        if (j.tare <= 0) { r.err = "Spoolman: no spool weight"; return; }
        b = "{\"remaining_weight\":" + String(max(0.0f, j.gross - j.tare), 1) + "}";
        code = smHttp("PATCH", "/spool/" + String(j.id), b, d);
      }
      if (code == 200) { readSpool(d, r); r.ok = true; }
      else { r.err = netErr(code, "weight"); r.unreachable = code < 0; if (r.unreachable) r.failed.push_back({ j.id, j.gross }); }
      return;
    }
    case J_FLUSH:                                           // send weights saved while Spoolman was offline
      for (auto& p : j.pend) {
        code = smHttp("PUT", "/spool/" + String(p.first) + "/measure", "{\"weight\":" + String(p.second, 1) + "}", d);
        if (code == 200 || code == 404) r.done++; else r.failed.push_back(p);
      }
      r.ok = r.failed.empty(); if (!r.ok) { r.err = "Spoolman: " + String(r.failed.size()) + " weights still queued"; r.unreachable = true; }
      return;
    case J_CREATE: {
      int vid = -1;                                         // vendor: find by exact name, else create
      if (j.brand.length() && !j.brand.equalsIgnoreCase("Generic")) {
        code = smHttp("GET", "/vendor?name=" + urlEnc(j.brand), "", d);
        if (code == 200) for (JsonObject v : d.as<JsonArray>()) if (j.brand.equalsIgnoreCase((const char*)(v["name"] | ""))) { vid = v["id"]; break; }
        if (vid < 0) {
          JsonDocument q; q["name"] = j.brand; if (j.tare > 0) q["empty_spool_weight"] = j.tare;
          String b; serializeJson(q, b);
          code = smHttp("POST", "/vendor", b, d);
          if (code != 200) { r.err = netErr(code, "vendor"); return; }
          vid = d["id"];
        }
      }
      int fid = -1;                                         // filament: same vendor + material + colour, else create
      code = smHttp("GET", "/filament?material=" + urlEnc(j.mat) + (vid >= 0 ? "&vendor.id=" + String(vid) : ""), "", d);
      if (code == 200) for (JsonObject f : d.as<JsonArray>()) {
        String c = String((const char*)(f["color_hex"] | "")); c.replace("#", "");
        int fv = f["vendor"]["id"] | -1;
        if (c.equalsIgnoreCase(j.col) && j.mat.equalsIgnoreCase((const char*)(f["material"] | "")) && fv == vid) { fid = f["id"]; break; }
      }
      if (fid < 0) {
        JsonDocument q; q["name"] = j.mat + " " + j.colName; q["material"] = j.mat; q["color_hex"] = j.col;
        q["density"] = densityFor(j.mat); q["diameter"] = 1.75; q["weight"] = cfg.fullNet;
        if (vid >= 0) q["vendor_id"] = vid;
        if (j.tare > 0) q["spool_weight"] = j.tare;
        String b; serializeJson(q, b);
        code = smHttp("POST", "/filament", b, d);
        if (code != 200) { r.err = netErr(code, "filament"); return; }
        fid = d["id"];
      }
      JsonDocument q; q["filament_id"] = fid; q["initial_weight"] = cfg.fullNet;      // full net weight -> correct "% left"
      if (j.tare > 0) q["spool_weight"] = j.tare;
      if (j.gross > j.tare + 5 && j.tare > 0) q["remaining_weight"] = j.gross - j.tare;
      if (cfg.smLocation.length()) q["location"] = cfg.smLocation;
      if (cfg.smArchivedNew) q["archived"] = true;
      if (cfg.smTagField && j.str.length() && smEnsureTagField()) q["extra"][TAG_FIELD] = "\"" + j.str + "\"";
      if (cfg.smLabel && smEnsureLabelField()) q["extra"][LABEL_FIELD] = "true";
      String b; serializeJson(q, b);
      code = smHttp("POST", "/spool", b, d);
      if (code != 200) { r.err = netErr(code, "spool"); return; }
      readSpool(d, r); r.ok = true;
      if (cfg.smTagField && j.str.length()) smFreeTag(j.str, r.id);
      return;
    }
    case J_SETTAG: {                                        // remember this tag's ID on the spool
      if (!smEnsureTagField()) { r.err = "Spoolman: can't add the tag field"; return; }
      JsonDocument q; q["extra"][TAG_FIELD] = "\"" + j.str + "\""; String b; serializeJson(q, b);
      code = smHttp("PATCH", "/spool/" + String(j.id), b, d);
      r.ok = code == 200; if (!r.ok) r.err = netErr(code, "tag");
      if (r.ok) smFreeTag(j.str, j.id);
      return;
    }
    case J_FINDTAG: {                                       // which spool has this tag ID?
      HTTPClient h; h.setTimeout(8000); h.setConnectTimeout(3000); h.useHTTP10(true);
      if (!h.begin(smBase() + "/spool?limit=1000")) { r.err = "Spoolman not reachable"; return; }
      code = h.GET();
      if (code != 200) { h.end(); r.err = netErr(code, "search"); r.unreachable = code < 0; return; }
      JsonDocument f; f[0]["id"] = true; f[0]["extra"][TAG_FIELD] = true;
      DeserializationError e = deserializeJson(d, h.getStream(), DeserializationOption::Filter(f)); h.end();
      if (e) { r.err = "Spoolman list unreadable"; return; }
      String want = "\"" + j.str + "\"";
      for (JsonObject s : d.as<JsonArray>()) if (String((const char*)(s["extra"][TAG_FIELD] | "")) == want && (int)(s["id"] | -1) > r.id) r.id = s["id"];   // newest wins
      r.ok = true;                                          // r.id stays -1 when no spool has it
      return;
    }
    case J_LIST: {                                          // recent spools (mode 0) or matching the selection (mode 1)
      String qs = "/spool?sort=last_used:desc,id:desc&limit=15";
      if (j.mode == 1) { qs += "&filament.material=" + urlEnc(j.mat); if (!j.brand.equalsIgnoreCase("Generic")) qs += "&filament.vendor.name=" + urlEnc(j.brand); }
      HTTPClient h; h.setTimeout(8000); h.setConnectTimeout(3000); h.useHTTP10(true);
      if (!h.begin(smBase() + qs)) { r.err = "Spoolman not reachable"; return; }
      code = h.GET();
      if (code != 200) { h.end(); r.err = netErr(code, "list"); r.unreachable = code < 0; return; }
      JsonDocument f; f[0]["id"] = true; f[0]["remaining_weight"] = true; f[0]["filament"]["material"] = true;
      f[0]["filament"]["name"] = true; f[0]["filament"]["color_hex"] = true;
      DeserializationError e = deserializeJson(d, h.getStream(), DeserializationOption::Filter(f)); h.end();
      if (e) { r.err = "Spoolman list unreadable"; return; }
      for (int pass = 0; pass < 2; pass++)                  // same colour first when matching
        for (JsonObject s : d.as<JsonArray>()) {
          String c = String((const char*)(s["filament"]["color_hex"] | "")); c.replace("#", "");
          bool same = c.equalsIgnoreCase(j.col);
          if (j.mode == 1 && (pass == 0) != same) continue;
          if (j.mode == 0 && pass == 1) continue;
          r.ids.push_back(s["id"]); r.labels.push_back(spoolEntryLabel(s));
        }
      r.ok = true;
      return;
    }
    case J_SETLOC: {
      JsonDocument q; q["location"] = j.str; String b; serializeJson(q, b);
      code = smHttp("PATCH", "/spool/" + String(j.id), b, d);
      r.ok = code == 200; r.location = j.str; if (!r.ok) r.err = netErr(code, "location");
      return;
    }
    case J_ARCHIVE:
      {                                                     // archiving also frees the spool's tag for reuse
        JsonDocument q; q["archived"] = true;
        if (cfg.smTagField && smEnsureTagField()) q["extra"][TAG_FIELD] = "\"\"";
        String b; serializeJson(q, b);
        code = smHttp("PATCH", "/spool/" + String(j.id), b, d);
      }
      r.ok = code == 200; if (!r.ok) r.err = netErr(code, "archive");
      return;
    case J_LABEL: {                                         // mode 1 = needs a label, 0 = label printed
      if (!smEnsureLabelField()) { r.err = "Spoolman: can't add the label field"; return; }
      JsonDocument q; q["extra"][LABEL_FIELD] = j.mode ? "true" : "false"; String b; serializeJson(q, b);
      code = smHttp("PATCH", "/spool/" + String(j.id), b, d);
      r.ok = code == 200; if (!r.ok) r.err = netErr(code, "label");
      return;
    }
    case J_LISTS: {                                         // vendors (+ empty spool weights) and materials
      code = smHttp("GET", "/vendor", "", d);
      if (code != 200) { r.err = netErr(code, "vendors"); r.unreachable = code < 0; return; }
      for (JsonObject v : d.as<JsonArray>()) { r.vNames.push_back(String((const char*)(v["name"] | ""))); r.vTares.push_back(v["empty_spool_weight"] | 0.0f); }
      code = smHttp("GET", "/material", "", d);
      if (code == 200) for (JsonVariant m : d.as<JsonArray>()) r.mats.push_back(m.as<String>());
      r.ok = true;
      return;
    }
    default: return;
  }
}

static void smTask(void*) {
  for (;;) {
    if (jobPending && !resReady) { runJob(job, res); resReady = true; jobPending = false; }
    vTaskDelay(pdMS_TO_TICKS(30));
  }
}

// offline queue: weights that could not be sent, kept in NVS until Spoolman answers again
static std::vector<std::pair<int, float>> offQ;
static void saveOffQ() {
  JsonDocument d; JsonArray a = d.to<JsonArray>();
  for (auto& p : offQ) { JsonArray e = a.add<JsonArray>(); e.add(p.first); e.add(p.second); }
  String s; serializeJson(d, s); prefs.putString("oq", s);
}
static void loadOffQ() {
  offQ.clear(); JsonDocument d;
  if (!deserializeJson(d, prefs.getString("oq", "[]"))) for (JsonArray e : d.as<JsonArray>()) offQ.push_back({ e[0].as<int>(), e[1].as<float>() });
}
static void offQAdd(int id, float g) {
  for (auto& p : offQ) if (p.first == id) { p.second = g; saveOffQ(); return; }
  if (offQ.size() >= 20) offQ.erase(offQ.begin());
  offQ.push_back({ id, g }); saveOffQ();
}

static String lastTagUid;                 // UID of the last tag read or written
// Spoolman health for the status icon: 0 waiting / unknown, 1 OK, 2 problem
static int smHealth = 0; static uint32_t smDownSince = 0;
static void smNoteResult(bool ok, bool unreachable) {
  if (ok) { smHealth = 1; smDownSince = 0; return; }
  if (!unreachable) { smHealth = 2; return; }            // Spoolman answered with an error
  if (!smDownSince) smDownSince = millis();
  smHealth = millis() - smDownSince > 120000 ? 2 : 0;    // unreachable: spotty at first, a problem after 2 min
}
static bool smQueue(JobType t, int id = -1, const String& str = "", int mode = 0, bool quiet = false) {
  if (!smOn) return false;
  if (jobPending || resReady) { if (!quiet) setStatus("Spoolman busy - try again", 0xFFC040); return false; }
  if (!wifiUp()) { if (!quiet) setStatus("Spoolman: Wi-Fi not connected", 0xFFC040); if (t == J_MEASURE && id >= 0 && scaleOk) offQAdd(id, grams); return false; }
  job = SmJob(); job.type = t; job.id = id; job.str = str; job.mode = mode;
  job.gross = (scaleBus != SB_NONE && scaleOk) ? grams : 0;
  job.tare = curTare();
  job.mat = selMatName; job.brand = selBrandName; job.col = hex6(selRgb); job.colName = colorName(selRgb);
  if (t == J_FLUSH) job.pend = offQ;
  jobPending = true; needDraw = true;
  return true;
}
static bool smBusy() { return jobPending; }
static bool updQueue(bool forced, bool channelSwitch = false) {   // the worker task does the network part
  if (jobPending || resReady) { if (forced) setStatus("Busy - try again", 0xFFC040); return false; }
  if (!wifiUp()) { if (forced) setStatus("Update: Wi-Fi not connected", 0xFFC040); return false; }
  job = SmJob(); job.type = J_UPDCHECK; job.id = channelSwitch ? 2 : forced ? 1 : 0; job.mode = cfg.beta ? 1 : 0;
  jobPending = true;
  if (channelSwitch) setStatus(cfg.beta ? "Beta on - finding latest beta..." : "Beta off - finding latest release...", 0x60C0FF, 15000);
  else if (forced) setStatus("Checking for updates...", 0x60C0FF, 15000);
  return true;
}
static void installUpdate(const String& ver, const String& url);
static float smInitial = 0, smRemaining = -1;    // linked spool's full net weight / remaining (from Spoolman)
static bool smNeedsLabel = false;               // linked spool still needs a printed label

static void applySpool(const SmResult& r) {
  TagInfo t; t.ok = true; t.mat = r.mat; t.col = r.col; t.brand = r.brand;
  if (t.mat.length() || t.col.length() || t.brand.length()) applyTag(t);
  selSpool = r.id; smTare = r.tare; smInitial = r.initial; smRemaining = r.remaining; smNeedsLabel = r.needsLabel;
  dirty = true; lastChange = millis();
}

static void openSpoolList(const SmResult& r);   // UI (spool picker)
static void writeNow(); static bool newSpoolWrite = false;   // NEW button: write the tag once the spool exists
static uint32_t protectUntil = 0; static String protectUid;
static void openReuse(const SmResult& r);     // UI: a tag from an archived / empty spool
static void smPoll() {                   // main loop: pick up a finished job
  if (!resReady) return;
  SmResult r = res; resReady = false; needDraw = true;
  if (r.type == J_UPDCHECK) {
    bool sw = r.id == 2;                           // channel switch: go to that channel's newest, even if older
    if (!r.ok) {
      if (sw && r.err.startsWith("No release candidate")) { setStatus("No release yet - staying on " + verLabel(), 0xFFC040, 6000); return; }
      if (r.forced) { setStatus(r.err, 0xFF5050, 5000); beep(600, 150); } return;
    }
    if (sw ? bareVer(r.newVer) == bareVer(FW_VERSION) : verKey(r.newVer) <= verKey(FW_VERSION)) {
      if (r.forced) setStatus("Up to date (" + verLabel() + ")", 0x40E060, 4000); return;
    }
    if (!r.binUrl.length()) { if (r.forced) setStatus(r.newVer + " has no SpoolDial.bin", 0xFF5050, 5000); return; }
    installUpdate(r.newVer, r.binUrl);
    return;
  }
  if (r.type == J_INSTALL) { installDone(r); return; }
  if (r.type != J_UPDCHECK) smNoteResult(r.ok || r.type == J_FLUSH && r.done > 0, r.unreachable);
  if (r.type == J_MEASURE || r.type == J_FLUSH) for (auto& p : r.failed) offQAdd(p.first, p.second);
  if (r.type == J_FLUSH) {
    std::vector<std::pair<int, float>> keep;
    for (auto& p : offQ) { bool sent = true; for (auto& f : r.failed) if (f.first == p.first) sent = false; if (!sent) keep.push_back(p); }
    offQ = keep; saveOffQ();
    if (r.done) setStatus("Sent " + String(r.done) + " saved weight(s) to Spoolman", 0x40E060);
    smReachable = r.ok; return;
  }
  if (!r.ok) {
    smReachable = !r.unreachable;
    if (r.type == J_MEASURE && r.unreachable) setStatus("Spoolman offline - weight saved, will send later", 0xFFC040, 5000);
    else setStatus(r.err, 0xFF5050, 4000);
    beep(600, 150); return;
  }
  smReachable = true;
  switch (r.type) {
    case J_PING: if (r.forced || !offQ.size()) setStatus("Spoolman OK", 0x40E060); break;
    case J_FETCH: {
      if (r.mode == 1 && (r.archived || (r.remaining >= 0 && r.remaining < 5)) && presentReader()) {   // tag of a used-up spool
        openReuse(r); break;
      }
      applySpool(r);
      String msg = "Spool #" + String(r.id) + "  " + selMatName + " " + colorName(selRgb);
      uint32_t col = 0x60C0FF;
      if (r.mode == 1 && scaleBus != SB_NONE && scaleOk && r.remaining >= 0 && smTare > 0 && grams > smTare + 5) {   // placed: compare
        float diff = (grams - smTare) - r.remaining;
        if (fabsf(diff) > cfg.smMismatch) { msg = "Scale " + String((int)roundf(grams - smTare)) + " g vs Spoolman " + String((int)roundf(r.remaining)) + " g - Re-weigh?"; col = 0xFFC040; }
      }
      setStatus(msg, col, 5000); beep(2400, 40); break;
    }
    case J_CREATE: {
      applySpool(r); setStatus("New spool #" + String(r.id) + (r.needsLabel ? " - print a label" : " in Spoolman"), 0x40E060, 4000); beep(2600, 60);
      if (pendingReuseArchive >= 0 && pendingReuseArchive != r.id) { logLine("Tag moved to spool #" + String(r.id) + ", archiving #" + String(pendingReuseArchive)); pendingArchive = pendingReuseArchive; }
      pendingReuseArchive = -1;
      if (newSpoolWrite) {                                  // NEW button: tag gets the spool # (a reused tag is overwritten without asking again)
        newSpoolWrite = false; ReaderState* p = presentReader();
        if (p) { protectUid = p->uid; protectUntil = millis() + 5000; writeNow(); }
      }
      break;
    }
    case J_MEASURE:
      smTare = r.tare > 0 ? r.tare : smTare; smRemaining = r.remaining; if (r.initial > 0) smInitial = r.initial;
      setStatus("Spool #" + String(r.id) + (r.remaining >= 0 ? "  " + String((int)roundf(r.remaining)) + " g left" : "  updated"), 0x40E060, 4000);
      if (cfg.smArchiveBelow > 0 && r.remaining >= 0 && r.remaining < cfg.smArchiveBelow) { pendingArchive = r.id; }
      break;
    case J_FINDTAG:
      if (r.id >= 0) { selSpool = r.id; smTare = 0; pendingFetch = r.id; setStatus("Tag belongs to spool #" + String(r.id), 0x60C0FF); }
      break;
    case J_SETTAG: break;
    case J_SETLOC: setStatus("Spool #" + String(r.id) + " -> " + r.location, 0x40E060); break;
    case J_LABEL: if (r.id == selSpool) smNeedsLabel = r.mode == 1; setStatus(r.mode ? "Spool #" + String(r.id) + " needs a label" : "Label done for #" + String(r.id), 0x40E060); break;
    case J_ARCHIVE: setStatus("Spool #" + String(r.id) + " archived, tag free", 0x40E060); if (selSpool == r.id) { selSpool = -1; smTare = 0; dirty = true; lastChange = millis(); } break;
    case J_LISTS:
      smVendorName = r.vNames; smVendorTare = r.vTares;
      if (cfg.smLists) {
        if (!r.vNames.empty()) { BRANDS.clear(); BRANDS.push_back("Generic"); for (auto& n : r.vNames) if (n.length()) BRANDS.push_back(n); }
        if (!r.mats.empty()) { MATERIALS.clear();
          for (auto& m : r.mats) { Material x { m, 0, 0 }; for (auto& c : cfg.mats) if (c.name.equalsIgnoreCase(m)) x = c; MATERIALS.push_back(x); } }
        resolveSel();
      }
      break;
    case J_LIST: openSpoolList(r); break;
    default: break;
  }
}

static void onTagSpoolId(int id) {        // a tag carried a Spoolman id: link it and pull the details
  if (id < 0) return;
  selSpool = id; smTare = 0;
  if (smOn && wifiUp()) smQueue(J_FETCH, id, "", 1);
}
// ---------------------------------------------------------------- web page
static void writeNow(); static void readNow(); static String fmtWeight(); static void applyScreen(); static void applySound();
static void drawUpd(const String& l1, const String& l2, int pct);
static String webNewSsid, webNewPass; static volatile bool webWifiChange = false;
// Served on your network (http://<name>.local or the IP) and on 192.168.4.1 during phone setup.
// One page, organised in sections; it reads and writes /api/cfg and polls /api/state.
static const char PAGE[] PROGMEM = R"HTML(<!doctype html><html><head><meta charset=utf-8>
<meta name=viewport content="width=device-width,initial-scale=1"><title>SpoolDial</title><style>
body{font-family:system-ui,sans-serif;max-width:560px;margin:0 auto;padding:12px;color:#222}
h1{font-size:22px;margin:6px 0 10px}details{border:1px solid #ddd;border-radius:10px;margin:8px 0;padding:6px 12px}
summary{font-weight:600;cursor:pointer;padding:6px 0}label{display:block;margin:10px 0 3px;font-size:14px}
input[type=text],input[type=password],input[type=number],select,textarea{width:100%;padding:7px;font-size:15px;box-sizing:border-box}
input[type=range]{width:100%}button{padding:8px 14px;margin:8px 6px 0 0;font-size:15px;border-radius:8px;border:1px solid #888;background:#f4f4f4}
.row{display:flex;gap:8px;align-items:center}.row>*{flex:1}.note{font-size:13px;color:#555}.ok{color:#080}.bad{color:#b00}
.sw{display:inline-block;width:14px;height:14px;border-radius:7px;border:1px solid #999;vertical-align:middle;margin-right:4px}
#live{font-size:15px;line-height:1.6}.chk label{display:inline-block;margin:3px 10px 3px 0}</style></head><body>
<h1 id=title>SpoolDial</h1><div id=msg class=note></div>
<details open><summary>Live control</summary><div id=live>loading...</div>
<div class=row><div><label>Type</label><select id=lmat></select></div><div><label>Brand</label><select id=lbrand></select></div></div>
<div class=row><div><label>Colour</label><select id=lcol></select></div><div><label>Spool #</label><input type=number id=lspool></div></div>
<button onclick=setSel()>Apply</button><button onclick="act('read')">Read tag</button><button onclick="act('write')">Write tag</button>
<div id=smbtn><button onclick="act('reweigh')">Re-weigh to Spoolman</button><button onclick="if(confirm('Create a new spool in Spoolman from the current type, brand and colour?'))act('newspool')">New spool</button>
<button onclick="if(confirm('Archive this spool?'))act('archive')">Archive</button>
<div class=row><select id=lloc></select><button onclick="act('loc&v='+encodeURIComponent(lloc.value))">Set location</button></div></div></details>
<details><summary>Wi-Fi</summary><p id=wnote class=note></p><label>Network</label><select id=wssid></select>
<button onclick=scan()>Scan</button><span id=sc class=note></span><label>or type a network name</label><input type=text id=wssid2>
<label>Password (empty = keep current)</label><input type=password id=wpass><button onclick=wifiSave()>Switch network</button>
<p class=note>SpoolDial tries the new network for 20 s. If it connects, the old one is forgotten; if not, it goes back.
The page then moves to the new address (on the Dial's screen, or http://NAME.local).</p></details>
<div id=sections></div>
<details><summary>Lists</summary><p class=note>Use the arrows to change the order (it is the order on the Dial). Save when done.</p>
<b>Materials</b> <span class=note>name, min / max print temperature</span><div id=emats></div>
<button onclick="addRow('mats')">+ Material</button><button onclick="resetList('mats')">Default list</button>
<p><b>Brands</b> <span class=note>name, empty spool weight (g)</span></p><div id=ebrands></div>
<button onclick="addRow('brands')">+ Brand</button><button onclick="resetList('brands')">Default list</button>
<p><b>Colours</b> <span class=note>untick to hide</span></p><div id=ecols></div>
<div class=row><input type=color id=ncol value="#ff8800" style="flex:0 0 50px"><input type=text id=ncoln placeholder="name"><button onclick=addCol()>+ Colour</button></div>
<button onclick="resetList('cols')">Default order</button>
<p><b>Spool locations</b></p><div id=elocs></div><button onclick="addRow('locs')">+ Location</button>
<p><button onclick=saveLists()>Save lists</button></p></details>
<details><summary>Scale calibration</summary><p class=note>1. Empty the cradle and press Zero. 2. Put a known weight on it, enter it, press Calibrate.</p>
<div class=row><button onclick="act('zero')">Zero</button><input type=number id=known placeholder="known weight, g"><button onclick="act('cal&g='+known.value)">Calibrate</button></div></details>
<details id=logd ontoggle="if(this.open)logPoll()"><summary>Live log</summary><p class=note>What SpoolDial is doing, newest at the bottom. Updates every 2 seconds while open.</p>
<pre id=logp style="max-height:320px;overflow:auto;font-size:12px;background:#111;color:#ddd;padding:8px;border-radius:6px;white-space:pre-wrap"></pre>
<button onclick="location='/api/log?dl=1'">Download log</button> <button onclick="$('logp').textContent='';logSeq=0;logPoll()">Reload</button></details>
<details><summary>Updates &amp; maintenance</summary><p id=fw class=note></p>
<button onclick="act('update')">Check for update now</button>
<label>Install a firmware file (SpoolDial.bin)</label><input type=file id=fwf accept=.bin><button onclick=upFw()>Install</button><span id=fwp class=note></span>
<label>Settings backup (passwords are not included)</label><button onclick="location='/backup'">Download backup</button>
<input type=file id=rsf accept=.json><button onclick=restore()>Restore from file</button>
<p><button onclick="if(confirm('Restart SpoolDial?'))act('restart')">Restart</button>
<button onclick="if(confirm('Erase ALL settings, including Wi-Fi?'))act('factory')">Factory reset</button></p></details>
<script>
const $=id=>document.getElementById(id);let C={},S={};let logSeq=0,logT=0;
async function logPoll(){clearTimeout(logT);if(!$('logd').open)return;try{const r=await fetch('/api/log?since='+logSeq);const t=await r.text();
const q=+r.headers.get('X-Log-Seq');if(q<logSeq)$('logp').textContent='';logSeq=q||logSeq;if(t){const p=$('logp'),b=p.scrollTop+p.clientHeight>=p.scrollHeight-8;p.textContent+=t;if(b)p.scrollTop=p.scrollHeight}}catch(e){}
logT=setTimeout(logPoll,2000)}
const SEC=[["Screen",[["screen.bright","Brightness","range",5,255],["screen.dimAfter","Dim after (seconds, 0 = never)","num"],
["screen.dimLevel","Dimmed brightness","range",0,255],["screen.offAfter","Screen off after (seconds, 0 = never)","num"],["screen.rot180","Rotate the screen 180°","bool"]]],
["Sound",[["sound.on","Sound","bool"],["sound.vol","Volume","range",0,255],["sound.dial","Dial clicks","bool"],["sound.touch","Touch sounds","bool"],["sound.tag","Tag sounds","bool"]]],
["Device",[["name","Device name (also sets NAME.local and the phone-setup network)","text"]]],
["Defaults",[["defaults.useAtStart","Start with these (otherwise the last used)","bool"],["defaults.mat","Default type","list","mats"],
["defaults.brand","Default brand","list","brands"],["defaults.color","Default colour","list","colors"],["defaults.readReplaces","Reading a tag replaces the selection (off = only shows it)","bool"]]],
["Tags",[["tags.autoRead","Read tags automatically when placed","bool"],["tags.autoWeigh","Auto-weigh: once a read tag's weight is steady, update the tag and Spoolman","bool"],["tags.weight","Write remaining weight","bool"],["tags.spool","Write Spoolman spool #","bool"],
["tags.temps","Write print temperatures","bool"],["tags.protect","Protect written tags (press WRITE twice to overwrite)","bool"],["tags.batch","Batch mode","bool"]]],
["Scale",[["scale.unit","Units","sel",["grams","kg","% left"]],["scale.fullNet","Full spool net weight, g (for %)","num"],["scale.autoZero","Auto-zero: quietly correct small drift when the cradle is empty","bool"]]],
["Spoolman",[["spoolman.on","Spoolman on","bool"],["spoolman.url","Address, e.g. http://192.168.0.50:7912","text"],["spoolman.autoSend","Send the weight on every tag write","bool"],
["spoolman.location","Location for new spools","text"],["spoolman.archivedNew","Create new spools as archived","bool"],["spoolman.tagField","Store each tag's ID on its spool","bool"],["spoolman.labelFlag","Flag new spools as needing a printed label","bool"],
["spoolman.mismatch","Flag weight differences above (g)","num"],["spoolman.archiveBelow","Archive automatically below (g, 0 = off)","num"],
["spoolman.lists","Use Spoolman's brands and materials","bool"],["spoolman.tares","Use Spoolman's empty-spool weights","bool"]]],
["Security",[["webPass","Password for this page (user: admin; empty = none)","pass"],["apPass","Phone-setup Wi-Fi password (8+ characters)","pass"]]],
["Updates",[["autoUpdate","Update automatically (checks daily)","bool"],["beta","Beta updates (test versions; turning this on or off installs that channel's newest now)","bool"]]]];
const g=(o,k)=>k.split('.').reduce((a,b)=>a&&a[b],o);
function s(o,k,v){const p=k.split('.');let a=o;for(let i=0;i<p.length-1;i++)a=a[p[i]]=a[p[i]]||{};a[p[p.length-1]]=v}
function msg(t,ok){$('msg').innerHTML='<span class='+(ok?'ok':'bad')+'>'+t+'</span>';setTimeout(()=>$('msg').innerHTML='',6000)}
async function j(u,o){const r=await fetch(u,o);const t=await r.text();try{return JSON.parse(t)}catch(e){return{msg:t}}}
function listOpts(k){if(k=='mats')return C.materials.map(m=>[m.name,m.name]);if(k=='brands')return C.brands.map(b=>[b.name,b.name]);
let L=C.builtinColors.filter(c=>!C.hiddenColors.includes(c.hex)).concat(C.customColors);const o=C.colorOrder;
if(o.length)L.sort((a,b)=>(o.indexOf(a.hex)+1||999)-(o.indexOf(b.hex)+1||999));return L.map(c=>[c.hex,c.name])}
function build(){let h='';SEC.forEach((x,si)=>{h+='<details><summary>'+x[0]+'</summary>';x[1].forEach(f=>{const id='f_'+f[0];const v=g(C,f[0]);
if(f[2]=='bool')h+='<label><input type=checkbox id="'+id+'" '+(v?'checked':'')+'> '+f[1]+'</label>';
else if(f[2]=='range')h+='<label>'+f[1]+' <span id="'+id+'_v">'+v+'</span></label><input type=range min='+f[3]+' max='+f[4]+' id="'+id+'" value="'+v+'" oninput="'+id.replace(/\./g,'\\.')+'_v.textContent=this.value">';
else if(f[2]=='list'){const o=listOpts(f[3]);h+='<label>'+f[1]+'</label><select id="'+id+'">'+o.map(x=>'<option value="'+esc(x[0])+'"'+(String(x[0]).toUpperCase()==String(v).toUpperCase()?' selected':'')+'>'+x[1]+'</option>').join('')+'</select>'}
else if(f[2]=='sel')h+='<label>'+f[1]+'</label><select id="'+id+'">'+f[3].map((o,i)=>'<option value='+i+(v==i?' selected':'')+'>'+o+'</option>').join('')+'</select>';
else h+='<label>'+f[1]+'</label><input type='+(f[2]=='num'?'number':f[2]=='pass'?'password':'text')+' id="'+id+'" value="'+(f[2]=='pass'?'':(v??''))+'"'+(f[2]=='pass'?' placeholder="(unchanged)"':'')+'>'});
h+='<button onclick="saveSec('+si+')">Save</button></details>'});$('sections').innerHTML=h}
async function saveSec(si){const b=document.getElementById('f_beta');if(b&&SEC[si][1].some(f=>f[0]=='beta')&&b.checked&&!C.beta&&!confirm('Turn on beta updates?\n\nBetas are test versions and may have bugs. SpoolDial will download and install the newest beta now, then keep updating to new betas.\n\nYou can turn beta off at any time; it then goes back to the newest release.')){b.checked=false;return}if(b&&SEC[si][1].some(f=>f[0]=='beta')&&!b.checked&&C.beta&&!confirm('Turn off beta updates?\n\nSpoolDial will download and install the newest release now. Until 2.0 is ready that is a \'Please stand by\' screen; turn beta back on there (hold the dial > Settings) to return.')){b.checked=true;return}const o={};SEC[si][1].forEach(f=>{const e=document.getElementById('f_'+f[0]);let v=f[2]=='bool'?e.checked:e.value;
if(f[2]=='num'||f[2]=='range'||f[2]=='sel')v=Number(v);if(f[2]=='pass'&&!v)return;s(o,f[0],v)});
const r=await j('/api/cfg',{method:'POST',body:JSON.stringify(o)});msg(r.msg||'Saved',!r.err);load()}
let E={};
const esc=v=>String(v??'').replace(/"/g,'&quot;');
const FIELDS={mats:[['name','text',''],['tmin','number','60px'],['tmax','number','60px']],brands:[['name','text',''],['spool_g','number','70px']],locs:[['v','text','']]};
function draw(k){const L=E[k],d=$(k=='cols'?'ecols':'e'+k);d.innerHTML=L.map((r,i)=>'<div class=row style="margin:3px 0">'+
(k=='cols'?'<input type=checkbox style="flex:0 0 20px" '+(r.hidden?'':'checked')+' onchange="E.cols['+i+'].hidden=!this.checked"><span class=sw style="flex:0 0 14px;background:#'+r.hex+'"></span>'+
(r.custom?'<input type=text value="'+esc(r.name)+'" oninput="E.cols['+i+'].name=this.value">':'<span>'+r.name+'</span>'):
FIELDS[k].map(f=>'<input type='+f[1]+' value="'+esc(r[f[0]])+'" style="'+(f[2]?'flex:0 0 '+f[2]:'')+'" oninput="E.'+k+'['+i+'].'+f[0]+'=this.value">').join(''))+
'<button style="flex:0 0 34px;margin:0;padding:6px" onclick="mv(\''+k+'\','+i+',-1)">&#9650;</button><button style="flex:0 0 34px;margin:0;padding:6px" onclick="mv(\''+k+'\','+i+',1)">&#9660;</button>'+
((k!='cols'||r.custom)?'<button style="flex:0 0 34px;margin:0;padding:6px" onclick="E.'+k+'.splice('+i+',1);draw(\''+k+'\')">&#10005;</button>':'<span style="flex:0 0 34px"></span>')+'</div>').join('')}
function mv(k,i,d){const L=E[k],j=i+d;if(j<0||j>=L.length)return;[L[i],L[j]]=[L[j],L[i]];draw(k)}
function addRow(k){E[k].push(k=='mats'?{name:'',tmin:0,tmax:0}:k=='brands'?{name:'',spool_g:0}:{v:''});draw(k)}
function addCol(){const h=$('ncol').value.replace('#','').toUpperCase();E.cols.push({hex:h,name:$('ncoln').value||'#'+h,custom:1,hidden:0});draw('cols')}
function colsDefault(){return C.builtinColors.map(c=>({hex:c.hex,name:c.name,custom:0,hidden:C.hiddenColors.includes(c.hex)?1:0})).concat(C.customColors.map(c=>({hex:c.hex,name:c.name,custom:1,hidden:0})))}
function resetList(k){if(k=='mats')E.mats=C.defaultMaterials.map(x=>({...x}));if(k=='brands')E.brands=C.defaultBrands.map(x=>({...x}));
if(k=='cols'){const cur={};E.cols.forEach(c=>cur[c.hex]=c);E.cols=colsDefault().map(c=>cur[c.hex]||c).concat(E.cols.filter(c=>c.custom&&!C.customColors.some(x=>x.hex==c.hex)))}draw(k)}
function fillLists(){E.mats=C.materials.map(x=>({...x}));E.brands=C.brands.map(x=>({...x}));E.locs=C.locations.map(v=>({v}));
let cols=colsDefault();if(C.colorOrder.length){const o=[];C.colorOrder.forEach(h=>{const c=cols.find(x=>x.hex==h);if(c)o.push(c)});cols.forEach(c=>{if(!o.includes(c))o.push(c)});cols=o}
E.cols=cols;['mats','brands','locs','cols'].forEach(draw)}
async function saveLists(){const o={materials:E.mats.filter(m=>m.name.trim()).map(m=>({name:m.name.trim(),tmin:+m.tmin||0,tmax:+m.tmax||0})),
brands:E.brands.filter(b=>b.name.trim()).map(b=>({name:b.name.trim(),spool_g:+b.spool_g||0})),locations:E.locs.map(l=>l.v.trim()).filter(x=>x),
customColors:E.cols.filter(c=>c.custom).map(c=>({hex:c.hex,name:c.name})),hiddenColors:E.cols.filter(c=>c.hidden&&!c.custom).map(c=>c.hex),colorOrder:E.cols.map(c=>c.hex)};
const r=await j('/api/cfg',{method:'POST',body:JSON.stringify(o)});msg(r.msg||'Lists saved',!r.err);load()}
async function load(){C=await j('/api/cfg');$('title').textContent=C.name;document.title=C.name;build();fillLists();
$('fw').textContent='Firmware v'+C.fw+(parseInt(C.fw)<2||C.fw.includes('-')?' beta':'')+(C.beta?' (beta updates on)':'')+(C.updErr?' - last update error: '+C.updErr:'');const w=C.wifi;$('wnote').innerHTML=(w.note?w.note+'<br>':'')+'Connected to '+w.ssid+(w.ip?', '+w.ip:'');
$('wssid').innerHTML='<option value="'+w.ssid+'">'+w.ssid+' (current)</option>';
$('lloc').innerHTML=C.locations.map(l=>'<option>'+l+'</option>').join('');state()}
async function state(){S=await j('/api/state');const sel=(id,arr,cur)=>{const e=$(id);if(document.activeElement==e)return;e.innerHTML=arr.map(x=>'<option'+(x==cur?' selected':'')+'>'+x+'</option>').join('')};
sel('lmat',S.mats,S.mat);sel('lbrand',S.brands,S.brand);const lc=$('lcol');if(document.activeElement!=lc)lc.innerHTML=S.colors.map(c=>'<option value="'+c.hex+'"'+(c.hex==S.color?' selected':'')+'>'+c.name+'</option>').join('')+(S.colors.some(c=>c.hex==S.color)?'':'<option selected value="'+S.color+'">#'+S.color+'</option>');
if(document.activeElement!=$('lspool'))$('lspool').value=S.spool>=0?S.spool:'';$('smbtn').style.display=S.smOn?'':'none';
$('live').innerHTML='<span class=sw style="background:#'+S.color+'"></span><b>'+S.mat+'</b> · '+S.brand+' · '+S.colorName+(S.spool>=0?' · spool #'+S.spool:'')+
'<br>Tag: '+(S.tag?'<span class=ok>on reader ('+S.tag+')</span>':'none')+(S.scale?' &nbsp; Scale: <b>'+S.weight+'</b>':'')+
(S.smOn?' &nbsp; Spoolman: '+(S.smOk?'<span class=ok>OK</span>':'<span class=bad>offline</span>')+(S.queued?' ('+S.queued+' queued)':''):'')+(S.status?'<br><i>'+S.status+'</i>':'')}
async function setSel(){const r=await j('/api/do?a=sel&mat='+encodeURIComponent(lmat.value)+'&brand='+encodeURIComponent(lbrand.value)+'&color='+lcol.value+'&spool='+(lspool.value||-1),{method:'POST'});msg(r.msg,!r.err);state()}
async function act(a){const r=await j('/api/do?a='+a,{method:'POST'});msg(r.msg,!r.err);setTimeout(state,800)}
function scan(){$('sc').textContent=' scanning...';fetch('/scan').then(r=>r.json()).then(x=>{if(x.scanning){setTimeout(scan,1200);return}
const e=$('wssid');x.nets.forEach(n=>{const o=document.createElement('option');o.value=n.ssid;o.textContent=n.ssid+' ('+n.rssi+' dBm)';e.appendChild(o)});$('sc').textContent=' '+x.nets.length+' found'})}
async function wifiSave(){const ss=$('wssid2').value.trim()||$('wssid').value;const r=await j('/api/wifi',{method:'POST',body:JSON.stringify({ssid:ss,pass:$('wpass').value})});msg(r.msg,!r.err)}
async function upFw(){const f=$('fwf').files[0];if(!f)return;const d=new FormData();d.append('f',f);$('fwp').textContent=' uploading...';
const r=await j('/fw',{method:'POST',body:d});$('fwp').textContent=' '+(r.msg||'')}
async function restore(){const f=$('rsf').files[0];if(!f)return;const t=await f.text();const r=await j('/restore',{method:'POST',body:t});msg(r.msg,!r.err);load()}
load();setInterval(state,2000);
</script></body></html>)HTML";

static bool webAuth() {
  if (!cfg.webPass.length() || apMode && WiFi.softAPgetStationNum() && web->client().localIP() == WiFi.softAPIP()) return true;
  if (web->authenticate("admin", cfg.webPass.c_str())) return true;
  web->requestAuthentication(BASIC_AUTH, "SpoolDial"); return false;
}
#define AUTH if (!webAuth()) return
static void sendJson(JsonDocument& d) { String s; serializeJson(d, s); web->send(200, "application/json", s); }
static void sendMsg(const String& m, bool err = false) { JsonDocument d; d["msg"] = m; if (err) d["err"] = true; sendJson(d); }

static void webRoot() { AUTH; web->send_P(200, "text/html", PAGE); }
static void webCfgGet() {
  AUTH; JsonDocument d; cfgToJson(d, false);
  JsonArray b = d["builtinColors"].to<JsonArray>();
  for (int i = 0; i < N_BUILTIN_SW; i++) { JsonObject o = b.add<JsonObject>(); o["hex"] = hex6(BUILTIN_SW[i].rgb); o["name"] = BUILTIN_SW[i].name; }
  JsonArray dm = d["defaultMaterials"].to<JsonArray>();
  for (auto& m : DEF_MATS) { JsonObject o = dm.add<JsonObject>(); o["name"] = m.name; o["tmin"] = m.tmin; o["tmax"] = m.tmax; }
  JsonArray db = d["defaultBrands"].to<JsonArray>();
  for (auto& b : DEF_BRANDS) { JsonObject o = db.add<JsonObject>(); o["name"] = b.name; o["spool_g"] = b.tare; }
  JsonObject w = d["wifi"].to<JsonObject>(); w["ssid"] = wifiUp() ? WiFi.SSID() : wifiSsid;
  w["ip"] = wifiUp() ? WiFi.localIP().toString() : ""; w["note"] = netNote;
  d["updErr"] = prefs.getString("upderr", "");
  sendJson(d);
}
static void applyCfgChange() { buildLists(); if (cfg.smLists) smQueue(J_LISTS, -1, "", 0, true); resolveSel(); applyScreen(); applySound(); saveCfg(); needDraw = true; }
static void webCfgPost() {
  AUTH; JsonDocument d;
  if (deserializeJson(d, web->arg("plain"))) { sendMsg("Bad data", true); return; }
  bool wasBeta = cfg.beta;
  cfgFromJson(d.as<JsonVariantConst>()); applyCfgChange();
  if (cfg.beta != wasBeta) { updQueue(true, true); sendMsg(cfg.beta ? "Beta on - installing the newest beta (watch the Dial)" : "Beta off - going back to the newest release (watch the Dial)"); return; }
  sendMsg("Saved");
}
static void webState() {
  AUTH; JsonDocument d;
  d["mat"] = selMatName; d["brand"] = selBrandName; d["color"] = hex6(selRgb); d["colorName"] = colorName(selRgb); d["spool"] = selSpool;
  ReaderState* p = presentReader(); d["tag"] = p ? p->uid : String("");
  d["scale"] = scaleBus != SB_NONE; d["weight"] = fmtWeight(); d["grams"] = grams;
  d["smOn"] = smOn; d["smOk"] = smReachable; d["queued"] = (int)offQ.size(); d["batch"] = cfg.batch;
  d["status"] = millis() < statusUntil ? statusText : String("");
  JsonArray m = d["mats"].to<JsonArray>(); for (auto& x : MATERIALS) m.add(x.name);
  JsonArray b = d["brands"].to<JsonArray>(); for (auto& x : BRANDS) b.add(x);
  JsonArray c = d["colors"].to<JsonArray>();
  for (auto& x : SWATCHES) { JsonObject o = c.add<JsonObject>(); o["hex"] = hex6(x.rgb); o["name"] = x.name; }
  sendJson(d);
}
static volatile bool webRestart = false, webFactory = false;
static void webDo() {
  AUTH; String a = web->arg("a");
  if (a == "write") { writeNow(); sendMsg(statusText); }
  else if (a == "read") { readNow(); sendMsg(statusText); }
  else if (a == "zero") { zeroScale(); sendMsg("Scale zeroed"); }
  else if (a == "cal") {
    float k = web->arg("g").toFloat();
    if (k <= 0 || gramsRaw <= 1) { sendMsg("Put the known weight on first, then enter it", true); return; }
    cfg.cal = k / gramsRaw; saveCfg(); sendMsg("Calibrated: factor " + String(cfg.cal, 4));
  }
  else if (a == "sel") {
    String m = web->arg("mat"), b = web->arg("brand"), c = web->arg("color"); int sp = web->arg("spool").toInt();
    if (m.length()) selMatName = m; if (b.length()) selBrandName = b; if (c.length() == 6) selRgb = hexToRgb(c);
    if (sp != selSpool) { selSpool = sp; smTare = 0; if (sp >= 0) smQueue(J_FETCH, sp, "", 0, true); }
    resolveSel(); dirty = true; lastChange = millis(); needDraw = true; sendMsg("Selection set on the Dial");
  }
  else if (a == "reweigh") { if (selSpool < 0) sendMsg("Link a spool first", true); else { smQueue(J_MEASURE, selSpool); sendMsg("Sending weight to Spoolman"); } }
  else if (a == "newspool") { smQueue(J_CREATE, -1, lastTagUid); sendMsg("Creating spool in Spoolman"); }
  else if (a == "archive") { if (selSpool < 0) sendMsg("No spool linked", true); else { smQueue(J_ARCHIVE, selSpool); sendMsg("Archiving spool #" + String(selSpool)); } }
  else if (a == "loc") { if (selSpool < 0) sendMsg("No spool linked", true); else { smQueue(J_SETLOC, selSpool, web->arg("v")); sendMsg("Setting location"); } }
  else if (a == "update") { updQueue(true); sendMsg("Checking - watch the Dial. If an update is found it installs and restarts."); }
  else if (a == "restart") { sendMsg("Restarting"); webRestart = true; }
  else if (a == "factory") { sendMsg("Erasing settings and restarting"); webFactory = true; }
  else sendMsg("Unknown action", true);
}
static void webWifi() {
  AUTH; JsonDocument d;
  if (deserializeJson(d, web->arg("plain"))) { sendMsg("Bad data", true); return; }
  String ss = d["ssid"] | ""; String pw = d["pass"] | ""; ss.trim();
  if (!ss.length()) { sendMsg("No network given", true); return; }
  webNewSsid = ss; webNewPass = pw; webWifiChange = true;
  sendMsg("Trying " + ss + " for 20 s - this page will disconnect. If it fails, SpoolDial returns to " + wifiSsid + ".");
}
static void webBackup() {
  AUTH; JsonDocument d; cfgToJson(d, false); d["backup"] = "SpoolDial settings";
  String s; serializeJsonPretty(d, s);
  web->sendHeader("Content-Disposition", "attachment; filename=\"" + cfg.name + "-settings.json\"");
  web->send(200, "application/json", s);
}
static void webRestore() {
  AUTH; JsonDocument d;
  if (deserializeJson(d, web->arg("plain")) || d["backup"].isNull()) { sendMsg("Not a SpoolDial backup file", true); return; }
  d.remove("webPass"); d.remove("apPass");               // passwords stay as they are
  cfgFromJson(d.as<JsonVariantConst>()); applyCfgChange();
  sendMsg("Settings restored");
}
static void webLog() {                    // live log: ?since=<seq> returns only newer lines; ?dl=1 downloads it
  AUTH;
  uint32_t since = web->hasArg("since") ? (uint32_t)web->arg("since").toInt() : 0;
  String o; uint32_t first = logSeq - logCount;
  for (int i = 0; i < logCount; i++) {
    uint32_t seq = first + i + 1; if (seq <= since) continue;
    o += logBuf[(logHead + LOG_N - logCount + i) % LOG_N]; o += '\n';
  }
  if (web->hasArg("dl")) { web->sendHeader("Content-Disposition", "attachment; filename=spooldial-log.txt"); web->send(200, "text/plain", o); return; }
  web->sendHeader("X-Log-Seq", String(logSeq)); web->send(200, "text/plain", o);
}
static String fwMsg;
static void webFwDone() { AUTH; bool ok = !Update.hasError(); sendMsg(ok ? "Installed - restarting" : "Install failed: " + fwMsg, !ok); if (ok) webRestart = true; }
static void webFwUpload() {
  if (cfg.webPass.length() && !web->authenticate("admin", cfg.webPass.c_str())) return;
  HTTPUpload& u = web->upload();
  if (u.status == UPLOAD_FILE_START) { fwMsg = ""; drawUpd("Installing firmware", "from the web page", 0); if (!Update.begin(UPDATE_SIZE_UNKNOWN)) fwMsg = Update.errorString(); }
  else if (u.status == UPLOAD_FILE_WRITE) { if (Update.write(u.buf, u.currentSize) != u.currentSize) fwMsg = Update.errorString(); }
  else if (u.status == UPLOAD_FILE_END) { if (!Update.end(true)) fwMsg = Update.errorString(); else drawUpd("Installed", "restarting...", 100); }
}
static void webScan() {
  AUTH;
  int k = WiFi.scanComplete();
  if (k == WIFI_SCAN_RUNNING) { web->send(200, "application/json", "{\"scanning\":true}"); return; }
  if (k < 0) { WiFi.scanNetworks(true); web->send(200, "application/json", "{\"scanning\":true}"); return; }
  JsonDocument d; JsonArray a = d["nets"].to<JsonArray>();
  for (int i = 0; i < k && i < 20; i++) {
    if (!WiFi.SSID(i).length()) continue;
    JsonObject o = a.add<JsonObject>(); o["ssid"] = WiFi.SSID(i); o["rssi"] = WiFi.RSSI(i);
  }
  WiFi.scanDelete(); sendJson(d);
}
static String hostName() {                // "SpoolDial-Garage" -> garage, anything else -> lower-case name
  String n = cfg.name; n.toLowerCase();
  if (n.startsWith("spooldial-") && n.length() > 10) n = n.substring(10);
  String o; for (char c : n) o += isalnum((unsigned char)c) ? c : '-';
  while (o.startsWith("-")) o.remove(0, 1); while (o.endsWith("-")) o.remove(o.length() - 1);
  return o.length() ? o : String("spooldial");
}
static void webStart() {
  if (web) return;
  web = new WebServer(80);
  web->on("/", HTTP_GET, webRoot);
  web->on("/api/cfg", HTTP_GET, webCfgGet); web->on("/api/cfg", HTTP_POST, webCfgPost);
  web->on("/api/state", HTTP_GET, webState); web->on("/api/do", HTTP_POST, webDo); web->on("/api/wifi", HTTP_POST, webWifi);
  web->on("/scan", HTTP_GET, webScan); web->on("/backup", HTTP_GET, webBackup); web->on("/restore", HTTP_POST, webRestore);
  web->on("/fw", HTTP_POST, webFwDone, webFwUpload); web->on("/api/log", HTTP_GET, webLog);
  web->onNotFound([]() { web->sendHeader("Location", "/"); web->send(302, "text/plain", ""); });
  web->begin();
}
static void apStart() {
  apName = cfg.name;
  if (cfg.name == "SpoolDial") { uint8_t m[6]; WiFi.macAddress(m); char n[24]; snprintf(n, sizeof n, "SpoolDial-%02X%02X", m[4], m[5]); apName = n; }
  apMode = true; netApply();
  WiFi.softAP(apName.c_str(), cfg.apPass.length() >= 8 ? cfg.apPass.c_str() : "spooldial");
  webStart();
}
static void apStop() {
  WiFi.softAPdisconnect(true);
  apMode = false; netApply();
}
// ---------------------------------------------------------------- UI
// Home: big rows (Type, Brand, Colour, and Spool when Spoolman is on), READ / WRITE, BATCH.
// Turn the dial or tap to highlight, press the dial or tap the highlighted item to open it.
// Lists: turn or tap to move, press or tap the middle to choose. Hold the dial = back.
// Hold the dial on the home screen = Settings.
enum UiMode { UI_HOME, UI_PICK_MAT, UI_PICK_BRAND, UI_PICK_COLOR, UI_SETTINGS, UI_SETGRP, UI_TEXT, UI_SCAN, UI_AP,
              UI_ADJUST, UI_SPOOLMENU, UI_SPOOLLIST, UI_LOCLIST, UI_CONFIRM, UI_UPDATING, UI_ZERO, UI_NEWSPOOL, UI_NEWREVIEW };
static UiMode ui = UI_HOME;
static int homeCur = 0;
static int pickCursor = 0;
static int colorPrev = -1;                 // colour bead last drawn (-1 = full redraw needed)
static uint32_t lastInput = 0;
static long encLast = 0;
static bool screenAsleep = false, screenDim = false;

static const uint16_t C_ROW = 0x18E3, C_HI = 0x1A7F, C_DIM = 0x8410;

static void textFit(const String& s, int maxw, const lgfx::IFont* big, const lgfx::IFont* small) {
  canvas.setFont(big);
  if (canvas.textWidth(s) > maxw) canvas.setFont(small);
}

// ---- sounds (Settings > Sound)
static void sndUi(int f, int ms) { if (cfg.sound && cfg.clkTouch) M5Dial.Speaker.tone(f, ms); }
static void sndTick() { if (cfg.sound && cfg.clkDial) M5Dial.Speaker.tone(6000, 6); }
static void applySound() { M5Dial.Speaker.setVolume(cfg.vol); }
static void applyScreen() {
  M5Dial.Display.setRotation(cfg.rot180 ? 2 : 0);
  M5Dial.Display.setBrightness(cfg.bright); screenDim = screenAsleep = false;
  colorPrev = -1; needDraw = true;
}

// ---- weight in the chosen unit, net of the empty spool. Works with or without Spoolman:
// empty-spool weight = the brand selected on the Dial (brand list / learned), else the linked Spoolman spool's.
static float curTare() { float b = tareFor(selBrand); return b > 0 ? b : (selSpool >= 0 && smTare > 0 ? smTare : 0); }
static String fmtWeight() {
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
static void btnGeom(int k, int& x, int& y, int& w, int& h) {     // k 0 = NEW (spool), 1 = WRITE
  y = nRows() == 4 ? 194 : 192; h = 28; w = 62; x = k == 0 ? 56 : 122;
}
// Wi-Fi symbol: green = connected, yellow = connecting / trying a network, red = problem
static uint32_t wifiDownSince = 0;
static const uint16_t WIFI_YELLOW = 0xFE60;            // warm yellow (255,204,0): clearly not green
static uint16_t wifiColor() {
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
static uint16_t smColor() {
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

static void drawHome() {
  canvas.fillSprite(TFT_BLACK);
  canvas.setTextDatum(middle_center);
  ReaderState* p = presentReader();
  {                                                      // BATCH button (top)
    bool hi = homeCur == nRows() + 2;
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
  for (int k = 0; k < 2; k++) {
    int x, y, w, h; btnGeom(k, x, y, w, h);
    bool hi = (homeCur == nRows() + k);
    canvas.fillRoundRect(x, y, w, h, h / 2, hi ? (k ? 0x2589 : C_HI) : C_ROW);
    if (hi) canvas.drawRoundRect(x - 1, y - 1, w + 2, h + 2, h / 2 + 1, TFT_WHITE);
    canvas.setTextDatum(middle_center); canvas.setFont(&fonts::FreeSansBold9pt7b);
    canvas.setTextColor(hi ? TFT_WHITE : C_DIM);
    canvas.drawString(k ? "WRITE" : "NEW", x + w / 2, y + h / 2 + 1);
  }
  if (millis() < flashUntil) for (int k = 0; k < 3; k++) canvas.drawCircle(120, 120, 118 - k, c565(flashColor));
  canvas.pushSprite(0, 0);
}
static int homeHit(int tx, int ty) {
  for (int i = 0; i < nRows(); i++) {
    int x, y, w, h; rowGeom(i, x, y, w, h);
    if (tx >= x - 6 && tx <= x + w + 6 && ty >= y - 2 && ty <= y + h + 2) return i;
  }
  for (int k = 0; k < 2; k++) {
    int x, y, w, h; btnGeom(k, x, y, w, h);
    if (tx >= x - 4 && tx <= x + w + 4 && ty >= y - 3 && ty <= y + h + 10) return nRows() + k;
  }
  return -1;
}

// ---- settings model: groups of items
enum ItemKind { K_TOGGLE, K_NUM, K_ACTION, K_INFO, K_CHOICE };
struct Item { const char* name; ItemKind kind; };
enum Group { G_WIFI, G_SPOOLMAN, G_SCREEN, G_SOUND, G_TAGS, G_SCALE, G_UPDATES, G_DEVICE, G_COUNT };
static const char* GROUP_NAMES[G_COUNT] = { "Wi-Fi", "Spoolman", "Screen", "Sound", "Tags", "Scale", "Updates", "Device" };
static const Item G_ITEMS[G_COUNT][8] = {
  { {"Network", K_ACTION}, {"Password", K_ACTION}, {"Status", K_INFO}, {"Web page", K_INFO}, {"Phone setup", K_ACTION} },
  { {"Spoolman", K_TOGGLE}, {"Address", K_ACTION}, {"Test connection", K_ACTION}, {"Send weight on write", K_TOGGLE},
    {"Use Spoolman lists", K_TOGGLE}, {"Use Spoolman weights", K_TOGGLE}, {"Queued weights", K_INFO}, {"Flag new for label", K_TOGGLE} },
  { {"Brightness", K_NUM}, {"Dim after", K_NUM}, {"Dimmed level", K_NUM}, {"Screen off after", K_NUM}, {"Rotate 180", K_TOGGLE} },
  { {"Sound", K_TOGGLE}, {"Volume", K_NUM}, {"Dial clicks", K_TOGGLE}, {"Touch sounds", K_TOGGLE}, {"Tag sounds", K_TOGGLE} },
  { {"Auto-read tags", K_TOGGLE}, {"Reading replaces selection", K_TOGGLE}, {"Write weight", K_TOGGLE},
    {"Write spool #", K_TOGGLE}, {"Write temperatures", K_TOGGLE}, {"Protect written tags", K_TOGGLE}, {"Batch mode", K_TOGGLE}, {"Auto-weigh", K_TOGGLE} },
  { {"Units", K_CHOICE}, {"Zero scale", K_ACTION}, {"Full spool (g)", K_NUM}, {"Calibrate", K_INFO}, {"Auto-zero", K_TOGGLE} },
  { {"Auto update", K_TOGGLE}, {"Beta updates", K_TOGGLE}, {"Check now", K_ACTION}, {"Version", K_INFO} },
  { {"Name", K_ACTION}, {"Lists, backup, security", K_INFO}, {"Restart", K_ACTION}, {"Factory reset", K_ACTION} },
};
static const int G_COUNTS[G_COUNT] = { 5, 8, 5, 5, 8, 5, 4, 4 };
static int curGroup = 0;
static String hostName();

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
      case 5: return onOff(cfg.protect); case 6: return onOff(cfg.batch); case 7: return onOff(cfg.autoWeigh); } break;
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
static const int MAX_SCAN = 15;
static String scanSsid[MAX_SCAN]; static int scanN = -1;     // -1 = scanning
enum TextTarget { T_PASS, T_SMURL, T_SSID, T_SPOOL, T_NAME };
static TextTarget textTarget = T_PASS;
static String textBuf;
static const char* TXT_SYMS = ".-_:/@!#$%&*+=?";
enum SpoolAct { SA_NUMBER, SA_RECENT, SA_MATCH, SA_REWEIGH, SA_LOCATION, SA_ARCHIVE, SA_NEW, SA_LABEL, SA_UNLINK, SA_COUNT };
static const char* SPOOL_ACTS[SA_COUNT] = { "Type a spool #", "Recent spools", "Matching spools", "Re-weigh now",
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
    case UI_TEXT: return textTarget == T_SPOOL ? 2 + 10 : 3 + 26 + 26 + 10 + (int)strlen(TXT_SYMS);
    default: return 1;
  }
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
    default: return "";
  }
}
static String listSub(int i) {
  if (ui == UI_SETGRP && i < G_COUNTS[curGroup]) return itemValue(curGroup, i);
  if (ui == UI_PICK_MAT && MATERIALS[i].tmin > 0) return String(MATERIALS[i].tmin) + "-" + String(MATERIALS[i].tmax) + " C";
  if (ui == UI_SPOOLMENU && i == SA_REWEIGH) return fmtWeight();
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
    default: return "";
  }
}

static void drawList() {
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
static void drawText() {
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
static void drawAdjust() {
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
static void drawConfirm() {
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
static void drawColor() {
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
static void drawAp() {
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
struct AutoWeigh { bool armed = false; String uid; TagInfo t; uint32_t at = 0; bool force = false; int prev = -1; };
static AutoWeigh aw;
static SmResult reuseFrom;
static void reuseGo() { TagInfo t; t.ok = true; t.mat = reuseFrom.mat; t.col = reuseFrom.col; t.brand = reuseFrom.brand; applyTag(t);
  reuseOld = reuseFrom.id; reuseOldArchived = reuseFrom.archived;
  selSpool = -1; smNeedsLabel = false; dirty = true; lastChange = millis(); openList(UI_NEWREVIEW, 3); }
static void openReuse(const SmResult& r) {
  reuseFrom = r; aw.armed = false; logLine("Tag of spool #" + String(r.id) + (r.archived ? " (archived)" : " (empty)") + " - offer reuse");
  askConfirm("Reuse this tag?", reuseGo, UI_HOME,
             "It belongs to spool #" + String(r.id) + ",|" + String(r.archived ? "which is archived." : "which is empty.") + "|Press: new spool, same filament|Hold: leave it");
  sndUi(1200, 120);
}
static void openSpoolList(const SmResult& r) {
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
    case UI_PICK_MAT: case UI_PICK_BRAND: pickDone(); break;
    case UI_NEWREVIEW: reuseOld = -1; reuseOldArchived = false; if (nRecent) openList(UI_NEWSPOOL, 0); else goHome(); break;
    default: goHome();
  }
  sndUi(1800, 20);
}

static void writeNow() {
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
static int stableRef = INT_MIN; static uint32_t stableSince = 0;   // scale steady (within 2 g) since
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
static float awTare() {                     // empty-spool weight for the tag on the reader
  const TagInfo& t = aw.t;
  int sid = t.smId >= 0 ? t.smId : (selSpool >= 0 && lastTagUid == aw.uid ? selSpool : -1);
  float tare = (t.brand.length() == 0 || t.brand.equalsIgnoreCase(selBrandName)) ? curTare() : tareForName(t.brand);
  if (tare <= 0 && sid >= 0 && sid == selSpool && smTare > 0) tare = smTare;
  return tare;
}
// The cradle must hold at least this much before a weight counts: 20 g, and half the empty spool (capped
// at 100 g) - so a spool resting half off the cradle isn't filed as nearly empty.
static float awPadBar(float tare) { return max(20.0f, min(100.0f, 0.5f * tare)); }
static void autoWeighNow(ReaderState& p);
static void awForceGo() { ReaderState* p = presentReader(); if (p && p->uid == aw.uid) { aw.force = true; autoWeighNow(*p); } }
static void autoWeighNow(ReaderState& p) {
  const TagInfo& t = aw.t;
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

static void handleTagData(const TagInfo& t, const String& uid, bool manual) {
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
static void readNow() {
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

static void doRestart() { saveSel(); delay(200); ESP.restart(); }
static void doFactory() { prefs.clear(); delay(200); ESP.restart(); }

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

static void handleHome() {
  int n = nRows() + 3;                     // rows, READ, WRITE, BATCH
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
    int i = touchY < 36 ? nRows() + 2 : homeHit(touchX, touchY);
    if (i < 0) return;
    if (i != homeCur) { homeCur = i; sndUi(5000, 10); needDraw = true; return; }   // first tap highlights
  }
activate:
  if (homeCur == nRows() + 2) {
    cfg.batch = !cfg.batch; saveCfg(); needDraw = true;
    setStatus(batch ? "Batch ON: new tags are written" : "Batch OFF", batch ? 0xFFA040 : 0xFFFFFF);
    sndUi(batch ? 3000 : 1500, 120);
  }
  else if (homeCur == nRows()) newSpool();
  else if (homeCur == nRows() + 1) writeNow();
  else if (homeCur == 0) openPicker(UI_PICK_MAT);
  else if (homeCur == 1) openPicker(UI_PICK_BRAND);
  else if (homeCur == 2) openPicker(UI_PICK_COLOR);
  else openList(UI_SPOOLMENU, 0);
}

static void handleList() {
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

static void handleText() {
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

static void handleAdjust() {
  int* v; int lo, hi, st; numItem(curGroup, pickCursor, v, lo, hi, st);
  int d = encSteps(true);
  if (d) { *v = constrain(*v + d * st, lo, hi);
    if (curGroup == G_SCREEN && pickCursor == 0) M5Dial.Display.setBrightness(cfg.bright);
    if (curGroup == G_SOUND && pickCursor == 1) applySound(); }
  auto t = M5Dial.Touch.getDetail();
  if (M5Dial.BtnA.wasHold()) { *v = adjOrig; applyScreen(); applySound(); openGroup(curGroup, pickCursor); return; }
  if (M5Dial.BtnA.wasClicked() || t.wasReleased()) { saveCfg(); applyScreen(); applySound(); sndUi(3200, 30); openGroup(curGroup, pickCursor); }
}

// ---- start-up: clear the scale, then zero it
static uint32_t zeroAskUntil = 0;
static void drawZero() {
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
static void handleZero() {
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

static void handleConfirm() {
  encSteps();
  auto t = M5Dial.Touch.getDetail();
  if (M5Dial.BtnA.wasHold()) { ui = confirmBack; needDraw = true; return; }
  if (M5Dial.BtnA.wasClicked() || t.wasReleased()) { if (confirmFn) confirmFn(); if (ui == UI_CONFIRM) { ui = confirmBack; needDraw = true; } }
}

static void handleColor() {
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

static void handleAp() {
  encSteps();
  auto t = M5Dial.Touch.getDetail();
  if (M5Dial.BtnA.wasClicked() || M5Dial.BtnA.wasHold() || t.wasReleased()) {
    apStop(); openGroup(G_WIFI, 4); setStatus("Phone setup closed", 0xFFFFFF);
  }
}
// ---- install a firmware update (blocking, with a progress screen; restarts when done)
static void drawUpd(const String& l1, const String& l2, int pct) {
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
static void installUpdate(const String& ver, const String& url) {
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
    h.setUserAgent("SpoolDial/" FW_VERSION);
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
static void runInstall(const SmJob& j, SmResult& r) {
  WiFi.setSleep(false);                                  // Wi-Fi power saving cuts download speed several times over
  for (int attempt = 1; attempt <= 3; attempt++) {
    if (downloadOnce(j.str, r.err)) { r.ok = true; return; }
    r.err = "try " + String(attempt) + ": " + r.err;
    vTaskDelay(pdMS_TO_TICKS(1500));
  }
}
static void installDone(const SmResult& r) {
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

// ---------------------------------------------------------------- main
void setup() {
  auto cfg5 = M5.config();
  M5Dial.begin(cfg5, true, false);
  M5Dial.BtnA.setHoldThresh(1000);
  Serial.begin(115200);
  prefs.begin("spooldial", false);
  logLine("SpoolDial v" FW_VERSION " starting (reset reason " + String((int)esp_reset_reason()) + ")");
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
    default: handleList(); break;
  }
  if (web) web->handleClient();
  if (webRestart) { delay(300); doRestart(); }
  if (webFactory) { delay(300); doFactory(); }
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
  if (ui == UI_HOME && !busy && now - lastPoll > 200) { lastPoll = now; pollReader(rd[which]); which ^= 1; }
  if (scaleBus != SB_NONE && !busy && now - lastScale > 400) {
    lastScale = now;
    bool ok = readScale(); exPortA();
    int g = (int)roundf(grams);
    if (ok != scaleOk || g != lastG) { scaleOk = ok; if (abs(g - lastG) > 20) lastActivity = now; lastG = g; if (ui == UI_HOME || ui == UI_ZERO || ui == UI_PICK_BRAND) needDraw = true;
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
      default: drawList(); break;
    }
  }
}
