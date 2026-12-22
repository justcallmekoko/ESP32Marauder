#pragma once

#include "configs.h"
#include <Arduino.h>
#include <ArduinoJson.h>

// The cache contains account statistics only. Upload credentials remain in settings.
#ifdef HAS_DIRECT_UPLOAD
namespace WardrivePlatformStats {
  enum Site : uint8_t { WIGLE = 0, WDGWARS = 1 };
  bool load(JsonDocument& document);
  bool fetch(Site site, String& error);
  bool fetchBoth(String& wigleError, String& wdgError);
  String compact(uint32_t value);
}
#endif
