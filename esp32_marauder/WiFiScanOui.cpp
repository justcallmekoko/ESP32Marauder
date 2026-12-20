// WiFiScan side of the OUI Scanner: starting the scan, and storing matches the way regular Marauder scans do.
#include "WiFiScan.h"
#include "OuiScanner.h"
#include "utils.h"
#include "MemoryGuard.h"
#include "IBeacon.h"

extern LinkedList<AccessPoint>* access_points;
extern LinkedList<Station>* stations;
extern LinkedList<BleDevice>* ble_devices;
extern Buffer buffer_obj;
#ifdef HAS_SCREEN
  extern Display display_obj;
#endif

void WiFiScan::ouiSnifferCallback(void* buf, wifi_promiscuous_pkt_type_t type) {
  extern WiFiScan wifi_scan_obj;
  if (!buf || (type != WIFI_PKT_MGMT && type != WIFI_PKT_DATA && type != WIFI_PKT_CTRL)) return;
  const wifi_promiscuous_pkt_t* p = (const wifi_promiscuous_pkt_t*)buf;
  size_t len = p->rx_ctrl.sig_len;
  if (len >= 4) len -= 4;                                       // FCS
  wifi_scan_obj.ouiHandleWifiFrame(p, len);
}

void WiFiScan::RunOuiScan(uint8_t scan_mode, uint16_t color) {
  startPcap("oui");
  this->setLEDMode(MODE_SNIFF);

  #ifdef HAS_BT
    RunBluetoothScan(scan_mode, color);                         // NimBLE init + callbacks, same path as MAC Monitor
  #endif

  #ifdef HAS_SCREEN
    this->setupScanDisplayArea(TFT_BLACK, color);
    display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
  #endif
  if (!oui_scan_obj.begin(color)) {
    #ifdef HAS_SCREEN
      display_obj.tft.drawString("Out of memory", 2, 40, 2);
    #endif
    return;                                                     // radio stays off; any press leaves the scan
  }

  esp_wifi_init(&cfg2);
  #ifdef HAS_IDF_3
    esp_wifi_set_country(&country);
    esp_event_loop_create_default();
  #endif
  this->setWiFiMode(WIFI_MODE_NULL, ouiSnifferCallback);
  // Marauder's default filter is MGMT|DATA. The scanner also wants control frames (RTS, BlockAck, PS-Poll...).
  const wifi_promiscuous_filter_t oui_filt = {.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA | WIFI_PROMIS_FILTER_MASK_CTRL};
  esp_wifi_set_promiscuous_filter(&oui_filt);
  this->changeChannel(this->set_channel);
  this->wifi_initialized = true;
  initTime = millis();
}

// Called from WiFiScan::main(): alternate BLE window / WiFi channel hop (same cadence as MAC Monitor), then
// resolve queued OUIs and redraw.
void WiFiScan::ouiMain(uint32_t currentTime) {
  if (currentTime - initTime >= this->channel_hop_delay * HOP_DELAY) {
    initTime = millis();
    #ifdef HAS_BT
      if (this->ble_scanning) {
        pBLEScan->stop();
        pBLEScan->clearResults();
        this->ble_scanning = false;
      }
      else if (WiFi.scanComplete() != WIFI_SCAN_RUNNING) {
        pBLEScan->start(0, scanCompleteCB, false);
        this->ble_scanning = true;
        return;
      }
    #endif
    channelHop();
  }
  oui_scan_obj.pump(currentTime);
  oui_scan_obj.render(currentTime, TFT_CYAN);
}

// ------------------------------------------------------------------------------------------ WiFi
static int findAP(const uint8_t bssid[6]) {
  for (int i = 0; i < access_points->size(); i++)
    if (!memcmp(access_points->get(i).bssid, bssid, 6)) return i;
  return -1;
}

