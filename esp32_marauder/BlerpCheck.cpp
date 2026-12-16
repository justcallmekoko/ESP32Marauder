#include "BlerpCheck.h"

#ifdef HAS_BT

#include "Display.h"
#include "WiFiScan.h"

BlerpChecker blerp_obj;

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

}  // namespace

void BlerpChecker::StartScan(uint8_t scan_mode_in, uint16_t color) {
  Stop();

  scan_mode = scan_mode_in;
  title_color = color;
  red_count = 0;
  amber_count = 0;
  green_count = 0;
  skip_count = 0;
  target_count = 0;
  target_index = 0;

  NimBLEDevice::init("");
  // Act as a total stranger: no bond storage, no MITM, and we offer only
  // legacy pairing. If the target completes pairing with us it accepted an
  // unauthenticated re-pairing (and, if it supports Secure Connections, a
  // downgrade to legacy).
  NimBLEDevice::setSecurityAuth(false, false, false);
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);

  #ifdef HAS_SCREEN
    display_obj.clearScreen();
    display_obj.tft.fillRect(0, 16, TFT_WIDTH, 16, title_color);
    display_obj.tft.setTextColor(TFT_BLACK, title_color);
    display_obj.tft.drawCentreString("BLERP Check", TFT_WIDTH / 2, 16, 2);
    showStatus("Scanning...", TFT_WHITE);
  #endif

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
          showStatus("No targets", TFT_YELLOW);
          printSummary();
          state = BlerpState::DONE;
        } else {
          Serial.print(F("BLERP: probing "));
          Serial.print(target_count);
          Serial.println(F(" target(s)"));
          showStatus("Found " + String((int)target_count) + " targets", TFT_WHITE);
          state = BlerpState::CONNECTING;
          state_start_ms = currentTime;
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
        const BlerpTarget& target = targets[target_index];
        Serial.print(F("BLERP ["));
        Serial.print((int)(target_index + 1));
        Serial.print(F("/"));
        Serial.print((int)target_count);
        Serial.print(F("] "));
        Serial.print(blerpMacString(target.address));
        Serial.print(F(" \""));
        Serial.print(blerpDisplayName(target.name));
        Serial.println(F("\" connecting..."));
        showStatus("Probe " + String((int)(target_index + 1)) + "/" +
                     String((int)target_count) + " " + blerpDisplayName(target.name),
                   TFT_WHITE);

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
        if (!client->connect(target.address, false, true, false)) {
          cleanupClient();
          marauder::BlerpProbeFacts facts;
          facts.connected = false;
          concludeProbe(facts);
        }
        break;
      }

      if (conn_ok) {
        int rc = ble_gap_security_initiate(client->getConnHandle());
        Serial.print(F("BLERP: security request sent rc="));
        Serial.println(rc);
        state = BlerpState::OBSERVING;
        state_start_ms = currentTime;
        last_poll_ms = 0;
      } else if (conn_failed) {
        Serial.print(F("BLERP: connect failed rc="));
        Serial.println(conn_fail_reason);
        cleanupClient();
        marauder::BlerpProbeFacts facts;
        facts.connected = false;
        concludeProbe(facts);
      } else if (currentTime - state_start_ms > BLERP_CONNECT_TIMEOUT_MS) {
        Serial.println(F("BLERP: connect timeout"));
        client->disconnect();
        cleanupClient();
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
  if (state == BlerpState::IDLE)
    return;

  cleanupClient();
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
    NimBLEDevice::deleteClient(client);
    client = nullptr;
  }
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
  const BlerpTarget& target = targets[target_index];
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

  #ifdef HAS_SCREEN
    uint16_t verdict_color = TFT_GREEN;
    if (conclusion.verdict == marauder::BlerpVerdict::RED)
      verdict_color = TFT_RED;
    else if (conclusion.verdict == marauder::BlerpVerdict::AMBER)
      verdict_color = TFT_YELLOW;
    else if (conclusion.verdict == marauder::BlerpVerdict::SKIP)
      verdict_color = TFT_DARKGREY;
    showStatus(blerpDisplayName(target.name) + " => " +
                 marauder::blerpVerdictName(conclusion.verdict),
               verdict_color);
    showCounters();
  #endif

  if (facts.connected && !disconnected)
    client->disconnect();
  cleanupClient();

  state = BlerpState::GAP;
  state_start_ms = millis();
}

void BlerpChecker::advanceTarget(uint32_t currentTime) {
  target_index++;
  if (target_index >= target_count) {
    printSummary();
    state = BlerpState::DONE;
  } else {
    state = BlerpState::CONNECTING;
    state_start_ms = currentTime;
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
    showStatus("Done R:" + String((int)red_count) + " A:" +
                     String((int)amber_count) + " G:" + String((int)green_count),
               red_count > 0 ? TFT_RED : TFT_GREEN);
  #endif
}

void BlerpChecker::showStatus(const String& text, uint16_t color) {
  #ifdef HAS_SCREEN
    display_obj.tft.setTextColor(color, TFT_BLACK);
    display_obj.showCenterText(text.c_str(), TFT_HEIGHT / 2);
  #endif
}

void BlerpChecker::showCounters() {
  #ifdef HAS_SCREEN
    display_obj.tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    String counters = "R:" + String((int)red_count) +
                      " A:" + String((int)amber_count) +
                      " G:" + String((int)green_count) +
                      " S:" + String((int)skip_count);
    display_obj.showCenterText(counters.c_str(), (TFT_HEIGHT / 2) + 30);
  #endif
}

#endif  // HAS_BT
