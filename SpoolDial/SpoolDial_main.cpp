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
//   Home: TYPE, BRAND, COLOR (+ SPOOL # when Spoolman is on), READ and WRITE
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
#include "ca_bundle.h"
#if __has_include("secrets.h")
#include "secrets.h"                         // DEFAULT_WIFI_SSID / DEFAULT_WIFI_PASS (not in the repo)
#endif
#ifndef DEFAULT_WIFI_SSID
#define DEFAULT_WIFI_SSID ""
#define DEFAULT_WIFI_PASS ""
#endif
#include "Rc522.h"

#define FW_VERSION "1.6.0"
#define UPDATE_REPO "aaronzandman/SpoolDial"     // GitHub repo whose releases carry SpoolDial.bin

// ---------------------------------------------------------------- data
struct Swatch { uint32_t rgb; const char* name; };
// The Snapmaker U1 screen's 20 filament colours, in ring order (neutrals, warm, cool,
// purples & pinks). Values marked "est." were not visible in Snapmaker's screenshot and
// are estimates; 2D9E59 is the exact value read back from the printer.
static const Swatch SWATCHES[] = {      // exact values from the U1 "Filament Details" screen, in its order
  {0xFFFFFF, "White"},       {0xE0E0E0, "Light gray"},  {0x8C9099, "Gray"},        {0x000000, "Black"},
  {0x6F4C2F, "Brown"},       {0xFEE5A5, "Cream"},       {0xF4C032, "Amber"},       {0xF8F81C, "Yellow"},
  {0xBEC9A5, "Sage"},        {0x2D9E59, "Green"},       {0x39FF14, "Neon green"},  {0x1B5E20, "Dark green"},
  {0x8BD5EE, "Light blue"},  {0x4DB6AC, "Teal"},        {0x1E88E5, "Blue"},        {0x003776, "Navy"},
  {0x6C5BB1, "Violet"},      {0x8E24AA, "Purple"},      {0xD81B60, "Raspberry"},   {0xF55A7C, "Pink"},
  {0xE72F1D, "Red"},         {0xF3D6E5, "Light pink"},  {0xF78E0E, "Orange"},      {0xE65100, "Dark orange"},
};
static const int NSW = sizeof(SWATCHES) / sizeof(SWATCHES[0]);

struct Material { const char* name; int tmin; int tmax; };
static const Material MATERIALS[] = {
  {"PLA", 190, 220}, {"PLA+", 200, 230}, {"PLA-CF", 200, 230}, {"PETG", 220, 250},
  {"PETG-CF", 230, 260}, {"ABS", 240, 270}, {"ASA", 240, 270}, {"TPU", 210, 230},
  {"PA", 260, 290}, {"PA-CF", 260, 290}, {"PC", 260, 290}, {"PVA", 190, 210}, {"HIPS", 220, 250},
};
static const int NMAT = sizeof(MATERIALS) / sizeof(MATERIALS[0]);

static const char* BRANDS[] = {
  "Generic", "Snapmaker", "Anycubic", "Bambu", "Elegoo", "eSun", "Polymaker",
  "Sunlu", "Overture", "Jayo", "Creality", "Kingroon",
};
static const int NBRAND = sizeof(BRANDS) / sizeof(BRANDS[0]);


// current selection
static int      selSwatch = 9;          // -1 = custom colour from a tag
static uint32_t selRgb = 0x2D9E59;
static int      selMat = 0;             // -1 = custom material from a tag
static String   selMatName = "PLA";
static int      selBrand = 0;           // -1 = custom brand from a tag
static int      selSpool = -1;          // Spoolman spool id, -1 = none
static float    smTare = 0;             // empty-spool weight from Spoolman for selSpool (0 = unknown)
static String   selBrandName = "Generic";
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

static void beep(int f, int ms) { M5Dial.Speaker.tone(f, ms); }

