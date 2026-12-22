#ifndef BLERP_CHECK_H
#define BLERP_CHECK_H

#include "configs.h"

#ifdef HAS_BT

#include <Arduino.h>
#include <NimBLEDevice.h>
#include "BlerpVerdict.h"
#include "BlerpUiLayout.h"

// BLERP (BLE Re-pairing) PoC: connect to bonded-looking peripherals as a
// total stranger, send an SMP security request, and observe whether the
// target re-pairs / encrypts with us without user interaction.
// Reference: "BLERP! How Bluetooth Leaks Users' Data Through Re-Pairing"
// (NDSS 2026, Sacchetti & Antonioli).

#define BLERP_MAX_TARGETS 8
#define BLERP_SCAN_SECONDS 8
#define BLERP_SCAN_GUARD_MS 15000
#define BLERP_CONNECT_TIMEOUT_MS 8000
#define BLERP_OBSERVE_TIMEOUT_MS 7000
#define BLERP_POLL_INTERVAL_MS 250
#define BLERP_TARGET_GAP_MS 800
#define BLERP_FINDING_CAPACITY 12

enum class BlerpState : uint8_t {
  IDLE,
  SCANNING,
  CONNECTING,
  OBSERVING,
  CLEANING,
  GAP,
  DONE
};

struct BlerpTarget {
  NimBLEAddress address;
  String name;
};

struct BlerpFinding {
  char name[24] = {0};
  char mac[18] = {0};
  marauder::BlerpVerdict verdict = marauder::BlerpVerdict::SKIP;
};

class BlerpChecker {
 public:
  BlerpChecker() = default;

  void StartScan(uint8_t scan_mode, uint16_t color);
  void Loop(uint32_t currentTime);
  void Stop();
  bool IsActive() const { return state != BlerpState::IDLE; }

  // Probe only this device (from the menu device list or `blerp -t <index>`)
  // instead of sweeping everything found by the built-in scan. Consumed by
  // the next StartScan().
  void SetSingleTarget(const uint8_t mac[6], const String& name);

  // Sweep the retained BLE device list (from a previous BT sniff scan),
  // iterating every saved device instead of running a fresh scan. Consumed
  // by the next StartScan().
  void SetSweepSaved(bool enabled = true);

  // Entry points invoked from the NimBLE host task.
  void handleScanResult(const NimBLEAdvertisedDevice* device);
  void handleScanEnd();
  void handleConnect();
  void handleConnectFail(int reason);
  void handleDisconnect(int reason);
  void handleAuthComplete();

 private:
  void setSavedResult(marauder::BlerpVerdict verdict);
  void addFinding(const BlerpTarget& target, marauder::BlerpVerdict verdict);
  #ifdef HAS_SCREEN
    void drawScreen();
    void drawActivity(const char* phase);
    void drawFindings();
    void drawFooter();
  #endif
  void beginCleanup(bool retry);
  void cleanupClient();
  void resetProbeFlags();
  bool readSecurityState(ble_gap_conn_desc* desc);
  void concludeProbe(const marauder::BlerpProbeFacts& facts);
  void advanceTarget(uint32_t currentTime);
  void printSummary();
  void loadSavedTarget(uint8_t index);
  void retryAsRandom();
  bool per_device_retry() const {
    return (single_run || sweep_saved_run) &&
           probe_addr_type == BLE_ADDR_PUBLIC;
  }
  uint8_t active_slot() const { return sweep_saved_run ? 0 : target_index; }

  BlerpState state = BlerpState::IDLE;
  uint8_t scan_mode = 0;
  uint16_t title_color = 0;
  uint32_t state_start_ms = 0;
  uint32_t last_poll_ms = 0;

  BlerpTarget targets[BLERP_MAX_TARGETS];
  volatile uint8_t target_count = 0;
  uint8_t target_index = 0;

  NimBLEClient* client = nullptr;
  bool connect_pending = false;
  bool cleanup_retry = false;
  bool cleanup_command_sent = false;

  volatile bool scan_done = false;
  volatile bool conn_ok = false;
  volatile bool conn_failed = false;
  volatile int conn_fail_reason = 0;
  volatile bool disconnected = false;
  volatile int disconnect_reason = 0;
  volatile bool auth_complete = false;

  uint8_t red_count = 0;
  uint8_t amber_count = 0;
  uint8_t green_count = 0;
  uint8_t skip_count = 0;
  BlerpFinding findings[BLERP_FINDING_CAPACITY];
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

extern BlerpChecker blerp_obj;

#endif  // HAS_BT
#endif  // BLERP_CHECK_H
