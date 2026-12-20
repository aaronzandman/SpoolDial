#include "spooldial.h"

// ---------------------------------------------------------------- persistence
// cfg -> JSON. Passwords are left out of backups (withSecrets = false).
void cfgToJson(JsonDocument& d, bool withSecrets) {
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
uint32_t hexToRgb(const String& h) { String x = h; x.replace("#", ""); return strtoul(x.c_str(), nullptr, 16) & 0xFFFFFF; }
void cfgFromJson(JsonVariantConst d) {      // partial updates allowed: only keys present change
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
void saveCfg() {
  JsonDocument d; cfgToJson(d, true);
  String s; serializeJson(d, s); prefs.putString("cfg", s);
}
void loadCfg() {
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

void resolveSel() {               // indices into the working lists, from the names/values
  selMat = -1; for (int i = 0; i < NMAT; i++) if (MATERIALS[i].name.equalsIgnoreCase(selMatName)) selMat = i;
  selBrand = -1; for (int i = 0; i < NBRAND; i++) if (BRANDS[i].equalsIgnoreCase(selBrandName)) selBrand = i;
  selSwatch = -1; for (int i = 0; i < NSW; i++) if (SWATCHES[i].rgb == selRgb) selSwatch = i;
}
void saveSel() {
  prefs.putUInt("rgb", selRgb); prefs.putString("matn", selMatName); prefs.putString("brn", selBrandName);
  prefs.putInt("spool", selSpool); prefs.putFloat("smtare", smTare);
}
void loadSel() {
  if (cfg.startDefaults) { selMatName = cfg.defMat; selBrandName = cfg.defBrand; selRgb = cfg.defRgb; selSpool = -1; smTare = 0; }
  else {
    selRgb = prefs.getUInt("rgb", cfg.defRgb); selMatName = prefs.getString("matn", cfg.defMat);
    selBrandName = prefs.getString("brn", cfg.defBrand);
    selSpool = prefs.getInt("spool", -1); smTare = prefs.getFloat("smtare", 0);
  }
  resolveSel();
}
