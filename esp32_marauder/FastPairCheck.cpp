#include "FastPairCheck.h"

#ifdef HAS_BT

#include "Display.h"
#include "WiFiScan.h"
#include "utils.h"

FastPairChecker fastpair_obj;

extern LinkedList<BleDevice>* ble_devices;

namespace {

// NimBLE host-task callbacks. All of these just record events; the state
// machine in Loop() (main task) interprets them.
class FastPairScanCallbacks : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice* device) override {
    fastpair_obj.handleScanResult(device);
  }
  void onScanEnd(const NimBLEScanResults& results, int reason) override {
    (void)results;
    (void)reason;
    fastpair_obj.handleScanEnd();
  }
};

class FastPairClientCallbacks : public NimBLEClientCallbacks {
  void onConnect(NimBLEClient* pClient) override {
    (void)pClient;
    fastpair_obj.handleConnect();
  }
  void onConnectFail(NimBLEClient* pClient, int reason) override {
    (void)pClient;
    fastpair_obj.handleConnectFail(reason);
  }
  void onDisconnect(NimBLEClient* pClient, int reason) override {
    (void)pClient;
    fastpair_obj.handleDisconnect(reason);
  }
};

FastPairScanCallbacks fp_scan_callbacks;
FastPairClientCallbacks fp_client_callbacks;

// Runs on the NimBLE host task.
void kbp_notify_callback(NimBLERemoteCharacteristic* pChr, uint8_t* pData,
                         size_t length, bool isNotify) {
  (void)pChr;
  (void)isNotify;
  fastpair_obj.handleKbpNotify(pData, length);
}

String fpMacString(const NimBLEAddress& address) {
  std::string s = address.toString();
  return String(s.c_str());
}

String fpDisplayName(const String& name) {
  if (name.length() == 0)
    return String("unnamed");
  if (name.length() > 16)
    return name.substring(0, 16);
  return name;
}

#ifdef HAS_SCREEN
String fpFitText(TFT_eSPI& tft, const String& value, int max_width,
                 uint8_t font) {
  if (tft.textWidth(value, font) <= max_width)
    return value;
  String fitted = value;
  while (fitted.length() > 0 &&
         tft.textWidth(fitted + "...", font) > max_width)
    fitted.remove(fitted.length() - 1);
  return fitted + "...";
}
#endif

// ble_devices stores NimBLE native LSB-first bytes; format MSB-first so the
// printed MAC matches the NimBLE toString output used by the CLI `list -b`.
String fpNativeMacToString(const uint8_t* native) {
  char buf[18];
  snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X", native[5],
           native[4], native[3], native[2], native[1], native[0]);
  return String(buf);
}

}  // namespace

