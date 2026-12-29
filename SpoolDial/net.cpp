#include <algorithm>
#define SPOOLDIAL_CA_BUNDLE_HERE
#include "spooldial.h"
#include "ca_bundle.h"
extern const uint8_t* const caBundlePtr = CA_BUNDLE;    // the one copy, shared with the other files
extern const unsigned caBundleLen = CA_BUNDLE_LEN;

// ---------------------------------------------------------------- network: Wi-Fi + Spoolman
#define smOn (cfg.smOn)
#define smUrl (cfg.smUrl)
// Settings live in NVS. Wi-Fi joins in the background; every Spoolman request runs in its own
// FreeRTOS task on core 0, so the screen and the dial never wait for the network.
static bool   wifiOn = true;                   // Wi-Fi is always on

String wifiSsid = ""; String wifiPass = "";
bool apMode = false;
String apName;
WebServer * web = nullptr;
bool smReachable = false;

static const char* DEF_SSID = DEFAULT_WIFI_SSID;      // none built in
static const char* DEF_PASS = DEFAULT_WIFI_PASS;
bool usingDefaultWifi = false;
void loadNet() {
  wifiOn = true; wifiSsid = prefs.getString("ssid", ""); wifiPass = prefs.getString("pass", "");
  if (!wifiSsid.length()) { wifiSsid = DEF_SSID; wifiPass = DEF_PASS; usingDefaultWifi = wifiSsid.length() > 0; }
}
static void saveNet() {
  prefs.putString("ssid", wifiSsid); prefs.putString("pass", wifiPass); saveCfg();
}
bool wifiUp() { return WiFi.status() == WL_CONNECTED; }

