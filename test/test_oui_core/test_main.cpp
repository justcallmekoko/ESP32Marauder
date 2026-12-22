#include <unity.h>

#include <cstring>

#include "OuiCore.h"

using namespace oui;

void setUp() {}
void tearDown() {}

namespace {
struct Mem { const char* p; size_t n, pos, chunk; };
size_t readMem(void* ctx, void* buf, size_t n) {
  Mem* m = static_cast<Mem*>(ctx);
  size_t take = n < m->chunk ? n : m->chunk;
  if (take > m->n - m->pos) take = m->n - m->pos;
  std::memcpy(buf, m->p + m->pos, take);
  m->pos += take;
  return take;
}
bool lookup(const char* csv, uint32_t o, CsvHit* h, size_t chunk = 7) {
  Mem m{csv, std::strlen(csv), 0, chunk};
  return csvLookup(readMem, &m, &o, 1, h) == 1;
}
// resolve everything the matcher queued, like the UI task does
void resolve(Matcher& m, const char* csv) {
  uint32_t p[16];
  const size_t n = m.takePending(p, 16);
  CsvHit h[16];
  Mem mm{csv, std::strlen(csv), 0, 13};
  csvLookup(readMem, &mm, p, n, h);
  m.resolved(p, h, n);
}
const char* kCsv = "E8:0A:B9,Cisco\n02:11:22,Virtual AP vendor\n44:55:66,Client vendor\n";
const uint8_t kAp[6] = {0xE8, 0x0A, 0xB9, 1, 2, 3};
const uint8_t kCli[6] = {0x44, 0x55, 0x66, 7, 8, 9};
}  // namespace

void test_parse_oui_forms() {
  uint32_t v = 0;
  TEST_ASSERT_TRUE(parseOui("E8:0A:B9", &v)); TEST_ASSERT_EQUAL_HEX32(0xE80AB9, v);
  TEST_ASSERT_TRUE(parseOui("e8-0a-b9", &v)); TEST_ASSERT_EQUAL_HEX32(0xE80AB9, v);
  TEST_ASSERT_TRUE(parseOui("E80AB9", &v));   TEST_ASSERT_EQUAL_HEX32(0xE80AB9, v);
  TEST_ASSERT_TRUE(parseOui("E8:0A:B9:11:22:33", &v)); TEST_ASSERT_EQUAL_HEX32(0xE80AB9, v);
  TEST_ASSERT_FALSE(parseOui("MA-L", &v));
  TEST_ASSERT_FALSE(parseOui("E80AB", &v));
  TEST_ASSERT_FALSE(parseOui("E80AB9Z", &v));
}

void test_csv_ieee_registry_format() {
  const char* ieee =
    "Registry,Assignment,Organization Name,Organization Address\r\n"
    "MA-L,286FB9,\"Nokia Shanghai Bell Co., Ltd.\",\"No.388 Ning Qiao Road\"\r\n"
    "MA-L,E80AB9,Cisco Systems,\"170 W Tasman\"\r\n";
  CsvHit h;
  TEST_ASSERT_TRUE(lookup(ieee, 0x286FB9, &h));
  TEST_ASSERT_EQUAL_STRING("Nokia Shanghai Bell Co.", h.org);   // quoted comma kept, label cut at 23 chars
  TEST_ASSERT_TRUE(lookup(ieee, 0xE80AB9, &h));
  TEST_ASSERT_EQUAL_STRING("Cisco Systems", h.org);
  TEST_ASSERT_FALSE(lookup(ieee, 0x111111, &h));
  TEST_ASSERT_TRUE(lookup(ieee, 0xE80AB9, &h, 1));       // read size doesn't change the result
  TEST_ASSERT_TRUE(lookup(ieee, 0xE80AB9, &h, 4096));
  uint32_t o[3] = {0xE80AB9, 0x999999, 0x286FB9};
  CsvHit hh[3];
  Mem m{ieee, std::strlen(ieee), 0, 16};
  TEST_ASSERT_EQUAL_UINT(2, csvLookup(readMem, &m, o, 3, hh));
  TEST_ASSERT_TRUE(hh[0].found); TEST_ASSERT_FALSE(hh[1].found); TEST_ASSERT_TRUE(hh[2].found);
}