void FastPairChecker::StartScan(uint8_t scan_mode_in, uint16_t color) {
  Stop();
  if (client != nullptr) {
    Serial.println(F("FASTPAIR: previous BLE client is still closing"));
    return;
  }

  scan_mode = scan_mode_in;
  title_color = color;
  red_count = 0;
  amber_count = 0;
  green_count = 0;
  skip_count = 0;
  finding_count = 0;
  target_count = 0;
  target_index = 0;
  single_run = false;
  sweep_saved_run = false;

  NimBLEDevice::init("");
  // No bond storage and no MITM: we are a stranger. The probe never
  // requests encryption, it only writes to the Fast Pair GATT service.
  NimBLEDevice::setSecurityAuth(false, false, false);
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);

  #ifdef HAS_SCREEN
    drawScreen();
  #endif

  if (single_target) {
    memcpy(cur_native_mac, single_mac, sizeof(cur_native_mac));
    // single_mac holds NimBLE native (LSB-first) bytes as stored in
    // ble_devices; ble_addr_t takes them as-is. Start with public type
    // and retry as random on connect failure (see Loop()).
    ble_addr_t sel;
    sel.type = BLE_ADDR_PUBLIC;
    memcpy(sel.val, single_mac, sizeof(sel.val));
    targets[0].address = NimBLEAddress(sel);
    targets[0].name = single_name;
    target_count = 1;
    single_target = false;
    single_run = true;
    probe_addr_type = BLE_ADDR_PUBLIC;
    Serial.println(F("FASTPAIR: single target probe"));
    state = FastPairState::CONNECTING;
    state_start_ms = millis();
    #ifdef HAS_SCREEN
      drawActivity("Connecting");
    #endif
    return;
  }

  if (sweep_saved) {
    sweep_saved_run = true;
    sweep_saved = false;  // request consumed by this StartScan()
    if (ble_devices == nullptr || ble_devices->size() == 0) {
      state = FastPairState::DONE;
      printSummary();
      return;
    }
    int saved_count = ble_devices->size();
    if (saved_count > 250)
      saved_count = 250;
    target_count = (uint8_t)saved_count;
    target_index = 0;
    loadSavedTarget(0);
    Serial.print(F("FASTPAIR: sweeping saved device list ("));
    Serial.print(saved_count);
    Serial.println(F(" devices)"));
    state = FastPairState::CONNECTING;
    state_start_ms = millis();
    #ifdef HAS_SCREEN
      drawActivity("Connecting");
    #endif
    return;
  }

  state = FastPairState::SCANNING;
  scan_done = false;
  state_start_ms = millis();

  NimBLEScan* p_scan = NimBLEDevice::getScan();
  if (p_scan == nullptr) {
    Serial.println(F("FASTPAIR: no scan object"));
    state = FastPairState::DONE;
    return;
  }
  p_scan->setScanCallbacks(&fp_scan_callbacks, false);
  p_scan->clearResults();
  p_scan->start(FP_AUDIT_SCAN_SECONDS);
  #ifdef HAS_SCREEN
    drawActivity("Scanning for Fast Pair");
  #endif
  Serial.print(F("FASTPAIR: scanning "));
  Serial.print(FP_AUDIT_SCAN_SECONDS);
  Serial.println(F("s for Fast Pair advertisers"));
}

