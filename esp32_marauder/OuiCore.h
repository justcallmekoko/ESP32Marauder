#pragma once
// OUI Scanner core: CSV lookup, 802.11 address extraction, OUI caches and the "scanned OUIs" table.
// No Arduino/ESP dependencies, so it is unit-tested on a PC (define OUI_HOST).
//
// Ported from the Dominion V7 OUI scanner (oui_lookup.cpp / oui_watch.cpp). The matching rules are the same:
//  - group (multicast) addresses are ignored
//  - locally administered (randomized) client MACs are ignored
//  - AP-only addresses (beacon/probe-response transmitter, BSSID fields) get the local bit cleared first,
//    because routers with virtual BSSIDs set it
//  - the radio callback never touches the SD card: unknown OUIs go to a pending queue and the UI task
//    resolves them against the CSV (positive and negative caches)
// Differences from Dominion: this returns per-frame hits (with BSSID context) so Marauder can store them as
// APs / stations, and there is a BLE path.
#include <stddef.h>
#include <stdint.h>

namespace oui {

constexpr size_t kOrgLen = 24;

struct CsvHit { bool found; char org[kOrgLen]; };
typedef size_t (*ReadFn)(void* ctx, void* buf, size_t n);

// "E8:0A:B9", "E8-0A-B9", "E80AB9" -> 0xE80AB9. A full MAC (12 hex digits) is accepted too: its first 3 bytes are used.
bool parseOui(const char* s, uint32_t* out);

// One streaming pass over a CSV (IEEE registry export or a plain list "OUI[,label]"), resolving all `n` OUIs.
// The first field on a line that parses as an OUI is the assignment, the field after it is the label.
// Returns how many were found. Stops early when all are found.
size_t csvLookup(ReadFn read, void* ctx, const uint32_t* ouis, size_t n, CsvHit* out);

struct Cand {
  uint8_t mac[6];
  bool direct;      // this address transmitted the frame, so the frame's RSSI is its RSSI
  bool ap_only;     // only an access point can have sent/owns this address
  bool matched;     // OUI is in the CSV
  char org[kOrgLen];
};

struct FrameInfo {
  Cand c[3];
  size_t n;
  uint8_t type, subtype;
  bool has_bssid;
  uint8_t bssid[6];
};

class Matcher {
 public:
  static constexpr size_t kPos = 32, kNeg = 192, kPend = 16;
  void clear();   // new CSV: forget everything learned
  // Analyze one 802.11 frame (management, control or data). Fills `out`, returns the number of *matched* candidates.
  size_t analyze(const uint8_t* f, size_t len, FrameInfo* out);
  // BLE: public (non-random) address only. True and org filled if the OUI is in the CSV. Unknown OUIs are queued.
  bool matchBle(const uint8_t mac[6], char org[kOrgLen]);
  size_t takePending(uint32_t* out, size_t max);
  void resolved(const uint32_t* ouis, const CsvHit* hits, size_t n);
  size_t pendingCount() const { return pend_n_; }
  uint32_t frames() const { return frames_; }

 private:
  bool lookup(uint32_t oui, char org[kOrgLen]);   // caller holds the lock
  struct Pos { uint32_t oui; char org[kOrgLen]; bool used; };
  Pos pos_[kPos] = {};
  uint32_t neg_[kNeg];
  uint32_t pend_[kPend] = {};
  size_t pend_n_ = 0, pos_next_ = 0, neg_next_ = 0;
  uint32_t frames_ = 0;
  bool inited_ = false;
};

enum Kind : uint8_t { KIND_AP = 0, KIND_STA = 1, KIND_BLE = 2 };

struct Seen {
  bool used;
  uint8_t kind, mac[6], channel;
  int8_t rssi;
  uint16_t hits;
  uint32_t last_ms;
  char name[33];       // SSID (AP) or BLE name, may be empty
  char org[kOrgLen];   // label from the CSV
};

// Every matched device, whatever list Marauder also stored it in. Backs the "Scanned OUIs" Fox Hunt category.
class SeenList {
 public:
  static constexpr size_t kMax = 48;
  void clear();
  // Insert or update. rssi < -127 means "not heard directly", keep the old one. Returns true if new.
  bool upsert(uint8_t kind, const uint8_t mac[6], int rssi, uint8_t channel, const char* name, const char* org, uint32_t now);
  bool get(size_t slot, Seen* out) const;   // slot in [0, kMax)
  size_t count() const;
  size_t countKind(uint8_t kind) const;
 private:
  Seen e_[kMax] = {};
};

}  // namespace oui
