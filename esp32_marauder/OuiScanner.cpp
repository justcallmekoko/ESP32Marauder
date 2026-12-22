#include "OuiScanner.h"
#ifdef HAS_SD
  #include "SDInterface.h"
#endif
#ifdef HAS_SCREEN
  #include "Display.h"
#endif
#include "utils.h"
#include <new>

#ifdef HAS_SD
  extern SDInterface sd_obj;
#endif
#ifdef HAS_SCREEN
  extern Display display_obj;
#endif

OuiScanner oui_scan_obj;

#ifdef HAS_SD
static size_t oui_file_read(void* ctx, void* buf, size_t n) {
  return ((File*)ctx)->read((uint8_t*)buf, n);
}

static bool endsWithCsv(const String& name) {
  if (name.length() < 5) return false;
  String tail = name.substring(name.length() - 4);
  tail.toLowerCase();
  return tail == ".csv";
}

static void scanDirForCsv(const String& dir, LinkedList<String>* out) {
  File d = SD.open(dir);
  if (!d || !d.isDirectory()) return;
  while (out->size() < 32) {
    File e = d.openNextFile();
    if (!e) break;
    if (e.isDirectory()) continue;
    String name = e.name();
    const int slash = name.lastIndexOf('/');
    if (slash >= 0) name = name.substring(slash + 1);          // some cores return the full path
    if (name.startsWith(".") || !endsWithCsv(name)) continue;  // skips macOS "._foo.csv" sidecar files
    out->add(dir == "/" ? "/" + name : dir + "/" + name);
  }
}
#endif

void OuiScanner::listCsvFiles(LinkedList<String>* out) {
  #ifdef HAS_SD
    if (!sd_obj.supported) return;
    scanDirForCsv("/OUI", out);
    scanDirForCsv("/", out);
  #endif
}

bool OuiScanner::selectCsv(const String& path) {
  if (path != csv_path) {
    csv_path = path;
    const int slash = path.lastIndexOf('/');
    csv_name = slash >= 0 ? path.substring(slash + 1) : path;
    if (st) { st->matcher.clear(); st->seen.clear(); }
  }
  return true;
}

bool OuiScanner::begin(uint16_t color) {
  if (!st) {
    st = new (std::nothrow) State();
    if (st) st->matcher.clear();
  }
  drawHeader(color);
  if (!st) { csv_error = -3; running = false; return false; }
  running = true;
  csv_error = hasCsv() ? 0 : -1;
  last_resolve_ms = last_draw_ms = millis();
  return true;
}

void OuiScanner::clearSeen() { if (st) st->seen.clear(); }

size_t OuiScanner::analyze(const uint8_t* frame, size_t len, oui::FrameInfo* out) {
  State* s = st;
  out->n = 0;
  return (s && running) ? s->matcher.analyze(frame, len, out) : 0;
}

bool OuiScanner::matchBle(const uint8_t mac[6], char org[oui::kOrgLen]) {
  State* s = st;
  return (s && running) ? s->matcher.matchBle(mac, org) : false;
}

void OuiScanner::note(uint8_t kind, const uint8_t mac[6], int rssi, uint8_t channel, const char* name, const char* org, uint32_t now) {
  if (st) st->seen.upsert(kind, mac, rssi, channel, name, org, now);
}

// Resolve OUIs heard for the first time. One pass over the file at most every 300 ms, so a big IEEE registry CSV
// (about 5 MB) never starves the radio or the UI. The sniffer callbacks never touch the SD card.
void OuiScanner::pump(uint32_t now) {
  if (!st || !running || !hasCsv()) return;
  if (now - last_resolve_ms < 300) return;
  uint32_t pend[oui::Matcher::kPend];
  const size_t n = st->matcher.takePending(pend, oui::Matcher::kPend);
  if (!n) return;
  last_resolve_ms = now;
  #ifdef HAS_SD
    File f = sd_obj.supported ? sd_obj.getFile(csv_path) : File();
    if (!f) { csv_error = -2; return; }
    csv_error = 0;
    oui::CsvHit hits[oui::Matcher::kPend];
    oui::csvLookup(oui_file_read, &f, pend, n, hits);
    f.close();
    st->matcher.resolved(pend, hits, n);
  #endif
}

