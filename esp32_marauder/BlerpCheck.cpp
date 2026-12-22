#include "BlerpCheck.h"

#ifdef HAS_BT

#include "Display.h"
#include "WiFiScan.h"
#include "utils.h"

BlerpChecker blerp_obj;

extern LinkedList<BleDevice>* ble_devices;

namespace {

// NimBLE host-task callbacks. All of these just record events; the state
// machine in Loop() (main task) interprets them.
class BlerpScanCallbacks : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice* device) override {
    blerp_obj.handleScanResult(device);
  }
  void onScanEnd(const NimBLEScanResults& results, int reason) override {
    (void)results;
    (void)reason;
    blerp_obj.handleScanEnd();
  }
};

class BlerpClientCallbacks : public NimBLEClientCallbacks {
  void onConnect(NimBLEClient* pClient) override {
    (void)pClient;
    blerp_obj.handleConnect();
  }
  void onConnectFail(NimBLEClient* pClient, int reason) override {
    (void)pClient;
    blerp_obj.handleConnectFail(reason);
  }
  void onDisconnect(NimBLEClient* pClient, int reason) override {
    (void)pClient;
    blerp_obj.handleDisconnect(reason);
  }
  void onAuthenticationComplete(NimBLEConnInfo& connInfo) override {
    (void)connInfo;
    blerp_obj.handleAuthComplete();
  }
};

BlerpScanCallbacks scan_callbacks;
BlerpClientCallbacks client_callbacks;

String blerpMacString(const NimBLEAddress& address) {
  std::string s = address.toString();
  return String(s.c_str());
}

String blerpDisplayName(const String& name) {
  if (name.length() == 0)
    return String("unnamed");
  if (name.length() > 16)
    return name.substring(0, 16);
  return name;
}

#ifdef HAS_SCREEN
String blerpFitText(TFT_eSPI& tft, const String& value, int max_width,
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
static String blerpNativeMacToString(const uint8_t* native) {
  char buf[18];
  snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X", native[5],
           native[4], native[3], native[2], native[1], native[0]);
  return String(buf);
}

}  // namespace

void BlerpChecker::StartScan(uint8_t scan_mode_in, uint16_t color) {
  Stop();
  if (client != nullptr) {
    Serial.println(F("BLERP: previous BLE client is still closing"));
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
  // Act as a total stranger: no bond storage, no MITM, and we offer only
  // legacy pairing. If the target completes pairing with us it accepted an
  // unauthenticated re-pairing (and, if it supports Secure Connections, a
  // downgrade to legacy).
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
    Serial.println(F("BLERP: single target probe"));
    state = BlerpState::CONNECTING;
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
      state = BlerpState::DONE;
      printSummary();
      return;
    }
    int saved_count = ble_devices->size();
    if (saved_count > 250)
      saved_count = 250;
    target_count = (uint8_t)saved_count;
    target_index = 0;
    loadSavedTarget(0);
    Serial.print(F("BLERP: sweeping saved device list ("));
    Serial.print(saved_count);
    Serial.println(F(" devices)"));
    state = BlerpState::CONNECTING;
    state_start_ms = millis();
    #ifdef HAS_SCREEN
      drawActivity("Connecting");
    #endif
    return;
  }

  state = BlerpState::SCANNING;
  scan_done = false;
  state_start_ms = millis();

  NimBLEScan* p_scan = NimBLEDevice::getScan();
  if (p_scan == nullptr) {
    Serial.println(F("BLERP: no scan object"));
    state = BlerpState::DONE;
    return;
  }
  p_scan->setScanCallbacks(&scan_callbacks, false);
  p_scan->clearResults();
  p_scan->start(BLERP_SCAN_SECONDS);
  #ifdef HAS_SCREEN
    drawActivity("Scanning BLE");
  #endif
  Serial.print(F("BLERP: scanning "));
  Serial.print(BLERP_SCAN_SECONDS);
  Serial.println(F("s for connectable targets"));
}

