#include "WardrivePlatformStats.h"

#ifdef HAS_DIRECT_UPLOAD
#include "settings.h"
#include <HTTPClient.h>
#include <StreamString.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
extern Settings settings_obj;

namespace WardrivePlatformStats {
namespace {
constexpr const char* path = "/wardrive_platform_stats.json";
constexpr const char* tempPath = "/wardrive_platform_stats.tmp";
constexpr const char* backupPath = "/wardrive_platform_stats.bak";

bool save(JsonDocument& document) {
  if (document.overflowed()) return false;
  File file = SPIFFS.open(tempPath, FILE_WRITE);
  if (!file) return false;
  const size_t written = serializeJson(document, file);
  file.close();
  if (!written) {
    SPIFFS.remove(tempPath);
    return false;
  }
  // Keep a recoverable old snapshot until the new one has been installed.
  const bool hadOld = SPIFFS.exists(path);
  if (hadOld) {
    if (SPIFFS.exists(backupPath)) {
      // A previous interrupted write left the recoverable snapshot here.
      if (!SPIFFS.remove(path)) {
        SPIFFS.remove(tempPath);
        return false;
      }
    } else if (!SPIFFS.rename(path, backupPath)) {
      SPIFFS.remove(tempPath);
      return false;
    }
  }
  if (!SPIFFS.rename(tempPath, path)) {
    if (SPIFFS.exists(backupPath) && !SPIFFS.exists(path)) SPIFFS.rename(backupPath, path);
    SPIFFS.remove(tempPath);
    return false;
  }
  SPIFFS.remove(backupPath);
  return true;
}

uint32_t count(JsonVariantConst value) {
  if (value.is<const char*>()) {
    const char* raw = value.as<const char*>();
    if (raw && raw[0] && raw[0] != '-') {
      char* end = nullptr;
      unsigned long parsed = strtoul(raw, &end, 10);
      if (end != raw && *end == '\0') return static_cast<uint32_t>(parsed);
    }
    return 0;
  }
  return value.is<uint32_t>() ? value.as<uint32_t>() :
         value.is<int32_t>() && value.as<int32_t>() >= 0 ? static_cast<uint32_t>(value.as<int32_t>()) : 0;
}

uint32_t first(JsonVariantConst object, const char* a, const char* b = nullptr) {
  JsonVariantConst value = object[a];
  return value.isNull() && b ? count(object[b]) : count(value);
}

bool validWigle(JsonDocument& response) {
  return response["success"] == true && response["statistics"].is<JsonObject>();
}

bool validWdg(JsonDocument& response) {
  return response["username"].is<const char*>() || response["user"].is<JsonObject>() ||
         !response["total"].isNull() || !response["wifi"].isNull();
}

int32_t responseDay(const String& date) {
  const int comma = date.indexOf(',');
  if (comma < 0) return 0;
  int day = 0, year = 0;
  char monthName[4] = {};
  if (sscanf(date.c_str() + comma + 1, "%d %3s %d", &day, monthName, &year) != 3 ||
      day < 1 || day > 31 || year < 2020) return 0;
  const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  int month = 0;
  for (int i = 0; i < 12; ++i)
    if (strncmp(monthName, months[i], 3) == 0) { month = i + 1; break; }
  if (!month) return 0;
  // Gregorian civil date to day number, independent of the device clock.
  year -= month <= 2;
  const int era = year / 400;
  const unsigned yoe = year - era * 400;
  const unsigned doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}
}

bool load(JsonDocument& document) {
  document.clear();
  File file = SPIFFS.open(path, FILE_READ);
  if (!file) file = SPIFFS.open(backupPath, FILE_READ);
  if (!file) return false;
  DeserializationError error = deserializeJson(document, file);
  file.close();
  if (error || document["version"] != 1) {
    document.clear();
    File backup = SPIFFS.open(backupPath, FILE_READ);
    if (!backup) return false;
    error = deserializeJson(document, backup);
    backup.close();
    if (error || document["version"] != 1) {
      document.clear();
      return false;
    }
  }
  return true;
}

bool fetch(Site site, String& error) {
  error = "";
  if (WiFi.status() != WL_CONNECTED) {
    error = "No WiFi connection";
    return false;
  }
  const bool wigle = site == WIGLE;
  String name = wigle ? settings_obj.loadSetting<String>("wu") : "";
  String token = wigle ? settings_obj.loadSetting<String>("wt") : settings_obj.loadSetting<String>(WDG_KEY_NAME);
  if (token.isEmpty() || (wigle && name.isEmpty())) {
    error = wigle ? "No WiGLE key" : "No WDG Wars key";
    return false;
  }
  WiFiClientSecure client;
  client.setInsecure(); // Matches the existing upload connection policy.
  HTTPClient http;
  const char* url = wigle ? "https://api.wigle.net/api/v2/stats/user" : "https://wdgwars.pl/api/me";
  if (!http.begin(client, url)) {
    error = "Connection setup failed";
    return false;
  }
  http.setTimeout(8000);
  http.useHTTP10(true);
  const char* headerKeys[] = {"Date"};
  http.collectHeaders(headerKeys, 1);
  http.addHeader("Accept", "application/json");
  if (wigle) http.setAuthorization(name.c_str(), token.c_str());
  else http.addHeader("X-API-Key", token);
  int status = http.GET();
  const String serverDate = status == 200 ? http.header("Date") : "";
  const int32_t day = responseDay(serverDate);
  if (status != 200) {
    error = status == 401 || status == 403 ? "Key refused (HTTP " + String(status) + ")" :
            status < 0 ? "Connection " + String(status) + ": " + HTTPClient::errorToString(status) :
                         "Server HTTP " + String(status);
    Serial.println(String("[STATS] ") + (wigle ? "WiGLE" : "WDGWars") + " HTTP: " + String(status));
    http.end();
    return false;
  }
  const int contentLength = http.getSize();
  DynamicJsonDocument filter(2048);
  if (wigle) {
    filter["success"] = true; filter["user"] = true; filter["userName"] = true;
    filter["rank"] = true; filter["monthRank"] = true;
    filter["prevRank"] = true; filter["prevMonthRank"] = true;
    JsonObject statistics = filter["statistics"].to<JsonObject>();
    for (const char* key : {"discoveredWiFiGPS", "discoveredWiFi", "discoveredBtGPS",
                            "discoveredBt", "discoveredCellGPS", "discoveredCell",
                            "totalWiFiLocations", "eventMonthCount", "eventPrevMonthCount",
                            "rank", "monthRank", "prevRank", "prevMonthRank"}) statistics[key] = true;
  } else {
    for (const char* key : {"username", "total", "total_count", "wifi", "wifi_count",
                            "ble", "bluetooth", "ble_count", "aircraft", "aircraft_count", "mesh",
                            "meshcore", "mesh_count", "rank", "position", "global_rank",
                            "badges", "gang", "team"}) filter[key] = true;
    filter["new_ap_limit"]["used"] = true;
    filter["new_ap_limit"]["count"] = true;
    filter["new_ap_limit"]["limit"] = true;
    filter["new_ap_limit"]["max"] = true;
    filter["new_ap_limit"]["cap"] = true;
    filter["your_rank"]["all_time"] = true;
    for (const char* key : {"username", "name", "total", "total_count", "wifi", "wifi_count",
                            "ble", "bluetooth", "ble_count", "aircraft", "aircraft_count",
                            "mesh", "meshcore", "mesh_count", "rank", "position",
                            "global_rank", "badges", "gang", "team"})
      filter["user"][key] = true;
  }
  DynamicJsonDocument response(wigle ? 4096 : 12288);
  if (filter.overflowed()) {
    http.end();
    error = "Stats filter unavailable";
    return false;
  }
  // getStream() exposes the wire body, including chunk framing. WDGWars can
  // send chunked JSON even for an HTTP/1.0 request; writeToStream() decodes it.
  StreamString body;
  if (contentLength > 0 && !body.reserve(contentLength + 1)) {
    http.end();
    error = "Not enough memory for stats";
    return false;
  }
  const int received = http.writeToStream(&body);
  http.end();
  if (received < 0) {
    error = "Response read " + String(received) + ": " + HTTPClient::errorToString(received);
    Serial.printf("[STATS] %s body read: %d, length=%d, bytes=%u\n",
                  wigle ? "WiGLE" : "WDGWars", received, contentLength,
                  static_cast<unsigned>(body.length()));
    return false;
  }
  DeserializationError parseError = deserializeJson(response, body.c_str(), body.length(),
      DeserializationOption::Filter(filter), DeserializationOption::NestingLimit(8));
  if (parseError) {
    error = String("JSON: ") + parseError.c_str();
    Serial.printf("[STATS] %s parse: %s, length=%d, bytes=%u, used=%u/%u\n",
                  wigle ? "WiGLE" : "WDGWars", parseError.c_str(), contentLength,
                  static_cast<unsigned>(body.length()),
                  static_cast<unsigned>(response.memoryUsage()), static_cast<unsigned>(response.capacity()));
    return false;
  }
  if (!(wigle ? validWigle(response) : validWdg(response))) {
    error = "Unexpected stats format";
    Serial.printf("[STATS] %s format: length=%d, used=%u/%u\n",
                  wigle ? "WiGLE" : "WDGWars", contentLength,
                  static_cast<unsigned>(response.memoryUsage()), static_cast<unsigned>(response.capacity()));
    return false;
  }
  DynamicJsonDocument cache(4096);
  load(cache);
  cache["version"] = 1;
  JsonObject item = cache[wigle ? "wigle" : "wdgwars"].as<JsonObject>();
  if (item.isNull()) item = cache[wigle ? "wigle" : "wdgwars"].to<JsonObject>();
  const String previousUser = item["user"] | "";
  item["as_of"] = day > 0 && serverDate.length() >= 16 ? serverDate.substring(5, 16) : "";
  if (wigle) {
    JsonVariantConst stats = response["statistics"];
    item["user"] = response["user"] | response["userName"] | "";
    item["wifi"] = first(stats, "discoveredWiFiGPS", "discoveredWiFi");
    item["wifi_all"] = first(stats, "discoveredWiFi");
    item["bluetooth"] = first(stats, "discoveredBtGPS", "discoveredBt");
    item["cell"] = first(stats, "discoveredCellGPS", "discoveredCell");
    item["sightings"] = first(stats, "totalWiFiLocations");
    item["rank"] = response["rank"].isNull() ? first(stats, "rank") : first(response.as<JsonVariantConst>(), "rank");
    item["month_rank"] = response["monthRank"].isNull() ? first(stats, "monthRank") : first(response.as<JsonVariantConst>(), "monthRank");
    item["month"] = first(stats, "eventMonthCount");
    item["last_month"] = first(stats, "eventPrevMonthCount");
    item["prev_rank"] = response["prevRank"].isNull() ? first(stats, "prevRank") : first(response.as<JsonVariantConst>(), "prevRank");
    item["prev_month_rank"] = response["prevMonthRank"].isNull() ? first(stats, "prevMonthRank") : first(response.as<JsonVariantConst>(), "prevMonthRank");
  } else {
    JsonVariantConst root = response.as<JsonVariantConst>();
    JsonVariantConst user = response["user"].is<JsonObject>() ? response["user"].as<JsonVariantConst>() : root;
    item["fields_verified"] = 1;
    auto find = [root, user](const char* a, const char* b = nullptr, const char* c = nullptr) -> JsonVariantConst {
      for (JsonVariantConst source : {root, user})
        for (const char* key : {a, b, c})
          if (key && !source[key].isNull()) return source[key];
      return JsonVariantConst();
    };
    auto setCount = [&item, &find](const char* destination, const char* a,
                                   const char* b = nullptr, const char* c = nullptr) {
      const JsonVariantConst value = find(a, b, c);
      if (value.isNull()) item.remove(destination);
      else item[destination] = count(value);
    };
    item["user"] = root["username"] | user["username"] | user["name"] | "";
    setCount("wifi", "wifi", "wifi_count");
    setCount("ble", "ble", "bluetooth", "ble_count");
    setCount("aircraft", "aircraft", "aircraft_count");
    setCount("mesh", "mesh", "meshcore", "mesh_count");
    setCount("total", "total", "total_count");
    const JsonVariantConst worldRank = root["your_rank"]["all_time"];
    const JsonVariantConst rank = worldRank.isNull() ? find("rank", "position", "global_rank") : worldRank;
    if (rank.isNull()) item.remove("rank");
    else item["rank"] = count(rank);
    Serial.printf("[STATS] WDGWars world rank: %s\n",
                  rank.isNull() ? "unavailable" : String(item["rank"].as<uint32_t>()).c_str());
    item.remove("level");
    JsonVariantConst badges = root["badges"].isNull() ? user["badges"] : root["badges"];
    if (badges.isNull()) item.remove("badges");
    else item["badges"] = badges.is<JsonArrayConst>() ? badges.as<JsonArrayConst>().size() : count(badges);
    JsonVariantConst gang = !root["gang"].isNull() ? root["gang"] :
                            !root["team"].isNull() ? root["team"] :
                            !user["gang"].isNull() ? user["gang"] : user["team"];
    if (gang.isNull()) item.remove("gang");
    else item["gang"] = gang.is<JsonObjectConst>() ? (gang["name"] | gang["tag"] | "") : (gang.as<const char*>() ? gang.as<const char*>() : "");
    JsonVariantConst limit = root["new_ap_limit"];
    if (limit["used"].isNull() && limit["count"].isNull()) item.remove("new_used");
    else item["new_used"] = first(limit, "used", "count");
    if (limit["cap"].isNull() && limit["limit"].isNull() && limit["max"].isNull()) item.remove("new_cap");
    else item["new_cap"] = !limit["cap"].isNull() ? count(limit["cap"]) : first(limit, "limit", "max");
    Serial.printf("[STATS] WDGWars fields: total=%d wifi=%d ble=%d aircraft=%d mesh=%d badges=%d new_used=%d new_cap=%d\n",
                  !item["total"].isNull(), !item["wifi"].isNull(), !item["ble"].isNull(),
                  !item["aircraft"].isNull(), !item["mesh"].isNull(), !item["badges"].isNull(),
                  !item["new_used"].isNull(), !item["new_cap"].isNull());
  }
  const uint32_t current = item[wigle ? "wifi" : "total"].as<uint32_t>();
  if (previousUser.length() && previousUser != String(item["user"] | "")) item.remove("daily");
  if (!wigle) {
    item.remove("daily");
    item.remove("week_growth");
    item.remove("growth_days");
  } else if (day > 0) {
    JsonArray history = item["daily"].as<JsonArray>();
    if (history.isNull()) history = item["daily"].to<JsonArray>();
    if (history.size() && history[history.size() - 1]["day"].as<int32_t>() == day)
      history[history.size() - 1]["count"] = current;
    else {
      JsonObject sample = history.createNestedObject();
      sample["day"] = day;
      sample["count"] = current;
    }
    while (history.size() > 8) history.remove(0);
    item.remove("week_growth");
    item.remove("growth_days");
    if (history.size() > 1) {
      JsonObject firstSample = history[0];
      int32_t elapsed = day - firstSample["day"].as<int32_t>();
      if (elapsed > 0 && current >= firstSample["count"].as<uint32_t>()) {
        item["week_growth"] = current - firstSample["count"].as<uint32_t>();
        item["growth_days"] = elapsed;
      }
    }
  } else {
    item.remove("week_growth");
    item.remove("growth_days");
  }
  if (!save(cache)) {
    error = "Could not save stats";
    return false;
  }
  return true;
}

bool fetchBoth(String& wigleError, String& wdgError) {
  bool wigle = fetch(WIGLE, wigleError);
  bool wdg = fetch(WDGWARS, wdgError);
  return wigle && wdg;
}

String compact(uint32_t value) {
  if (value < 1000) return String(static_cast<unsigned long>(value));
  const uint32_t divisor = value < 1000000 ? 1000 : value < 1000000000 ? 1000000 : 1000000000;
  const char suffix = divisor == 1000 ? 'K' : divisor == 1000000 ? 'M' : 'B';
  return String(static_cast<unsigned long>(value / divisor)) + "." +
         String(static_cast<unsigned long>((static_cast<uint64_t>(value % divisor) * 10) / divisor)) + suffix;
}
}
#endif