void test_csv_plain_watch_list() {
  const char* plain = "AA:BB:CC,Flock camera\n11-22-33\n# comment\nDD:EE:FF:01:02:03,Full mac";
  CsvHit h;
  TEST_ASSERT_TRUE(lookup(plain, 0xAABBCC, &h)); TEST_ASSERT_EQUAL_STRING("Flock camera", h.org);
  TEST_ASSERT_TRUE(lookup(plain, 0x112233, &h)); TEST_ASSERT_EQUAL_STRING("OUI 112233", h.org);
  TEST_ASSERT_TRUE(lookup(plain, 0xDDEEFF, &h)); TEST_ASSERT_EQUAL_STRING("Full mac", h.org);
}

void test_beacon_is_queued_then_matched_with_ap_context() {
  uint8_t beacon[40] = {0x80, 0x00};
  std::memset(beacon + 4, 0xFF, 6); std::memcpy(beacon + 10, kAp, 6); std::memcpy(beacon + 16, kAp, 6);
  Matcher m; m.clear();
  FrameInfo fi;
  TEST_ASSERT_EQUAL_UINT(0, m.analyze(beacon, sizeof(beacon), &fi));   // unknown OUI -> queued
  TEST_ASSERT_EQUAL_UINT(1, m.pendingCount());
  resolve(m, kCsv);
  TEST_ASSERT_EQUAL_UINT(0, m.pendingCount());
  TEST_ASSERT_EQUAL_UINT(1, m.analyze(beacon, sizeof(beacon), &fi));
  TEST_ASSERT_EQUAL_UINT8(0, fi.type); TEST_ASSERT_EQUAL_UINT8(8, fi.subtype);
  TEST_ASSERT_TRUE(fi.has_bssid);
  TEST_ASSERT_EQUAL_MEMORY(kAp, fi.bssid, 6);
  bool found = false;
  for (size_t i = 0; i < fi.n; ++i) if (fi.c[i].matched) {
    found = true;
    TEST_ASSERT_TRUE(fi.c[i].direct); TEST_ASSERT_TRUE(fi.c[i].ap_only);
    TEST_ASSERT_EQUAL_STRING("Cisco", fi.c[i].org);
  }
  TEST_ASSERT_TRUE(found);
}

void test_virtual_bssid_resolves_but_random_client_is_ignored() {
  Matcher m; m.clear();
  FrameInfo fi;
  uint8_t vb[40] = {0x80, 0x00};
  const uint8_t vmac[6] = {0xEA, 0x0A, 0xB9, 9, 9, 9};            // E8 with the local bit set
  std::memset(vb + 4, 0xFF, 6); std::memcpy(vb + 10, vmac, 6); std::memcpy(vb + 16, vmac, 6);
  m.analyze(vb, sizeof(vb), &fi); resolve(m, kCsv);
  TEST_ASSERT_EQUAL_UINT(1, m.analyze(vb, sizeof(vb), &fi));
  TEST_ASSERT_TRUE(fi.c[0].mac[0] == 0xEA || fi.c[1].mac[0] == 0xEA);   // mac reported as sent

  uint8_t pr[30] = {0x40, 0x00};
  const uint8_t rnd[6] = {0x02, 0x11, 0x22, 1, 2, 3};             // randomized client, OUI is in the list
  std::memset(pr + 4, 0xFF, 6); std::memcpy(pr + 10, rnd, 6); std::memset(pr + 16, 0xFF, 6);
  m.analyze(pr, sizeof(pr), &fi); resolve(m, kCsv);
  TEST_ASSERT_EQUAL_UINT(0, m.analyze(pr, sizeof(pr), &fi));
}