void FastPairChecker::Loop(uint32_t currentTime) {
  switch (state) {
    case FastPairState::SCANNING: {
      if (scan_done) {
        if (target_count == 0) {
          Serial.println(F("FASTPAIR: no Fast Pair targets found"));
          state = FastPairState::DONE;
          printSummary();
        } else {
          Serial.print(F("FASTPAIR: probing "));
          Serial.print(target_count);
          Serial.println(F(" target(s)"));
          state = FastPairState::CONNECTING;
          state_start_ms = currentTime;
          #ifdef HAS_SCREEN
            drawActivity("Connecting");
          #endif
        }
      } else if (currentTime - state_start_ms > FP_AUDIT_SCAN_GUARD_MS) {
        // Scan-end callback never fired; proceed with whatever we have.
        scan_done = true;
      }
      break;
    }

    case FastPairState::CONNECTING: {
      if (client == nullptr) {
        resetProbeFlags();
        const FastPairTarget& target = targets[active_slot()];
        Serial.print(F("FASTPAIR ["));
        Serial.print((int)(target_index + 1));
        Serial.print(F("/"));
        Serial.print((int)target_count);
        Serial.print(F("] "));
        Serial.print(fpMacString(target.address));
        Serial.print(F(" \""));
        Serial.print(fpDisplayName(target.name));
        Serial.println(F("\" connecting..."));
        #ifdef HAS_SCREEN
          drawActivity(probe_addr_type == BLE_ADDR_RANDOM
                           ? "Retry random address" : "Connecting");
        #endif

        client = NimBLEDevice::createClient();
        if (client == nullptr) {
          marauder::FastPairProbeFacts probe_facts;
          concludeProbe(probe_facts);
          break;
        }
        client->setClientCallbacks(&fp_client_callbacks, false);
        client->setConnectTimeout(FP_AUDIT_CONNECT_TIMEOUT_MS);
        // Async connect with MTU exchange; attribute discovery follows in
        // the DISCOVERING state once the connection is up.
        if (client->connect(target.address, true, true, true))
          connect_pending = true;
        else if (per_device_retry())
          beginCleanup(true);
        else {
          marauder::FastPairProbeFacts probe_facts;
          concludeProbe(probe_facts);
        }
        break;
      }

      if (conn_ok) {
        connect_pending = false;
        state = FastPairState::DISCOVERING;
        state_start_ms = currentTime;
        #ifdef HAS_SCREEN
          drawActivity("Discovering GATT");
        #endif
      } else if (conn_failed) {
        Serial.print(F("FASTPAIR: connect failed rc="));
        Serial.println(conn_fail_reason);
        connect_pending = false;
        if (per_device_retry()) {
          beginCleanup(true);
          break;
        }
        marauder::FastPairProbeFacts probe_facts;
        concludeProbe(probe_facts);
      } else if (currentTime - state_start_ms > FP_AUDIT_CONNECT_TIMEOUT_MS) {
        Serial.println(F("FASTPAIR: connect timeout"));
        if (per_device_retry()) {
          beginCleanup(true);
          break;
        }
        marauder::FastPairProbeFacts probe_facts;
        concludeProbe(probe_facts);
      }
      break;
    }

    case FastPairState::DISCOVERING: {
      if (client == nullptr || !client->isConnected()) {
        marauder::FastPairProbeFacts probe_facts;
        probe_facts.connected = false;
        concludeProbe(probe_facts);
        break;
      }
      // Blocking discovery (host task does the work; we wait for it).
      const std::vector<NimBLERemoteService*>& services =
          client->getServices(true);
      (void)services;
      if (disconnected) {
        marauder::FastPairProbeFacts probe_facts;
        probe_facts.connected = true;
        concludeProbe(probe_facts);
        break;
      }
      locateKbpCharacteristics();
      if (!facts.has_fp_service || !facts.has_kbp_char) {
        concludeProbe(facts);
        break;
      }
      state = FastPairState::READING;
      state_start_ms = currentTime;
      #ifdef HAS_SCREEN
        drawActivity("Reading pairing state");
      #endif
      break;
    }

    case FastPairState::READING: {
      if (client == nullptr || !client->isConnected()) {
        marauder::FastPairProbeFacts probe_facts = facts;
        concludeProbe(probe_facts);
        break;
      }

      // Discoverable Feature (0x1238): bit 0 reports pairing mode. Absent
      // or unreadable leaves the predicate state unknown (AMBER ceiling).
      NimBLERemoteService* svc =
          client->getService(NimBLEUUID((uint16_t)0xFE2C));
      if (svc != nullptr) {
        NimBLERemoteCharacteristic* df =
            svc->getCharacteristic(NimBLEUUID((uint16_t)0x1238));
        if (df != nullptr && df->canRead()) {
          NimBLEAttValue value = df->readValue();
          if (value.length() >= 1) {
            facts.pairing_mode_known = true;
            facts.pairing_mode = (value.data()[0] & 0x01) != 0;
            Serial.print(F("FASTPAIR: pairing mode="));
            Serial.println(facts.pairing_mode ? 1 : 0);
          }
        }
      }

      // Subscribe to KBP notifications, then send the invalid-signature
      // request. A vulnerable target answers with its public key anyway.
      if (!kbp_char->subscribe(true, kbp_notify_callback))
        Serial.println(F("FASTPAIR: KBP subscribe failed"));

      uint8_t request[FP_KBP_REQUEST_LEN];
      for (size_t i = 0; i < FP_KBP_REQUEST_LEN; i++)
        request[i] = (uint8_t)random(256);

      #ifdef HAS_SCREEN
        drawActivity("Sending bad-signature request");
      #endif
      facts.write_sent =
          kbp_char->writeValue(request, FP_KBP_REQUEST_LEN, true);
      if (!facts.write_sent)
        Serial.println(F("FASTPAIR: KBP write rejected by stack"));

      state = FastPairState::PROBING;
      state_start_ms = currentTime;
      break;
    }

    case FastPairState::PROBING: {
      marauder::FastPairProbeFacts probe_facts = facts;
      if (kbp_notified) {
        probe_facts.responded = true;
        probe_facts.response_len = kbp_notify_len;
        concludeProbe(probe_facts);
      } else if (disconnected) {
        probe_facts.peer_error = true;
        concludeProbe(probe_facts);
      } else if (currentTime - state_start_ms > FP_AUDIT_RESPONSE_TIMEOUT_MS) {
        concludeProbe(probe_facts);
      }
      break;
    }

    case FastPairState::CLEANING: {
      // A pending async connection has no connection handle. disconnect()
      // cannot cancel it, and deleting its client leaves NimBLE with a
      // callback pointing at freed memory. Wait for the cancellation event.
      if (client != nullptr) {
        if (connect_pending && !conn_ok && !conn_failed && !disconnected) {
          if (!cleanup_command_sent) {
            if (!client->cancelConnect())
              Serial.println(F("FASTPAIR: connect cancellation request failed"));
            cleanup_command_sent = true;
          }
        } else {
          // A connection can complete while cancellation is being sent.
          // In that case the next command must terminate the new link.
          if (connect_pending && conn_ok && client->isConnected())
            cleanup_command_sent = false;
          connect_pending = false;
          if (client->isConnected() && !disconnected) {
            if (!cleanup_command_sent) {
              if (kbp_char != nullptr)
                kbp_char->unsubscribe();
              if (!client->disconnect())
                Serial.println(F("FASTPAIR: disconnect request failed"));
              cleanup_command_sent = true;
            }
          } else if (!client->isConnected()) {
            cleanupClient();
          }
        }
      }

      if (client == nullptr) {
        if (cleanup_retry) {
          retryAsRandom();
          state = FastPairState::CONNECTING;
        } else {
          state = FastPairState::GAP;
        }
        state_start_ms = currentTime;
      } else if (currentTime - state_start_ms > FP_AUDIT_CONNECT_TIMEOUT_MS + 2000) {
        Serial.println(F("FASTPAIR: client cleanup timed out; stopping sweep"));
        #ifdef HAS_SCREEN
          drawActivity("BLE cleanup stalled");
        #endif
        state = FastPairState::DONE;
      }
      break;
    }

    case FastPairState::GAP: {
      if (currentTime - state_start_ms >= FP_AUDIT_TARGET_GAP_MS)
        advanceTarget(currentTime);
      break;
    }

    case FastPairState::DONE:
    case FastPairState::IDLE:
    default:
      break;
  }
}

