#pragma once

#ifndef Buffer_h
#define Buffer_h

#include "Arduino.h"
#include "FS.h"
#include "settings.h"
#include "esp_wifi_types.h"
#include "configs.h"

//#define BUF_SIZE 3 * 1024 // Had to reduce buffer size to save RAM. GG @spacehuhn
//#define SNAP_LEN 2324 // max len of each recieved packet

//extern bool useSD;

extern Settings settings_obj;

class Buffer {
  public:
    Buffer();
    void pcapOpen(const char* file_name, fs::FS* fs, bool serial);
    // dated=false keeps the plain name_0 form, for list files that are
    // deleted and rewritten under a fixed name (APs, SSIDs, Airtags).
    void logOpen(const char* file_name, fs::FS* fs, bool serial, bool dated = true);
    void gpxOpen(const char* file_name, fs::FS* fs, bool serial);
    void append(wifi_promiscuous_pkt_t *packet, int len);
    void append(String log);
    void save();
    String getFileName();
    bool isLoggingToStorage() const { return fs && writing && !storageError; }
    bool hasStorageError() const { return storageError; }
    void setDirectory(const char* path);
  private:
    void createFile(const char* name, bool is_pcap, bool is_gpx = false, bool dated = true);
    void open(bool is_pcap);
    void openFile(const char* file_name, fs::FS* fs, bool serial, bool is_pcap, bool is_gpx = false, bool dated = true);
    void add(const uint8_t* buf, uint32_t len, bool is_pcap);
    void write(int32_t n);
    void write(uint32_t n);
    void write(uint16_t n);
    void write(const uint8_t* buf, uint32_t len);
    bool writeUnlocked(const uint8_t* buf, uint32_t len);
    bool saveSerial(const uint8_t* data, uint32_t len);

    uint8_t* bufA;
    uint8_t* bufB;

    uint32_t bufSizeA = 0;
    uint32_t bufSizeB = 0;

    bool writing = false; // acceppting writes to buffer
    bool useA = true; // writing to bufA or bufB
    bool saving = false; // currently saving onto the SD card
    portMUX_TYPE bufferMux = portMUX_INITIALIZER_UNLOCKED;

    String fileName = "/0.pcap";
    const char* directory = NULL;
    File file;
    fs::FS* fs;
    bool serial;
    bool storageError = false;
};

#endif
