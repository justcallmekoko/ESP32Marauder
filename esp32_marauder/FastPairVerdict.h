#ifndef FAST_PAIR_VERDICT_H
#define FAST_PAIR_VERDICT_H

#include <cstddef>
#include <cstdint>
#include <string>

// Pure logic for the Fast Pair audit (Google Fast Pair Key-Based Pairing,
// CVE-2025-36911 "WhisperPair", Sacchetti et al. NDSS 2026). Separated from
// the NimBLE state machine so it can be unit tested natively (same pattern
// as BlerpVerdict).
namespace marauder {

// Stage 1: result of passively parsing advertisements for the Fast Pair
// service (16-bit service data UUID 0xFE2C).
struct FastPairAdvInfo {
  bool has_service = false;    // advertisement carries 0x16/0xFE2C data
  bool model_id_known = false; // a 24-bit Model ID was extracted
  uint32_t model_id = 0;
  bool account_key_adv = false; // account-key advertisement variant (0x01)
};

// Walks the raw advertising payload (AD structure list) and fills `out`.
// Returns true when the Fast Pair service data is present.
bool parseFastPairAdv(const uint8_t* adv, size_t len, FastPairAdvInfo& out);

enum class FastPairVerdict : uint8_t {
  SKIP,   // target could not be probed / not Fast Pair capable over GATT
  RED,    // invalid-signature request accepted outside pairing mode
  AMBER,  // invalid-signature request accepted while (possibly) in pairing
  GREEN   // target rejected or ignored the invalid-signature request
};

// Stored in each retained BLE device as one byte. Larger values mean a
// stronger observed finding; SKIP is an inconclusive sentinel, not a risk.
enum class FastPairRiskLevel : uint8_t {
  UNTESTED = 0,
  GREEN = 1,
  AMBER = 2,
  RED = 3,
  SKIP = 255
};

constexpr FastPairRiskLevel fastPairRiskLevel(FastPairVerdict verdict) {
  return verdict == FastPairVerdict::RED ? FastPairRiskLevel::RED :
         verdict == FastPairVerdict::AMBER ? FastPairRiskLevel::AMBER :
         verdict == FastPairVerdict::GREEN ? FastPairRiskLevel::GREEN :
                                            FastPairRiskLevel::SKIP;
}

// Stage 2/3 facts gathered by the active probe.
struct FastPairProbeFacts {
  bool connected = false;
  bool has_fp_service = false;  // 0xFE2C present in the GATT table
  bool has_kbp_char = false;    // Key-Based Pairing char 0x1233 present
  bool write_sent = false;      // request reached the target's stack
  bool responded = false;       // notification arrived => request accepted
  uint16_t response_len = 0;
  bool peer_error = false;      // ATT error / disconnect before response
  bool pairing_mode_known = false; // Discoverable Feature (0x1238) readable
  bool pairing_mode = false;       // bit 0 of Discoverable Feature
};

struct FastPairProbeConclusion {
  FastPairVerdict verdict = FastPairVerdict::SKIP;
  std::string reason;
};

const char* fastPairVerdictName(FastPairVerdict verdict);
FastPairProbeConclusion fastPairConclude(const FastPairProbeFacts& facts);

}  // namespace marauder

#endif  // FAST_PAIR_VERDICT_H