void FastPairChecker::Stop() {
  if (state == FastPairState::IDLE && client == nullptr)
    return;

  if (client != nullptr) {
    if (state != FastPairState::CLEANING)
      beginCleanup(false);
    const uint32_t wait_start = millis();
    while (client != nullptr &&
           millis() - wait_start < FP_AUDIT_CONNECT_TIMEOUT_MS + 2000) {
      Loop(millis());
      delay(10);
    }
    if (client != nullptr) {
      Serial.println(F("FASTPAIR: client still active after stop"));
      state = FastPairState::DONE;
      return;
    }
  }
  NimBLEScan* p_scan = NimBLEDevice::getScan();
  if (p_scan != nullptr && p_scan->isScanning())
    p_scan->stop();

  state = FastPairState::IDLE;
}

// ---- NimBLE host-task entry points ----

void FastPairChecker::handleScanResult(const NimBLEAdvertisedDevice* device) {
  if (state != FastPairState::SCANNING || device == nullptr)
    return;
  if (target_count >= FP_AUDIT_MAX_TARGETS)
    return;
  if (!device->isConnectable())
    return;

  // Stage 1 filter: only devices advertising the Fast Pair service data
  // (0x16/0xFE2C) are worth an active probe.
  if (device->getServiceData(NimBLEUUID((uint16_t)0xFE2C)).length() == 0)
    return;

  for (uint8_t i = 0; i < target_count; i++) {
    if (targets[i].address == device->getAddress())
      return;
  }

  FastPairTarget target;
  target.address = device->getAddress();
  target.name = device->haveName() ? String(device->getName().c_str()) : String("");
  targets[target_count] = target;
  target_count++;
}