// New AP entry, the same fields a regular AP scan fills in. essid may be empty (AP only known from a client frame).
static bool addAP(const uint8_t bssid[6], const String& essid, uint8_t channel, int8_t rssi, uint8_t sec, const char beacon[2], const String& man) {
  if (!marauder::RuntimeMemoryGuard::instance().allow(sizeof(AccessPoint) + sizeof(LinkedList<uint16_t>) + 128)) return false;
  AccessPoint ap;
  ap.essid = essid.length() ? essid : macToString(bssid);
  ap.channel = channel;
  memcpy(ap.bssid, bssid, 6);
  ap.selected = false;
  ap.stations = new LinkedList<uint16_t>();
  ap.has_msg_1 = ap.has_msg_2 = ap.has_msg_3 = ap.has_msg_4 = false;
  ap.beacon[0] = beacon ? beacon[0] : 0;
  ap.beacon[1] = beacon ? beacon[1] : 0;
  ap.rssi = rssi;
  ap.sec = sec;
  ap.wps = false;
  ap.packets = 0;
  ap.man = man;
  ap.last_seen_ms = millis();
  if (!marauder::memoryGuardedAdd(access_points, ap)) { delete ap.stations; return false; }
  return true;
}

void WiFiScan::ouiHandleWifiFrame(const wifi_promiscuous_pkt_t* p, size_t len) {
  oui::FrameInfo fi;
  if (!oui_scan_obj.analyze(p->payload, len, &fi)) return;

  const uint8_t* f = p->payload;
  const int8_t rssi = (int8_t)(p->rx_ctrl.rssi < -127 ? -127 : p->rx_ctrl.rssi > 0 ? 0 : p->rx_ctrl.rssi);
  const uint8_t channel = p->rx_ctrl.channel;
  const uint32_t now = millis();
  const bool is_beacon = fi.type == 0 && (fi.subtype == 8 || fi.subtype == 5) && len >= 38;   // beacon / probe response

  // SSID + security, only a beacon / probe response carries them
  String essid = "";
  uint8_t sec = WIFI_SECURITY_UNKNOWN;
  if (is_beacon) {
    if (f[36] == 0 && f[37] > 0 && f[37] <= 32 && (size_t)(38 + f[37]) <= len)
      for (int i = 0; i < f[37]; i++) essid.concat((char)f[38 + i]);
    sec = this->getSecurityType(f, len);
  }

  bool saved_frame = false;
  for (size_t i = 0; i < fi.n; i++) {
    const oui::Cand& c = fi.c[i];
    if (!c.matched) continue;
    const bool is_ap = c.ap_only || (fi.has_bssid && !memcmp(c.mac, fi.bssid, 6));
    const int rssi_direct = c.direct ? rssi : -200;             // only a frame the device sent says anything about its RSSI

    if (is_ap) {
      int idx = findAP(c.mac);
      const bool this_is_its_beacon = is_beacon && !memcmp(c.mac, f + 10, 6);
      if (idx >= 0) {
        AccessPoint ap = access_points->get(idx);
        if (c.direct) { ap.rssi = rssi; ap.channel = channel; ap.last_seen_ms = now; }
        if (!ap.man.length()) ap.man = c.org;
        // upgrade an AP that was first only known from a client frame once its beacon shows up
        if (this_is_its_beacon && essid.length() && ap.essid == macToString(ap.bssid)) {
          ap.essid = essid; ap.sec = sec; ap.beacon[0] = f[34]; ap.beacon[1] = f[35];
        }
        access_points->set(idx, ap);
      } else {
        const char cap[2] = {(char)(len >= 36 ? f[34] : 0), (char)(len >= 36 ? f[35] : 0)};
        if (this_is_its_beacon) addAP(c.mac, essid, channel, rssi, sec, cap, String(c.org));
        else                    addAP(c.mac, "", channel, c.direct ? rssi : -127, WIFI_SECURITY_UNKNOWN, nullptr, String(c.org));
      }
      oui_scan_obj.note(oui::KIND_AP, c.mac, rssi_direct, channel, essid.c_str(), c.org, now);
    }
    else {
      // client. Station entries need an AP to hang off, so link to the frame's BSSID (adding it if we haven't seen it)
      int ap_idx = -1;
      if (fi.has_bssid && !(fi.bssid[0] & 1) && (fi.bssid[0] | fi.bssid[1] | fi.bssid[2] | fi.bssid[3] | fi.bssid[4] | fi.bssid[5])) {
        ap_idx = findAP(fi.bssid);
        if (ap_idx < 0 && addAP(fi.bssid, "", channel, -127, WIFI_SECURITY_UNKNOWN, nullptr, String("")))
          ap_idx = access_points->size() - 1;
      }
      if (ap_idx >= 0) {
        int sta_idx = -1;
        for (int s = 0; s < stations->size(); s++)
          if (!memcmp(stations->get(s).mac, c.mac, 6)) { sta_idx = s; break; }
        if (sta_idx >= 0) {
          Station sta = stations->get(sta_idx);
          sta.last_seen_ms = now;
          stations->set(sta_idx, sta);
        } else if (this->checkMem(sizeof(Station) + 64)) {
          Station sta = {};
          memcpy(sta.mac, c.mac, 6);
          sta.selected = false;
          sta.packets = 0;
          sta.ap = (uint16_t)ap_idx;
          sta.last_seen_ms = now;
          if (marauder::memoryGuardedAdd(stations, sta)) {
            AccessPoint ap = access_points->get(ap_idx);
            marauder::memoryGuardedAdd(ap.stations, (uint16_t)(stations->size() - 1));
            access_points->set(ap_idx, ap);
          }
        }
      }
      oui_scan_obj.note(oui::KIND_STA, c.mac, rssi_direct, channel, "", c.org, now);
    }
    saved_frame = true;
  }
  if (saved_frame) buffer_obj.append((wifi_promiscuous_pkt_t*)p, (int)len);
}

