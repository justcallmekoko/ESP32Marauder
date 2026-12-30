#include <cstring>

namespace {
void copyIfPresent(char* destination, size_t destinationSize,
                   const char* source, bool present) {
  if (!present) return;
  std::strncpy(destination, source, destinationSize - 1);
  destination[destinationSize - 1] = '\0';
}

#ifdef HAS_SD
String remoteIdXmlEscape(String value) {
  value.replace("&", "&amp;");
  value.replace("<", "&lt;");
  value.replace(">", "&gt;");
  value.replace("\"", "&quot;");
  value.replace("'", "&apos;");
  return value;
}
#endif

void updateKnownRemoteIdObservation(RemoteIdRecord& record,
                                    const uint8_t mac[6],
                                    RemoteIdTransport transport,
                                    int8_t rssi, uint32_t now) {
  memcpy(record.mac, mac, sizeof(record.mac));
  record.transportMask |= static_cast<uint8_t>(transport);
  record.rssi = rssi;
  if (record.isLost) {
    record.isLost = false;
    ++record.reacquiredCount;
    record.lastReacquiredMs = now;
  }
  record.lastSeenMs = now;
  ++record.packetCount;
  if (record.rateWindowStartedMs == 0) record.rateWindowStartedMs = now;
  ++record.rateWindowPackets;
  const uint32_t elapsed = now - record.rateWindowStartedMs;
  if (elapsed >= 1000) {
    record.packetRateHz = record.rateWindowPackets * 1000.0f /
                          static_cast<float>(elapsed);
    record.rateWindowStartedMs = now;
    record.rateWindowPackets = 0;
  }
}
}

void WiFiScan::mergeRemoteIdRecord(RemoteIdRecord& destination,
                                   const RemoteIdRecord& source) {
  const bool acceptUasId = source.hasUasId &&
      remoteIdShouldReplaceBasicId(destination.idType, destination.hasUasId,
                                   source.idType);
  copyIfPresent(destination.uasId, sizeof(destination.uasId), source.uasId,
                acceptUasId);
  copyIfPresent(destination.operatorId, sizeof(destination.operatorId),
                source.operatorId, source.hasOperatorId);
  copyIfPresent(destination.description, sizeof(destination.description),
                source.description, source.hasDescription);
  if (acceptUasId) {
    destination.hasUasId = true;
    destination.idType = source.idType;
    destination.uaType = source.uaType;
  }
  if (source.hasOperatorId) destination.hasOperatorId = true;
  if (source.hasDescription) destination.hasDescription = true;
  if (source.hasLocation) {
    if (!destination.hasLocation && source.historyCount != 0) {
      memcpy(destination.history, source.history, sizeof(destination.history));
      destination.historyCount = source.historyCount;
    }
    remoteIdUpdateLocation(destination, source.latitudeE7, source.longitudeE7);
    destination.altitudeGeoM = source.altitudeGeoM;
    destination.altitudePressureM = source.altitudePressureM;
    destination.heightM = source.heightM;
    destination.horizontalSpeedMps = source.horizontalSpeedMps;
    destination.verticalSpeedMps = source.verticalSpeedMps;
    destination.directionDeg = source.directionDeg;
    destination.operationalStatus = source.operationalStatus;
    destination.horizontalAccuracy = source.horizontalAccuracy;
    destination.verticalAccuracy = source.verticalAccuracy;
    destination.speedAccuracy = source.speedAccuracy;
    destination.locationTimestampDeciseconds =
        source.locationTimestampDeciseconds;
    destination.heightIsAboveGround = source.heightIsAboveGround;
    destination.directionValid = source.directionValid;
    destination.horizontalSpeedValid = source.horizontalSpeedValid;
    destination.verticalSpeedValid = source.verticalSpeedValid;
    destination.altitudePressureValid = source.altitudePressureValid;
    destination.altitudeGeoValid = source.altitudeGeoValid;
    destination.heightValid = source.heightValid;
    destination.locationTimestampValid = source.locationTimestampValid;
  }
  if (source.hasAuthentication) {
    destination.hasAuthentication = true;
    destination.authenticationType = source.authenticationType;
    destination.authenticationPage = source.authenticationPage;
    destination.authenticationLastPage = source.authenticationLastPage;
    destination.authenticationLength = source.authenticationLength;
    destination.authenticationTimestamp = source.authenticationTimestamp;
  }
  if (source.hasOperatorLocation) {
    destination.hasOperatorLocation = true;
    destination.operatorLatitudeE7 = source.operatorLatitudeE7;
    destination.operatorLongitudeE7 = source.operatorLongitudeE7;
    destination.operatorLocationType = source.operatorLocationType;
    destination.classificationType = source.classificationType;
    destination.areaCount = source.areaCount;
    destination.areaRadiusM = source.areaRadiusM;
    destination.areaCeilingM = source.areaCeilingM;
    destination.areaFloorM = source.areaFloorM;
    destination.areaCeilingValid = source.areaCeilingValid;
    destination.areaFloorValid = source.areaFloorValid;
    destination.categoryEu = source.categoryEu;
    destination.classEu = source.classEu;
    destination.operatorAltitudeGeoM = source.operatorAltitudeGeoM;
    destination.operatorAltitudeValid = source.operatorAltitudeValid;
    destination.systemTimestamp = source.systemTimestamp;
  }
}

bool WiFiScan::processRemoteIdWifiFrame(const uint8_t* frame, size_t length,
                                        const uint8_t mac[6], int8_t rssi,
                                        uint8_t channel) {
  RemoteIdRecord decoded;
  RemoteIdDecodeResult result = remote_id_decoder.decodeWifiBeacon(frame, length, decoded);
  RemoteIdTransport transport = RemoteIdTransport::WifiBeacon;
  if (result != RemoteIdDecodeResult::Decoded) {
    result = remote_id_decoder.decodeWifiNan(frame, length, decoded);
    transport = RemoteIdTransport::WifiNan;
  }
  if (result != RemoteIdDecodeResult::Decoded)
    return false;

  const uint32_t now = millis();
  RemoteIdRecord snapshot;
  bool shouldLog = false;
  portENTER_CRITICAL(&remote_id_mux);
  RemoteIdRecord* record = decoded.hasUasId
      ? remote_id_store.findByUasId(decoded.uasId)
      : nullptr;
  RemoteIdRecord* provisional = remote_id_store.findByMac(mac);
  if (record == nullptr)
    record = &remote_id_store.observe(mac, transport, rssi, now);
  else {
    if (provisional != nullptr && provisional != record) {
      mergeRemoteIdRecord(*record, *provisional);
      record->transportMask |= provisional->transportMask;
      record->packetCount += provisional->packetCount;
      record->lostCount += provisional->lostCount;
      record->reacquiredCount += provisional->reacquiredCount;
      remote_id_store.eraseByMac(mac, record);
      record = remote_id_store.findByUasId(decoded.uasId);
    }
    updateKnownRemoteIdObservation(*record, mac, transport, rssi, now);
  }
  mergeRemoteIdRecord(*record, decoded);
  record->lastWifiChannel = channel;
  shouldLog = now - record->lastLoggedMs >= 1000;
  if (shouldLog) record->lastLoggedMs = now;
  snapshot = *record;
  portEXIT_CRITICAL(&remote_id_mux);
  if (shouldLog) logRemoteIdRecord(snapshot);
  return true;
}