void BlerpChecker::Loop(uint32_t currentTime) {
  switch (state) {
    case BlerpState::SCANNING: {
      if (scan_done) {
        if (target_count == 0) {
          Serial.println(F("BLERP: no connectable targets found"));
          state = BlerpState::DONE;
          printSummary();
        } else {
          Serial.print(F("BLERP: probing "));
          Serial.print(target_count);
          Serial.println(F(" target(s)"));
          state = BlerpState::CONNECTING;
          state_start_ms = currentTime;
          #ifdef HAS_SCREEN
            drawActivity("Connecting");
          #endif
        }
      } else if (currentTime - state_start_ms > BLERP_SCAN_GUARD_MS) {
        // Scan-end callback never fired; proceed with whatever we have.
        scan_done = true;
      }
      break;
    }

    case BlerpState::CONNECTING: {
      if (client == nullptr) {
        resetProbeFlags();
        const BlerpTarget& target = targets[active_slot()];
        Serial.print(F("BLERP ["));
        Serial.print((int)(target_index + 1));
        Serial.print(F("/"));
        Serial.print((int)target_count);
        Serial.print(F("] "));
        Serial.print(blerpMacString(target.address));
        Serial.print(F(" \""));
        Serial.print(blerpDisplayName(target.name));
        Serial.println(F("\" connecting..."));
        #ifdef HAS_SCREEN
          drawActivity(probe_addr_type == BLE_ADDR_RANDOM
                           ? "Retry random address" : "Connecting");
        #endif

        client = NimBLEDevice::createClient();
        if (client == nullptr) {
          marauder::BlerpProbeFacts facts;
          facts.connected = false;
          concludeProbe(facts);
          break;
        }
        client->setClientCallbacks(&client_callbacks, false);
        // Async connect, skip service discovery and MTU exchange: we only
        // care about the link-layer/SMP behaviour.
        if (client->connect(target.address, false, true, false))
          connect_pending = true;
        else if (per_device_retry())
          beginCleanup(true);
        else {
          marauder::BlerpProbeFacts facts;
          concludeProbe(facts);
        }
        break;
      }

      if (conn_ok) {
        connect_pending = false;
        int rc = ble_gap_security_initiate(client->getConnHandle());
        Serial.print(F("BLERP: security request sent rc="));
        Serial.println(rc);
        #ifdef HAS_SCREEN
          drawActivity("Observing security");
        #endif
        state = BlerpState::OBSERVING;
        state_start_ms = currentTime;
        last_poll_ms = 0;
      } else if (conn_failed) {
        Serial.print(F("BLERP: connect failed rc="));
        Serial.println(conn_fail_reason);
        connect_pending = false;
        if (per_device_retry()) {
          beginCleanup(true);
          break;
        }
        marauder::BlerpProbeFacts facts;
        facts.connected = false;
        concludeProbe(facts);
      } else if (currentTime - state_start_ms > BLERP_CONNECT_TIMEOUT_MS) {
        Serial.println(F("BLERP: connect timeout"));
        if (per_device_retry()) {
          beginCleanup(true);
          break;
        }
        marauder::BlerpProbeFacts facts;
        facts.connected = false;
        concludeProbe(facts);
      }
      break;
    }

    case BlerpState::OBSERVING: {
      if (last_poll_ms == 0 || currentTime - last_poll_ms >= BLERP_POLL_INTERVAL_MS) {
        last_poll_ms = currentTime;

        ble_gap_conn_desc desc;
        if (readSecurityState(&desc) && desc.sec_state.encrypted) {
          marauder::BlerpProbeFacts facts;
          facts.connected = true;
          facts.encrypted = true;
          facts.authenticated = desc.sec_state.authenticated != 0;
          facts.key_size = (uint8_t)desc.sec_state.key_size;
          concludeProbe(facts);
        } else if (disconnected) {
          marauder::BlerpProbeFacts facts;
          facts.connected = true;
          facts.peer_rejected = true;
          concludeProbe(facts);
        } else if (currentTime - state_start_ms > BLERP_OBSERVE_TIMEOUT_MS) {
          marauder::BlerpProbeFacts facts;
          facts.connected = true;
          facts.timed_out = true;
          concludeProbe(facts);
        }
      }
      break;
    }

    case BlerpState::CLEANING: {
      // A pending async connection has no connection handle. disconnect()
      // cannot cancel it, and deleting its client leaves NimBLE with a
      // callback pointing at freed memory. Wait for the cancellation event.
      if (client != nullptr) {
        if (connect_pending && !conn_ok && !conn_failed && !disconnected) {
          if (!cleanup_command_sent) {
            if (!client->cancelConnect())
              Serial.println(F("BLERP: connect cancellation request failed"));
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
              if (!client->disconnect())
                Serial.println(F("BLERP: disconnect request failed"));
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
          state = BlerpState::CONNECTING;
        } else {
          state = BlerpState::GAP;
        }
        state_start_ms = currentTime;
      } else if (currentTime - state_start_ms > BLERP_CONNECT_TIMEOUT_MS + 2000) {
        Serial.println(F("BLERP: client cleanup timed out; stopping sweep"));
        #ifdef HAS_SCREEN
          drawActivity("BLE cleanup stalled");
        #endif
        state = BlerpState::DONE;
      }
      break;
    }

    case BlerpState::GAP: {
      if (currentTime - state_start_ms >= BLERP_TARGET_GAP_MS)
        advanceTarget(currentTime);
      break;
    }

    case BlerpState::DONE:
    case BlerpState::IDLE:
    default:
      break;
  }
}

void BlerpChecker::Stop() {
  if (state == BlerpState::IDLE && client == nullptr)
    return;

  if (client != nullptr) {
    if (state != BlerpState::CLEANING)
      beginCleanup(false);
    const uint32_t wait_start = millis();
    while (client != nullptr && millis() - wait_start < BLERP_CONNECT_TIMEOUT_MS + 2000) {
      Loop(millis());
      delay(10);
    }
    if (client != nullptr) {
      Serial.println(F("BLERP: client still active after stop"));
      state = BlerpState::DONE;
      return;
    }
  }
  NimBLEScan* p_scan = NimBLEDevice::getScan();
  if (p_scan != nullptr && p_scan->isScanning())
    p_scan->stop();

  state = BlerpState::IDLE;
}

// ---- NimBLE host-task entry points ----

void BlerpChecker::handleScanResult(const NimBLEAdvertisedDevice* device) {
  if (state != BlerpState::SCANNING || device == nullptr)
    return;
  if (target_count >= BLERP_MAX_TARGETS)
    return;
  if (!device->isConnectable())
    return;

  for (uint8_t i = 0; i < target_count; i++) {
    if (targets[i].address == device->getAddress())
      return;
  }

  BlerpTarget target;
  target.address = device->getAddress();
  target.name = device->haveName() ? String(device->getName().c_str()) : String("");
  targets[target_count] = target;
  target_count++;
}

void BlerpChecker::handleScanEnd() { scan_done = true; }
void BlerpChecker::handleConnect() { conn_ok = true; }

void BlerpChecker::handleConnectFail(int reason) {
  conn_failed = true;
  conn_fail_reason = reason;
}

void BlerpChecker::handleDisconnect(int reason) {
  disconnected = true;
  disconnect_reason = reason;
}

void BlerpChecker::handleAuthComplete() { auth_complete = true; }

// ---- internals ----

bool BlerpChecker::readSecurityState(ble_gap_conn_desc* desc) {
  if (client == nullptr)
    return false;
  return ble_gap_conn_find(client->getConnHandle(), desc) == 0;
}

void BlerpChecker::cleanupClient() {
  if (client != nullptr) {
    if (NimBLEDevice::deleteClient(client))
      client = nullptr;
    else
      Serial.println(F("BLERP: client deletion failed"));
  }
}

void BlerpChecker::beginCleanup(bool retry) {
  cleanup_retry = retry;
  cleanup_command_sent = false;
  state = BlerpState::CLEANING;
  state_start_ms = millis();
  #ifdef HAS_SCREEN
    drawActivity("Closing connection");
  #endif
}

void BlerpChecker::resetProbeFlags() {
  conn_ok = false;
  conn_failed = false;
  conn_fail_reason = 0;
  disconnected = false;
  disconnect_reason = 0;
  auth_complete = false;
}

void BlerpChecker::concludeProbe(const marauder::BlerpProbeFacts& facts) {
  const BlerpTarget& target = targets[active_slot()];
  const marauder::BlerpProbeConclusion conclusion = marauder::blerpConclude(facts);

  switch (conclusion.verdict) {
    case marauder::BlerpVerdict::RED:
      red_count++;
      break;
    case marauder::BlerpVerdict::AMBER:
      amber_count++;
      break;
    case marauder::BlerpVerdict::GREEN:
      green_count++;
      break;
    default:
      skip_count++;
      break;
  }

  Serial.print(F("BLERP RESULT: "));
  Serial.print(blerpMacString(target.address));
  Serial.print(F(" VERDICT="));
  Serial.print(marauder::blerpVerdictName(conclusion.verdict));
  Serial.print(F(" enc="));
  Serial.print(facts.encrypted ? 1 : 0);
  Serial.print(F(" auth="));
  Serial.print(facts.authenticated ? 1 : 0);
  Serial.print(F(" key="));
  Serial.print((int)facts.key_size);
  Serial.print(F(" disc_rc="));
  Serial.print(disconnect_reason);
  Serial.print(F(" reason=\""));
  Serial.print(conclusion.reason.c_str());
  Serial.println(F("\""));

  setSavedResult(conclusion.verdict);
  if (conclusion.verdict == marauder::BlerpVerdict::RED ||
      conclusion.verdict == marauder::BlerpVerdict::AMBER)
    addFinding(target, conclusion.verdict);
  #ifdef HAS_SCREEN
    drawFindings();
    drawFooter();
  #endif

  beginCleanup(false);
}

void BlerpChecker::advanceTarget(uint32_t currentTime) {
  target_index++;
  if (target_index >= target_count) {
    state = BlerpState::DONE;
    printSummary();
  } else {
    if (sweep_saved_run)
      loadSavedTarget(target_index);
    state = BlerpState::CONNECTING;
    state_start_ms = currentTime;
    #ifdef HAS_SCREEN
      drawActivity("Connecting");
    #endif
  }
}

void BlerpChecker::printSummary() {
  Serial.print(F("BLERP SUMMARY: RED="));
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

void BlerpChecker::SetSingleTarget(const uint8_t mac[6], const String& name) {
  memcpy(single_mac, mac, sizeof(single_mac));
  single_name = name;
  single_target = true;
  sweep_saved = false;
}

void BlerpChecker::SetSweepSaved(bool enabled) {
  sweep_saved = enabled;
  if (enabled)
    single_target = false;
}

// Load ble_devices[index] (retained from a previous BT sniff scan) into
// target slot 0 as the current probe target.
void BlerpChecker::loadSavedTarget(uint8_t index) {
  const BleDevice& device = ble_devices->get(index);
  memcpy(cur_native_mac, device.mac, sizeof(cur_native_mac));
  probe_addr_type = BLE_ADDR_PUBLIC;
  ble_addr_t sel;
  sel.type = BLE_ADDR_PUBLIC;
  memcpy(sel.val, cur_native_mac, sizeof(sel.val));
  targets[0].address = NimBLEAddress(sel);
  targets[0].name = device.name.length() ? device.name
                                         : blerpNativeMacToString(cur_native_mac);
}

// Selected devices may use a random address; retry the current target once
// as random.
void BlerpChecker::retryAsRandom() {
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

void BlerpChecker::setSavedResult(marauder::BlerpVerdict verdict) {
  if (ble_devices == nullptr || target_count == 0)
    return;
  const uint8_t* mac = targets[active_slot()].address.getBase()->val;
  for (int i = 0; i < ble_devices->size(); ++i) {
    BleDevice saved = ble_devices->get(i);
    if (memcmp(saved.mac, mac, sizeof(saved.mac)) != 0)
      continue;
    saved.blerp_level = marauder::blerpRiskLevel(verdict);
    ble_devices->set(i, saved);
  }
}

void BlerpChecker::addFinding(const BlerpTarget& target,
                              marauder::BlerpVerdict verdict) {
  if (finding_count == BLERP_FINDING_CAPACITY) {
    for (uint8_t i = 1; i < BLERP_FINDING_CAPACITY; ++i)
      findings[i - 1] = findings[i];
  } else {
    ++finding_count;
  }
  BlerpFinding& finding = findings[finding_count - 1];
  target.name.toCharArray(finding.name, sizeof(finding.name));
  blerpMacString(target.address).toCharArray(finding.mac,
                                              sizeof(finding.mac));
  finding.verdict = verdict;
}

#ifdef HAS_SCREEN
void BlerpChecker::drawScreen() {
  TFT_eSPI& tft = display_obj.tft;
  #ifdef HAS_ILI9341
    const bool touch_exit = true;
  #else
    const bool touch_exit = false;
  #endif
  ui_layout = marauder::blerpUiLayout(tft.width(), tft.height(),
                                      STATUS_BAR_WIDTH, touch_exit,
                                      BLERP_FINDING_CAPACITY);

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
  #ifndef MARAUDER_POOM
  tft.setTextDatum(TL_DATUM);
  #endif
  tft.fillRect(0, ui_layout.header_y, ui_layout.width,
               ui_layout.height - ui_layout.header_y, TFT_BLACK);
  tft.fillRect(0, ui_layout.header_y, ui_layout.width,
               ui_layout.header_h, title_color);
  tft.setTextColor(TFT_BLACK, title_color);
  tft.drawString(ui_layout.width < 180 ? "BLERP" : "BLERP CHECK",
                 6, ui_layout.header_y,
                 ui_layout.width < 180 || ui_layout.header_h < 16 ? 1 : 2);
  if (ui_layout.touch_exit)
    display_obj.touchToExit();
  drawFindings();
  drawFooter();
}

void BlerpChecker::drawActivity(const char* phase) {
  TFT_eSPI& tft = display_obj.tft;
  tft.setFreeFont(NULL);
  tft.setTextSize(1);
  #ifndef MARAUDER_POOM
  tft.setTextDatum(TL_DATUM);
  #endif
  const bool tiny = ui_layout.height < 100;
  const bool roomy = ui_layout.height >= 200;
  const uint16_t panel = 0x18C3;  // dark slate, distinct from the list
  tft.fillRect(0, ui_layout.activity_y, ui_layout.width,
               ui_layout.activity_h, panel);

  if (target_count > 0 && state != BlerpState::SCANNING &&
      state != BlerpState::DONE) {
    const BlerpTarget& target = targets[active_slot()];
    const uint8_t name_font = ui_layout.width >= 180 && !tiny ? 2 : 1;
    String name = target.name.length() ? target.name : String("Unnamed device");
    tft.setTextColor(TFT_WHITE, panel);
    tft.drawString(blerpFitText(tft, name, ui_layout.width - 12, name_font),
                   6, ui_layout.activity_y + (tiny ? 1 : 4), name_font);

    const String mac = blerpMacString(target.address);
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
    const String activity = state == BlerpState::DONE ? "Sweep finished" :
                            target_count == 0 ? "Finding BLE devices" :
                                                "Preparing targets";
    tft.drawString(blerpFitText(tft, activity, ui_layout.width - 12, 1),
                   6, ui_layout.activity_y + (tiny ? 1 : 4), 1);
  }

  const int16_t phase_y = ui_layout.activity_y + ui_layout.activity_h -
                          (tiny ? 9 : (roomy ? 22 : 13));
  tft.setTextColor(TFT_YELLOW, panel);
  tft.drawString(blerpFitText(tft, String(phase), ui_layout.width - 12,
                              tiny || !roomy ? 1 : 2),
                 6, phase_y, tiny || !roomy ? 1 : 2);
}

void BlerpChecker::drawFindings() {
  TFT_eSPI& tft = display_obj.tft;
  tft.setFreeFont(NULL);
  tft.setTextSize(1);
  #ifndef MARAUDER_POOM
  tft.setTextDatum(TL_DATUM);
  #endif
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
    const BlerpFinding& finding = findings[first + row];
    const int16_t y = ui_layout.list_y + row * ui_layout.row_h;
    const uint16_t bg = (row & 1) ? 0x1082 : 0x0861;
    const bool red = finding.verdict == marauder::BlerpVerdict::RED;
    tft.fillRect(0, y, ui_layout.width, ui_layout.row_h, bg);
    tft.setTextColor(red ? TFT_RED : TFT_YELLOW, bg);
    tft.drawString(red ? "RED" : "AMBER", 6, y + 2, 1);
    tft.setTextColor(TFT_WHITE, bg);
    if (ui_layout.height < 100) {
      tft.drawString(finding.mac + 9, 48, y + 2, 1);
      continue;
    }
    tft.drawString(blerpFitText(tft, String(finding.name),
                                ui_layout.width - 56, 1),
                   48, y + 2, 1);
    tft.setTextColor(TFT_CYAN, bg);
    tft.drawString(finding.mac, ui_layout.width < 180 ? 6 : 48,
                   y + (ui_layout.row_h >= 30 ? 16 : 13), 1);
  }
}

void BlerpChecker::drawFooter() {
  TFT_eSPI& tft = display_obj.tft;
  tft.setFreeFont(NULL);
  tft.setTextSize(1);
  #ifndef MARAUDER_POOM
  tft.setTextDatum(TL_DATUM);
  #endif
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