// -------------------------------------------------------------------------------------- Bluetooth
#ifdef HAS_BT
// Same device record a regular "BT Sniff" builds, but only for public addresses whose OUI is in the CSV.
void WiFiScan::ouiHandleBle(MarauderBLEAdvertisedDevice* adv, const uint8_t mac[6], int rssi, const String& mac_str,
                            const String& name, int name_length, const uint8_t* payload, size_t len) {
  if (adv->getAddress().getType() != 0) return;                  // random addresses have no vendor prefix
  char org[oui::kOrgLen];
  if (!oui_scan_obj.matchBle(mac, org)) return;           // unknown OUIs are queued for the main loop

  BleDevice ble_device;
  const bool is_ibeacon = marauder::parseIBeacon(payload, len, ble_device.ibeacon);
  ble_device.is_ibeacon = is_ibeacon;
  ble_device.device_type = is_ibeacon ? "iBeacon" : this->classifyBLEDevice(adv);
  if (is_ibeacon)
    ble_device.name = "iBeacon " + String(ble_device.ibeacon.major) + ":" + String(ble_device.ibeacon.minor);
  else if (name_length > 0)
    ble_device.name = name;
  else
    ble_device.name = mac_str;
  ble_device.rssi = rssi;
  ble_device.last_seen_ms = millis();
  memcpy(ble_device.mac, mac, 6);
  this->retainBLEFoxHuntSubtype(adv, ble_device);

  const int existing = this->seenBLEDevice(ble_device);
  if (existing >= 0) {
    ble_device.selected = ble_devices->get(existing).selected;
    ble_device.blerp_level = ble_devices->get(existing).blerp_level;
    ble_device.name = ble_devices->get(existing).name;
    memcpy(ble_device.mac, ble_devices->get(existing).mac, 6);
    ble_devices->set(existing, ble_device);
  } else {
    this->retainBLEDevice(ble_device);
  }
  oui_scan_obj.note(oui::KIND_BLE, mac, rssi, 0, ble_device.name.c_str(), org, millis());
}
#endif