void test_data_frames_give_client_and_bssid_roles() {
  Matcher m; m.clear();
  FrameInfo fi;
  uint8_t d[30] = {0x08, 0x01};                                    // ToDS
  std::memcpy(d + 4, kAp, 6); std::memcpy(d + 10, kCli, 6); std::memcpy(d + 16, kAp, 6);
  m.analyze(d, sizeof(d), &fi); resolve(m, kCsv);
  TEST_ASSERT_EQUAL_UINT(2, m.analyze(d, sizeof(d), &fi));
  TEST_ASSERT_TRUE(fi.has_bssid);
  TEST_ASSERT_EQUAL_MEMORY(kAp, fi.bssid, 6);
  for (size_t i = 0; i < fi.n; ++i) {
    if (!std::memcmp(fi.c[i].mac, kAp, 6))  { TEST_ASSERT_TRUE(fi.c[i].ap_only);  TEST_ASSERT_FALSE(fi.c[i].direct); }
    if (!std::memcmp(fi.c[i].mac, kCli, 6)) { TEST_ASSERT_FALSE(fi.c[i].ap_only); TEST_ASSERT_TRUE(fi.c[i].direct); }
  }
  uint8_t d2[30] = {0x08, 0x02};                                   // FromDS
  std::memcpy(d2 + 4, kCli, 6); std::memcpy(d2 + 10, kAp, 6); std::memcpy(d2 + 16, kAp, 6);
  TEST_ASSERT_EQUAL_UINT(2, m.analyze(d2, sizeof(d2), &fi));
  TEST_ASSERT_EQUAL_MEMORY(kAp, fi.bssid, 6);
}

void test_control_frames_and_bad_lengths() {
  Matcher m; m.clear();
  FrameInfo fi;
  uint8_t d[30] = {0x08, 0x01};
  std::memcpy(d + 4, kAp, 6); std::memcpy(d + 10, kCli, 6); std::memcpy(d + 16, kAp, 6);
  m.analyze(d, sizeof(d), &fi); resolve(m, kCsv);                  // learn both OUIs
  uint8_t ack[10] = {0xD4, 0x00}; std::memcpy(ack + 4, kCli, 6);
  TEST_ASSERT_EQUAL_UINT(1, m.analyze(ack, sizeof(ack), &fi));     // ack: receiver only
  TEST_ASSERT_EQUAL_UINT(1, fi.n); TEST_ASSERT_FALSE(fi.c[0].direct); TEST_ASSERT_FALSE(fi.has_bssid);
  uint8_t rts[16] = {0xB4, 0x00}; std::memcpy(rts + 4, kAp, 6); std::memcpy(rts + 10, kCli, 6);
  TEST_ASSERT_EQUAL_UINT(2, m.analyze(rts, sizeof(rts), &fi));
  TEST_ASSERT_EQUAL_UINT(0, m.analyze(rts, 12, &fi));              // too short for a transmitter
  TEST_ASSERT_EQUAL_UINT(0, m.analyze(d, 20, &fi));                // too short for a mgmt/data header
  TEST_ASSERT_EQUAL_UINT(0, m.analyze(nullptr, 100, &fi));
  uint8_t gb[30] = {0x08, 0x01}; const uint8_t grp[6] = {0x01, 0x00, 0x5E, 1, 2, 3};
  std::memcpy(gb + 4, grp, 6); std::memcpy(gb + 10, grp, 6);
  TEST_ASSERT_EQUAL_UINT(0, m.analyze(gb, sizeof(gb), &fi));       // group addresses never match
}

void test_unknown_oui_is_queued_once_then_negative_cached() {
  Matcher m; m.clear();
  FrameInfo fi;
  uint8_t other[30] = {0x08, 0x01}; const uint8_t om[6] = {0x70, 1, 2, 3, 4, 5};
  std::memcpy(other + 4, om, 6); std::memcpy(other + 10, om, 6);
  m.analyze(other, sizeof(other), &fi); m.analyze(other, sizeof(other), &fi);
  TEST_ASSERT_EQUAL_UINT(1, m.pendingCount());
  resolve(m, kCsv);
  TEST_ASSERT_EQUAL_UINT(0, m.analyze(other, sizeof(other), &fi));
  TEST_ASSERT_EQUAL_UINT(0, m.pendingCount());                      // negative cache hit, not re-queued
}

