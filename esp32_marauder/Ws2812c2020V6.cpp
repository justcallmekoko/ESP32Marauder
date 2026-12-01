#include "configs.h"

#ifdef MARAUDER_C5

#include "Ws2812c2020V6.h"

Ws2812c2020V6::Ws2812c2020V6(uint16_t pixel_count, uint8_t pin)
    : pin_(pin) {
  (void)pixel_count;  // The C5 LowKey has exactly one onboard pixel.
}

void Ws2812c2020V6::begin() {
  pinMode(pin_, OUTPUT);
  digitalWrite(pin_, LOW);
  delayMicroseconds(RESET_TIME_US);

  ready_ = rmtInit(pin_, RMT_TX_MODE, RMT_MEM_NUM_BLOCKS_1,
                   RMT_FREQUENCY_HZ);
  if (ready_) {
    rmtSetEOT(pin_, LOW);
  }
}

void Ws2812c2020V6::setBrightness(uint8_t brightness) {
  brightness_ = brightness;
}

uint32_t Ws2812c2020V6::Color(uint8_t red, uint8_t green,
                              uint8_t blue) const {
  return (static_cast<uint32_t>(red) << 16) |
         (static_cast<uint32_t>(green) << 8) | blue;
}

void Ws2812c2020V6::setPixelColor(uint16_t pixel, uint32_t color) {
  if (pixel != 0) return;

  grb_[0] = static_cast<uint8_t>(color >> 8);
  grb_[1] = static_cast<uint8_t>(color >> 16);
  grb_[2] = static_cast<uint8_t>(color);
}

void Ws2812c2020V6::show() {
  if (!ready_) begin();
  if (!ready_) return;

  const uint32_t elapsed = micros() - last_show_us_;
  if (elapsed < RESET_TIME_US) {
    delayMicroseconds(RESET_TIME_US - elapsed);
  }

  rmt_data_t symbols[SYMBOL_COUNT];
  size_t symbol = 0;
  for (uint8_t byte : grb_) {
    const uint8_t scaled = static_cast<uint8_t>(
        (static_cast<uint16_t>(byte) * (brightness_ + 1U)) >> 8);
    for (uint8_t mask = 0x80; mask != 0; mask >>= 1) {
      const bool one = (scaled & mask) != 0;
      symbols[symbol].level0 = HIGH;
      symbols[symbol].duration0 = one ? T1H_TICKS : T0H_TICKS;
      symbols[symbol].level1 = LOW;
      symbols[symbol].duration1 = one ? T1L_TICKS : T0L_TICKS;
      ++symbol;
    }
  }

  if (rmtWrite(pin_, symbols, SYMBOL_COUNT, WRITE_TIMEOUT_MS)) {
    last_show_us_ = micros();
  }
}

#endif  // MARAUDER_C5
