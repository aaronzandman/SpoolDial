// SpoolDial - declarations shared by the .cpp files in this folder.
// FW_VERSION and UPDATE_REPO are #defines in SpoolDial_main.cpp (release.yml reads FW_VERSION there).
#pragma once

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
#define DEFAULT_WIFI_SSID ""                 // no built-in network: set it with Phone setup
#define DEFAULT_WIFI_PASS ""
#include "Rc522.h"
#include <mbedtls/md.h>                      // HMAC-SHA256 for Snapmaker tag keys
struct Swatch { uint32_t rgb; String name; };
struct Material { String name; int tmin; int tmax; };
struct BrandDef { const char* name; float tare; };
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
#define NSW ((int)SWATCHES.size())
#define NMAT ((int)MATERIALS.size())
#define NBRAND ((int)BRANDS.size())
static const int PA_SDA = 13, PA_SCL = 15;
static const int PB_P1 = 1,  PB_P2 = 2;
static const uint8_t SCALE_ADDR = 0x26, RFID_ADDR = 0x28;
enum ScaleBus { SB_NONE, SB_A, SB_B12, SB_B21 };
#define LOG_N 80
struct TagInfo { bool ok; String mat, col, brand; String uid; String err; int weightG = -1; int smId = -1; int tmin = 0, tmax = 0; bool readOnly = false; String note; };
struct ReaderState { Rc522* r; bool present; String uid; int misses; bool enabled; };
enum JobType { J_NONE, J_FETCH, J_MEASURE, J_CREATE, J_PING, J_UPDCHECK, J_LIST, J_FINDTAG, J_SETTAG,
               J_SETLOC, J_ARCHIVE, J_LISTS, J_FLUSH, J_INSTALL, J_LABEL, J_EMPTY };
struct SmJob { JobType type = J_NONE; int id = -1; float gross = 0; float tare = 0; String mat, brand, col, colName, str;
               int mode = 0; std::vector<std::pair<int, float>> pend; };
struct SmResult { JobType type = J_NONE; bool ok = false; String err; int id = -1; String mat, brand, col, location, fname; bool archived = false, needsLabel = false;
                  float tare = 0; float remaining = -1, initial = 0; String newVer, binUrl; bool forced = false; int mode = 0;
                  std::vector<int> ids; std::vector<String> labels;                  // spool list
                  std::vector<String> vNames; std::vector<float> vTares; std::vector<String> mats;   // Spoolman lists
                  std::vector<std::pair<int, float>> failed; int done = 0; bool unreachable = false; };
struct GhVal { int key; String val; };
enum UiMode { UI_HOME, UI_PICK_MAT, UI_PICK_BRAND, UI_PICK_COLOR, UI_SETTINGS, UI_SETGRP, UI_TEXT, UI_SCAN, UI_AP,
              UI_ADJUST, UI_SPOOLMENU, UI_SPOOLLIST, UI_LOCLIST, UI_CONFIRM, UI_UPDATING, UI_ZERO, UI_NEWSPOOL, UI_NEWREVIEW, UI_COPY, UI_EMPTY };
static const uint16_t WIFI_YELLOW = 0xFE60;
enum ItemKind { K_TOGGLE, K_NUM, K_ACTION, K_INFO, K_CHOICE };
struct Item { const char* name; ItemKind kind; };
enum Group { G_WIFI, G_SPOOLMAN, G_SCREEN, G_SOUND, G_TAGS, G_SCALE, G_UPDATES, G_DEVICE, G_COUNT };
static const int MAX_SCAN = 15;
enum TextTarget { T_PASS, T_SMURL, T_SSID, T_SPOOL, T_NAME };
enum SpoolAct { SA_NUMBER, SA_RECENT, SA_MATCH, SA_REWEIGH, SA_EMPTY, SA_LOCATION, SA_ARCHIVE, SA_NEW, SA_LABEL, SA_UNLINK, SA_COUNT };
struct AutoWeigh { bool armed = false; String uid; TagInfo t; uint32_t at = 0; bool force = false; int prev = -1; };

// Version strings for files other than SpoolDial_main.cpp
#ifndef FW_VERSION
extern const char kFwVersion[];
extern const char kUpdateRepo[];
#define FW_VERSION kFwVersion
#define UPDATE_REPO kUpdateRepo
#endif
// The CA bundle lives in net.cpp only (one copy in flash); other files reach it through these
#ifndef SPOOLDIAL_CA_BUNDLE_HERE
extern const uint8_t* const caBundlePtr;
extern const unsigned caBundleLen;
#define CA_BUNDLE caBundlePtr
#define CA_BUNDLE_LEN caBundleLen
#endif


// --- SpoolDial_main.cpp
extern const Swatch BUILTIN_SW[24];
extern const int N_BUILTIN_SW;
extern const Material DEF_MATS[13];
extern const BrandDef DEF_BRANDS[12];
extern Cfg cfg;
extern std::vector<Swatch> SWATCHES;
extern std::vector<Material> MATERIALS;
extern std::vector<String> BRANDS;
String normBrand(const String& b);
void cfgDefaults();
void buildLists();
extern int selSwatch;
extern uint32_t selRgb;
extern int selMat;
extern String selMatName;
extern int selBrand;
extern int selSpool;
extern float smTare;
extern String selBrandName;
extern uint32_t lastActivity;
extern bool batch;
extern Rc522 rfidInt;
extern Rc522 rfidExt;
extern bool hasExt;
extern uint32_t seenUntil;
extern ScaleBus scaleBus;
extern int curScl;
extern int curSda;
extern Preferences prefs;
extern uint32_t lastChange;
extern bool dirty;
extern M5Canvas canvas;
extern uint16_t ringLut[360];