void test_ble_public_address_match() {
  Matcher m; m.clear();
  char org[kOrgLen];
  const uint8_t bm[6] = {0xE8, 0x0A, 0xB9, 5, 5, 5};
  TEST_ASSERT_FALSE(m.matchBle(bm, org));
  TEST_ASSERT_EQUAL_UINT(1, m.pendingCount());
  resolve(m, kCsv);
  TEST_ASSERT_TRUE(m.matchBle(bm, org));
  TEST_ASSERT_EQUAL_STRING("Cisco", org);
}

void test_seen_list_kinds_and_bounds() {
  SeenList s; s.clear();
  const uint8_t a[6] = {1, 2, 3, 4, 5, 6};
  TEST_ASSERT_TRUE(s.upsert(KIND_STA, a, -60, 6, "", "Vendor", 100));
  TEST_ASSERT_FALSE(s.upsert(KIND_STA, a, -50, 6, "", "Vendor", 200));
  Seen x{};
  for (size_t i = 0; i < SeenList::kMax; ++i) if (s.get(i, &x)) {
    TEST_ASSERT_EQUAL_UINT8(KIND_STA, x.kind); TEST_ASSERT_EQUAL_INT8(-50, x.rssi);
    TEST_ASSERT_EQUAL_UINT16(2, x.hits); TEST_ASSERT_EQUAL_UINT32(200, x.last_ms);
  }
  s.upsert(KIND_AP, a, -200, 6, "MyNet", "Vendor", 300);            // -200 = not heard directly, rssi kept
  s.upsert(KIND_STA, a, -40, 6, "", "Vendor", 400);                 // once an AP, always an AP
  for (size_t i = 0; i < SeenList::kMax; ++i) if (s.get(i, &x)) {
    TEST_ASSERT_EQUAL_UINT8(KIND_AP, x.kind); TEST_ASSERT_EQUAL_STRING("MyNet", x.name);
  }
  TEST_ASSERT_TRUE(s.upsert(KIND_BLE, a, -70, 0, "tag", "Vendor", 500));   // same bytes, other radio
  TEST_ASSERT_EQUAL_UINT(2, s.count()); TEST_ASSERT_EQUAL_UINT(1, s.countKind(KIND_BLE));
  for (int i = 0; i < 100; ++i) { uint8_t mm[6] = {9, 9, 9, 9, 9, (uint8_t)i}; s.upsert(KIND_STA, mm, -60, 1, "", "V", 1000 + i); }
  TEST_ASSERT_EQUAL_UINT(SeenList::kMax, s.count());                // bounded
  const uint8_t last[6] = {9, 9, 9, 9, 9, 99};
  bool has_last = false;
  for (size_t i = 0; i < SeenList::kMax; ++i) if (s.get(i, &x) && !std::memcmp(x.mac, last, 6)) has_last = true;
  TEST_ASSERT_TRUE(has_last);                                       // newest survives, stalest replaced
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_parse_oui_forms);
  RUN_TEST(test_csv_ieee_registry_format);
  RUN_TEST(test_csv_plain_watch_list);
  RUN_TEST(test_beacon_is_queued_then_matched_with_ap_context);
  RUN_TEST(test_virtual_bssid_resolves_but_random_client_is_ignored);
  RUN_TEST(test_data_frames_give_client_and_bssid_roles);
  RUN_TEST(test_control_frames_and_bad_lengths);
  RUN_TEST(test_unknown_oui_is_queued_once_then_negative_cached);
  RUN_TEST(test_ble_public_address_match);
  RUN_TEST(test_seen_list_kinds_and_bounds);
  return UNITY_END();
}