void FastPairChecker::handleScanEnd() { scan_done = true; }
void FastPairChecker::handleConnect() { conn_ok = true; }

void FastPairChecker::handleConnectFail(int reason) {
  conn_failed = true;
  conn_fail_reason = reason;
}

void FastPairChecker::handleDisconnect(int reason) {
  disconnected = true;
  disconnect_reason = reason;
}

void FastPairChecker::handleKbpNotify(const uint8_t* data, size_t length) {
  (void)data;
  kbp_notify_len = (uint16_t)length;
  kbp_notified = true;
}

// ---- internals ----

void FastPairChecker::cleanupClient() {
  if (client != nullptr) {
    kbp_char = nullptr;
    if (NimBLEDevice::deleteClient(client))
      client = nullptr;
    else
      Serial.println(F("FASTPAIR: client deletion failed"));
  }
}

void FastPairChecker::beginCleanup(bool retry) {
  cleanup_retry = retry;
  cleanup_command_sent = false;
  state = FastPairState::CLEANING;
  state_start_ms = millis();
  #ifdef HAS_SCREEN
    drawActivity("Closing connection");
  #endif
}

void FastPairChecker::resetProbeFlags() {
  conn_ok = false;
  conn_failed = false;
  conn_fail_reason = 0;
  disconnected = false;
  disconnect_reason = 0;
  kbp_notified = false;
  kbp_notify_len = 0;
  facts = marauder::FastPairProbeFacts();
}

bool FastPairChecker::locateKbpCharacteristics() {
  kbp_char = nullptr;
  facts.has_fp_service = false;
  facts.has_kbp_char = false;
  if (client == nullptr)
    return false;

  NimBLERemoteService* svc =
      client->getService(NimBLEUUID((uint16_t)0xFE2C));
  if (svc == nullptr)
    return false;
  facts.has_fp_service = true;

  kbp_char = svc->getCharacteristic(NimBLEUUID((uint16_t)0x1233));
  facts.has_kbp_char = kbp_char != nullptr;
  return facts.has_kbp_char;
}

void FastPairChecker::concludeProbe(const marauder::FastPairProbeFacts& probe_facts) {
  const FastPairTarget& target = targets[active_slot()];
  const marauder::FastPairProbeConclusion conclusion =
      marauder::fastPairConclude(probe_facts);

  switch (conclusion.verdict) {
    case marauder::FastPairVerdict::RED:
      red_count++;
      break;
    case marauder::FastPairVerdict::AMBER:
      amber_count++;
      break;
    case marauder::FastPairVerdict::GREEN:
      green_count++;
      break;
    default:
      skip_count++;
      break;
  }

  Serial.print(F("FASTPAIR RESULT: "));
  Serial.print(fpMacString(target.address));
  Serial.print(F(" VERDICT="));
  Serial.print(marauder::fastPairVerdictName(conclusion.verdict));
  Serial.print(F(" fp_svc="));
  Serial.print(probe_facts.has_fp_service ? 1 : 0);
  Serial.print(F(" kbp="));
  Serial.print(probe_facts.has_kbp_char ? 1 : 0);
  Serial.print(F(" write="));
  Serial.print(probe_facts.write_sent ? 1 : 0);
  Serial.print(F(" resp_len="));
  Serial.print((int)probe_facts.response_len);
  Serial.print(F(" pairing="));
  Serial.print(probe_facts.pairing_mode_known
                   ? (probe_facts.pairing_mode ? "1" : "0")
                   : "?");
  Serial.print(F(" disc_rc="));
  Serial.print(disconnect_reason);
  Serial.print(F(" reason=\""));
  Serial.print(conclusion.reason.c_str());
  Serial.println(F("\""));

  setSavedResult(conclusion.verdict);
  if (conclusion.verdict == marauder::FastPairVerdict::RED ||
      conclusion.verdict == marauder::FastPairVerdict::AMBER)
    addFinding(target, conclusion.verdict);
  #ifdef HAS_SCREEN
    drawFindings();
    drawFooter();
  #endif

  beginCleanup(false);
}

