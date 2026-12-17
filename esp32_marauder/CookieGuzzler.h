#ifndef _COOKIE_GUZZLER_H_
#define _COOKIE_GUZZLER_H_

#include <stdint.h>
#include <stddef.h>

/*
  Cookie Guzzler (muted-peer variant) pure metrics/scheduler logic.

  The attacker sends valid SAE Commits to a target AP in bursts from a single
  spoofed STA MAC at a time and never answers ("muted"). Vulnerable APs hold
  the incomplete SAE instance and retransmit their Commit (or Commit-with-
  cookie) frames, producing receive amplification:
      amplification = AP SAE frames observed / SAE Commits we sent

  Reference: Chatzoglou/Kambourakis/Kolias, JISA 2021 (also covered by
  NCC Group's WPA3 DoS writeup and the airgeddon plugin).
  This header/impl pair is Arduino-free so it can be exercised by the native
  Unity tests in test/test_cookie_guzzler/.
*/
namespace CookieGuzzler {

// Commits sent from one spoofed MAC before rotating to a fresh MAC.
static const uint8_t DEFAULT_BURST_LEN = 10;

// Commits injected back-to-back (1 ms apart) each time the burst interval
// elapses. Also the per-loop-iteration catch-up cap so a stalled main loop
// cannot spiral. One P-256 scalar mult per frame keeps our own CPU the
// practical rate ceiling.
static const uint8_t TX_PER_TICK = 10;

// Touch-adjustable TX rate (commits/s per target): 5..100 in steps of 5.
static const uint8_t MIN_TX_RATE = 5;
static const uint8_t MAX_TX_RATE = 100;
static const uint8_t RATE_STEP = 5;

// Clamp a TX rate into [MIN_TX_RATE, MAX_TX_RATE] snapped to RATE_STEP.
uint8_t clamp_rate(uint8_t rate);

// current +/- RATE_STEP (dir < 0 decreases), clamped + snapped.
uint8_t step_rate(uint8_t current, int8_t dir);

// Milliseconds between commits for a rate (rate 5 -> 200 ms, 100 -> 10 ms).
uint16_t rate_to_interval_ms(uint8_t rate);

// Minimum gap between bursts to the same target (ms). Historical fixed
// cadence; per-target pacing now derives from the adjustable TX rate via
// rate_to_interval_ms().
static const uint16_t BURST_INTERVAL_MS = 100;

// Redraw / serial-report cadence (ms).
static const uint32_t UI_INTERVAL_MS = 1000;

enum AmpLevel {
  AMP_NONE = 0, // no data yet
  AMP_LOW,      // < 2.0x  — AP answers roughly once per commit (no observed
                //           retransmission amplification; likely patched or
                //           anti-clogging dropped us outright)
  AMP_MID,      // 2.0x .. <4.0x — some retransmission observed
  AMP_HIGH      // >= 4.0x — strong amplification, matches the vulnerable
                //           profile from the research
};

// rx frames per tx commit. Returns 0.0 when nothing was sent yet.
float amplification(uint32_t tx, uint32_t rx);

// Amplification classification (uses integer-safe math on the caller side
// where possible via amplification_x10()).
AmpLevel amp_level(float amp);

// Integer-safe amplification in tenths (e.g. 73 == 7.3x). Saturates at
// UINT16_MAX instead of wrapping.
uint16_t amplification_x10(uint32_t tx, uint32_t rx);

// True when the current spoofed MAC has been used for burst_len commits and
// a fresh MAC should start a new burst. burst_len 0 selects DEFAULT_BURST_LEN.
bool burst_exhausted(uint8_t sent, uint8_t burst_len);

// Formats "TX:<tx> RX:<rx> <a.b>x" into buf (NUL-terminated, truncation
// safe). Used verbatim on both the display list and the serial log so the
// two never disagree.
void format_stats(char* buf, size_t n, uint32_t tx, uint32_t rx);

} // namespace CookieGuzzler

#endif // _COOKIE_GUZZLER_H_