bool WiFiScan::processRemoteIdBlePayload(const uint8_t* payload, size_t length,
                                        const uint8_t mac[6], int8_t rssi,
                                        RemoteIdTransport transport) {
  if (payload == nullptr) return false;
  size_t offset = 0;
  while (offset < length) {
    const size_t adLength = payload[offset];
    if (adLength == 0) break;
    if (offset + adLength + 1 > length) return false;
    const uint8_t adType = payload[offset + 1];
    if (adType == 0x16 && adLength >= 4) {
      RemoteIdRecord decoded;
      if (remote_id_decoder.decodeBleServiceData(payload + offset + 2,
                                                  adLength - 1, decoded) ==
          RemoteIdDecodeResult::Decoded) {
        const uint32_t now = millis();
        RemoteIdRecord snapshot;
        bool shouldLog = false;
        portENTER_CRITICAL(&remote_id_mux);
        RemoteIdRecord* record = decoded.hasUasId
            ? remote_id_store.findByUasId(decoded.uasId)
            : nullptr;
        RemoteIdRecord* provisional = remote_id_store.findByMac(mac);
        if (record == nullptr)
          record = &remote_id_store.observe(mac, transport, rssi, now);
        else {
          if (provisional != nullptr && provisional != record) {
            mergeRemoteIdRecord(*record, *provisional);
            record->transportMask |= provisional->transportMask;
            record->packetCount += provisional->packetCount;
            record->lostCount += provisional->lostCount;
            record->reacquiredCount += provisional->reacquiredCount;
            remote_id_store.eraseByMac(mac, record);
            record = remote_id_store.findByUasId(decoded.uasId);
          }
          updateKnownRemoteIdObservation(*record, mac, transport, rssi, now);
        }
        mergeRemoteIdRecord(*record, decoded);
        shouldLog = now - record->lastLoggedMs >= 1000;
        if (shouldLog) record->lastLoggedMs = now;
        snapshot = *record;
        portEXIT_CRITICAL(&remote_id_mux);
        if (shouldLog) logRemoteIdRecord(snapshot);
        return true;
      }
    }
    offset += adLength + 1;
  }
  return false;
}

void WiFiScan::remoteIdWifiCallback(void* buf, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_MGMT || buf == nullptr) return;
  extern WiFiScan wifi_scan_obj;
  wifi_promiscuous_pkt_t* packet = static_cast<wifi_promiscuous_pkt_t*>(buf);
  if (packet->rx_ctrl.channel != 6) return;
  size_t length = packet->rx_ctrl.sig_len;
  if (length >= 4) length -= 4;
  if (length < 24 || (packet->payload[0] != 0x80 && packet->payload[0] != 0xD0)) return;
  wifi_scan_obj.processRemoteIdWifiFrame(packet->payload, length,
                                        packet->payload + 10,
                                        packet->rx_ctrl.rssi,
                                        packet->rx_ctrl.channel);
}

void WiFiScan::RunRemoteIdScan(uint8_t scan_mode, uint16_t color) {
  if (scan_mode == REMOTE_ID_SCAN_ALL) {
    clearRemoteIds();
  }

  #ifdef HAS_SD
    startLog("remoteid");
    buffer_obj.append("millis,uas_id,operator_id,transport,channel,rssi,packets,packet_rate_hz,state,lost_count,reacquired_count,last_lost_ms,last_reacquired_ms,lat,lon,alt_geo,alt_geo_valid,height,height_valid,speed,speed_valid,heading,heading_valid,operator_lat,operator_lon,auth_type,auth_page,auth_last_page,auth_length,auth_timestamp\n");
    startRemoteIdGpx();
  #endif

  #ifdef HAS_SCREEN
    setupScanDisplayArea(TFT_BLACK, color);
    // Preserve the status bar at the top of the display. Clearing the entire
    // screen erases its background, while periodic status updates repaint only
    // individual fields and leave the bar looking fragmented.
    display_obj.tft.fillRect(0, STATUS_BAR_WIDTH, SCREEN_WIDTH,
                             SCREEN_HEIGHT - STATUS_BAR_WIDTH, TFT_BLACK);
    display_obj.tft.setTextWrap(false);
    display_obj.tft.setTextSize(1);
    display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
    display_obj.tft.drawCentreString(scan_mode == REMOTE_ID_SCAN_TARGET
                                        ? "Remote ID Target"
                                        : "Remote ID Scan",
                                    TFT_WIDTH / 2, 16, 2);
    #ifdef HAS_ILI9341
      display_obj.touchToExit();
    #endif
  #endif

  esp_wifi_init(&cfg2);
  #ifdef HAS_IDF_3
    esp_wifi_set_country(&country);
    esp_event_loop_create_default();
  #endif
  setWiFiMode(WIFI_MODE_NULL, remoteIdWifiCallback);
  changeChannel(6);
  wifi_initialized = true;
  Serial.println("Remote ID Wi-Fi sniffing on channel 6");

  setupRemoteIdBle();

  setLEDMode(MODE_SNIFF);
  initTime = millis();
  remote_id_last_render_ms = 0;
}

String WiFiScan::remoteIdLabel(size_t index) const {
  RemoteIdRecord snapshot;
  portENTER_CRITICAL(&remote_id_mux);
  const RemoteIdRecord* record = remote_id_store.at(index);
  if (record != nullptr) snapshot = *record;
  portEXIT_CRITICAL(&remote_id_mux);
  if (record == nullptr) return "";
  String id = screenIdentifier(
      snapshot.hasUasId ? String(snapshot.uasId) : macToString(snapshot.mac));
  String label = String(snapshot.rssi) + " " + id;
  #ifdef HAS_GPS
    if (gps_obj.getFixStatus() && snapshot.hasLocation) {
      char distance[16];
      remoteIdFormatDistanceKm(remoteIdDistanceMeters(
          gps_obj.getLatInt() * 10, gps_obj.getLonInt() * 10,
          snapshot.latitudeE7, snapshot.longitudeE7),
          distance, sizeof(distance));
      if (distance[0] != '\0') label += " " + String(distance);
    }
  #endif
  return label;
}

bool WiFiScan::selectRemoteIdTarget(size_t index) {
  portENTER_CRITICAL(&remote_id_mux);
  const RemoteIdRecord* record = remote_id_store.at(index);
  if (record == nullptr) {
    portEXIT_CRITICAL(&remote_id_mux);
    return false;
  }
  memcpy(remote_id_target_mac, record->mac, sizeof(remote_id_target_mac));
  remote_id_target_has_uas = record->hasUasId;
  memset(remote_id_target_uas, 0, sizeof(remote_id_target_uas));
  if (record->hasUasId)
    strncpy(remote_id_target_uas, record->uasId,
            sizeof(remote_id_target_uas) - 1);
  remote_id_target_selected = true;
  portEXIT_CRITICAL(&remote_id_mux);
  return true;
}

