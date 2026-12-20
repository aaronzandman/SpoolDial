#include "spooldial.h"

// ---------------------------------------------------------------- web page
#define smOn (cfg.smOn)
#define smUrl (cfg.smUrl)
    

String webNewSsid; String webNewPass; volatile bool webWifiChange = false;
// Served on your network (http://<name>.local or the IP) and on 192.168.4.1 during phone setup.
// One page, organised in sections; it reads and writes /api/cfg and polls /api/state.
#include "web_page.h"                     // PAGE: the web page HTML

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
volatile bool webRestart = false; volatile bool webFactory = false;
static void webDo() {
  AUTH; String a = web->arg("a");
  if (a == "write") { writeNow(); sendMsg(statusText); }
  else if (a == "read") { readNow(); sendMsg(statusText); }
  else if (a == "zero") { zeroScale(); sendMsg("Scale zeroed"); }
  else if (a == "copy") { startCopy(); sendMsg("Copy mode on the Dial: put the tag to copy on the reader"); }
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
String hostName() {                // "SpoolDial-Garage" -> garage, anything else -> lower-case name
  String n = cfg.name; n.toLowerCase();
  if (n.startsWith("spooldial-") && n.length() > 10) n = n.substring(10);
  String o; for (char c : n) o += isalnum((unsigned char)c) ? c : '-';
  while (o.startsWith("-")) o.remove(0, 1); while (o.endsWith("-")) o.remove(o.length() - 1);
  return o.length() ? o : String("spooldial");
}
void webStart() {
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
void apStart() {
  apName = cfg.name;
  if (cfg.name == "SpoolDial") { uint8_t m[6]; WiFi.macAddress(m); char n[24]; snprintf(n, sizeof n, "SpoolDial-%02X%02X", m[4], m[5]); apName = n; }
  apMode = true; netApply();
  WiFi.softAP(apName.c_str(), cfg.apPass.length() >= 8 ? cfg.apPass.c_str() : "spooldial");
  webStart();
}
void apStop() {
  WiFi.softAPdisconnect(true);
  apMode = false; netApply();
}
