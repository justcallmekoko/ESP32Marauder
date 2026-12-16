#ifndef BLERP_VERDICT_H
#define BLERP_VERDICT_H

#include <cstdint>
#include <string>

// Pure verdict logic for the BLERP re-pairing check (NDSS 2026,
// Sacchetti & Antonioli). Separated from the NimBLE state machine so it
// can be unit tested natively (same pattern as FoxHuntTarget).
namespace marauder {

enum class BlerpVerdict : uint8_t {
  SKIP,   // target could not be probed
  RED,    // stranger got unauthenticated encryption (0-click re-pair)
  AMBER,  // stranger pairing completed but required authentication (1-click)
  GREEN   // no unauthenticated re-pairing observed
};

// Stored in each retained BLE device as one byte. Larger values mean a
// stronger observed finding; SKIP is an inconclusive sentinel, not a risk.
enum class BlerpRiskLevel : uint8_t {
  UNTESTED = 0,
  GREEN = 1,
  AMBER = 2,
  RED = 3,
  SKIP = 255
};

constexpr BlerpRiskLevel blerpRiskLevel(BlerpVerdict verdict) {
  return verdict == BlerpVerdict::RED ? BlerpRiskLevel::RED :
         verdict == BlerpVerdict::AMBER ? BlerpRiskLevel::AMBER :
         verdict == BlerpVerdict::GREEN ? BlerpRiskLevel::GREEN :
                                         BlerpRiskLevel::SKIP;
}

struct BlerpProbeFacts {
  bool connected = false;
  bool encrypted = false;
  bool authenticated = false;
  uint8_t key_size = 0;       // negotiated encryption key size in bits
  bool peer_rejected = false; // peer refused security / dropped the link
  bool timed_out = false;     // no SMP response within the observe window
};

struct BlerpProbeConclusion {
  BlerpVerdict verdict = BlerpVerdict::SKIP;
  std::string reason;
};

const char* blerpVerdictName(BlerpVerdict verdict);
BlerpProbeConclusion blerpConclude(const BlerpProbeFacts& facts);

}  // namespace marauder

#endif