void WiFiScan::clearRemoteIds() {
  portENTER_CRITICAL(&remote_id_mux);
  remote_id_store.clear();
  remote_id_target_selected = false;
  remote_id_target_has_uas = false;
  memset(remote_id_target_uas, 0, sizeof(remote_id_target_uas));
  memset(remote_id_target_mac, 0, sizeof(remote_id_target_mac));
  portEXIT_CRITICAL(&remote_id_mux);
}

void WiFiScan::logRemoteIdRecord(const RemoteIdRecord& record) {
  const uint32_t now = millis();
  String line = String(now) + "," +
                (record.hasUasId ? String(record.uasId) : macToString(record.mac)) + "," +
                (record.hasOperatorId ? String(record.operatorId) : "") + "," +
                String(record.transportMask) + "," +
                String(record.lastWifiChannel) + "," + String(record.rssi) + "," +
                String(record.packetCount) + "," +
                String(record.packetRateHz, 1) + "," +
                String(record.isLost ? "lost" : "active") + "," +
                String(record.lostCount) + "," + String(record.reacquiredCount) + "," +
                String(record.lastLostMs) + "," + String(record.lastReacquiredMs) + "," +
                String(record.latitudeE7 / 1e7, 7) + "," +
                String(record.longitudeE7 / 1e7, 7) + "," +
                String(record.altitudeGeoM, 1) + "," + String(record.altitudeGeoValid ? 1 : 0) + "," +
                String(record.heightM, 1) + "," + String(record.heightValid ? 1 : 0) + "," +
                String(record.horizontalSpeedMps, 1) + "," + String(record.horizontalSpeedValid ? 1 : 0) + "," +
                String(record.directionDeg) + "," + String(record.directionValid ? 1 : 0) + "," +
                String(record.operatorLatitudeE7 / 1e7, 7) + "," +
                String(record.operatorLongitudeE7 / 1e7, 7) + "," +
                String(record.hasAuthentication ? record.authenticationType : 0) + "," +
                String(record.hasAuthentication ? record.authenticationPage : 0) + "," +
                String(record.hasAuthentication ? record.authenticationLastPage : 0) + "," +
                String(record.hasAuthentication ? record.authenticationLength : 0) + "," +
                String(record.hasAuthentication ? record.authenticationTimestamp : 0);
  Serial.println("RID," + line);
  #ifdef HAS_SD
    buffer_obj.append(line + "\n");
  #endif
}