// --- helpers.cpp
uint16_t c565(uint32_t rgb);
float lum(uint32_t rgb);
String hex6(uint32_t rgb);
int nearestSwatch(uint32_t rgb);
String colorName(uint32_t rgb);
void beep(int f, int ms);
void tagSnd(int f, int ms);
extern String statusText;
extern uint32_t statusColor;
extern uint32_t statusUntil;
extern uint32_t flashColor;
extern uint32_t flashUntil;
extern bool needDraw;
extern String logBuf[LOG_N];
extern int logCount;
extern int logHead;
extern uint32_t logSeq;
void logLine(const String& m);
void setStatus(const String& s, uint32_t col, uint32_t ms = 3000);
void flash(uint32_t col, uint32_t ms = 700);

// --- scale.cpp
bool exPortA();
void probeScale();
void detectHardware();
extern bool scaleOk;
extern float grams;
extern float gramsRaw;
bool readScale();
extern float bootCradle;
extern bool zeroedSinceBoot;
void zeroScale();
extern std::vector<String> smVendorName;
extern std::vector<float> smVendorTare;
float tareForName(const String& b);
size_t brandCatalogCount();                 // brand_catalog.h is included only by scale.cpp (one copy in flash)
const char* brandCatalogName(size_t i);
float tareFor(int);
void setTare(int, float g);

// --- nfc.cpp
bool readPages(Rc522& r, int first, uint8_t* buf, int len);
int ccBytes(Rc522& r);
TagInfo decodeOpenSpool(const uint8_t* d, int n);
int encodeOpenSpool(uint8_t* out, int cap, const String& mat, const String& col, const String& brand, int tmin, int tmax, int weightG = -1, int smId = -1);
bool isNtag(Rc522& r);
TagInfo readTag(Rc522& r);
extern ReaderState rd[2];
void applyTag(const TagInfo& t);
extern TagInfo recentTags[3];
extern int nRecent;
extern int reuseOld;
extern bool reuseOldArchived;
void rememberTag(const TagInfo& t);
extern bool lastWriteOk;
void doWrite(ReaderState& s);
bool selectAgain(ReaderState& s);
bool eraseTag(ReaderState& s, String& err);   // blank the tag (empty NDEF message) so it can be reused
void pollReader(ReaderState& s);
ReaderState* presentReader();
int reuseTagIdx();

// --- persistence.cpp
void cfgToJson(JsonDocument& d, bool withSecrets);
uint32_t hexToRgb(const String& h);
void cfgFromJson(JsonVariantConst d);
void saveCfg();
void loadCfg();
void resolveSel();
void saveSel();
void loadSel();

// --- net.cpp
extern String wifiPass;
extern String wifiSsid;
extern bool apMode;
extern String apName;
extern WebServer * web;
extern bool smReachable;
extern bool usingDefaultWifi;
void loadNet();
bool wifiUp();
extern bool updRetryBoot;
extern bool wifiTrying;
extern String netNote;
extern String trySsid;
extern String pendingSsid;
void wifiTry(const String& ssid, String pass);
void wifiTryPoll(void (*status)(const String&, uint32_t));
void netApply();
extern SmJob job;
extern volatile bool jobPending;
extern volatile bool resReady;
extern int pendingArchive; extern int pendingOpened;
extern int pendingFetch;
extern int pendingReuseArchive;
extern int pendingTag;
extern bool pendingLists;
String verLabel();
void smTask(void*);
extern std::vector<std::pair<int, float>> offQ;
void loadOffQ();
extern String lastTagUid;
extern int smHealth;
bool smQueue(JobType t, int id = -1, const String& str = "", int mode = 0, bool quiet = false);
bool smBusy();
bool updQueue(bool forced, bool channelSwitch = false);
extern float smInitial;
extern float smRemaining;
extern bool smNeedsLabel;
extern bool newSpoolWrite;
extern uint32_t protectUntil;
extern String protectUid;
void smPoll();
void onTagSpoolId(int id);
extern String smColName; extern uint32_t smColRgb;   // the selected spool's colour word from its Spoolman filament name
extern int staleSpool;                               // a spool id a tag carries that Spoolman no longer has

// --- web.cpp
extern String webNewPass;
extern String webNewSsid;
extern volatile bool webWifiChange;
extern volatile bool webFactory;
extern volatile bool webRestart;
String hostName();
void webStart();
void apStart();
void apStop();

// --- ui.cpp
extern UiMode ui;
extern uint32_t lastInput;
extern long encLast;
extern bool screenAsleep;
extern bool screenDim;
void sndUi(int f, int ms);
void applySound();
void applyScreen();
float curTare();
String fmtWeight();
uint16_t wifiColor();
uint16_t smColor();
void drawHome();
extern String scanSsid[MAX_SCAN];
extern int scanN;
void drawList();
void drawText();
void drawAdjust();
void drawConfirm();
void drawColor();
void drawAp();
extern AutoWeigh aw;
void openReuse(const SmResult& r);
void openSpoolList(const SmResult& r);
void writeNow();
extern int stableRef;
extern uint32_t stableSince;
float awTare();
float awPadBar(float tare);
void autoWeighNow(ReaderState& p);
void handleTagData(const TagInfo& t, const String& uid, bool manual);
void readNow();
void doRestart();
void doFactory();
void handleHome();
void handleList();
void handleText();
void handleAdjust();
extern uint32_t zeroAskUntil;
void drawCopy(); void handleCopy(); void startCopy(); void copyOnTag(ReaderState& s);   // copy one tag to the next ones
void drawZero();
void handleZero();
void handleConfirm();
void handleColor();
void handleAp();
void drawUpd(const String& l1, const String& l2, int pct);
void installUpdate(const String& ver, const String& url);
void runInstall(const SmJob& j, SmResult& r);
void installDone(const SmResult& r);