void FastPairChecker::advanceTarget(uint32_t currentTime) {
  target_index++;
  if (target_index >= target_count) {
    state = FastPairState::DONE;
    printSummary();
  } else {
    if (sweep_saved_run)
      loadSavedTarget(target_index);
    state = FastPairState::CONNECTING;
    state_start_ms = currentTime;
    #ifdef HAS_SCREEN
      drawActivity("Connecting");
    #endif
  }
}

void FastPairChecker::printSummary() {
  Serial.print(F("FASTPAIR SUMMARY: RED="));
  Serial.print((int)red_count);
  Serial.print(F(" AMBER="));
  Serial.print((int)amber_count);
  Serial.print(F(" GREEN="));
  Serial.print((int)green_count);
  Serial.print(F(" SKIP="));
  Serial.println((int)skip_count);

  #ifdef HAS_SCREEN
    drawActivity("Sweep complete");
    drawFooter();
  #endif
}

void FastPairChecker::SetSingleTarget(const uint8_t mac[6], const String& name) {
  memcpy(single_mac, mac, sizeof(single_mac));
  single_name = name;
  single_target = true;
  sweep_saved = false;
}

void FastPairChecker::SetSweepSaved(bool enabled) {
  sweep_saved = enabled;
  if (enabled)
    single_target = false;
}

// Load ble_devices[index] (retained from a previous BT sniff scan) into
// target slot 0 as the current probe target.
void FastPairChecker::loadSavedTarget(uint8_t index) {
  const BleDevice& device = ble_devices->get(index);
  memcpy(cur_native_mac, device.mac, sizeof(cur_native_mac));
  probe_addr_type = BLE_ADDR_PUBLIC;
  ble_addr_t sel;
  sel.type = BLE_ADDR_PUBLIC;
  memcpy(sel.val, cur_native_mac, sizeof(sel.val));
  targets[0].address = NimBLEAddress(sel);
  targets[0].name = device.name.length() ? device.name
                                         : fpNativeMacToString(cur_native_mac);
}

// Selected devices may use a random address; retry the current target once
// as random.
void FastPairChecker::retryAsRandom() {
  probe_addr_type = BLE_ADDR_RANDOM;
  ble_addr_t sel;
  sel.type = BLE_ADDR_RANDOM;
  memcpy(sel.val, cur_native_mac, sizeof(sel.val));
  targets[0].address = NimBLEAddress(sel);
  #ifdef HAS_SCREEN
    drawActivity("Retry random address");
  #endif
  resetProbeFlags();
}

void FastPairChecker::setSavedResult(marauder::FastPairVerdict verdict) {
  if (ble_devices == nullptr || target_count == 0)
    return;
  const uint8_t* mac = targets[active_slot()].address.getBase()->val;
  for (int i = 0; i < ble_devices->size(); ++i) {
    BleDevice saved = ble_devices->get(i);
    if (memcmp(saved.mac, mac, sizeof(saved.mac)) != 0)
      continue;
    saved.fp_level = marauder::fastPairRiskLevel(verdict);
    ble_devices->set(i, saved);
  }
}

void FastPairChecker::addFinding(const FastPairTarget& target,
                                 marauder::FastPairVerdict verdict) {
  if (finding_count == FP_AUDIT_FINDING_CAPACITY) {
    for (uint8_t i = 1; i < FP_AUDIT_FINDING_CAPACITY; ++i)
      findings[i - 1] = findings[i];
  } else {
    ++finding_count;
  }
  FastPairFinding& finding = findings[finding_count - 1];
  target.name.toCharArray(finding.name, sizeof(finding.name));
  fpMacString(target.address).toCharArray(finding.mac, sizeof(finding.mac));
  finding.verdict = verdict;
}