// Switching networks: try the new one for 20 s. If it connects, it replaces the old one (the old
// one is forgotten). If not, go back to the old network. The result is kept as a note for the
// screen and the web page.
bool wifiTrying = false;
String trySsid; static String tryPass; static String oldSsid; static String oldPass; String netNote;
static uint32_t tryUntil = 0;
String pendingSsid;                       // picked on the Dial, waiting for its password
void wifiTry(const String& ssid, String pass) {
  if (!ssid.length()) return;
  if (!pass.length() && ssid == wifiSsid) pass = wifiPass;
  oldSsid = wifiSsid; oldPass = wifiPass; trySsid = ssid; tryPass = pass;
  wifiTrying = true; tryUntil = millis() + 20000;
  netNote = "Trying " + ssid + "...";
  WiFi.disconnect(); WiFi.mode(WiFi.getMode() == WIFI_AP_STA || WiFi.getMode() == WIFI_AP ? WIFI_AP_STA : WIFI_STA);
  WiFi.begin(trySsid.c_str(), tryPass.c_str());
}
void wifiTryPoll(void (*status)(const String&, uint32_t)) {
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

void netApply() {                 // (re)start Wi-Fi to match the settings
  WiFi.persistent(false);
  bool sta = wifiOn && wifiSsid.length();
  if (apMode) WiFi.mode(sta ? WIFI_AP_STA : WIFI_AP);
  else WiFi.mode(sta ? WIFI_STA : WIFI_OFF);
  if (sta) { WiFi.setAutoReconnect(true); WiFi.begin(wifiSsid.c_str(), wifiPass.c_str()); }
}

// ---- Spoolman worker
// One job at a time runs in its own FreeRTOS task on core 0; the main loop picks up the result.

SmJob job; static SmResult res;
 
volatile bool jobPending = false; volatile bool resReady = false;
static const char* TAG_FIELD = "spooldial_tag";
static const char* LABEL_FIELD = "spooldial_label";       // boolean custom field: label still to print
int pendingOpened = -1;   // a "Boxed" spool that was just weighed: set its location to "Opened"
int pendingArchive = -1; int pendingFetch = -1; int pendingTag = -1; int pendingReuseArchive = -1;   // follow-up jobs, queued when the worker is free
bool pendingLists = false;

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
  r.fname = String((const char*)(d["filament"]["name"] | ""));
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
String verLabel() { return String(String("v") + FW_VERSION) + (isBetaVer(FW_VERSION) ? " beta" : ""); }

// Ask the GitHub API and scan the reply as it streams in, keeping only the string values of the
// keys asked for. Nothing big is held in memory (the replies are 5-50 KB; the Dial may not have
// that much free in one piece while the screen and TLS are up).

static bool ghScan(const String& path, const char* const* keys, int nkeys, std::vector<GhVal>& out, String& err) {
  out.clear();
  NetworkClientSecure cl; cl.setCACertBundle(CA_BUNDLE, CA_BUNDLE_LEN); cl.setTimeout(15);
  HTTPClient h; h.setTimeout(15000); h.setUserAgent(String("SpoolDial/") + FW_VERSION);
  h.useHTTP10(true);                               // plain body, no chunk markers in the stream
  if (!h.begin(cl, String(String("https://api.github.com/repos/") + UPDATE_REPO) + path)) { err = "Update check failed"; return false; }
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
  // only spools whose tag field contains this ID (Spoolman filters on extra fields; an older one returns them all)
  if (!h.begin(smBase() + "/spool?allow_archived=true&limit=1000&extra." + TAG_FIELD + "=" + urlEnc(uid))) return;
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
      else { r.id = j.id; r.err = code == 404 ? "Spool #" + String(j.id) + " not found" : netErr(code, "spool"); r.unreachable = code < 0; }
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
      if (!h.begin(smBase() + "/spool?limit=1000&extra." + TAG_FIELD + "=" + urlEnc(j.str))) { r.err = "Spoolman not reachable"; return; }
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
    case J_EMPTY: {                                         // empty spool weighed: mode 1 = save for the brand, 2 = archive, 4 = tag erased
      r.mode = j.mode; r.tare = j.gross; r.brand = j.brand;
      if ((j.mode & 1) && j.brand.length() && !j.brand.equalsIgnoreCase("Generic")) {
        code = smHttp("GET", "/vendor?name=" + urlEnc(j.brand), "", d);
        int vid = -1;
        if (code == 200) for (JsonObject v : d.as<JsonArray>()) if (String((const char*)(v["name"] | "")).equalsIgnoreCase(j.brand)) { vid = v["id"] | -1; break; }
        if (vid >= 0) {
          JsonDocument q; q["empty_spool_weight"] = roundf(j.gross); String b; serializeJson(q, b);
          code = smHttp("PATCH", "/vendor/" + String(vid), b, d);
          if (code != 200) { r.err = netErr(code, "brand weight"); r.unreachable = code < 0; return; }
        }
      }
      if (j.id >= 0) {
        JsonDocument q;
        if (j.mode & 3) q["spool_weight"] = roundf(j.gross);    // weighed (erase alone needs no weight)
        if (j.mode & 2) q["archived"] = true;
        if ((j.mode & 6) && cfg.smTagField && smEnsureTagField()) q["extra"][TAG_FIELD] = "\"\"";
        String b; serializeJson(q, b);
        code = smHttp("PATCH", "/spool/" + String(j.id), b, d);
        if (code != 200) { r.err = netErr(code, "spool"); r.unreachable = code < 0; return; }
      }
      r.ok = true; return;
    }
    case J_LABEL: {                                         // mode 1 = needs a label, 2 = print it now (SpoolScan), 0 = label printed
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

void smTask(void*) {
  for (;;) {
    if (jobPending && !resReady) {
      static const char* const JN[] = { "job", "fetch", "weigh", "new spool", "ping", "update check", "list", "find tag", "tag",
                                        "location", "archive", "lists", "upload", "install", "label", "empty spool" };   // in JobType order
      uint32_t t0 = millis(); runJob(job, res); uint32_t dt = millis() - t0;
      if (dt > 3000 && job.type != J_UPDCHECK && job.type != J_INSTALL)   // slow Spoolman step: note it, to see where the time goes
        logLine(String("Spoolman ") + ((int)job.type < (int)(sizeof JN / sizeof JN[0]) ? JN[job.type] : "job") + " took " + String(dt / 1000.0f, 1) + " s");
      resReady = true; jobPending = false;
    }
    vTaskDelay(pdMS_TO_TICKS(30));
  }
}

// offline queue: weights that could not be sent, kept in NVS until Spoolman answers again
std::vector<std::pair<int, float>> offQ;
static void saveOffQ() {
  JsonDocument d; JsonArray a = d.to<JsonArray>();
  for (auto& p : offQ) { JsonArray e = a.add<JsonArray>(); e.add(p.first); e.add(p.second); }
  String s; serializeJson(d, s); prefs.putString("oq", s);
}
void loadOffQ() {
  offQ.clear(); JsonDocument d;
  if (!deserializeJson(d, prefs.getString("oq", "[]"))) for (JsonArray e : d.as<JsonArray>()) offQ.push_back({ e[0].as<int>(), e[1].as<float>() });
}
static void offQAdd(int id, float g) {
  for (auto& p : offQ) if (p.first == id) { p.second = g; saveOffQ(); return; }
  if (offQ.size() >= 20) offQ.erase(offQ.begin());
  offQ.push_back({ id, g }); saveOffQ();
}

String lastTagUid;                 // UID of the last tag read or written
// Spoolman health for the status icon: 0 waiting / unknown, 1 OK, 2 problem
int smHealth = 0; static uint32_t smDownSince = 0;
static void smNoteResult(bool ok, bool unreachable) {
  if (ok) { smHealth = 1; smDownSince = 0; return; }
  if (!unreachable) { smHealth = 2; return; }            // Spoolman answered with an error
  if (!smDownSince) smDownSince = millis();
  smHealth = millis() - smDownSince > 120000 ? 2 : 0;    // unreachable: spotty at first, a problem after 2 min
}
bool smQueue(JobType t, int id, const String& str, int mode, bool quiet) {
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
bool smBusy() { return jobPending; }
bool updQueue(bool forced, bool channelSwitch) {   // the worker task does the network part
  if (jobPending || resReady) { if (forced) setStatus("Busy - try again", 0xFFC040); return false; }
  if (!wifiUp()) { if (forced) setStatus("Update: Wi-Fi not connected", 0xFFC040); return false; }
  job = SmJob(); job.type = J_UPDCHECK; job.id = channelSwitch ? 2 : forced ? 1 : 0; job.mode = cfg.beta ? 1 : 0;
  jobPending = true;
  if (channelSwitch) setStatus(cfg.beta ? "Beta on - finding latest beta..." : "Beta off - finding latest release...", 0x60C0FF, 15000);
  else if (forced) setStatus("Checking for updates...", 0x60C0FF, 15000);
  return true;
}

float smInitial = 0; float smRemaining = -1;    // linked spool's full net weight / remaining (from Spoolman)
bool updRetryBoot = false;              // this start is the retry after an update check error -1
bool smNeedsLabel = false;               // linked spool still needs a printed label

// The colour word in a Spoolman filament name ("Matte Black", "Dark Grey PETG"), as a swatch name, so the screen says what
// the spool is called rather than guessing from its hex (a near-black #1B1B1D would otherwise read "Dark gray").
String smColName; uint32_t smColRgb = 0;
int staleSpool = -1;
static int tagPrevSel = -1;                           // the selection a tag's spool id replaced
static String colourWordOf(String n) {               // the colour words in the spool's name: "Red", or "Red Purple" for a dual colour
  n.toLowerCase(); n.replace("grey", "gray"); n = " " + n + " ";
  for (char& c : n) if (!isalnum((unsigned char)c)) c = ' ';
  static const char* const extra[] = {"Dark gray", "Silver", "Gold", "Beige", "Skin", "Copper", "Bronze", "Transparent",
                                      "Clear", "Natural", "Magenta", "Cyan", "Lavender", "Sky blue", "Dark blue", "Dark red"};
  std::vector<String> hits;
  auto tryName = [&](const String& name) { String w = name; w.toLowerCase(); if (n.indexOf(" " + w + " ") >= 0) hits.push_back(name); };
  for (int i = 0; i < N_BUILTIN_SW; i++) tryName(BUILTIN_SW[i].name);
  for (auto e : extra) tryName(e);
  std::vector<std::pair<int, String>> keep;           // drop a hit that's part of a longer one ("green" in "dark green")
  for (auto& h : hits) {
    String hl = h; hl.toLowerCase(); bool inner = false;
    for (auto& o : hits) { String ol = o; ol.toLowerCase(); if (ol != hl && ol.indexOf(hl) >= 0) inner = true; }
    if (!inner) keep.push_back({ n.indexOf(" " + hl + " "), h });
  }
  if (keep.empty() || keep.size() > 3) return "";
  std::sort(keep.begin(), keep.end(), [](const std::pair<int, String>& a, const std::pair<int, String>& b) { return a.first < b.first; });
  String out;                                         // in the order the name gives them, e.g. "Red Purple"
  for (auto& k : keep) { if (out.length()) out += " "; out += k.second; }
  return out;
}
static void applySpool(const SmResult& r) {
  TagInfo t; t.ok = true; t.mat = r.mat; t.col = r.col; t.brand = r.brand;
  smColName = colourWordOf(r.fname); smColRgb = r.col.length() == 6 ? hexToRgb(r.col) : 0;
  if (t.mat.length() || t.col.length() || t.brand.length()) applyTag(t);
  selSpool = r.id; smTare = r.tare; smInitial = r.initial; smRemaining = r.remaining; smNeedsLabel = r.needsLabel;
  dirty = true; lastChange = millis();
}

   // UI (spool picker)
 bool newSpoolWrite = false;   // NEW button: write the tag once the spool exists
uint32_t protectUntil = 0; String protectUid;
     // UI: a tag from an archived / empty spool
void smPoll() {                   // main loop: pick up a finished job
  if (!resReady) return;
  SmResult r = res; resReady = false; needDraw = true;
  if (r.type == J_UPDCHECK) {
    bool sw = r.id == 2;                           // channel switch: go to that channel's newest, even if older
    if (!r.ok) {
      if (sw && r.err.startsWith("No release candidate")) { setStatus("No release yet - staying on " + verLabel(), 0xFFC040, 6000); return; }
      if (r.forced && r.err.endsWith("error -1") && !updRetryBoot) {   // couldn't reach GitHub: restart once (fresh memory) and check again
        logLine("Update check couldn't connect - restarting to try again");
        prefs.putUChar("updRetry", 1); prefs.putString("bootNote", "restarted to retry the update check");
        doRestart(); return;
      }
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
  if (!r.ok && r.type == J_FETCH && r.id >= 0 && r.err.endsWith("not found")) {   // a tag's spool that Spoolman no longer has
    staleSpool = r.id; smReachable = true;
    if (selSpool == r.id) {                           // go back to what was selected before the tag (e.g. a spool sent from SpoolScan)
      selSpool = tagPrevSel != r.id ? tagPrevSel : -1; smTare = 0; dirty = true; lastChange = millis();
      if (selSpool >= 0) smQueue(J_FETCH, selSpool, "", 0, true);
    }
    logLine("Spool #" + String(r.id) + " is not in Spoolman; the tag gets " + (selSpool >= 0 ? "#" + String(selSpool) : String("a new spool")) + " when written");
    setStatus("Tag's spool #" + String(r.id) + " is gone" + (selSpool >= 0 ? " - using #" + String(selSpool) : ""), 0xFFC040, 6000);
    beep(600, 150); tagPrevSel = -1; return;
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
      if (r.location.equalsIgnoreCase("Boxed")) pendingOpened = r.id;   // weighed on the scale: it's out of its box (queued next)
      setStatus("Spool #" + String(r.id) + (r.remaining >= 0 ? "  " + String((int)roundf(r.remaining)) + " g left" : "  updated"), 0x40E060, 4000);
      if (cfg.smArchiveBelow > 0 && r.remaining >= 0 && r.remaining < cfg.smArchiveBelow) { pendingArchive = r.id; }
      break;
    case J_FINDTAG:
      if (r.id >= 0) { selSpool = r.id; smTare = 0; pendingFetch = r.id; setStatus("Tag belongs to spool #" + String(r.id), 0x60C0FF); }
      break;
    case J_SETTAG: break;
    case J_SETLOC: setStatus("Spool #" + String(r.id) + " -> " + r.location, 0x40E060); break;
    case J_EMPTY: {
      for (size_t i = 0; i < smVendorName.size(); i++) if ((r.mode & 1) && smVendorName[i].equalsIgnoreCase(r.brand)) smVendorTare[i] = roundf(r.tare);
      String m = String((int)roundf(r.tare)) + " g";
      if (r.id >= 0) m = "#" + String(r.id) + " empty " + m;
      if (r.mode & 2) m += ", archived";
      if (!(r.mode & 3)) m = "Tag erased" + (r.id >= 0 ? ", off #" + String(r.id) : String(""));
      setStatus(m, 0x40E060, 5000);
      if ((r.mode & 2) && selSpool == r.id) { selSpool = -1; smTare = 0; smNeedsLabel = false; dirty = true; lastChange = millis(); }
      break;
    }
    case J_LABEL: if (r.id == selSpool) smNeedsLabel = r.mode != 0;
      setStatus(r.mode == 2 ? "Label #" + String(r.id) + " sent to SpoolScan" : r.mode ? "Spool #" + String(r.id) + " needs a label" : "Label done for #" + String(r.id), 0x40E060); break;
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

void onTagSpoolId(int id) {        // a tag carried a Spoolman id: link it and pull the details
  if (id < 0) return;
  if (id == staleSpool) return;                       // Spoolman said this spool is gone: keep what's selected
  if (selSpool != id) tagPrevSel = selSpool;
  selSpool = id; smTare = 0;
  if (smOn && wifiUp()) smQueue(J_FETCH, id, "", 1);
}
