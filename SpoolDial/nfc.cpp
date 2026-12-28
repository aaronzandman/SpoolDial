#include "spooldial.h"

// ---------------------------------------------------------------- NFC / OpenSpool
static int lastWrittenG = -1;

static String uidStr(const Rc522::Uid& u) {
  String s; char b[4];
  for (byte i = 0; i < u.size; i++) { snprintf(b, sizeof b, "%02X", u.uidByte[i]); s += b; }
  return s;
}

// read user pages 4.. into buf (len bytes, multiple of 16)
bool readPages(Rc522& r, int first, uint8_t* buf, int len) {
  for (int off = 0; off < len; off += 16) {
    byte tmp[18]; byte sz = sizeof tmp;
    if (r.MIFARE_Read(first + off / 4, tmp, &sz) != Rc522::STATUS_OK) return false;
    memcpy(buf + off, tmp, 16);
  }
  return true;
}

int ccBytes(Rc522& r) {        // NDEF data area from the capability container
  byte tmp[18]; byte sz = sizeof tmp;
  if (r.MIFARE_Read(3, tmp, &sz) != Rc522::STATUS_OK) return -1;
  if (tmp[0] != 0xE1) return 0;
  return tmp[2] * 8;
}

TagInfo decodeOpenSpool(const uint8_t* d, int n) {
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

int encodeOpenSpool(uint8_t* out, int cap, const String& mat, const String& col,
                           const String& brand, int tmin, int tmax, int weightG, int smId) {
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
bool isNtag(Rc522& r) { return r.uid.sak == 0x00; }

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

TagInfo readTag(Rc522& r) {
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

ReaderState rd[2] = { {&rfidExt, false, "", 0, false}, {&rfidInt, false, "", 0, true} };

void applyTag(const TagInfo& t) {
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
TagInfo recentTags[3]; int nRecent = 0;
// reusing a tag: the spool it belonged to (archived when the new spool is made, unless it already is)
int reuseOld = -1; bool reuseOldArchived = false;
void rememberTag(const TagInfo& t) {
  if (!t.ok) return;
  int at = nRecent;                                     // already in the list? move it to the front
  for (int i = 0; i < nRecent; i++) if (recentTags[i].uid == t.uid) { at = i; break; }
  if (at == nRecent && nRecent < 3) nRecent++;
  if (at >= 3) at = 2;
  for (int i = at; i > 0; i--) recentTags[i] = recentTags[i - 1];
  recentTags[0] = t;
}

bool lastWriteOk = false;
void doWrite(ReaderState& s) {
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

bool eraseTag(ReaderState& s, String& err) {   // empty NDEF message on page 4: readers see a blank, reusable tag
  if (!selectAgain(s)) { err = "No tag on the reader"; return false; }
  Rc522& r = *s.r;
  if (!isNtag(r)) { err = "Not an NTAG tag"; return false; }
  int cap = ccBytes(r);
  if (cap <= 0) { err = cap < 0 ? "Read failed - hold still" : "Tag not NDEF formatted"; return false; }
  uint8_t blank[8] = { 0x03, 0x00, 0xFE, 0x00, 0x00, 0x00, 0x00, 0x00 };
  for (int p = 0; p < 2; p++)
    if (r.MIFARE_Ultralight_Write(4 + p, blank + p * 4, 4) != Rc522::STATUS_OK) { err = "Erase failed - hold still or the tag is locked"; return false; }
  uint8_t back[16];
  if (!readPages(r, 4, back, 16) || back[0] != 0x03 || back[1] != 0x00) { err = "Erase didn't verify"; return false; }
  return true;
}

bool selectAgain(ReaderState& s) {   // wake a halted tag and select it
  byte atqa[2]; byte sz = 2;
  uint8_t st = s.r->PICC_WakeupA(atqa, &sz);
  if (st != Rc522::STATUS_OK && st != Rc522::STATUS_COLLISION) return false;
  if (!s.r->PICC_ReadCardSerial()) return false;
  return uidStr(s.r->uid) == s.uid;
}

        // Spoolman link (defined in the network section)
   // UI section

void pollReader(ReaderState& s) {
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
  if (ui == UI_COPY) {
    copyOnTag(s);
  } else if (batch) {
    doWrite(s);
  } else if (cfg.autoRead) {
    TagInfo t = readTag(*s.r);
    handleTagData(t, s.uid, false);
  } else setStatus("Tag on reader - press READ", 0x60C0FF, 3000);
  s.r->PICC_HaltA();
}

ReaderState* presentReader() {
  for (auto& s : rd) if (s.enabled && s.present) return &s;
  return nullptr;
}
int reuseTagIdx() {                  // the tag on the reader, if it holds a spool's details (-1 = none)
  ReaderState* p = presentReader(); if (!p) return -1;
  for (int i = 0; i < nRecent; i++) if (recentTags[i].uid == p->uid) return i;
  return -1;
}

