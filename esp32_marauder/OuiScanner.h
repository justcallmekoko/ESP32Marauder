#pragma once
// OUI Scanner: pick a .csv of OUIs from the SD card (SD:/OUI), then sniff WiFi + Bluetooth and flag every device
// whose MAC prefix is in that list. Matches are stored the way regular Marauder scans store them (APs ->
// access_points, clients -> stations linked to their AP, BLE -> ble_devices). Modeled on the Dominion OUI scanner.
//
// Nothing here runs or allocates at boot: the working state (about 5.6 KB) is allocated the first time a scan starts.
#include "configs.h"
#include "OuiCore.h"
#include <Arduino.h>
#include <LinkedList.h>

class OuiScanner {
  public:
    String csv_path = "";
    String csv_name = "";
    bool running = false;
    int  csv_error = 0;            // 0 ok, -1 no csv chosen, -2 csv can't be opened, -3 out of memory

    bool hasCsv() const { return csv_path.length() > 0; }
    // .csv files (case-insensitive) in SD:/OUI and the SD root. Returns full paths, /OUI first.
    void listCsvFiles(LinkedList<String>* out);
    // Choosing a different file forgets the OUI caches and the scanned table; choosing the same file keeps them.
    bool selectCsv(const String& path);
    bool begin(uint16_t color);                // scan start (draws the title bar). False if out of memory.
    void end() { running = false; }
    void pump(uint32_t now);                   // resolve queued OUIs against the CSV. Main-loop task only.
    void render(uint32_t now, uint16_t color); // live list on the TFT
    void clearSeen();

    // Used by the sniffer callbacks. All are no-ops until begin() has allocated the state.
    size_t analyze(const uint8_t* frame, size_t len, oui::FrameInfo* out);
    bool   matchBle(const uint8_t mac[6], char org[oui::kOrgLen]);
    void   note(uint8_t kind, const uint8_t mac[6], int rssi, uint8_t channel, const char* name, const char* org, uint32_t now);

  private:
    struct State { oui::Matcher matcher; oui::SeenList seen; };
    State* st = nullptr;
    uint32_t last_resolve_ms = 0, last_draw_ms = 0;
    void drawHeader(uint16_t color);
};

extern OuiScanner oui_scan_obj;
