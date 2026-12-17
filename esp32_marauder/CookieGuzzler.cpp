#include "CookieGuzzler.h"
#include <cstdio>

namespace CookieGuzzler {

float amplification(uint32_t tx, uint32_t rx) {
  if (tx == 0)
    return 0.0f;
  return (float)rx / (float)tx;
}

AmpLevel amp_level(float amp) {
  if (amp < 2.0f)
    return AMP_LOW;
  if (amp < 4.0f)
    return AMP_MID;
  return AMP_HIGH;
}

uint16_t amplification_x10(uint32_t tx, uint32_t rx) {
  if (tx == 0)
    return 0;
  const uint32_t tenths = (rx * 10u) / tx;
  return tenths > UINT16_MAX ? UINT16_MAX : (uint16_t)tenths;
}

bool burst_exhausted(uint8_t sent, uint8_t burst_len) {
  const uint8_t limit = (burst_len == 0) ? DEFAULT_BURST_LEN : burst_len;
  return sent >= limit;
}

uint8_t clamp_rate(uint8_t rate) {
  if (rate < MIN_TX_RATE)
    return MIN_TX_RATE;
  if (rate > MAX_TX_RATE)
    return MAX_TX_RATE;
  return (uint8_t)(rate - (rate % RATE_STEP));
}

uint8_t step_rate(uint8_t current, int8_t dir) {
  int16_t next = (int16_t)clamp_rate(current) + (dir < 0 ? -(int16_t)RATE_STEP : (int16_t)RATE_STEP);
  if (next < (int16_t)MIN_TX_RATE)
    next = MIN_TX_RATE;
  if (next > (int16_t)MAX_TX_RATE)
    next = MAX_TX_RATE;
  return clamp_rate((uint8_t)next);
}

uint16_t rate_to_interval_ms(uint8_t rate) {
  return (uint16_t)(1000 / clamp_rate(rate));
}

void format_stats(char* buf, size_t n, uint32_t tx, uint32_t rx) {
  if (buf == NULL || n == 0)
    return;
  const uint16_t tenths = amplification_x10(tx, rx);
  // Tiny manual formatter: display code calls this on the draw path where
  // String churn is unwanted.
  int written = snprintf(buf, n, "TX:%lu RX:%lu %u.%ux",
                         (unsigned long)tx, (unsigned long)rx,
                         (unsigned)(tenths / 10), (unsigned)(tenths % 10));
  if (written < 0 && n > 0)
    buf[0] = '\0';
}

} // namespace CookieGuzzler