// status line
static String statusText = "";
static uint32_t statusColor = 0xFFFFFF;
static uint32_t statusUntil = 0;
static uint32_t flashColor = 0, flashUntil = 0;
static bool needDraw = true;              // redraw only when something changed
static void setStatus(const String& s, uint32_t col, uint32_t ms = 3000) {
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
static float grams = 0;
static bool readScale() {
  if (scaleBus == SB_NONE || !scaleSelect()) return false;
  uint8_t d[4];
  bool ok = M5.Ex_I2C.readRegister(SCALE_ADDR, 0x10, d, 4, 400000);
  if (ok) { float f; memcpy(&f, d, 4); if (isfinite(f)) grams = f; else ok = false; }
  return ok;
}
static void zeroScale() {
  if (scaleBus == SB_NONE || !scaleSelect()) return;
  uint8_t one = 1;
  M5.Ex_I2C.writeRegister(SCALE_ADDR, 0x50, &one, 1, 400000);
}

// Typical empty 1 kg spool per brand, from SpoolmanDB (github.com/Donkie/SpoolmanDB, Nov 2026).
// Weighing one of your own empty spools (hold the weight) replaces the value for that brand.
static const float STD_SPOOL_G[] = {
  0,     // Generic   - unknown, weigh one
  154,   // Snapmaker
  127,   // Anycubic  (plastic; cardboard 125)
  250,   // Bambu     (reusable plastic spool)
  154,   // Elegoo
  170,   // eSun      (cardboard; plastic 240)
  140,   // Polymaker (cardboard)
  189,   // Sunlu     (plastic)
  155,   // Overture  (cardboard)
  120,   // Jayo      (1.1 kg cardboard)
  120,   // Creality
  142,   // Kingroon
};
static bool tareIsLearned(int brand) {
  if (brand < 0) return false;
  char k[8]; snprintf(k, sizeof k, "t%d", brand);
  return prefs.getFloat(k, 0) > 0;
}
static float tareFor(int brand) {
  if (brand < 0) return 0;
  char k[8]; snprintf(k, sizeof k, "t%d", brand);
  float g = prefs.getFloat(k, 0);
  if (g > 0) return g;
  return brand < (int)(sizeof STD_SPOOL_G / sizeof STD_SPOOL_G[0]) ? STD_SPOOL_G[brand] : 0;
}
static void setTare(int brand, float g) {
  char k[8]; snprintf(k, sizeof k, "t%d", brand);
  prefs.putFloat(k, g);
}

// ---------------------------------------------------------------- NFC / OpenSpool
static int lastWrittenG = -1;
struct TagInfo { bool ok; String mat, col, brand; String uid; String err; int weightG = -1; int smId = -1; };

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

static TagInfo readTag(Rc522& r) {
  TagInfo t; t.ok = false; t.uid = uidStr(r.uid);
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
  if (selMat >= 0) { tmin = MATERIALS[selMat].tmin; tmax = MATERIALS[selMat].tmax; }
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
  float t0 = selSpool >= 0 && smTare > 0 ? smTare : tareFor(selBrand);
  if (scaleBus != SB_NONE && scaleOk && t0 > 0 && grams > t0 + 2) wg = (int)roundf(grams - t0);
  lastWrittenG = wg;
  int n = encodeOpenSpool(data, min(cap, (int)sizeof data), mat, hex6(selRgb), selBrandName, tmin, tmax, wg, selSpool);
  if (n < 0 && wg >= 0) {   // NTAG213 is tight: drop the weight, then the Spoolman id, before giving up
    lastWrittenG = -1;
    n = encodeOpenSpool(data, min(cap, (int)sizeof data), mat, hex6(selRgb), selBrandName, tmin, tmax, -1, selSpool);
  }
  if (n < 0 && selSpool >= 0)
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

static bool lastWriteOk = false;
static void doWrite(ReaderState& s) {
  String err;
  bool ok = writeTag(*s.r, err);
  lastWriteOk = ok;
  if (ok) {
    setStatus("Written  " + selMatName + " " + colorName(selRgb) +
              (lastWrittenG >= 0 ? "  " + String(lastWrittenG) + " g" : ""), 0x40E060);
    flash(0x40E060); beep(2400, 60); delay(70); beep(3200, 90);
  } else {
    setStatus(err, 0xFF5050);
    flash(0xFF3030); beep(500, 300);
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
  if (batch) {
    doWrite(s);
  } else {
    TagInfo t = readTag(*s.r);
    if (t.ok) {
      applyTag(t); dirty = true; lastChange = millis();
      onTagSpoolId(t.smId);
      setStatus("Tag: " + selMatName + " " + colorName(selRgb) +
                (t.weightG >= 0 ? "  " + String(t.weightG) + " g" : ""), 0x60C0FF, 4000);
      flash(0x60C0FF, 400); beep(2000, 60);
    } else {
      setStatus(t.err + "  (" + t.uid.substring(0, 8) + ")", 0xFFC040, 4000);
      flash(0xFFC040, 400); beep(1200, 80);
    }
  }
  s.r->PICC_HaltA();
}

static ReaderState* presentReader() {
  for (auto& s : rd) if (s.enabled && s.present) return &s;
  return nullptr;
}

// ---------------------------------------------------------------- persistence
static void saveSel() {
  prefs.putInt("sw3", selSwatch); prefs.putUInt("rgb", selRgb);
  prefs.putInt("mat", selMat); prefs.putString("matn", selMatName);
  prefs.putInt("br", selBrand); prefs.putString("brn", selBrandName);
  prefs.putBool("batch", batch); prefs.putInt("spool", selSpool); prefs.putFloat("smtare", smTare);
}
static void loadSel() {
  selSwatch = prefs.getInt("sw3", 9); selRgb = prefs.getUInt("rgb", SWATCHES[9].rgb);
  if (selSwatch >= NSW) selSwatch = 9;
  if (selSwatch >= 0) selRgb = SWATCHES[selSwatch].rgb;
  selMat = prefs.getInt("mat", 0); selMatName = prefs.getString("matn", "PLA");
  selBrand = prefs.getInt("br", 0); selBrandName = prefs.getString("brn", "Generic");
  batch = prefs.getBool("batch", false);
  selSpool = prefs.getInt("spool", -1); smTare = prefs.getFloat("smtare", 0);
}

// ---------------------------------------------------------------- network: Wi-Fi + Spoolman
// Settings live in NVS. Wi-Fi joins in the background; every Spoolman request runs in its own
// FreeRTOS task on core 0, so the screen and the dial never wait for the network.
static bool   wifiOn = true, smOn = false;     // Wi-Fi is always on
static bool   autoUpdate = true;                // check GitHub daily and install newer firmware
static String wifiSsid = "", wifiPass = "", smUrl = "http://";
static bool   apMode = false;
static String apName;
static const char* AP_PASS = "spooldial";
static WebServer* web = nullptr;
static bool   smReachable = false;

static const char* DEF_SSID = DEFAULT_WIFI_SSID;      // default network, from secrets.h (kept out of the repo)
static const char* DEF_PASS = DEFAULT_WIFI_PASS;
static bool usingDefaultWifi = false;
static void loadNet() {
  wifiOn = true; wifiSsid = prefs.getString("ssid", ""); wifiPass = prefs.getString("pass", "");
  if (!wifiSsid.length()) { wifiSsid = DEF_SSID; wifiPass = DEF_PASS; usingDefaultWifi = wifiSsid.length() > 0; }
  autoUpdate = prefs.getBool("autoupd", true);
  smOn = prefs.getBool("sm", false); smUrl = prefs.getString("smurl", "http://");
}
static void saveNet() {
  prefs.putBool("wifi", wifiOn); prefs.putString("ssid", wifiSsid); prefs.putString("pass", wifiPass);
  prefs.putBool("sm", smOn); prefs.putString("smurl", smUrl); prefs.putBool("autoupd", autoUpdate);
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
enum JobType { J_NONE, J_FETCH, J_MEASURE, J_CREATE, J_PING, J_UPDCHECK };
struct SmJob { JobType type = J_NONE; int id = -1; float gross = 0; float tare = 0; String mat, brand, col, colName; };
struct SmResult { JobType type = J_NONE; bool ok = false; String err; int id = -1; String mat, brand, col; float tare = 0; float remaining = -1;
                  String newVer, binUrl; bool forced = false; };
static SmJob job; static SmResult res;
static volatile bool jobPending = false, resReady = false;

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
  r.tare = d["spool_weight"] | (d["filament"]["spool_weight"] | (d["filament"]["vendor"]["empty_spool_weight"] | 0.0f));
  r.remaining = d["remaining_weight"] | -1.0f;
}

// ---- firmware updates from GitHub releases (tag vX.Y.Z with an asset named SpoolDial.bin)
static long verNum(String v) {                    // "v1.6.0" -> 10600
  v.trim(); if (v.startsWith("v") || v.startsWith("V")) v.remove(0, 1);
  int a = v.toInt(); int p = v.indexOf('.'); int b = p >= 0 ? v.substring(p + 1).toInt() : 0;
  int q = p >= 0 ? v.indexOf('.', p + 1) : -1; int c = q >= 0 ? v.substring(q + 1).toInt() : 0;
  return a * 10000L + b * 100L + c;
}
static void checkUpdate(SmResult& r) {
  NetworkClientSecure cl; cl.setCACertBundle(CA_BUNDLE, CA_BUNDLE_LEN);
  HTTPClient h; h.setTimeout(8000); h.setUserAgent("SpoolDial/" FW_VERSION);
  if (!h.begin(cl, "https://api.github.com/repos/" UPDATE_REPO "/releases/latest")) { r.err = "Update check failed"; return; }
  int code = h.GET();
  if (code != 200) { r.err = code == 404 ? "No releases published yet" : "Update check error " + String(code); h.end(); return; }
  JsonDocument f; f["tag_name"] = true; f["assets"][0]["name"] = true; f["assets"][0]["browser_download_url"] = true;
  JsonDocument d; DeserializationError e = deserializeJson(d, h.getStream(), DeserializationOption::Filter(f));
  h.end();
  if (e) { r.err = "Update info unreadable"; return; }
  r.newVer = String((const char*)(d["tag_name"] | ""));
  for (JsonObject a : d["assets"].as<JsonArray>())
    if (String((const char*)(a["name"] | "")) == "SpoolDial.bin") r.binUrl = String((const char*)(a["browser_download_url"] | ""));
  r.ok = r.newVer.length() > 0;
  if (!r.ok) r.err = "Update info unreadable";
}

static void runJob(const SmJob& j, SmResult& r) {
  r = SmResult(); r.type = j.type; r.forced = j.id == 1;
  if (!wifiUp()) { r.err = "Wi-Fi not connected"; return; }
  if (j.type == J_UPDCHECK) { checkUpdate(r); return; }
  JsonDocument d; int code;
  switch (j.type) {
    case J_PING:
      code = smHttp("GET", "/info", "", d);
      r.ok = code == 200; if (!r.ok) r.err = code < 0 ? "Spoolman not reachable" : "Spoolman error " + String(code);
      return;
    case J_FETCH:
      code = smHttp("GET", "/spool/" + String(j.id), "", d);
      if (code == 200) { readSpool(d, r); r.ok = true; }
      else r.err = code == 404 ? "Spool #" + String(j.id) + " not found" : code < 0 ? "Spoolman not reachable" : "Spoolman error " + String(code);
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
      else r.err = code < 0 ? "Spoolman not reachable" : "Spoolman weight error " + String(code);
      return;
    }
    case J_CREATE: {
      // vendor: find by exact name, else create
      int vid = -1;
      if (j.brand.length() && !j.brand.equalsIgnoreCase("Generic")) {
        code = smHttp("GET", "/vendor?name=" + urlEnc(j.brand), "", d);
        if (code == 200) for (JsonObject v : d.as<JsonArray>()) if (j.brand.equalsIgnoreCase((const char*)(v["name"] | ""))) { vid = v["id"]; break; }
        if (vid < 0) {
          JsonDocument q; q["name"] = j.brand; String b; serializeJson(q, b);
          code = smHttp("POST", "/vendor", b, d);
          if (code != 200) { r.err = "Spoolman vendor error " + String(code); return; }
          vid = d["id"];
        }
      }
      // filament: same vendor + material + colour, else create
      int fid = -1;
      String qs = "/filament?material=" + urlEnc(j.mat) + (vid >= 0 ? "&vendor.id=" + String(vid) : "");
      code = smHttp("GET", qs, "", d);
      if (code == 200) for (JsonObject f : d.as<JsonArray>()) {
        String c = String((const char*)(f["color_hex"] | "")); c.replace("#", "");
        int fv = f["vendor"]["id"] | -1;
        if (c.equalsIgnoreCase(j.col) && j.mat.equalsIgnoreCase((const char*)(f["material"] | "")) && fv == vid) { fid = f["id"]; break; }
      }
      if (fid < 0) {
        JsonDocument q; q["name"] = j.mat + " " + j.colName; q["material"] = j.mat; q["color_hex"] = j.col;
        q["density"] = densityFor(j.mat); q["diameter"] = 1.75; q["weight"] = 1000;
        if (vid >= 0) q["vendor_id"] = vid;
        if (j.tare > 0) q["spool_weight"] = j.tare;
        String b; serializeJson(q, b);
        code = smHttp("POST", "/filament", b, d);
        if (code != 200) { r.err = "Spoolman filament error " + String(code); return; }
        fid = d["id"];
      }
      JsonDocument q; q["filament_id"] = fid;
      if (j.tare > 0) q["spool_weight"] = j.tare;
      if (j.gross > j.tare + 5 && j.tare > 0) q["remaining_weight"] = j.gross - j.tare;
      String b; serializeJson(q, b);
      code = smHttp("POST", "/spool", b, d);
      if (code != 200) { r.err = "Spoolman spool error " + String(code); return; }
      readSpool(d, r); r.ok = true;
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

static bool smQueue(JobType t, int id = -1) {
  if (!smOn) return false;
  if (jobPending || resReady) { setStatus("Spoolman busy - try again", 0xFFC040); return false; }
  if (!wifiUp()) { setStatus("Spoolman: Wi-Fi not connected", 0xFFC040); return false; }
  job = SmJob(); job.type = t; job.id = id;
  job.gross = (scaleBus != SB_NONE && scaleOk) ? grams : 0;
  job.tare = smTare > 0 ? smTare : tareFor(selBrand);
  job.mat = selMatName; job.brand = selBrandName; job.col = hex6(selRgb); job.colName = colorName(selRgb);
  jobPending = true; needDraw = true;
  return true;
}
static bool smBusy() { return jobPending; }
static bool updQueue(bool forced) {               // the worker task does the network part
  if (jobPending || resReady) { if (forced) setStatus("Busy - try again", 0xFFC040); return false; }
  if (!wifiUp()) { if (forced) setStatus("Update: Wi-Fi not connected", 0xFFC040); return false; }
  job = SmJob(); job.type = J_UPDCHECK; job.id = forced ? 1 : 0;
  jobPending = true;
  if (forced) setStatus("Checking for updates...", 0x60C0FF, 15000);
  return true;
}
static void installUpdate(const String& ver, const String& url);

static void applySpool(const SmResult& r) {
  TagInfo t; t.ok = true; t.mat = r.mat; t.col = r.col; t.brand = r.brand;
  if (t.mat.length() || t.col.length() || t.brand.length()) applyTag(t);
  selSpool = r.id; smTare = r.tare;
  dirty = true; lastChange = millis();
}

static void smPoll() {                   // main loop: pick up a finished job
  if (!resReady) return;
  SmResult r = res; resReady = false; needDraw = true;
  if (r.type == J_UPDCHECK) {
    if (!r.ok) { if (r.forced) { setStatus(r.err, 0xFF5050, 5000); beep(600, 150); } return; }
    if (verNum(r.newVer) <= verNum(FW_VERSION)) { if (r.forced) setStatus("Up to date (v" FW_VERSION ")", 0x40E060, 4000); return; }
    if (!r.binUrl.length()) { if (r.forced) setStatus(r.newVer + " has no SpoolDial.bin", 0xFF5050, 5000); return; }
    installUpdate(r.newVer, r.binUrl);
    return;
  }
  if (!r.ok) { smReachable = r.err.indexOf("reachable") < 0 && r.err.indexOf("Wi-Fi") < 0; setStatus(r.err, 0xFF5050, 4000); beep(600, 150); return; }
  smReachable = true;
  switch (r.type) {
    case J_PING: setStatus("Spoolman OK", 0x40E060); break;
    case J_FETCH: applySpool(r); setStatus("Spool #" + String(r.id) + "  " + selMatName + " " + colorName(selRgb), 0x60C0FF, 4000); beep(2400, 40); break;
    case J_CREATE: applySpool(r); setStatus("New spool #" + String(r.id) + " in Spoolman", 0x40E060, 4000); beep(2600, 60); break;
    case J_MEASURE:
      smTare = r.tare > 0 ? r.tare : smTare;
      setStatus("Spool #" + String(r.id) + (r.remaining >= 0 ? "  " + String((int)roundf(r.remaining)) + " g left" : "  updated"), 0x40E060, 4000);
      break;
    default: break;
  }
}

static void onTagSpoolId(int id) {        // a tag carried a Spoolman id: link it and pull the details
  if (id < 0) return;
  selSpool = id; smTare = 0;
  if (smOn && wifiUp()) smQueue(J_FETCH, id);
}

// ---- phone setup (AP mode + small web page)
static String htmlEsc(const String& v) { String o = v; o.replace("&", "&amp;"); o.replace("\"", "&quot;"); o.replace("<", "&lt;"); return o; }
static void webRoot() {
  String h = F("<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'><title>SpoolDial</title>"
               "<style>body{font-family:sans-serif;max-width:420px;margin:20px auto;padding:0 12px}label{display:block;margin:14px 0 4px}"
               "input[type=text],input[type=password]{width:100%;padding:8px;font-size:16px;box-sizing:border-box}"
               "button{margin-top:18px;padding:10px 18px;font-size:16px}</style><h2>SpoolDial settings</h2><form method=post action=/save>");
  if (netNote.length()) h += "<p style='background:#eef;padding:8px;border-radius:6px'>" + htmlEsc(netNote) + "</p>";
  h += "<label>Wi-Fi network</label><select name=ssid id=ssid style='width:100%;padding:8px;font-size:16px'>"
       "<option value=\"" + htmlEsc(wifiSsid) + "\" selected>" + htmlEsc(wifiSsid) + " (current)</option></select>";
  h += "<button type=button onclick='scan()' style='margin-top:8px'>Scan for networks</button> <span id=sc></span>";
  h += "<label>or type a network name</label><input type=text name=ssid2 placeholder='leave empty to use the list'>";
  h += "<label>Wi-Fi password (leave empty to keep the current one)</label><input type=password name=pass>";
  h += F("<p style='font-size:13px;color:#555'>Changing network: SpoolDial tries the new one for 20 s. If it connects, "
         "the old network is forgotten and this page moves to the new address (shown on the Dial, or "
         "<b>http://spooldial.local</b>). If it fails, SpoolDial goes back to the old network: reload this page "
         "after about 30 s to see what happened.</p>");
  h += "<label><input type=checkbox name=sm " + String(smOn ? "checked" : "") + "> Spoolman on</label>";
  h += "<label>Spoolman address</label><input type=text name=smurl placeholder='http://192.168.0.50:7912' value=\"" + htmlEsc(smUrl) + "\">";
  h += "<label><input type=checkbox name=batch " + String(batch ? "checked" : "") + "> Batch mode</label>";
  h += "<label><input type=checkbox name=autoupd " + String(autoUpdate ? "checked" : "") + "> Update automatically (checks daily)</label>";
  h += "<button type=submit>Save</button></form><p>Wi-Fi: " + String(wifiUp() ? "connected to " + htmlEsc(WiFi.SSID()) + ", " + WiFi.localIP().toString() : "not connected") + "</p>";
  h += "<p>Firmware v" FW_VERSION " &nbsp; <button type=button onclick=\"fetch('/update',{method:'POST'}).then(r=>r.text()).then(t=>alert(t))\">Check for update now</button></p>";
  h += F("<script>function scan(){var s=document.getElementById('sc');s.textContent='scanning...';"
         "fetch('/scan').then(r=>r.json()).then(j=>{if(j.scanning){setTimeout(scan,1200);return;}"
         "var e=document.getElementById('ssid');var cur=e.options[0].value;"
         "j.nets.forEach(n=>{if(n.ssid==cur)return;var o=document.createElement('option');o.value=n.ssid;"
         "o.textContent=n.ssid+'  ('+n.rssi+' dBm'+(n.open?', open':'')+')';e.appendChild(o);});"
         "s.textContent=j.nets.length+' found';}).catch(()=>{s.textContent='scan failed';});}</script>");
  web->send(200, "text/html", h);
}
static volatile bool webSaved = false;
static String webNewSsid, webNewPass; static volatile bool webWifiChange = false;
static volatile bool webUpdCheck = false;
static void webUpdate() { webUpdCheck = true; web->send(200, "text/plain", "Checking - watch the Dial's screen. If an update is found it installs and restarts."); }
static void webScan() {
  int k = WiFi.scanComplete();
  if (k == WIFI_SCAN_RUNNING) { web->send(200, "application/json", "{\"scanning\":true}"); return; }
  if (k < 0) { WiFi.scanNetworks(true); web->send(200, "application/json", "{\"scanning\":true}"); return; }
  JsonDocument d; JsonArray a = d["nets"].to<JsonArray>();
  for (int i = 0; i < k && i < 20; i++) {
    if (!WiFi.SSID(i).length()) continue;
    JsonObject o = a.add<JsonObject>(); o["ssid"] = WiFi.SSID(i); o["rssi"] = WiFi.RSSI(i);
    o["open"] = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
  }
  WiFi.scanDelete();
  String out; serializeJson(d, out); web->send(200, "application/json", out);
}
static void webSave() {
  smOn = web->hasArg("sm"); batch = web->hasArg("batch"); autoUpdate = web->hasArg("autoupd");
  String ns = web->arg("ssid2"); ns.trim(); if (!ns.length()) { ns = web->arg("ssid"); ns.trim(); }
  String np = web->arg("pass");
  if (ns.length() && (ns != wifiSsid || np.length())) { webNewSsid = ns; webNewPass = np; webWifiChange = true; }
  smUrl = web->arg("smurl"); smUrl.trim();
  saveNet(); saveSel();
  web->send(200, "text/html", F("<meta name=viewport content='width=device-width'><p>Saved. SpoolDial is joining your Wi-Fi."
                               "</p><p><a href=/>Back</a></p>"));
  webSaved = true;
}
// The settings page is served all the time: on your network at the Dial's IP (or
// http://spooldial.local), and on 192.168.4.1 while phone setup is running.
static void webStart() {
  if (web) return;
  web = new WebServer(80);
  web->on("/", HTTP_GET, webRoot); web->on("/save", HTTP_POST, webSave); web->on("/scan", HTTP_GET, webScan); web->on("/update", HTTP_POST, webUpdate);
  web->onNotFound([]() { web->sendHeader("Location", "/"); web->send(302, "text/plain", ""); });
  web->begin();
}
static void apStart() {
  uint8_t m[6]; WiFi.macAddress(m);
  char n[24]; snprintf(n, sizeof n, "SpoolDial-%02X%02X", m[4], m[5]); apName = n;
  apMode = true; netApply();
  WiFi.softAP(apName.c_str(), AP_PASS);
  webStart();
}
static void apStop() {
  WiFi.softAPdisconnect(true);
  apMode = false; netApply();
}

// ---------------------------------------------------------------- UI
// Home: big rows (Type, Brand, Colour, and Spool # when Spoolman is on) + WRITE TAG.
// Turn the dial or tap to highlight, press the dial or tap the highlighted row to open it.
// Lists: turn or tap to move, press or tap the middle to choose. Hold the dial = back.
// Hold the dial on the home screen = Settings.
enum UiMode { UI_HOME, UI_PICK_MAT, UI_PICK_BRAND, UI_PICK_COLOR, UI_SETTINGS, UI_TEXT, UI_SCAN, UI_AP };
static UiMode ui = UI_HOME;
static int homeCur = 0;
static int pickCursor = 0;
static int colorPrev = -1;                 // colour bead last drawn (-1 = full redraw needed)
static uint32_t lastInput = 0;
static long encLast = 0;

static const uint16_t C_ROW = 0x18E3, C_HI = 0x1A7F, C_DIM = 0x8410;

static void textFit(const String& s, int maxw, const lgfx::IFont* big, const lgfx::IFont* small) {
  canvas.setFont(big);
  if (canvas.textWidth(s) > maxw) canvas.setFont(small);
}

// ---- home layout (3 or 4 rows)
static int nRows() { return smOn ? 4 : 3; }
static void rowGeom(int i, int& x, int& y, int& w, int& h) {
  if (nRows() == 4) { x = 26; w = 188; h = 31; y = 56 + i * 34; }
  else { x = 28; w = 184; h = 38; y = 60 + i * 43; }
}
static void btnGeom(int k, int& x, int& y, int& w, int& h) {     // k 0 = READ, 1 = WRITE
  y = nRows() == 4 ? 194 : 192; h = 28; w = 62; x = k == 0 ? 56 : 122;
}

static void drawNetBadge() {
  if (wifiOn) canvas.fillCircle(170, 23, 4, wifiUp() ? TFT_GREENYELLOW : TFT_ORANGE);
  if (smOn) { canvas.setFont(&fonts::Font0); canvas.setTextDatum(middle_left);
    canvas.setTextColor(smBusy() ? TFT_CYAN : (smReachable ? TFT_GREENYELLOW : C_DIM)); canvas.drawString("SM", 177, 23);
    canvas.setTextDatum(middle_center); }
}

static String spoolLabel() { return smBusy() ? String("...") : selSpool >= 0 ? "#" + String(selSpool) : String("none"); }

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
  if (millis() < seenUntil) canvas.fillCircle(64, 23, 4, TFT_GREENYELLOW);
  drawNetBadge();
  if (millis() < statusUntil) {
    canvas.setTextColor(c565(statusColor)); canvas.setFont(&fonts::Font2);
    canvas.drawString(statusText, 120, 44);
  } else {                                               // tag status + weight
    String line = p ? "TAG READY" : "PLACE TAG";
    uint16_t col = p ? TFT_GREENYELLOW : C_DIM;
    if (scaleBus != SB_NONE) {
      float t = selSpool >= 0 && smTare > 0 ? smTare : tareFor(selBrand); char b[40];
      if (!scaleOk) snprintf(b, sizeof b, "scale ?");
      else if (t > 0) snprintf(b, sizeof b, "%d g left", (int)roundf(max(0.0f, grams - t)));
      else snprintf(b, sizeof b, "%d g", (int)roundf(grams));
      line += "  -  "; line += b;
    }
    canvas.setFont(&fonts::Font2); canvas.setTextColor(col); canvas.drawString(line, 120, 44);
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
    canvas.drawString(k ? "WRITE" : "READ", x + w / 2, y + h / 2 + 1);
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

// ---- generic vertical carousel (type, brand, settings, text entry, Wi-Fi scan)
static const int MAX_SCAN = 15;
static String scanSsid[MAX_SCAN]; static int scanN = -1;     // -1 = scanning
enum TextTarget { T_PASS, T_SMURL, T_SSID, T_SPOOL };
static TextTarget textTarget = T_PASS;
static String textBuf;
static const char* TXT_SYMS = ".-_:/@!#$%&*+=?";
static const char* NUM_TOK[] = { "OK", "DEL", "NEW", "NONE" };

enum SetItem { S_NET, S_PASS, S_SM, S_SMURL, S_SMTEST, S_AP, S_BATCH, S_AUTOUPD, S_UPDNOW, S_STATUS, S_VER, S_BACK, S_COUNT };

static int listCount() {
  switch (ui) {
    case UI_PICK_MAT: return NMAT;
    case UI_PICK_BRAND: return NBRAND;
    case UI_SETTINGS: return S_COUNT;
    case UI_SCAN: return scanN < 0 ? 1 : scanN + 1;
    case UI_TEXT: return textTarget == T_SPOOL ? 4 + 10 : 3 + 26 + 26 + 10 + (int)strlen(TXT_SYMS);
    default: return 1;
  }
}
static String tokenName(int i) {
  if (textTarget == T_SPOOL) return i < 4 ? String(NUM_TOK[i]) : String((char)('0' + i - 4));
  if (i == 0) return "OK"; if (i == 1) return "DEL"; if (i == 2) return "SPACE";
  i -= 3; if (i < 26) return String((char)('a' + i)); i -= 26; if (i < 26) return String((char)('A' + i));
  i -= 26; if (i < 10) return String((char)('0' + i)); i -= 10; return String(TXT_SYMS[i]);
}
static String setName(int i) {
  static const char* N[] = { "Network", "Password", "Spoolman", "Spoolman address", "Test Spoolman",
                             "Phone setup", "Batch mode", "Auto update", "Check for update", "Wi-Fi status", "Version", "Back" };
  return N[i];
}
static String setValue(int i) {
  switch (i) {
    case S_NET: return wifiTrying ? "trying " + trySsid : (wifiSsid.length() ? wifiSsid : "not set");
    case S_PASS: return wifiPass.length() ? "set" : "not set";
    case S_SM: return smOn ? "On" : "Off";
    case S_SMURL: { String u = smUrl; u.replace("http://", ""); return u.length() ? u : "not set"; }
    case S_SMTEST: return smBusy() ? "testing..." : smReachable ? "reachable" : "tap to test";
    case S_AP: return "start";
    case S_BATCH: return batch ? "On" : "Off";
    case S_AUTOUPD: return autoUpdate ? "Daily" : "Off";
    case S_UPDNOW: return "tap to check now";
    case S_STATUS: return wifiTrying ? "trying " + trySsid : wifiUp() ? WiFi.localIP().toString() : "connecting...";
    case S_VER: return "v" FW_VERSION;
    default: return "";
  }
}
static String listName(int i) {
  switch (ui) {
    case UI_PICK_MAT: return MATERIALS[i].name;
    case UI_PICK_BRAND: return BRANDS[i];
    case UI_SETTINGS: return setName(i);
    case UI_SCAN: return scanN < 0 ? String("Scanning...") : i < scanN ? scanSsid[i] : String("Type a name...");
    case UI_TEXT: return tokenName(i);
    default: return "";
  }
}
static String listSub(int i) { return ui == UI_SETTINGS ? setValue(i) : String(""); }
static int listCurrent() { return ui == UI_PICK_MAT ? selMat : ui == UI_PICK_BRAND ? selBrand : -1; }
static const char* listTitle() {
  switch (ui) {
    case UI_PICK_MAT: return "<  TYPE"; case UI_PICK_BRAND: return "<  BRAND"; case UI_SETTINGS: return "<  SETTINGS";
    case UI_SCAN: return "<  WI-FI NETWORK";
    case UI_TEXT: return textTarget == T_PASS ? "<  WI-FI PASSWORD" : textTarget == T_SMURL ? "<  SPOOLMAN ADDRESS" :
                         textTarget == T_SSID ? "<  NETWORK NAME" : "<  SPOOLMAN SPOOL #";
    default: return "";
  }
}

static int listCY() { return ui == UI_TEXT ? 140 : 120; }

static void drawList() {
  canvas.fillSprite(TFT_BLACK);
  canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::Font2); canvas.setTextColor(C_DIM);
  canvas.drawString(listTitle(), 120, 28);
  int n = listCount(), cur = listCurrent(), cy = listCY();
  if (ui == UI_TEXT) {                                   // what has been typed so far
    canvas.drawRoundRect(24, 44, 192, 28, 8, 0x4208);
    String v = textBuf; canvas.setFont(&fonts::FreeSans9pt7b);
    while (v.length() && canvas.textWidth(v) > 176) v.remove(0, 1);
    canvas.setTextColor(TFT_WHITE); canvas.drawString(v + "_", 120, 59);
  }
  for (int k = -1; k <= 1; k++) {
    if (n < 2 && k) continue;
    int i = ((pickCursor + k) % n + n) % n;
    int y = cy + k * (ui == UI_TEXT ? 44 : 50);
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
      int hh = ui == UI_TEXT ? 32 : 36;
      canvas.fillRoundRect(44, y - hh / 2, 152, hh, 12, C_ROW);
      textFit(nm, 136, &fonts::FreeSans9pt7b, &fonts::Font2);
      canvas.setTextColor(0xC618);
      canvas.drawString(nm, 120, y + 1);
    }
    if (i == cur) canvas.fillCircle(k == 0 ? 44 : 56, y, 3, TFT_GREENYELLOW);
  }
  canvas.setFont(&fonts::Font0); canvas.setTextColor(C_DIM);
  if (ui != UI_TEXT) canvas.drawString(String(pickCursor + 1) + " / " + n, 120, 196);
  canvas.drawString(ui == UI_TEXT ? "press: add  -  OK: done" : "press or tap middle to choose", 120, 210);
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
  canvas.drawString(String("password: ") + AP_PASS, 120, 110);
  canvas.drawString("2. Open in a browser", 120, 136);
  canvas.setFont(&fonts::FreeSansBold9pt7b); canvas.setTextColor(TFT_CYAN);
  canvas.drawString("192.168.4.1", 120, 156);
  canvas.setFont(&fonts::Font0); canvas.setTextColor(C_DIM);
  canvas.drawString(String("clients: ") + WiFi.softAPgetStationNum(), 120, 180);
  canvas.drawString("press or tap to finish", 120, 200);
  canvas.pushSprite(0, 0);
}

// ---- navigation
static void goHome() { ui = UI_HOME; needDraw = true; }
static void openList(UiMode m, int cursor) { ui = m; pickCursor = cursor; needDraw = true; colorPrev = -1; beep(4200, 15); }
static void openPicker(UiMode m) {
  if (m == UI_PICK_COLOR) openList(m, selSwatch >= 0 ? selSwatch : nearestSwatch(selRgb));
  else { ui = m; int c = listCurrent(); openList(m, c >= 0 ? c : 0); }
}
static void openText(TextTarget t, const String& start) {
  textTarget = t; textBuf = start; openList(UI_TEXT, t == T_SPOOL ? 4 : 3);
}
static void openScan() {
  scanN = -1;
  if (WiFi.getMode() == WIFI_OFF) WiFi.mode(WIFI_STA);
  WiFi.scanDelete(); WiFi.scanNetworks(true);
  openList(UI_SCAN, 0);
}
static void backFromList() {
  if (ui == UI_TEXT || ui == UI_SCAN) openList(UI_SETTINGS, ui == UI_SCAN ? S_NET : (textTarget == T_SMURL ? S_SMURL : S_PASS));
  else goHome();
  if (ui == UI_SETTINGS && textTarget == T_SPOOL) goHome();
  beep(1800, 20);
}

static void writeNow() {
  ReaderState* p = presentReader();
  if (!p) { setStatus("No tag on a reader", 0xFFC040); beep(800, 150); return; }
  if (p->r == &rfidExt) exPortA();
  if (!selectAgain(*p)) { setStatus("Tag moved - try again", 0xFFC040); beep(800, 150); return; }
  doWrite(*p); p->r->PICC_HaltA();
  // keep Spoolman's remaining weight in step with the scale
  if (lastWriteOk && smOn && selSpool >= 0 && scaleBus != SB_NONE && scaleOk && grams > 5) smQueue(J_MEASURE, selSpool);
}

static void readNow() {
  ReaderState* p = presentReader();
  if (!p) { setStatus("No tag on a reader", 0xFFC040); beep(800, 150); return; }
  if (p->r == &rfidExt) exPortA();
  if (!selectAgain(*p)) { setStatus("Tag moved - try again", 0xFFC040); beep(800, 150); return; }
  TagInfo t = readTag(*p->r);
  p->r->PICC_HaltA();
  if (t.ok) {
    applyTag(t); dirty = true; lastChange = millis(); onTagSpoolId(t.smId);
    setStatus("Read: " + selMatName + " " + colorName(selRgb) + (t.smId >= 0 ? "  #" + String(t.smId) : ""), 0x60C0FF, 4000);
    flash(0x60C0FF, 400); beep(2000, 60);
  } else { setStatus(t.err, 0xFFC040, 4000); beep(1200, 80); }
}

static void textOk() {
  switch (textTarget) {
    case T_PASS: {
      String ss = pendingSsid.length() ? pendingSsid : wifiSsid; pendingSsid = "";
      wifiTry(ss, textBuf); setStatus("Trying " + ss + " (20 s)...", 0x60C0FF, 20000); goHome(); break;
    }
    case T_SSID: pendingSsid = textBuf; openText(T_PASS, ""); break;
    case T_SMURL: smUrl = textBuf; saveNet(); smQueue(J_PING); openList(UI_SETTINGS, S_SMURL); break;
    case T_SPOOL:
      if (textBuf.length()) { selSpool = textBuf.toInt(); smTare = 0; dirty = true; lastChange = millis(); smQueue(J_FETCH, selSpool); }
      goHome(); break;
  }
}

static void chooseList() {
  int i = pickCursor;
  switch (ui) {
    case UI_PICK_MAT: selMat = i; selMatName = MATERIALS[i].name; dirty = true; lastChange = millis(); goHome(); beep(3200, 30); return;
    case UI_PICK_BRAND: selBrand = i; selBrandName = BRANDS[i]; dirty = true; lastChange = millis(); goHome(); beep(3200, 30); return;
    case UI_SCAN:
      if (scanN < 0) return;
      if (i < scanN) { pendingSsid = scanSsid[i]; openText(T_PASS, ""); }
      else openText(T_SSID, wifiSsid);
      return;
    case UI_TEXT: {
      String t = tokenName(i);
      if (t == "OK") { textOk(); return; }
      if (t == "DEL") { if (textBuf.length()) textBuf.remove(textBuf.length() - 1); }
      else if (t == "SPACE") textBuf += ' ';
      else if (t == "NEW") { if (smQueue(J_CREATE)) setStatus("Creating spool in Spoolman...", 0x60C0FF); goHome(); return; }
      else if (t == "NONE") { selSpool = -1; smTare = 0; dirty = true; lastChange = millis(); goHome(); return; }
      else if (textBuf.length() < 63) textBuf += t;
      beep(5000, 10); needDraw = true; return;
    }
    case UI_SETTINGS:
      switch (i) {
        case S_NET: openScan(); return;
        case S_PASS: openText(T_PASS, ""); return;
        case S_SM: smOn = !smOn; saveNet(); if (smOn) smQueue(J_PING); homeCur = 0; break;
        case S_SMURL: openText(T_SMURL, smUrl); return;
        case S_SMTEST: smQueue(J_PING); break;
        case S_AP: apStart(); ui = UI_AP; needDraw = true; beep(3000, 40); return;
        case S_BATCH: batch = !batch; dirty = true; lastChange = millis(); break;
        case S_AUTOUPD: autoUpdate = !autoUpdate; saveNet(); break;
        case S_UPDNOW: updQueue(true); goHome(); return;
        case S_BACK: goHome(); return;
        default: break;
      }
      beep(3200, 30); needDraw = true; return;
    default: return;
  }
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
  else if (encAcc && now - encMoved > 70) {              // came to rest between our counts
    if (abs(encAcc) >= 2) { st = encAcc > 0 ? 1 : -1; if (encCpd == 4 && ++encHalf >= 3) encCpd = 2; }
    encAcc = 0;
  }
  if (!st) return 0;
  uint32_t dt = now - encLastStep; encLastStep = now;
  if (accel) st *= dt < 25 ? 4 : dt < 50 ? 2 : 1;          // fast spin: skip
  lastInput = now; M5Dial.Speaker.tone(6000, 6); needDraw = true;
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
      if (selBrand >= 0 && scaleOk && grams > 5) {
        setTare(selBrand, grams);
        setStatus(String("Empty ") + selBrandName + " spool = " + (int)roundf(grams) + " g", 0x40E060);
        beep(2600, 120);
      } else { setStatus(selBrand < 0 ? "Pick a listed brand first" : "Put an empty spool on", 0xFFC040); beep(800, 150); }
    }
    if (!(t.wasReleased() && !touchLong)) return;
    if (touchY >= 36 && touchY < 54) { if (scaleBus != SB_NONE) { zeroScale(); setStatus("Scale zeroed", 0xFFFFFF, 1500); beep(2000, 50); } return; }
    int i = touchY < 36 ? nRows() + 2 : homeHit(touchX, touchY);
    if (i < 0) return;
    if (i != homeCur) { homeCur = i; beep(5000, 10); needDraw = true; return; }   // first tap highlights
  }
activate:                                                                         // press, or second tap
  if (homeCur == nRows() + 2) {
    batch = !batch; dirty = true; lastChange = millis(); needDraw = true;
    setStatus(batch ? "Batch ON: new tags are written" : "Batch OFF", batch ? 0xFFA040 : 0xFFFFFF);
    beep(batch ? 3000 : 1500, 120);
  }
  else if (homeCur == nRows()) readNow();
  else if (homeCur == nRows() + 1) writeNow();
  else if (homeCur == 0) openPicker(UI_PICK_MAT);
  else if (homeCur == 1) openPicker(UI_PICK_BRAND);
  else if (homeCur == 2) openPicker(UI_PICK_COLOR);
  else openText(T_SPOOL, selSpool >= 0 ? String(selSpool) : String(""));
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
    int cy = listCY(), sp = ui == UI_TEXT ? 44 : 50;
    if (t.y < (ui == UI_TEXT ? 40 : 46)) { backFromList(); return; }
    if (abs(t.y - cy) <= 26) { chooseList(); return; }
    if (t.y < cy - 26 && t.y > cy - sp - 22) pickCursor = (pickCursor - 1 + n) % n;
    else if (t.y > cy + 26 && t.y < cy + sp + 22) pickCursor = (pickCursor + 1) % n;
    else return;
    beep(5000, 10); needDraw = true;
  }
  if (ui != UI_TEXT && millis() - lastInput > 30000) goHome();
}

static void handleColor() {
  int d = encSteps(true);
  if (d) pickCursor = ((pickCursor + d) % NSW + NSW) % NSW;
  auto choose = [&]() { selSwatch = pickCursor; selRgb = SWATCHES[pickCursor].rgb; dirty = true; lastChange = millis(); goHome(); beep(3200, 30); };
  if (M5Dial.BtnA.wasHold()) { goHome(); beep(1800, 20); return; }
  if (M5Dial.BtnA.wasClicked()) { choose(); return; }
  auto t = M5Dial.Touch.getDetail();
  if (t.wasPressed()) lastInput = millis();
  if (t.wasReleased()) {
    lastInput = millis();
    float dx = t.x - 120, dy = t.y - 120, r = sqrtf(dx * dx + dy * dy);
    if (r < 64) { choose(); return; }
    if (r >= 90) {
      float a = atan2f(dy, dx) * RAD_TO_DEG + 90; if (a < 0) a += 360;
      pickCursor = (int)roundf(a / (360.0f / NSW)) % NSW; beep(5000, 10); needDraw = true;
    } else { goHome(); beep(1800, 20); }
  }
  if (millis() - lastInput > 30000) goHome();
}

static void handleAp() {
  encSteps();
  auto t = M5Dial.Touch.getDetail();
  if (M5Dial.BtnA.wasClicked() || M5Dial.BtnA.wasHold() || t.wasReleased()) {
    apStop(); openList(UI_SETTINGS, S_AP); setStatus("Phone setup closed", 0xFFFFFF);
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
static void installUpdate(const String& ver, const String& url) {
  drawUpd("Updating to " + ver, "keep the Dial powered", 0);
  beep(2400, 60);
  NetworkClientSecure cl; cl.setCACertBundle(CA_BUNDLE, CA_BUNDLE_LEN);
  httpUpdate.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  httpUpdate.rebootOnUpdate(false);
  static int lastPct = -1; lastPct = -1;
  httpUpdate.onProgress([](int cur, int total) {
    int pct = total > 0 ? (int)(100LL * cur / total) : 0;
    if (pct != lastPct) { lastPct = pct; canvas.fillRect(40, 134, 160, 40, TFT_BLACK);
      canvas.drawRoundRect(40, 136, 160, 14, 7, 0x4208); canvas.fillRoundRect(42, 138, max(8, 156 * pct / 100), 10, 5, TFT_GREENYELLOW);
      canvas.setTextColor(C_DIM); canvas.setFont(&fonts::Font2); canvas.drawString(String(pct) + " %", 120, 166); canvas.pushSprite(0, 0); }
  });
  t_httpUpdate_return r = httpUpdate.update(cl, url);
  if (r == HTTP_UPDATE_OK) {
    drawUpd("Updated to " + ver, "restarting...", 100); beep(3200, 120); delay(1200); ESP.restart();
  }
  setStatus("Update failed: " + httpUpdate.getLastErrorString(), 0xFF5050, 8000);
  beep(500, 300); needDraw = true;
}

// ---------------------------------------------------------------- main
void setup() {
  auto cfg = M5.config();
  M5Dial.begin(cfg, true, false);
  M5Dial.BtnA.setHoldThresh(1000);
  M5Dial.Display.setRotation(0);
  M5Dial.Display.setBrightness(160);
  canvas.setColorDepth(16);
  canvas.createSprite(240, 240);
  buildRing();
  prefs.begin("spooldial", false);
  loadSel();
  loadNet();

  canvas.fillSprite(TFT_BLACK);
  canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::FreeSansBold12pt7b); canvas.setTextColor(TFT_WHITE);
  canvas.drawString("SpoolDial", 120, 105);
  canvas.setFont(&fonts::Font2); canvas.setTextColor(TFT_DARKGREY);
  canvas.drawString("v" FW_VERSION, 120, 135);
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
  netApply();
  webStart();
  xTaskCreatePinnedToCore(smTask, "spoolman", 10240, nullptr, 1, nullptr, 0);
  encLast = M5Dial.Encoder.read();
  char vb[48];
  if (intVer == 0x00 || intVer == 0xFF) snprintf(vb, sizeof vb, "Dial reader NOT FOUND (%02X)", intVer);
  else snprintf(vb, sizeof vb, "Reader OK%s%s", hasExt ? " +Port A" : "", scaleBus != SB_NONE ? " +scale" : "");
  setStatus(vb, (intVer == 0x00 || intVer == 0xFF) ? 0xFF5050 : 0xA0A0A0, 5000);
  beep(2500, 40);
}

void loop() {
  M5Dial.update();
  switch (ui) {
    case UI_HOME: handleHome(); break;
    case UI_PICK_COLOR: handleColor(); break;
    case UI_AP: handleAp(); break;
    default: handleList(); break;
  }
  if (web) web->handleClient();
  static uint32_t nextUpd = 60000;                       // first check a minute after start, then daily
  if (webUpdCheck) { webUpdCheck = false; updQueue(true); }
  if (autoUpdate && wifiUp() && (int32_t)(millis() - nextUpd) > 0) { if (updQueue(false)) nextUpd = millis() + 24UL * 3600UL * 1000UL; }
  if (usingDefaultWifi && wifiUp()) { usingDefaultWifi = false; prefs.putString("ssid", wifiSsid); prefs.putString("pass", wifiPass); }
  if (webWifiChange) { webWifiChange = false; wifiTry(webNewSsid, webNewPass); setStatus("Trying " + webNewSsid + " (20 s)...", 0x60C0FF, 20000); }
  wifiTryPoll([](const String& m, uint32_t c) { setStatus(m, c, 6000); beep(c == 0x40E060 ? 2600 : 600, 120); });
  if (webSaved) { webSaved = false; if (smOn && !wifiTrying) smQueue(J_PING); if (!wifiTrying) setStatus("Settings saved from browser", 0x40E060); }
  smPoll();

  static uint32_t lastPoll = 0, lastScale = 0, lastTick = 0, lastNet = 0;
  static int which = 0, lastG = INT_MIN;
  static bool lastStatus = false, lastFlash = false, lastSeen = false, lastUp = false;
  uint32_t now = millis();
  bool busy = now - lastInput < 600;                      // never block the UI while the user is turning/tapping
  if (ui == UI_HOME && !busy && now - lastPoll > 200) { lastPoll = now; pollReader(rd[which]); which ^= 1; }
  if (scaleBus != SB_NONE && !busy && now - lastScale > 400) {
    lastScale = now;
    bool ok = readScale(); exPortA();
    int g = (int)roundf(grams);
    if (ok != scaleOk || g != lastG) { scaleOk = ok; lastG = g; if (ui == UI_HOME) needDraw = true; }
  }
  if (ui == UI_SCAN && scanN < 0) {
    int k = WiFi.scanComplete();
    if (k >= 0) { scanN = min(k, MAX_SCAN); for (int i = 0; i < scanN; i++) scanSsid[i] = WiFi.SSID(i); WiFi.scanDelete(); needDraw = true; }
    else if (k == WIFI_SCAN_FAILED) { scanN = 0; needDraw = true; }
  }
  if (now - lastNet > 1000) {                             // Wi-Fi up/down, AP clients
    lastNet = now;
    bool up = wifiUp();
    if (up != lastUp) {
      lastUp = up; needDraw = true;
      if (up) { MDNS.end(); if (MDNS.begin("spooldial")) MDNS.addService("http", "tcp", 80); if (smOn) smQueue(J_PING); }
    }
    if (ui == UI_AP || ui == UI_SETTINGS) needDraw = true;
  }
  bool st = now < statusUntil, fl = now < flashUntil, se = now < seenUntil;
  if (st != lastStatus || fl != lastFlash || se != lastSeen) { lastStatus = st; lastFlash = fl; lastSeen = se; needDraw = true; }
  if (dirty && now - lastChange > 3000) { saveSel(); dirty = false; }
  if (needDraw && now - lastTick > 16) {
    lastTick = now; needDraw = false;
    if (ui == UI_HOME) drawHome(); else if (ui == UI_PICK_COLOR) drawColor(); else if (ui == UI_AP) drawAp(); else drawList();
  }
}