void OuiScanner::drawHeader(uint16_t color) {
  #ifdef HAS_SCREEN
    #ifdef HAS_FULL_SCREEN
      display_obj.tft.fillRect(0, 16, SCREEN_WIDTH, 16, color);
      display_obj.tft.setTextColor(TFT_BLACK, color);
      display_obj.tft.drawCentreString("OUI Scanner", SCREEN_WIDTH / 2, 16, 2);
    #endif
  #endif
}

#ifdef HAS_SCREEN
// Row layout: "<tag> <rssi> <label>" where tag is A (AP), S (station) or B (BLE). Most recently heard first.
void OuiScanner::render(uint32_t now, uint16_t color) {
  if (!st || now - last_draw_ms < 250) return;
  last_draw_ms = now;

  #ifdef HAS_MINI_SCREEN
    const int font = 1, row_h = 10, y0 = 18, chars = (SCREEN_WIDTH / 6) - 1;
  #else
    const int font = 2, row_h = 17, y0 = 36, chars = (SCREEN_WIDTH / 8) - 1;
  #endif
  const int foot_h = row_h + 2;
  int rows = (SCREEN_HEIGHT - y0 - foot_h) / row_h;
  if (rows < 1) return;
  if (rows > 16) rows = 16;

  // newest first
  int order[oui::SeenList::kMax]; uint32_t when[oui::SeenList::kMax]; size_t cnt = 0;
  for (size_t s = 0; s < oui::SeenList::kMax; ++s) {
    oui::Seen x;
    if (!st->seen.get(s, &x)) continue;
    size_t p = cnt++;
    while (p > 0 && (int32_t)(x.last_ms - when[p - 1]) > 0) { order[p] = order[p - 1]; when[p] = when[p - 1]; --p; }
    order[p] = (int)s; when[p] = x.last_ms;
  }

  display_obj.tft.setTextWrap(false);
  display_obj.tft.setTextPadding(SCREEN_WIDTH);
  if (!cnt) {
    display_obj.tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
    display_obj.tft.drawString(csv_error == -2 ? "Can't open CSV" : "Listening...", 2, y0, font);
  }
  for (int r = 0; r < rows; ++r) {
    const int y = y0 + r * row_h;
    if ((size_t)r >= cnt) {
      if (cnt || r > 0) { display_obj.tft.setTextColor(TFT_BLACK, TFT_BLACK); display_obj.tft.drawString("", 2, y, font); }
      continue;
    }
    oui::Seen x; st->seen.get(order[r], &x);
    const char tag = x.kind == oui::KIND_AP ? 'A' : x.kind == oui::KIND_STA ? 'S' : 'B';
    const char* label = x.name[0] ? x.name : x.org;
    char line[48];
    snprintf(line, sizeof(line), "%c %d %.*s", tag, (int)x.rssi, chars - 6, label);
    const uint16_t c = x.kind == oui::KIND_AP ? TFT_GREEN : x.kind == oui::KIND_STA ? TFT_MAGENTA : TFT_CYAN;
    const bool fresh = (uint32_t)(now - x.last_ms) < 3000;
    display_obj.tft.setTextColor(fresh ? c : TFT_DARKGREY, TFT_BLACK);
    display_obj.tft.drawString(line, 2, y, font);
  }
  // footer: file name + counts
  char foot[64];
  snprintf(foot, sizeof(foot), "%.12s A%u S%u B%u", csv_name.c_str(),
           (unsigned)st->seen.countKind(oui::KIND_AP), (unsigned)st->seen.countKind(oui::KIND_STA), (unsigned)st->seen.countKind(oui::KIND_BLE));
  display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
  display_obj.tft.drawString(foot, 2, SCREEN_HEIGHT - foot_h + 1, font);
  display_obj.tft.setTextPadding(0);
}
#else
void OuiScanner::render(uint32_t, uint16_t) {}
#endif