#ifdef HAS_SCREEN
void FastPairChecker::drawScreen() {
  TFT_eSPI& tft = display_obj.tft;
  #ifdef HAS_ILI9341
    const bool touch_exit = true;
  #else
    const bool touch_exit = false;
  #endif
  ui_layout = marauder::blerpUiLayout(tft.width(), tft.height(),
                                      STATUS_BAR_WIDTH, touch_exit,
                                      FP_AUDIT_FINDING_CAPACITY);

  // The status bar owns rows above STATUS_BAR_WIDTH. The ordinary scrolling
  // renderer must not replay old lines across this fixed layout.
  if (display_obj.display_buffer != nullptr)
    display_obj.display_buffer->clear();
  #ifdef SCREEN_BUFFER
    if (display_obj.screen_buffer != nullptr)
      display_obj.screen_buffer->clear();
  #endif
  tft.setFreeFont(NULL);
  tft.setTextSize(1);
  tft.setTextWrap(false);
  tft.setTextDatum(TL_DATUM);
  tft.fillRect(0, ui_layout.header_y, ui_layout.width,
               ui_layout.height - ui_layout.header_y, TFT_BLACK);
  tft.fillRect(0, ui_layout.header_y, ui_layout.width,
               ui_layout.header_h, title_color);
  tft.setTextColor(TFT_BLACK, title_color);
  tft.drawString(ui_layout.width < 180 ? "FASTPAIR" : "FAST PAIR AUDIT",
                 6, ui_layout.header_y,
                 ui_layout.width < 180 || ui_layout.header_h < 16 ? 1 : 2);
  if (ui_layout.touch_exit)
    display_obj.touchToExit();
  drawFindings();
  drawFooter();
}

void FastPairChecker::drawActivity(const char* phase) {
  TFT_eSPI& tft = display_obj.tft;
  tft.setFreeFont(NULL);
  tft.setTextSize(1);
  tft.setTextDatum(TL_DATUM);
  const bool tiny = ui_layout.height < 100;
  const bool roomy = ui_layout.height >= 200;
  const uint16_t panel = 0x18C3;  // dark slate, distinct from the list
  tft.fillRect(0, ui_layout.activity_y, ui_layout.width,
               ui_layout.activity_h, panel);

  if (target_count > 0 && state != FastPairState::SCANNING &&
      state != FastPairState::DONE) {
    const FastPairTarget& target = targets[active_slot()];
    const uint8_t name_font = ui_layout.width >= 180 && !tiny ? 2 : 1;
    String name = target.name.length() ? target.name : String("Unnamed device");
    tft.setTextColor(TFT_WHITE, panel);
    tft.drawString(fpFitText(tft, name, ui_layout.width - 12, name_font),
                   6, ui_layout.activity_y + (tiny ? 1 : 4), name_font);

    const String mac = fpMacString(target.address);
    uint8_t mac_font = ui_layout.width >= 180 && !tiny ? 2 : 1;
    if (tft.textWidth(mac, mac_font) > ui_layout.width - 12)
      mac_font = 1;
    tft.setTextColor(TFT_CYAN, panel);
    tft.drawString(mac, 6,
                   ui_layout.activity_y + (tiny ? 10 : (roomy ? 29 : 20)),
                   mac_font);

    const String progress = String((int)(target_index + 1)) + "/" +
                            String((int)target_count);
    const uint8_t progress_font = ui_layout.width < 180 ? 1 : 2;
    const int16_t progress_w = tft.textWidth(progress, progress_font) + 10;
    tft.fillRect(ui_layout.width - progress_w, ui_layout.header_y, progress_w,
                 ui_layout.header_h, title_color);
    tft.setTextColor(TFT_BLACK, title_color);
    tft.drawRightString(progress, ui_layout.width - 5, ui_layout.header_y,
                        progress_font);
  } else {
    tft.setTextColor(TFT_WHITE, panel);
    const String activity = state == FastPairState::DONE ? "Sweep finished" :
                            target_count == 0 ? "Finding Fast Pair devices" :
                                                "Preparing targets";
    tft.drawString(fpFitText(tft, activity, ui_layout.width - 12, 1),
                   6, ui_layout.activity_y + (tiny ? 1 : 4), 1);
  }

  const int16_t phase_y = ui_layout.activity_y + ui_layout.activity_h -
                          (tiny ? 9 : (roomy ? 22 : 13));
  tft.setTextColor(TFT_YELLOW, panel);
  tft.drawString(fpFitText(tft, String(phase), ui_layout.width - 12,
                           tiny || !roomy ? 1 : 2),
                 6, phase_y, tiny || !roomy ? 1 : 2);
}

