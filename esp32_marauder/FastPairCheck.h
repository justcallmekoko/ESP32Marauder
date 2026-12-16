#ifndef FAST_PAIR_CHECK_H
#define FAST_PAIR_CHECK_H

#include "configs.h"

#ifdef HAS_BT

#include <Arduino.h>
#include <NimBLEDevice.h>
#include "BlerpUiLayout.h"
#include "FastPairVerdict.h"

// Fast Pair audit PoC (stages 1-3): passively flag devices advertising the
// Google Fast Pair service (0xFE2C), then actively send a Key-Based Pairing
// request carrying a garbage ECDSA signature and observe whether the target
// accepts it. Acceptance outside pairing mode is the WhisperPair predicate
// violation (CVE-2025-36911, Sacchetti et al. NDSS 2026).
//
// GATT layout (Fast Pair service 0xFE2C):
//   0x1233 Key-Based Pairing   (write + notify: request in, response out)
//   0x1236 Fast Pair Feature   (read)
//   0x1238 Discoverable Feature (read, bit 0 = pairing mode)

#define FP_AUDIT_MAX_TARGETS 8
#define FP_AUDIT_SCAN_SECONDS 8
#define FP_AUDIT_SCAN_GUARD_MS 15000
#define FP_AUDIT_CONNECT_TIMEOUT_MS 8000
#define FP_AUDIT_READ_TIMEOUT_MS 4000
#define FP_AUDIT_RESPONSE_TIMEOUT_MS 6000
#define FP_AUDIT_TARGET_GAP_MS 800
#define FP_AUDIT_FINDING_CAPACITY 12

// Key-Based Pairing request: 6-byte anti-spoof data + 64-byte signature.
#define FP_KBP_REQUEST_LEN 70

enum class FastPairState : uint8_t {
  IDLE,
  SCANNING,
  CONNECTING,
  DISCOVERING,
  READING,
  PROBING,
  CLEANING,
  GAP,
  DONE
};

struct FastPairTarget {
  NimBLEAddress address;
  String name;
};

struct FastPairFinding {
  char name[24] = {0};
  char mac[18] = {0};
  marauder::FastPairVerdict verdict = marauder::FastPairVerdict::SKIP;
};

class FastPairChecker {
 public:
  FastPairChecker() = default;

  void StartScan(uint8_t scan_mode, uint16_t color);
  void Loop(uint32_t currentTime);
  void Stop();
  bool IsActive() const { return state != FastPairState::IDLE; }

  // Probe only this device (from the menu device list or
  // `fpaudit -t <index>`). Consumed by the next StartScan().
  void SetSingleTarget(const uint8_t mac[6], const String& name);

  // Sweep the retained BLE device list (from a previous BT sniff scan).
  // Consumed by the next StartScan().
  void SetSweepSaved(bool enabled = true);

  // Entry points invoked from the NimBLE host task.
  void handleScanResult(const NimBLEAdvertisedDevice* device);
  void handleScanEnd();
  void handleConnect();
  void handleConnectFail(int reason);
  void handleDisconnect(int reason);
  void handleKbpNotify(const uint8_t* data, size_t length);

 private:
  void setSavedResult(marauder::FastPairVerdict verdict);
  void addFinding(const FastPairTarget& target,
                  marauder::FastPairVerdict verdict);
  #ifdef HAS_SCREEN
    void drawScreen();
    void drawActivity(const char* phase);
    void drawFindings();
    void drawFooter();
  #endif
  void beginCleanup(bool retry);
  void cleanupClient();
  void resetProbeFlags();
  void concludeProbe(const marauder::FastPairProbeFacts& facts);
  bool locateKbpCharacteristics();
  void runGattProbe();
  void advanceTarget(uint32_t currentTime);
  void printSummary();
  void loadSavedTarget(uint8_t index);
  void retryAsRandom();
  bool per_device_retry() const {
    return (single_run || sweep_saved_run) &&
           probe_addr_type == BLE_ADDR_PUBLIC;
  }
  uint8_t active_slot() const { return sweep_saved_run ? 0 : target_index; }

  FastPairState state = FastPairState::IDLE;
  uint8_t scan_mode = 0;
  uint16_t title_color = 0;
  uint32_t state_start_ms = 0;

  FastPairTarget targets[FP_AUDIT_MAX_TARGETS];
  volatile uint8_t target_count = 0;
  uint8_t target_index = 0;

  NimBLEClient* client = nullptr;
  NimBLERemoteCharacteristic* kbp_char = nullptr;
  bool connect_pending = false;
  bool cleanup_retry = false;
  bool cleanup_command_sent = false;

  volatile bool scan_done = false;
  volatile bool conn_ok = false;
  volatile bool conn_failed = false;
  volatile int conn_fail_reason = 0;
  volatile bool disconnected = false;
  volatile int disconnect_reason = 0;

  // Written by the NimBLE host task from the notify callback.
  volatile bool kbp_notified = false;
  volatile uint16_t kbp_notify_len = 0;

  marauder::FastPairProbeFacts facts;

  uint8_t red_count = 0;
  uint8_t amber_count = 0;
  uint8_t green_count = 0;
  uint8_t skip_count = 0;
  FastPairFinding findings[FP_AUDIT_FINDING_CAPACITY];
  uint8_t finding_count = 0;
  #ifdef HAS_SCREEN
    marauder::BlerpUiLayout ui_layout;
  #endif

  bool single_target = false;
  uint8_t single_mac[6] = {0};
  String single_name;
  bool single_run = false;
  uint8_t probe_addr_type = 0;

  bool sweep_saved = false;
  bool sweep_saved_run = false;
  // NimBLE-native (LSB-first) MAC of the device currently being probed in
  // single/saved-sweep modes, used for the public->random address retry.
  uint8_t cur_native_mac[6] = {0};
};

extern FastPairChecker fastpair_obj;

#endif  // HAS_BT
#endif  // FAST_PAIR_CHECK_H
