#include "spooldial.h"
#include "brand_catalog.h"

// ---------------------------------------------------------------- I2C / scale
static bool exUse(int sda, int scl) {
  if (sda == curSda && scl == curScl) return true;
  M5.Ex_I2C.release();
  bool ok = M5.Ex_I2C.begin(I2C_NUM_0, sda, scl);
  curSda = sda; curScl = scl;
  return ok;
}
bool exPortA() { return exUse(PA_SDA, PA_SCL); }
static bool scaleSelect() {
  switch (scaleBus) {
    case SB_A:   return exUse(PA_SDA, PA_SCL);
    case SB_B12: return exUse(PB_P1, PB_P2);
    case SB_B21: return exUse(PB_P2, PB_P1);
    default: return false;
  }
}
static bool probe(uint8_t addr) { return M5.Ex_I2C.scanID(addr, 100000); }

void probeScale() {
  if (probe(SCALE_ADDR)) scaleBus = SB_A;
  else if (exUse(PB_P1, PB_P2) && probe(SCALE_ADDR)) scaleBus = SB_B12;
  else if (exUse(PB_P2, PB_P1) && probe(SCALE_ADDR)) scaleBus = SB_B21;
  else scaleBus = SB_NONE;
  exPortA();
}
void detectHardware() {
  exPortA();
  hasExt = probe(RFID_ADDR);
  if (probe(SCALE_ADDR)) scaleBus = SB_A;
  else if (exUse(PB_P1, PB_P2) && probe(SCALE_ADDR)) scaleBus = SB_B12;
  else if (exUse(PB_P2, PB_P1) && probe(SCALE_ADDR)) scaleBus = SB_B21;
  else scaleBus = SB_NONE;
  exPortA();
}
bool scaleOk = false;
float grams = 0; float gramsRaw = 0;     // grams = raw * calibration factor
bool readScale() {
  if (scaleBus == SB_NONE || !scaleSelect()) return false;
  uint8_t d[4];
  bool ok = M5.Ex_I2C.readRegister(SCALE_ADDR, 0x10, d, 4, 400000);
  if (ok) { float f; memcpy(&f, d, 4); if (isfinite(f)) { gramsRaw = f; grams = f * cfg.cal; } else ok = false; }
  return ok;
}
// Boot zero: the Mini Scales starts each power-up reading the empty cradle's weight. The first zero after
// power-up remembers that reading ("cradle"), so the next boot can zero by itself when it sees the same weight.
float bootCradle = 0;              // remembered empty-cradle reading at power-up (0 = not known yet)
bool zeroedSinceBoot = false;
void zeroScale() {
  if (scaleBus == SB_NONE || !scaleSelect()) return;
  if (!zeroedSinceBoot && scaleOk && fabsf(grams) > 8.0f && fabsf(grams) < 3000.0f) {
    bootCradle = grams; prefs.putFloat("cradle", grams);
  }
  zeroedSinceBoot = true;
  uint8_t one = 1;
  M5.Ex_I2C.writeRegister(SCALE_ADDR, 0x50, &one, 1, 400000);
}

// empty-spool weights, by brand name (user table; Spoolman's vendor weights when that option is on)
 
std::vector<String> smVendorName; std::vector<float> smVendorTare;
size_t brandCatalogCount() { return sizeof(BRAND_CATALOG) / sizeof(BRAND_CATALOG[0]); }
const char* brandCatalogName(size_t i) { return BRAND_CATALOG[i].name; }
static float catalogTare(const String& b) {
  String n = normBrand(b); if (!n.length()) return 0;
  for (auto& c : BRAND_CATALOG) if (normBrand(c.name) == n) return c.g;
  return 0;
}
float tareForName(const String& b) {
  if (cfg.smTares) for (size_t i = 0; i < smVendorName.size(); i++) if (smVendorName[i].equalsIgnoreCase(b) && smVendorTare[i] > 0) return smVendorTare[i];
  for (size_t i = 0; i < cfg.brands.size(); i++) if (cfg.brands[i].equalsIgnoreCase(b) && cfg.tares[i] > 0) return cfg.tares[i];
  return catalogTare(b);                             // not set by the user: the usual weight from SpoolmanDB
}
float tareFor(int) { return tareForName(selBrandName); }
static bool tareIsLearned(int) { return tareForName(selBrandName) > 0; }
void setTare(int, float g) {
  for (size_t i = 0; i < cfg.brands.size(); i++) if (cfg.brands[i].equalsIgnoreCase(selBrandName)) { cfg.tares[i] = g; saveCfg(); return; }
  cfg.brands.push_back(selBrandName); cfg.tares.push_back(g); saveCfg();
}