void FastPairChecker::drawFindings() {
  TFT_eSPI& tft = display_obj.tft;
  tft.setFreeFont(NULL);
  tft.setTextSize(1);
  tft.setTextDatum(TL_DATUM);
  if (ui_layout.findings_h > 0) {
    tft.fillRect(0, ui_layout.findings_y, ui_layout.width,
                 ui_layout.findings_h, 0x3186);
    tft.setTextColor(TFT_WHITE, 0x3186);
    tft.drawString(ui_layout.width < 180 ? "FINDINGS" :
                   "RED / AMBER FINDINGS", 6, ui_layout.findings_y + 2, 1);
    tft.drawRightString(String((int)red_count + (int)amber_count),
                        ui_layout.width - 6, ui_layout.findings_y + 2, 1);
  }
  tft.fillRect(0, ui_layout.list_y, ui_layout.width,
               ui_layout.list_bottom - ui_layout.list_y, TFT_BLACK);
  if (finding_count == 0) {
    if (ui_layout.visible_rows > 0) {
      tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
      tft.drawString(ui_layout.width < 180 ? "No findings yet" :
                     "No RED / AMBER results yet", 6,
                     ui_layout.list_y + 4, 1);
    }
    return;
  }

  const uint8_t shown = finding_count < ui_layout.visible_rows
                            ? finding_count : ui_layout.visible_rows;
  const uint8_t first = finding_count - shown;
  for (uint8_t row = 0; row < shown; ++row) {
    const FastPairFinding& finding = findings[first + row];
    const int16_t y = ui_layout.list_y + row * ui_layout.row_h;
    const uint16_t bg = (row & 1) ? 0x1082 : 0x0861;
    const bool red = finding.verdict == marauder::FastPairVerdict::RED;
    tft.fillRect(0, y, ui_layout.width, ui_layout.row_h, bg);
    tft.setTextColor(red ? TFT_RED : TFT_YELLOW, bg);
    tft.drawString(red ? "RED" : "AMBER", 6, y + 2, 1);
    tft.setTextColor(TFT_WHITE, bg);
    if (ui_layout.height < 100) {
      tft.drawString(finding.mac + 9, 48, y + 2, 1);
      continue;
    }
    tft.drawString(fpFitText(tft, String(finding.name),
                             ui_layout.width - 56, 1),
                   48, y + 2, 1);
    tft.setTextColor(TFT_CYAN, bg);
    tft.drawString(finding.mac, ui_layout.width < 180 ? 6 : 48,
                   y + (ui_layout.row_h >= 30 ? 16 : 13), 1);
  }
}

void FastPairChecker::drawFooter() {
  TFT_eSPI& tft = display_obj.tft;
  tft.setFreeFont(NULL);
  tft.setTextSize(1);
  tft.setTextDatum(TL_DATUM);
  tft.fillRect(0, ui_layout.footer_y, ui_layout.width,
               ui_layout.height - ui_layout.footer_y, 0x3186);
  tft.setTextColor(TFT_WHITE, 0x3186);
  String counts = "R:" + String((int)red_count) +
                  "  A:" + String((int)amber_count);
  if (ui_layout.width >= 180)
    counts += "  G:" + String((int)green_count) +
              "  S:" + String((int)skip_count);
  tft.drawString(counts, 6, ui_layout.footer_y +
                 (ui_layout.height >= 200 ? 3 : 1), 1);
}
#endif

#endif  // HAS_BT
