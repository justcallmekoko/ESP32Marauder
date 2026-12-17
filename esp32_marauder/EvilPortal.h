#pragma once

#ifndef EvilPortal_h
#define EvilPortal_h

#include "ESPAsyncWebServer.h"
#include <AsyncTCP.h>
#include <DNSServer.h>
#include <WiFi.h>

#include "configs.h"
#include "settings.h"
#ifdef HAS_SCREEN
  #include "Display.h"
  #include <LinkedList.h>
#endif
#include "SDInterface.h"
#include "Buffer.h"
#include "lang_var.h"

extern Settings settings_obj;
extern SDInterface sd_obj;
#ifdef HAS_SCREEN
  extern Display display_obj;
#endif
extern Buffer buffer_obj; 

#define WAITING 0
#define GOOD 1
#define BAD 2

#define SET_HTML_CMD "sethtml="
#define SET_AP_CMD "setap="
#define RESET_CMD "reset"
#define START_CMD "start"
#define ACK_CMD "ack"
#define MAX_AP_NAME_SIZE 32
#define WIFI_SCAN_EVIL_PORTAL 30

extern char apName[MAX_AP_NAME_SIZE];

extern char* index_html;

struct ssid {
  String essid;
  uint8_t channel;
  uint8_t bssid[6];
  bool selected;
};

struct AccessPoint {
  String essid;
  uint8_t channel;
  uint8_t bssid[6];
  bool selected;
  uint8_t attack_scope = 0;
 // LinkedList<char>* beacon;
  char beacon[2];
  int8_t rssi;
  LinkedList<uint16_t>* stations;
  uint16_t packets;
  uint8_t sec;
  bool wps;
  String man;
  bool has_msg_1;
  bool has_msg_2;
  bool has_msg_3;
  bool has_msg_4;
  uint32_t last_seen_ms;
  // Cookie Guzzler (SAE muted-peer) per-AP audit state
  uint32_t guz_tx = 0;        // SAE Commits we sent to this AP
  uint32_t guz_rx = 0;        // AP SAE frames observed (retransmissions)
  uint8_t guz_src[6] = {0};   // current spoofed STA MAC for this AP
  uint8_t guz_burst = 0;      // commits sent from current spoofed MAC
  uint32_t guz_last_ms = 0;   // last commit timestamp for this AP
};

class CaptiveRequestHandler : public AsyncWebHandler {
public:
  CaptiveRequestHandler() {}
  virtual ~CaptiveRequestHandler() {}

  bool canHandle(AsyncWebServerRequest *request) { return true; }

  void handleRequest(AsyncWebServerRequest *request) {
    request->send(200, "text/html", index_html ? index_html : "");
  }
};

class EvilPortal {

  private:
    bool runServer;
    bool name_received;
    bool password_received;

    String user_name;
    String password;

    bool has_html;

    DNSServer dnsServer;

    void (*resetFunction)(void) = 0;

    bool setHtml();
    bool setAP(LinkedList<ssid>* ssids, LinkedList<AccessPoint>* access_points);
    void setupServer();
    void startPortal();
    void startAP();
    void sendToDisplay(String msg);

  public:
    int ap_index = -1;

    String target_html_name = "index.html";
    uint8_t selected_html_index = 0;

    bool using_serial_html;
    bool has_ap;

    LinkedList<String>* html_files;

    void cleanup();
    String get_user_name();
    String get_password();
    bool setAP(String essid);
    bool setAPFromConfig();
    void setup();
    bool begin(LinkedList<ssid>* ssids, LinkedList<AccessPoint>* access_points);
    void main(uint8_t scan_mode);
    void setHtmlFromSerial();

};

#endif
