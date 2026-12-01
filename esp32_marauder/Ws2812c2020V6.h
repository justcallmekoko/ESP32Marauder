#pragma once

#include <Arduino.h>
#include "esp32-hal-rmt.h"

// Worldsemi WS2812C-2020-V6/W timing differs from the legacy WS2812
// waveform used by Adafruit_NeoPixel. In particular, both low phases must be
// at least 580 ns and a reset requires at least 280 us low.
class Ws2812c2020V6 {
 public:
  Ws2812c2020V6(uint16_t pixel_count, uint8_t pin);

  void begin();
  void setBrightness(uint8_t brightness);
  void setPixelColor(uint16_t pixel, uint32_t color);
  void show();

  uint32_t Color(uint8_t red, uint8_t green, uint8_t blue) const;

 private:
  static constexpr uint32_t RMT_FREQUENCY_HZ = 10000000;
  static constexpr uint16_t RESET_TIME_US = 300;
  static constexpr uint16_t SYMBOL_COUNT = 24;
  static constexpr uint16_t WRITE_TIMEOUT_MS = 10;

  // 100 ns RMT ticks. Values stay inside the V6/W datasheet windows:
  // T0H=300 ns, T1H=700 ns, T0L=T1L=700 ns.
  static constexpr uint16_t T0H_TICKS = 3;
  static constexpr uint16_t T1H_TICKS = 7;
  static constexpr uint16_t T0L_TICKS = 7;
  static constexpr uint16_t T1L_TICKS = 7;

  uint8_t pin_;
  uint8_t brightness_ = 255;
  uint8_t grb_[3] = {0, 0, 0};
  uint32_t last_show_us_ = 0;
  bool ready_ = false;
};