#ifdef HAS_SD
void WiFiScan::startRemoteIdGpx() {
  remote_id_gpx_active = false;
  remote_id_gpx_file_name = "";
  memset(remote_id_gpx_tracks, 0, sizeof(remote_id_gpx_tracks));
  if (!sd_obj.supported || !settings_obj.loadSetting<bool>("SavePCAP")) return;
  for (uint16_t index = 0; index < 10000; ++index) {
    const String candidate = "/remoteid_" + String(index) + ".gpx";
    if (!SD.exists(candidate)) {
      remote_id_gpx_file_name = candidate;
      remote_id_gpx_session_index = index;
      break;
    }
  }
  if (remote_id_gpx_file_name.length() == 0) return;
  File file = SD.open(remote_id_gpx_file_name, FILE_WRITE);
  if (!file) return;
  file.print("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
  file.print("<gpx version=\"1.1\" creator=\"ESP32 Marauder Remote ID\" ");
  file.print("xmlns=\"http://www.topografix.com/GPX/1/1\">\n");
  file.close();
  remote_id_gpx_active = true;
  Serial.println("Remote ID GPX: " + remote_id_gpx_file_name);
}

void WiFiScan::logRemoteIdGpxPositions(uint32_t nowMs) {
  if (!remote_id_gpx_active) return;
  size_t count = 0;
  portENTER_CRITICAL(&remote_id_mux);
  for (size_t i = 0; i < remote_id_store.size() && count < REMOTE_ID_CAPACITY; ++i) {
    RemoteIdRecord* record = remote_id_store.at(i);
    if (record == nullptr || !record->hasLocation ||
        record->lastGpxRevision == record->locationRevision ||
        nowMs - record->lastGpxLoggedMs < 1000)
      continue;
    record->lastGpxLoggedMs = nowMs;
    record->lastGpxRevision = record->locationRevision;
    remote_id_snapshots[count++] = *record;
  }
  portEXIT_CRITICAL(&remote_id_mux);
  if (count == 0) return;

  for (size_t i = 0; i < count; ++i) {
    const RemoteIdRecord& record = remote_id_snapshots[i];
    size_t trackIndex = REMOTE_ID_CAPACITY;
    for (size_t track = 0; track < REMOTE_ID_CAPACITY; ++track) {
      RemoteIdGpxTrack& candidate = remote_id_gpx_tracks[track];
      if (!candidate.used) continue;
      if (remoteIdIdentityMatches(candidate.uasId, candidate.mac, record)) {
        trackIndex = track;
        if (record.hasUasId && candidate.uasId[0] == '\0') {
          strncpy(candidate.uasId, record.uasId, sizeof(candidate.uasId) - 1);
          strncpy(candidate.name, record.uasId, sizeof(candidate.name) - 1);
        }
        break;
      }
    }
    if (trackIndex == REMOTE_ID_CAPACITY) {
      for (size_t track = 0; track < REMOTE_ID_CAPACITY; ++track) {
        if (remote_id_gpx_tracks[track].used) continue;
        trackIndex = track;
        RemoteIdGpxTrack& created = remote_id_gpx_tracks[track];
        created.used = true;
        memcpy(created.mac, record.mac, sizeof(created.mac));
        if (record.hasUasId) {
          strncpy(created.uasId, record.uasId, sizeof(created.uasId) - 1);
          strncpy(created.name, record.uasId, sizeof(created.name) - 1);
        } else {
          macToString(record.mac).toCharArray(created.name, sizeof(created.name));
        }
        break;
      }
    }
    if (trackIndex == REMOTE_ID_CAPACITY) continue;

    char fragmentPath[40];
    snprintf(fragmentPath, sizeof(fragmentPath), "/remoteid_%u_%u.tmp",
             remote_id_gpx_session_index, static_cast<unsigned>(trackIndex));
    File fragment = SD.open(fragmentPath, FILE_APPEND);
    if (!fragment) continue;
    fragment.print("      <trkpt lat=\"");
    fragment.print(record.latitudeE7 / 1e7, 7);
    fragment.print("\" lon=\"");
    fragment.print(record.longitudeE7 / 1e7, 7);
    fragment.print("\">\n");
    if (record.altitudeGeoValid) {
      fragment.print("        <ele>");
      fragment.print(record.altitudeGeoM, 1);
      fragment.print("</ele>\n");
    }
    fragment.print("      </trkpt>\n");
    fragment.close();
    ++remote_id_gpx_tracks[trackIndex].pointCount;
  }
}

void WiFiScan::finishRemoteIdGpx() {
  if (!remote_id_gpx_active) return;
  File file = SD.open(remote_id_gpx_file_name, FILE_APPEND);
  if (file) {
    uint8_t copyBuffer[256];
    for (size_t trackIndex = 0; trackIndex < REMOTE_ID_CAPACITY; ++trackIndex) {
      const RemoteIdGpxTrack& track = remote_id_gpx_tracks[trackIndex];
      if (!track.used || track.pointCount == 0) continue;
      char fragmentPath[40];
      snprintf(fragmentPath, sizeof(fragmentPath), "/remoteid_%u_%u.tmp",
               remote_id_gpx_session_index, static_cast<unsigned>(trackIndex));
      File fragment = SD.open(fragmentPath, FILE_READ);
      if (!fragment) continue;
      file.print("  <trk>\n    <name>");
      file.print(remoteIdXmlEscape(String(track.name)));
      file.print("</name>\n    <desc>Remote ID device route</desc>\n    <trkseg>\n");
      while (fragment.available()) {
        const size_t bytesRead = fragment.read(copyBuffer, sizeof(copyBuffer));
        if (bytesRead == 0) break;
        file.write(copyBuffer, bytesRead);
      }
      fragment.close();
      file.print("    </trkseg>\n  </trk>\n");
      SD.remove(fragmentPath);
    }
    file.print("</gpx>\n");
    file.close();
  }
  memset(remote_id_gpx_tracks, 0, sizeof(remote_id_gpx_tracks));
  remote_id_gpx_active = false;
}
#endif

size_t WiFiScan::snapshotRemoteIds(RemoteIdRecord* records,
                                   size_t capacity) const {
  if (records == nullptr || capacity == 0) return 0;
  portENTER_CRITICAL(&remote_id_mux);
  const size_t count = std::min(capacity, remote_id_store.size());
  for (size_t i = 0; i < count; ++i) records[i] = *remote_id_store.at(i);
  portEXIT_CRITICAL(&remote_id_mux);
  return count;
}

size_t WiFiScan::remoteIdCount() const {
  portENTER_CRITICAL(&remote_id_mux);
  const size_t count = remote_id_store.size();
  portEXIT_CRITICAL(&remote_id_mux);
  return count;
}

bool WiFiScan::snapshotRemoteIdTarget(RemoteIdRecord& record) const {
  portENTER_CRITICAL(&remote_id_mux);
  const RemoteIdRecord* selected = nullptr;
  if (remote_id_target_selected) {
    selected = remote_id_target_has_uas
        ? remote_id_store.findByUasId(remote_id_target_uas)
        : remote_id_store.findByMac(remote_id_target_mac);
    if (selected == nullptr)
      selected = remote_id_store.findByMac(remote_id_target_mac);
  }
  if (selected != nullptr) record = *selected;
  portEXIT_CRITICAL(&remote_id_mux);
  return selected != nullptr;
}

void WiFiScan::renderRemoteIdGlobal() {
  #ifdef HAS_SCREEN
    const size_t recordCount =
        snapshotRemoteIds(remote_id_snapshots, REMOTE_ID_CAPACITY);
    const RemoteIdLayout layout = remoteIdLayoutForDisplay(SCREEN_WIDTH, SCREEN_HEIGHT);
    const int16_t top = 34;
    const int16_t contentHeight = SCREEN_HEIGHT - top;
    const int16_t legendHeight = layout == RemoteIdLayout::SplitListGrid ? 12 : 0;
    const int16_t listHeight = layout == RemoteIdLayout::SplitListGrid
                                   ? (contentHeight - legendHeight) / 2
                                   : contentHeight;
    display_obj.tft.fillRect(0, top, SCREEN_WIDTH, contentHeight, TFT_BLACK);
    display_obj.tft.setTextSize(1);
    display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
    display_obj.tft.setCursor(2, top + 2);
    display_obj.tft.print("RID devices: " + String(recordCount) +
                          " CH:" + String(set_channel));
    const size_t rows = layout == RemoteIdLayout::Compact ? 5 :
                        static_cast<size_t>((listHeight - 14) / 10);
    const size_t first = recordCount > rows
                             ? recordCount - rows
                             : 0;
    int16_t y = top + 13;
    for (size_t i = first; i < recordCount; ++i) {
      const RemoteIdRecord* record = &remote_id_snapshots[i];
      char transports[16];
      remoteIdFormatTransports(record->transportMask, transports,
                               sizeof(transports));
      display_obj.tft.setCursor(2, y);
      display_obj.tft.setTextColor(rssiToColor(record->rssi), TFT_BLACK);
      String id = screenIdentifier(
          record->hasUasId ? String(record->uasId) : macToString(record->mac));
      display_obj.tft.print(String(i) + ":" + String(record->rssi) +
                            " [" + String(transports) + "] " + id);
      y += 10;
    }
    if (first > 0) {
      display_obj.tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
      display_obj.tft.setCursor(SCREEN_WIDTH - 58, top + 2);
      display_obj.tft.print("+" + String(first) + " older");
    }

    if (layout == RemoteIdLayout::SplitListGrid) {
      const int16_t legendTop = top + listHeight;
      display_obj.tft.setTextColor(TFT_GREEN, TFT_BLACK);
      display_obj.tft.setCursor(3, legendTop + 1);
      display_obj.tft.print("M Marauder");
      display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
      display_obj.tft.setCursor(SCREEN_WIDTH / 2 - 30, legendTop + 1);
      display_obj.tft.print("A Aircraft");
      display_obj.tft.setTextColor(TFT_MAGENTA, TFT_BLACK);
      display_obj.tft.setCursor(SCREEN_WIDTH - 62, legendTop + 1);
      display_obj.tft.print("O Operator");
      const int16_t gridTop = legendTop + legendHeight;
      const int16_t gridHeight = SCREEN_HEIGHT - gridTop;
      display_obj.tft.drawRect(0, gridTop, SCREEN_WIDTH, gridHeight, TFT_DARKGREY);
      display_obj.tft.drawFastVLine(SCREEN_WIDTH / 2, gridTop + 2,
                                   gridHeight - 4, TFT_DARKGREY);
      display_obj.tft.drawFastHLine(2, gridTop + gridHeight / 2,
                                   SCREEN_WIDTH - 4, TFT_DARKGREY);
      display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
      display_obj.tft.setCursor(SCREEN_WIDTH / 2 - 3, gridTop + 2);
      display_obj.tft.print("N");
      #ifdef HAS_GPS
        if (gps_obj.getFixStatus()) {
          const int32_t originLat = gps_obj.getLatInt() * 10;
          const int32_t originLon = gps_obj.getLonInt() * 10;
          const float radius = remoteIdGridScaleMeters(remote_id_snapshots,
              recordCount, originLat, originLon, 50.0f);
          display_obj.tft.fillCircle(SCREEN_WIDTH / 2,
              gridTop + gridHeight / 2, 3, TFT_GREEN);
          for (size_t i = 0; i < recordCount; ++i) {
            const RemoteIdRecord* record = &remote_id_snapshots[i];
            if (record->hasLocation) {
              RemoteIdGridPoint previousTail;
              bool hasPreviousTail = false;
              for (size_t h = 0; h < record->historyCount; ++h) {
                const RemoteIdGridPoint tail = remoteIdProjectHistoryToGrid(
                    *record, record->history[h], originLat, originLon,
                    SCREEN_WIDTH, gridHeight, radius, 8);
                if (tail.visible) {
                  if (hasPreviousTail)
                    display_obj.tft.drawLine(previousTail.x,
                        gridTop + previousTail.y, tail.x,
                        gridTop + tail.y, TFT_RED);
                  previousTail = tail;
                  hasPreviousTail = true;
                }
              }
              RemoteIdGridPoint p = remoteIdProjectToGrid(record->latitudeE7,
                  record->longitudeE7, originLat, originLon,
                  SCREEN_WIDTH, gridHeight, radius, 8);
              if (hasPreviousTail && p.visible)
                display_obj.tft.drawLine(previousTail.x,
                    gridTop + previousTail.y, p.x, gridTop + p.y, TFT_RED);
              if (p.visible)
                display_obj.tft.fillCircle(p.x, gridTop + p.y, 3, TFT_CYAN);
              else if (p.offGrid)
                display_obj.tft.drawCircle(p.x, gridTop + p.y, 4, TFT_CYAN);
            }
            if (record->hasOperatorLocation) {
              RemoteIdGridPoint p = remoteIdProjectToGrid(record->operatorLatitudeE7,
                  record->operatorLongitudeE7, originLat, originLon,
                  SCREEN_WIDTH, gridHeight, radius, 8);
              if (p.visible)
                display_obj.tft.fillCircle(p.x, gridTop + p.y, 3, TFT_MAGENTA);
              else if (p.offGrid)
                display_obj.tft.drawCircle(p.x, gridTop + p.y, 4, TFT_MAGENTA);
            }
          }
          display_obj.tft.setCursor(3, SCREEN_HEIGHT - 10);
          display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
          char radiusLabel[16];
          remoteIdFormatGridRadius(radius, radiusLabel, sizeof(radiusLabel));
          display_obj.tft.print("R " + String(radiusLabel));
        } else {
          display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
          display_obj.tft.drawCentreString("NO GPS FIX", SCREEN_WIDTH / 2,
                                           gridTop + gridHeight / 2 - 4, 1);
        }
      #else
        display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
        display_obj.tft.drawCentreString("GPS UNAVAILABLE", SCREEN_WIDTH / 2,
                                         gridTop + gridHeight / 2 - 4, 1);
      #endif
    }
  #endif
}

void WiFiScan::renderRemoteIdTarget() {
  RemoteIdRecord snapshot;
  if (!snapshotRemoteIdTarget(snapshot)) return;
  const RemoteIdRecord* record = &snapshot;
  #ifdef HAS_SCREEN
    display_obj.tft.fillRect(0, 34, SCREEN_WIDTH, SCREEN_HEIGHT - 34, TFT_BLACK);
    display_obj.tft.setTextSize(1);
    display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
    int16_t y = 36;
    auto line = [&](const String& value, uint16_t color = TFT_WHITE) {
      display_obj.tft.setCursor(2, y);
      display_obj.tft.setTextColor(color, TFT_BLACK);
      display_obj.tft.print(value);
      y += 11;
    };
    line(record->hasUasId ? "ID " + screenIdentifier(String(record->uasId))
                          : "MAC " + screenIdentifier(macToString(record->mac)), TFT_CYAN);
    if (record->hasOperatorId)
      line("OP " + screenIdentifier(String(record->operatorId)), TFT_MAGENTA);
    if (record->hasDescription) line("DESC " + String(record->description));
    char transports[16];
    remoteIdFormatTransports(record->transportMask, transports,
                             sizeof(transports));
    line("TRANSPORT: " + String(transports), TFT_CYAN);
    line("RSSI " + String(record->rssi) + "  AGE " +
         String((millis() - record->lastSeenMs) / 1000) + "s");
    if (record->isLost)
      line("STATUS LOST  RATE " + String(record->packetRateHz, 1) + "/s", TFT_RED);
    else if (record->lastReacquiredMs != 0 &&
             millis() - record->lastReacquiredMs < 10000)
      line("STATUS REACQUIRED  " + String(record->packetRateHz, 1) + "/s", TFT_YELLOW);
    else
      line("PKT " + String(record->packetCount) + " " +
           String(record->packetRateHz, 1) + "/s CH " +
           String(record->lastWifiChannel), TFT_GREEN);
    if (record->hasLocation) {
      line("LAT " + String(record->latitudeE7 / 1e7, 7));
      line("LON " + String(record->longitudeE7 / 1e7, 7));
      String altitude = record->altitudeGeoValid
          ? String(record->altitudeGeoM, 1) + "m" : "N/A";
      String height = record->heightValid
          ? String(record->heightM, 1) + "m" : "N/A";
      line("ALT " + altitude + "  H " + height);
      String speed = record->horizontalSpeedValid
          ? String(record->horizontalSpeedMps, 1) + "m/s" : "N/A";
      String heading = record->directionValid
          ? String(record->directionDeg) : "N/A";
      line("SPD " + speed + "  HDG " + heading);
    }
    if (record->hasAuthentication)
      line("AUTH " + String(record->authenticationType) + " PAGE " +
           String(record->authenticationPage) + "/" +
           String(record->authenticationLastPage), TFT_YELLOW);
    if (record->hasOperatorLocation) {
      line("OPLAT " + String(record->operatorLatitudeE7 / 1e7, 7), TFT_MAGENTA);
      line("OPLON " + String(record->operatorLongitudeE7 / 1e7, 7), TFT_MAGENTA);
    }
    #ifdef HAS_GPS
      if (gps_obj.getFixStatus() && record->hasLocation) {
        const float distance = remoteIdDistanceMeters(gps_obj.getLatInt() * 10,
            gps_obj.getLonInt() * 10, record->latitudeE7, record->longitudeE7);
        const float bearing = remoteIdBearingDegrees(gps_obj.getLatInt() * 10,
            gps_obj.getLonInt() * 10, record->latitudeE7, record->longitudeE7);
        line("RANGE " + String(distance, 0) + "m  BRG " + String(bearing, 0), TFT_GREEN);
      }
    #endif
  #endif
}

// ============================================================================
// Fake Remote ID broadcast (screen-based feature, WIFI_ATTACK_RID_BROADCAST)
//
// Touch the map to drop fake drone orbit centers; Z-/Z+ change the map scale,
// +1/+5 spawn random drones inside the current view, DEL removes the newest,
// TX toggles transmitting. Everything except the placed lat/lon (identity,
// MAC, altitude, orbit radius/period, telemetry) is randomized. Beacon
// layout matches RemoteIdTransmitter.h and is verified round-trip against
// RemoteIdDecoder by test/test_rid_transmitter.
// ============================================================================
#if defined(HAS_RID_BROADCAST_CONTROLS)
namespace {
#if defined(HAS_TOUCH) && !defined(HAS_FACES_KEYBOARD)
constexpr bool kRidTxTouch = true;
#else
constexpr bool kRidTxTouch = false;
#endif
constexpr uint8_t kRidTxButtonCount = 7;
constexpr int16_t kRidTxButtonTop = 36;
constexpr int16_t kRidTxButtonHeight = 26;
constexpr int16_t kRidTxInfoY = kRidTxTouch ? 94 : 38;
constexpr int16_t kRidTxGridTop = kRidTxTouch ? 107 : 49;
constexpr int16_t kRidTxFooter = kRidTxTouch ? 28 : 32;
constexpr float kRidTxZoomLadder[6] = {50.0f, 100.0f, 200.0f, 400.0f,
                                       800.0f, 1600.0f};
constexpr size_t kRidTxZoomSteps = sizeof(kRidTxZoomLadder) / sizeof(kRidTxZoomLadder[0]);
constexpr uint32_t kRidTxCycleMs = 1000;
constexpr uint32_t kRidTxRenderMs = 500;
constexpr uint32_t kRidTxButtonDebounceMs = 250;
constexpr uint32_t kRidTxPlaceDebounceMs = 200;

uint32_t ridtxDeviceRng(void) {
  static uint32_t state = static_cast<uint32_t>(micros()) ^
                          static_cast<uint32_t>(random(0, INT32_MAX)) ^
                          0x9E3779B9u;
  state ^= state << 13;
  state ^= state >> 17;
  state ^= state << 5;
  return state;
}

float ridTxZoomNeighbors(float radius, int direction) {
  // direction > 0 zooms in (smaller radius), < 0 zooms out.
  if (direction > 0) {
    for (size_t i = kRidTxZoomSteps; i > 0; --i)
      if (kRidTxZoomLadder[i - 1] < radius - 1.0f) return kRidTxZoomLadder[i - 1];
    return kRidTxZoomLadder[0];
  }
  for (size_t i = 0; i < kRidTxZoomSteps; ++i)
    if (kRidTxZoomLadder[i] > radius + 1.0f) return kRidTxZoomLadder[i];
  return kRidTxZoomLadder[kRidTxZoomSteps - 1];
}

bool ridTxGpsOrigin(int32_t& lat_e7, int32_t& lon_e7) {
  #ifdef HAS_GPS
    if (!gps_obj.getFixStatus()) return false;
    lat_e7 = gps_obj.getLatInt() * 10;
    lon_e7 = gps_obj.getLonInt() * 10;
    return true;
  #else
    return false;
  #endif
}
}  // namespace

void WiFiScan::drawRemoteIdBroadcastButtons() {
  if (!kRidTxTouch) return;
  const int16_t button_width = SCREEN_WIDTH / 4;
  const char* labels[kRidTxButtonCount] = {"Exit", "Zoom -", "Zoom +", "Add 1",
                                          "Add 5", "Delete", rid_tx_enabled ? "TX ON" : "TX OFF"};
  display_obj.tft.setFreeFont(NULL);
  display_obj.tft.setTextFont(1);
  display_obj.tft.setTextSize(1);
  const uint8_t datum = display_obj.tft.getTextDatum();
  display_obj.tft.setTextDatum(MC_DATUM);
  display_obj.tft.setTextPadding(0);
  for (uint8_t i = 0; i < kRidTxButtonCount; ++i) {
    const int16_t left = (i % 4) * button_width + 1;
    const int16_t top = kRidTxButtonTop + (i / 4) * 28;
    const uint16_t color = i == 6 ? (rid_tx_enabled ? TFT_GREEN : TFT_RED) : TFT_WHITE;
    display_obj.tft.fillRect(left, top, button_width - 2, kRidTxButtonHeight, TFT_DARKGREY);
    display_obj.tft.setTextColor(color, TFT_DARKGREY);
    display_obj.tft.drawString(labels[i], left + (button_width - 2) / 2,
                              top + kRidTxButtonHeight / 2, 1);
  }
  display_obj.tft.setTextDatum(datum);
}

void WiFiScan::renderRemoteIdBroadcast() {
  // Compose the changing area off-screen. Never clear the visible controls.
  TFT_eSprite frame(&display_obj.tft);
  frame.setColorDepth(8);
  if (frame.createSprite(SCREEN_WIDTH, SCREEN_HEIGHT) == nullptr) return;
  frame.fillSprite(TFT_BLACK);
  frame.setTextFont(1);
  frame.setTextSize(1);
  frame.setTextWrap(false);
  const int16_t grid_height = SCREEN_HEIGHT - kRidTxGridTop - kRidTxFooter;
  frame.drawRect(0, kRidTxGridTop, SCREEN_WIDTH, grid_height, TFT_DARKGREY);
  frame.drawFastVLine(SCREEN_WIDTH / 2, kRidTxGridTop + 2,
                                grid_height - 4, TFT_DARKGREY);
  frame.drawFastHLine(2, kRidTxGridTop + grid_height / 2,
                                SCREEN_WIDTH - 4, TFT_DARKGREY);
  frame.setTextColor(TFT_WHITE, TFT_BLACK);
  frame.setCursor(SCREEN_WIDTH / 2 - 3, kRidTxGridTop + 2);
  frame.print("N");

  int32_t origin_lat_e7 = 0;
  int32_t origin_lon_e7 = 0;
  const bool have_fix = ridTxGpsOrigin(origin_lat_e7, origin_lon_e7);

  if (!kRidTxTouch) {
    const char* actions[] = {"Exit", "Zoom out", "Zoom in", "Add 1 dot", "Add 5 dots", "Delete last", rid_tx_enabled ? "Pause TX" : "Resume TX", "Place dot"};
    frame.fillRect(0, 16, SCREEN_WIDTH, 19, TFT_DARKGREY);
    frame.setTextColor(TFT_WHITE, TFT_DARKGREY);
    frame.drawCentreString(rid_tx_controls.placing ? "MAP CURSOR" : actions[rid_tx_controls.action()], SCREEN_WIDTH / 2, 21, 1);
    if (!rid_tx_controls.placing) {
      frame.drawString("<", 3, 21, 1);
      frame.drawString(">", SCREEN_WIDTH - 9, 21, 1);
    }
  }

  // Info line: fleet size, TX state, measured frame rate, channel.
  frame.setCursor(2, kRidTxInfoY);
  frame.setTextColor(TFT_CYAN, TFT_BLACK);
  if (SCREEN_WIDTH < 200) {
    frame.print(String((int)rid_tx_count) + "/8 " + (rid_tx_enabled ? "TX ON " : "TX OFF ") + (have_fix ? "GPS OK" : "NO GPS"));
  } else {
    frame.print("DEV " + String((int)rid_tx_count) + "/8  " +
                (rid_tx_enabled ? "TX ON " : "TX OFF ") + "CH6");
  }

  char span_label[16];
  char radius_label[16];
  remoteIdFormatGridRadius(rid_tx_radius_m * 2, span_label, sizeof(span_label));
  remoteIdFormatGridRadius(rid_tx_radius_m, radius_label, sizeof(radius_label));
  frame.setTextColor(TFT_WHITE, TFT_BLACK);
  if (kRidTxTouch) {
    frame.setCursor(3, SCREEN_HEIGHT - 23);
    frame.print("Map: " + String(span_label) + " x " + String(span_label));
    frame.setCursor(3, SCREEN_HEIGHT - 12);
    frame.print("Center to edge: " + String(radius_label));
  } else {
    frame.setCursor(2, SCREEN_HEIGHT - 30);
    frame.print(String(span_label) + " x " + String(span_label));
    frame.setCursor(2, SCREEN_HEIGHT - 20);
    #if defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV) || defined(HAS_FACES_KEYBOARD)
      frame.print(rid_tx_controls.placing ? "WASD:move Enter:place" : "WASD:tools Enter:use");
      frame.setCursor(2, SCREEN_HEIGHT - 10);
      frame.print("Tab/Backspace:tools");
    #else
      frame.print(rid_tx_controls.placing ? "Stick:move Click:dot" : "Stick:tools Click:use");
      frame.setCursor(2, SCREEN_HEIGHT - 10);
      frame.print(rid_tx_controls.placing ? "Hold click:tools" : "Place dot opens map");
    #endif
  }

  if (!have_fix) {
    frame.setTextColor(TFT_RED, TFT_BLACK);
    frame.drawCentreString((SCREEN_WIDTH < 200 ? "Waiting for GPS" : "Waiting for GPS fix"), SCREEN_WIDTH / 2,
                           kRidTxGridTop + grid_height / 2 - 12, 1);
    frame.setTextColor(TFT_WHITE, TFT_BLACK);
    frame.drawCentreString((SCREEN_WIDTH < 200 ? "Cannot place dots" : "Dot placement unavailable"), SCREEN_WIDTH / 2,
                           kRidTxGridTop + grid_height / 2 + 2, 1);
    frame.pushSprite(0, kRidTxTouch ? kRidTxInfoY : 16, 0, kRidTxTouch ? kRidTxInfoY : 16,
                     SCREEN_WIDTH, SCREEN_HEIGHT - (kRidTxTouch ? kRidTxInfoY : 16));
    return;
  }

  // Marauder/origin dot (same green center as the sniffer grid).
  frame.fillCircle(SCREEN_WIDTH / 2,
                             kRidTxGridTop + grid_height / 2, 3, TFT_GREEN);

  for (size_t i = 0; i < ridtx::kMaxDrones; ++i) {
    if (!rid_tx_fleet[i].in_use) continue;
    // Orbit center = the user-placed operator point (magenta, like the
    // sniffer's operator markers).
    const RemoteIdGridPoint center = remoteIdProjectToGrid(
        rid_tx_fleet[i].center_lat_e7, rid_tx_fleet[i].center_lon_e7,
        origin_lat_e7, origin_lon_e7, SCREEN_WIDTH, grid_height,
        rid_tx_radius_m, 6);
    if (center.visible)
      frame.fillCircle(center.x, kRidTxGridTop + center.y, 2,
                                 TFT_MAGENTA);
    // Current simulated aircraft position (cyan, like the sniffer).
    const ridtx::Telemetry telemetry =
        ridtx::compute_telemetry(rid_tx_fleet[i], millis());
    const RemoteIdGridPoint point = remoteIdProjectToGrid(
        telemetry.latitude_e7, telemetry.longitude_e7, origin_lat_e7,
        origin_lon_e7, SCREEN_WIDTH, grid_height, rid_tx_radius_m, 6);
    if (point.visible) {
      frame.fillCircle(point.x, kRidTxGridTop + point.y, 3, TFT_CYAN);
      frame.setTextColor(TFT_CYAN, TFT_BLACK);
      frame.setCursor(point.x + 5, kRidTxGridTop + point.y - 4);
      frame.print(String(rid_tx_fleet[i].uas_id + 3));
    } else {
      frame.drawCircle(point.x, kRidTxGridTop + point.y, 4, TFT_CYAN);
    }
  }

  if (!kRidTxTouch && rid_tx_controls.placing) {
    const int16_t cx = 6 + rid_tx_controls.cursorX * (SCREEN_WIDTH - 12) / 1000;
    const int16_t cy = kRidTxGridTop + 6 + rid_tx_controls.cursorY * (grid_height - 12) / 1000;
    frame.drawFastHLine(cx - 4, cy, 9, TFT_YELLOW);
    frame.drawFastVLine(cx, cy - 4, 9, TFT_YELLOW);
  }
  frame.pushSprite(0, kRidTxTouch ? kRidTxInfoY : 16, 0, kRidTxTouch ? kRidTxInfoY : 16,
                   SCREEN_WIDTH, SCREEN_HEIGHT - (kRidTxTouch ? kRidTxInfoY : 16));
}

void WiFiScan::RunRemoteIdBroadcast(uint8_t scan_mode, uint16_t color) {
  ridtx::clear_fleet(rid_tx_fleet, &rid_tx_count, ridtx::kMaxDrones);
  rid_tx_controls = RidBroadcastControls{};
  rid_tx_enabled = true;
  rid_tx_radius_m = 200.0f;
  rid_tx_frames_total = 0;
  rid_tx_frames_last_second = 0;
  rid_tx_rate_window_start_ms = millis();
  rid_tx_last_cycle_ms = 0;
  rid_tx_last_button_ms = 0;
  rid_tx_last_place_ms = 0;

  #ifdef HAS_SCREEN
    setupScanDisplayArea(TFT_BLACK, color);
    display_obj.tft.fillRect(0, STATUS_BAR_WIDTH, SCREEN_WIDTH,
                             SCREEN_HEIGHT - STATUS_BAR_WIDTH, TFT_BLACK);
    display_obj.tft.setTextWrap(false);
    display_obj.tft.setTextSize(1);
    display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
    display_obj.tft.drawCentreString("RID Broadcast", TFT_WIDTH / 2, 16, 2);
  #endif

  wifi_config_t tx_ap_config;
  memset(&tx_ap_config, 0, sizeof(tx_ap_config));
  tx_ap_config.ap.ssid_hidden = 1;
  tx_ap_config.ap.beacon_interval = 10000;
  tx_ap_config.ap.ssid_len = 0;
  esp_wifi_init(&cfg);
  #ifdef HAS_IDF_3
    esp_wifi_set_country(&country);
  #endif
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  esp_wifi_set_mode(WIFI_MODE_AP);
  esp_wifi_set_config(WIFI_IF_AP, &tx_ap_config);
  esp_wifi_start();
  this->setMac();
  this->changeChannel(ridtx::kRidChannel);
  esp_wifi_set_promiscuous(false);
  esp_wifi_set_max_tx_power(78);
  this->wifi_initialized = true;
  this->setLEDMode(MODE_ATTACK);
  initTime = millis();
  #ifdef HAS_SCREEN
    drawRemoteIdBroadcastButtons();
    renderRemoteIdBroadcast();
  #endif
}

void WiFiScan::RemoteIdBroadcastLoop(uint32_t currentTime) {
  #ifdef HAS_SCREEN
    int32_t origin_lat_e7 = 0;
    int32_t origin_lon_e7 = 0;
    const bool have_fix = ridTxGpsOrigin(origin_lat_e7, origin_lon_e7);

    if (have_fix && rid_tx_enabled && rid_tx_count > 0) {
      if (rid_tx_last_cycle_ms == 0) rid_tx_last_cycle_ms = currentTime;
      if (currentTime - rid_tx_last_cycle_ms >= kRidTxCycleMs) {
        rid_tx_last_cycle_ms += kRidTxCycleMs;
        if (currentTime - rid_tx_last_cycle_ms > 5 * kRidTxCycleMs)
          rid_tx_last_cycle_ms = currentTime;
        uint8_t frame[ridtx::kMaxFrameLength];
        for (size_t i = 0; i < ridtx::kMaxDrones; ++i) {
          if (!rid_tx_fleet[i].in_use) continue;
          const ridtx::Telemetry telemetry =
              ridtx::compute_telemetry(rid_tx_fleet[i], currentTime);
          const size_t length = ridtx::build_beacon(
              rid_tx_fleet[i], telemetry, ridtx::kRidChannel,
              static_cast<uint64_t>(currentTime) * 1000ULL, frame,
              sizeof(frame));
          if (length > 0 &&
              esp_wifi_80211_tx(WIFI_IF_AP, frame, length, false) == ESP_OK) {
            rid_tx_frames_total++;
            rid_tx_frames_last_second++;
          }
          delay(2);
        }
      }
    }

    if (currentTime - rid_tx_rate_window_start_ms >= 1000) {
      rid_tx_rate_window_start_ms = currentTime;
      rid_tx_frames_last_second = 0;
    }

    if (currentTime - rid_tx_last_render_ms >= kRidTxRenderMs) {
      rid_tx_last_render_ms = currentTime;
      renderRemoteIdBroadcast();
    }
  #endif
}

bool WiFiScan::executeRemoteIdBroadcastAction(uint8_t index) {
  const uint32_t now = millis();
      switch (index) {
        case 0:  // EXIT: caller runs the standard menu exit sequence.
          return true;
        case 1:  // Zoom out
          rid_tx_radius_m = ridTxZoomNeighbors(rid_tx_radius_m, -1);
          break;
        case 2:  // Zoom in
          rid_tx_radius_m = ridTxZoomNeighbors(rid_tx_radius_m, 1);
          break;
        case 3:   // +1 random drone inside the current view
        case 4: { // +5 random drones
          const int count = index == 3 ? 1 : 5;
          int32_t origin_lat_e7 = 0;
          int32_t origin_lon_e7 = 0;
          if (!ridTxGpsOrigin(origin_lat_e7, origin_lon_e7)) break;
          const int16_t grid_height = SCREEN_HEIGHT - kRidTxGridTop - kRidTxFooter;
          for (int n = 0; n < count; ++n) {
            const int16_t px = static_cast<int16_t>(
                random(8, SCREEN_WIDTH - 8));
            const int16_t py = static_cast<int16_t>(
                random(8, grid_height - 8));
            const RemoteIdLatLng latlng = remoteIdUnprojectGridToLatLon(
                px, py, origin_lat_e7, origin_lon_e7, SCREEN_WIDTH,
                grid_height, rid_tx_radius_m);
            if (latlng.valid)
              ridtx::add_drone(rid_tx_fleet, &rid_tx_count, ridtx::kMaxDrones,
                               latlng.latitudeE7, latlng.longitudeE7, now,
                               ridtxDeviceRng, nullptr);
          }
          break;
        }
        case 5: {  // DEL newest
          for (int16_t i = static_cast<int16_t>(ridtx::kMaxDrones) - 1;
               i >= 0; --i) {
            if (rid_tx_fleet[i].in_use) {
              ridtx::remove_drone_at(rid_tx_fleet, &rid_tx_count,
                                     ridtx::kMaxDrones, i);
              break;
            }
          }
          break;
        }
        case 6:  // TX toggle
          rid_tx_enabled = !rid_tx_enabled;
          drawRemoteIdBroadcastButtons();
          break;
      }
  renderRemoteIdBroadcast();
  return false;
}

void WiFiScan::placeRemoteIdBroadcastDot(uint16_t x, uint16_t y) {
  const uint32_t now = millis();
    if (now - rid_tx_last_place_ms < kRidTxPlaceDebounceMs) return;
    if (x == rid_tx_last_place_x && y == rid_tx_last_place_y &&
        now - rid_tx_last_place_ms < 1000)
      return;
    rid_tx_last_place_ms = now;
    rid_tx_last_place_x = x;
    rid_tx_last_place_y = y;
    int32_t origin_lat_e7 = 0;
    int32_t origin_lon_e7 = 0;
    if (!ridTxGpsOrigin(origin_lat_e7, origin_lon_e7)) return;
    const int16_t grid_height = SCREEN_HEIGHT - kRidTxGridTop - kRidTxFooter;
    const int16_t grid_y = static_cast<int16_t>(y) - kRidTxGridTop;
    const RemoteIdLatLng latlng = remoteIdUnprojectGridToLatLon(
        x, grid_y, origin_lat_e7, origin_lon_e7, SCREEN_WIDTH, grid_height,
        rid_tx_radius_m);
    size_t placed_index = 0;
    if (latlng.valid &&
        ridtx::add_drone(rid_tx_fleet, &rid_tx_count, ridtx::kMaxDrones,
                         latlng.latitudeE7, latlng.longitudeE7, now,
                         ridtxDeviceRng, &placed_index)) {
      // Immediate feedback marker at the touch point.
      display_obj.tft.drawCircle(x, y, 6, TFT_MAGENTA);
    }
  renderRemoteIdBroadcast();
}

bool WiFiScan::handleRemoteIdBroadcastInput(bool up, bool down, bool left,
    bool right, bool select, bool back, uint32_t now) {
  const bool wasPlacing = rid_tx_controls.placing;
  const uint8_t wasSelected = rid_tx_controls.selected;
  const int16_t oldX = rid_tx_controls.cursorX, oldY = rid_tx_controls.cursorY;
  const int action = rid_tx_controls.update(up, down, left, right, select, back, now);
  if (action == 8) {
    const int16_t height = SCREEN_HEIGHT - kRidTxGridTop - kRidTxFooter;
    placeRemoteIdBroadcastDot(6 + rid_tx_controls.cursorX * (SCREEN_WIDTH - 12) / 1000,
        kRidTxGridTop + 6 + rid_tx_controls.cursorY * (height - 12) / 1000);
  } else if (action >= 0) {
    return executeRemoteIdBroadcastAction(action);
  }
  if (wasPlacing != rid_tx_controls.placing || wasSelected != rid_tx_controls.selected ||
      oldX != rid_tx_controls.cursorX || oldY != rid_tx_controls.cursorY) renderRemoteIdBroadcast();
  return false;
}

bool WiFiScan::handleRemoteIdBroadcastTouch(uint16_t x, uint16_t y) {
  const uint32_t now = millis();
  const int16_t button_width = SCREEN_WIDTH / 4;

  // Button row.
  if (y >= kRidTxButtonTop &&
      y < kRidTxButtonTop + 56 && x < SCREEN_WIDTH) {
    if (now - rid_tx_last_button_ms < kRidTxButtonDebounceMs) return false;
    rid_tx_last_button_ms = now;
    const int16_t index = (y - kRidTxButtonTop) / 28 * 4 + x / button_width;
    if ((y - kRidTxButtonTop) % 28 >= kRidTxButtonHeight ||
        x % button_width == 0 || x % button_width >= button_width - 1) return false;
    if (index >= 0 && index < kRidTxButtonCount) {
      return executeRemoteIdBroadcastAction(index);
    }
  }

  // Map placement: tap = fake drone orbit center at that lat/lon.
  if (y > kRidTxGridTop &&
      y < SCREEN_HEIGHT - kRidTxFooter) {
    placeRemoteIdBroadcastDot(x, y);
    return false;
  }
  return false;
}
#endif  // HAS_RID_BROADCAST_CONTROLS
