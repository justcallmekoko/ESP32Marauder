#include "OuiCore.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(ESP_PLATFORM) && !defined(ARDUINO)   // native unit tests
  #define OUI_LOCK()   do {} while (0)
  #define OUI_UNLOCK() do {} while (0)
#else
  #include "freertos/FreeRTOS.h"
  #include "freertos/portmacro.h"
  static portMUX_TYPE s_oui_mux = portMUX_INITIALIZER_UNLOCKED;
  #define OUI_LOCK()   portENTER_CRITICAL(&s_oui_mux)
  #define OUI_UNLOCK() portEXIT_CRITICAL(&s_oui_mux)
#endif

namespace oui {
static constexpr uint32_t kEmpty = 0xFFFFFFFFu;

// ---------------------------------------------------------------- CSV lookup
namespace {
constexpr size_t kFields = 4, kFieldMax = 40;
struct Line {
  char f[kFields][kFieldMax + 1];
  size_t len[kFields];
  size_t field = 0;
  bool quoted = false, any = false;
  void reset() { field = 0; quoted = false; any = false; for (size_t i = 0; i < kFields; ++i) { f[i][0] = 0; len[i] = 0; } }
  void put(char c) {
    if (field >= kFields) return;
    if (len[field] < kFieldMax) { f[field][len[field]++] = c; f[field][len[field]] = 0; }
  }
};
void trim(char* s) {
  size_t n = strlen(s);
  while (n && (unsigned char)s[n - 1] <= ' ') s[--n] = 0;
  size_t lead = 0;
  while (s[lead] && (unsigned char)s[lead] <= ' ') ++lead;
  if (lead) memmove(s, s + lead, strlen(s + lead) + 1);
}
}  // namespace

bool parseOui(const char* s, uint32_t* out) {
  uint32_t v = 0; int digits = 0;
  for (; *s; ++s) {
    if (*s == '-' || *s == ':') continue;
    if (!isxdigit((unsigned char)*s)) return false;
    if (digits < 6) v = (v << 4) | (uint32_t)(isdigit((unsigned char)*s) ? *s - '0' : (tolower((unsigned char)*s) - 'a' + 10));
    if (++digits > 12) return false;
  }
  if (digits != 6 && digits != 12) return false;
  *out = v;
  return true;
}

size_t csvLookup(ReadFn read, void* ctx, const uint32_t* ouis, size_t n, CsvHit* out) {
  for (size_t i = 0; i < n; ++i) { out[i].found = false; out[i].org[0] = 0; }
  if (!read || !n) return 0;
  size_t found = 0;
  Line L; L.reset();
  char small[64];
  char* heap = (char*)malloc(512);
  char* const buf = heap ? heap : small;
  const size_t cap = heap ? 512 : sizeof(small);
  auto end_line = [&]() {
    if (L.any) {
      for (size_t k = 0; k < kFields; ++k) {
        trim(L.f[k]);
        uint32_t v;
        if (strlen(L.f[k]) > 17 || !parseOui(L.f[k], &v)) continue;
        const char* org = (k + 1 < kFields) ? L.f[k + 1] : "";
        for (size_t i = 0; i < n; ++i) {
          if (out[i].found || ouis[i] != v) continue;
          out[i].found = true; ++found;
          if (org[0]) snprintf(out[i].org, kOrgLen, "%.23s", org);
          else snprintf(out[i].org, kOrgLen, "OUI %06X", (unsigned)v);
        }
        break;                                   // the first OUI-looking field is the assignment
      }
    }
    L.reset();
  };
  for (;;) {
    const size_t got = read(ctx, buf, cap);
    if (!got) break;
    for (size_t i = 0; i < got; ++i) {
      const char c = buf[i];
      if (c == '\r') continue;
      if (c == '\n' && !L.quoted) { end_line(); if (found == n) { free(heap); return found; } continue; }
      L.any = true;
      if (c == '"') { L.quoted = !L.quoted; continue; }
      if (c == ',' && !L.quoted) { if (L.field < kFields) ++L.field; continue; }
      L.put(c);
    }
  }
  end_line();
  free(heap);
  return found;
}

// ------------------------------------------------------------------- Matcher
void Matcher::clear() {
  OUI_LOCK();
  memset(pos_, 0, sizeof(pos_));
  for (auto& n : neg_) n = kEmpty;
  pend_n_ = pos_next_ = neg_next_ = 0; frames_ = 0; inited_ = true;
  OUI_UNLOCK();
}

// true if the OUI is in the CSV. Unknown OUIs get queued for the UI task. Caller holds the lock.
bool Matcher::lookup(uint32_t oui, char org[kOrgLen]) {
  if (!inited_) { for (auto& n : neg_) n = kEmpty; inited_ = true; }
  for (const auto& p : pos_) if (p.used && p.oui == oui) { memcpy(org, p.org, kOrgLen); return true; }
  bool known = false;
  for (uint32_t n : neg_) if (n == oui) { known = true; break; }
  for (size_t i = 0; i < pend_n_ && !known; ++i) if (pend_[i] == oui) known = true;
  if (!known && pend_n_ < kPend) pend_[pend_n_++] = oui;
  return false;
}

size_t Matcher::analyze(const uint8_t* f, size_t len, FrameInfo* out) {
  out->n = 0; out->has_bssid = false;
  if (!f || len < 10) return 0;
  const uint8_t type = (f[0] >> 2) & 3, st = (f[0] >> 4) & 15;
  out->type = type; out->subtype = st;
  size_t n = 0;
  auto add = [&](const uint8_t* a, bool direct, bool ap_only) {
    for (size_t i = 0; i < n; ++i) if (!memcmp(out->c[i].mac, a, 6)) { out->c[i].direct |= direct; out->c[i].ap_only |= ap_only; return; }
    Cand& c = out->c[n++];
    memcpy(c.mac, a, 6); c.direct = direct; c.ap_only = ap_only; c.matched = false; c.org[0] = 0;
  };
  auto set_bssid = [&](const uint8_t* a) { memcpy(out->bssid, a, 6); out->has_bssid = true; };
  if (type == 0) {                                          // management: addr1 receiver, addr2 transmitter, addr3 bssid
    if (len < 24) return 0;
    add(f + 16, false, true);
    add(f + 10, true, st == 8 || st == 5);                  // only access points send beacons and probe responses
    add(f + 4, false, false);
    set_bssid(f + 16);
  } else if (type == 2) {                                   // data
    if (len < 24) return 0;
    const uint8_t ds = f[1] & 3;
    add(f + 10, true, ds == 2);                             // from ds: the transmitter is the access point
    add(f + 4, false, ds == 1);                             // to ds: the receiver is the access point
    if (ds == 1) set_bssid(f + 4); else if (ds == 2) set_bssid(f + 10); else if (ds == 0) set_bssid(f + 16);
  } else if (type == 1) {                                   // control: short frames, no addr3
    switch (st) {
      case 8: case 9: case 11:                              // block ack req, block ack, rts
        if (len < 16) return 0;
        add(f + 10, true, false); add(f + 4, false, false); break;
      case 10:                                              // ps-poll: bssid + transmitting client
        if (len < 16) return 0;
        add(f + 10, true, false); add(f + 4, false, true); set_bssid(f + 4); break;
      case 14: case 15:                                     // cf-end: sent by the access point
        if (len < 16) return 0;
        add(f + 10, true, true); add(f + 4, false, false); break;
      case 12: case 13:                                     // cts, ack: only the receiver address, presence only
        add(f + 4, false, false); break;
      default: return 0;
    }
  } else return 0;
  out->n = n;

  size_t matched = 0;
  OUI_LOCK();
  ++frames_;
  for (size_t i = 0; i < n; ++i) {
    Cand& c = out->c[i];
    uint8_t b0 = c.mac[0];
    if (b0 & 1) continue;                                   // group address
    if (b0 & 2) { if (!c.ap_only) continue; b0 &= (uint8_t)~2; }   // randomized client mac, or a virtual bssid
    if (!(c.mac[0] | c.mac[1] | c.mac[2] | c.mac[3] | c.mac[4] | c.mac[5])) continue;
    const uint32_t o = ((uint32_t)b0 << 16) | ((uint32_t)c.mac[1] << 8) | c.mac[2];
    if (lookup(o, c.org)) { c.matched = true; ++matched; }
  }
  OUI_UNLOCK();
  return matched;
}

bool Matcher::matchBle(const uint8_t mac[6], char org[kOrgLen]) {
  if (mac[0] & 1) return false;
  const uint32_t o = ((uint32_t)mac[0] << 16) | ((uint32_t)mac[1] << 8) | mac[2];
  OUI_LOCK();
  const bool ok = lookup(o, org);
  OUI_UNLOCK();
  return ok;
}

size_t Matcher::takePending(uint32_t* out, size_t max) {
  OUI_LOCK();
  const size_t n = pend_n_ < max ? pend_n_ : max;
  memcpy(out, pend_, n * sizeof(uint32_t));
  OUI_UNLOCK();
  return n;
}

void Matcher::resolved(const uint32_t* ouis, const CsvHit* hits, size_t n) {
  OUI_LOCK();
  for (size_t k = 0; k < n; ++k) {
    for (size_t i = 0; i < pend_n_; ++i) if (pend_[i] == ouis[k]) { pend_[i] = pend_[--pend_n_]; break; }
    if (hits[k].found) {
      Pos& p = pos_[pos_next_++ % kPos];
      p.used = true; p.oui = ouis[k]; snprintf(p.org, kOrgLen, "%.23s", hits[k].org);
    } else neg_[neg_next_++ % kNeg] = ouis[k];
  }
  OUI_UNLOCK();
}

// ------------------------------------------------------------------ SeenList
void SeenList::clear() { OUI_LOCK(); memset(e_, 0, sizeof(e_)); OUI_UNLOCK(); }

bool SeenList::upsert(uint8_t kind, const uint8_t mac[6], int rssi, uint8_t channel, const char* name, const char* org, uint32_t now) {
  const bool ble = kind == KIND_BLE;
  bool is_new = false;
  OUI_LOCK();
  Seen* d = nullptr;
  for (auto& x : e_) if (x.used && (x.kind == KIND_BLE) == ble && !memcmp(x.mac, mac, 6)) { d = &x; break; }
  if (!d) {
    for (auto& x : e_) if (!x.used) { d = &x; break; }
    if (!d) { d = &e_[0]; for (auto& x : e_) if ((int32_t)(x.last_ms - d->last_ms) < 0) d = &x; }   // replace the stalest
    memset(d, 0, sizeof(*d));
    d->used = true; d->kind = kind; memcpy(d->mac, mac, 6); d->rssi = -127; is_new = true;
    snprintf(d->org, kOrgLen, "%.23s", org ? org : "");
  }
  if (kind == KIND_AP || d->kind == KIND_AP) d->kind = KIND_AP; else d->kind = kind;   // once an AP, always an AP
  if (rssi >= -127) d->rssi = (int8_t)(rssi > 0 ? 0 : rssi);
  if (channel) d->channel = channel;
  if (name && name[0]) snprintf(d->name, sizeof(d->name), "%.32s", name);
  d->last_ms = now;
  if (d->hits < 65535) ++d->hits;
  OUI_UNLOCK();
  return is_new;
}

bool SeenList::get(size_t slot, Seen* out) const {
  if (slot >= kMax) return false;
  OUI_LOCK();
  const bool ok = e_[slot].used;
  if (ok) *out = e_[slot];
  OUI_UNLOCK();
  return ok;
}
size_t SeenList::count() const { size_t n = 0; for (const auto& x : e_) if (x.used) ++n; return n; }
size_t SeenList::countKind(uint8_t kind) const { size_t n = 0; for (const auto& x : e_) if (x.used && x.kind == kind) ++n; return n; }

}  // namespace oui
