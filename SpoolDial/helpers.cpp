#include "spooldial.h"

// ---------------------------------------------------------------- helpers
uint16_t c565(uint32_t rgb) { return M5Dial.Display.color565((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF); }
float lum(uint32_t rgb) {
  return (0.299f * ((rgb >> 16) & 0xFF) + 0.587f * ((rgb >> 8) & 0xFF) + 0.114f * (rgb & 0xFF)) / 255.0f;
}
String hex6(uint32_t rgb) { char b[8]; snprintf(b, sizeof b, "%06X", (unsigned)(rgb & 0xFFFFFF)); return String(b); }

int nearestSwatch(uint32_t rgb) {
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

String colorName(uint32_t rgb) {
  if (selSpool >= 0 && smColName.length() && rgb == smColRgb) return smColName;   // the spool's own colour word from Spoolman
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
  if ((k == "orange" || k == "yellow") && l > 0.85) return "Cream";      // very pale warm tones read as cream, not light orange
  if (k == "red" && l > 0.65) k = "pink";
  String cap = k; cap.setCharAt(0, toupper(cap[0]));
  if (k == "brown" || k == "beige") return cap;
  if (l < 0.3) return "Dark " + k;
  if (l > 0.72 && k != "pink") return "Light " + k;
  return cap;
}

void beep(int f, int ms) { if (cfg.sound && cfg.clkTouch) M5Dial.Speaker.tone(f, ms); }
void tagSnd(int f, int ms) { if (cfg.sound && cfg.sndTag) M5Dial.Speaker.tone(f, ms); }

// status line
String statusText = "";
uint32_t statusColor = 0xFFFFFF;
uint32_t statusUntil = 0;
uint32_t flashColor = 0; uint32_t flashUntil = 0;
bool needDraw = true;              // redraw only when something changed
// live log: the last LOG_N lines, shown on the web page (Live log) and on the serial port

String logBuf[LOG_N]; int logHead = 0; int logCount = 0; uint32_t logSeq = 0;
void logLine(const String& m) {
  uint32_t t = millis() / 1000; char ts[16];
  snprintf(ts, sizeof ts, "%02lu:%02lu:%02lu ", (unsigned long)(t / 3600), (unsigned long)(t / 60 % 60), (unsigned long)(t % 60));
  logBuf[logHead] = String(ts) + m; logHead = (logHead + 1) % LOG_N; if (logCount < LOG_N) logCount++; logSeq++;
  Serial.println(logBuf[(logHead + LOG_N - 1) % LOG_N]);
}
void setStatus(const String& s, uint32_t col, uint32_t ms) {
  if (s != statusText || millis() >= statusUntil) logLine(s);
  statusText = s; statusColor = col; statusUntil = millis() + ms; needDraw = true;
}
void flash(uint32_t col, uint32_t ms) { flashColor = col; flashUntil = millis() + ms; needDraw = true; }

