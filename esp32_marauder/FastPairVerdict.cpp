#include "FastPairVerdict.h"

namespace marauder {

namespace {

// 16-bit Fast Pair service UUID, stored little-endian inside the AD
// structure as it appears on air.
constexpr uint8_t kServiceUuidLe[2] = {0x2C, 0xFE};

}  // namespace

bool parseFastPairAdv(const uint8_t* adv, size_t len, FastPairAdvInfo& out) {
  if (adv == nullptr)
    return false;

  size_t i = 0;
  while (i < len) {
    const uint8_t ad_len = adv[i];
    if (ad_len == 0)
      break;              // terminator / padding
    if (i + 1 + ad_len > len)
      break;              // truncated trailing structure
    const uint8_t ad_type = adv[i + 1];
    const uint8_t* data = adv + i + 2;
    const size_t data_len = static_cast<size_t>(ad_len) - 1;

    if (ad_type == 0x16 && data_len >= 3 && data[0] == kServiceUuidLe[0] &&
        data[1] == kServiceUuidLe[1]) {
      out.has_service = true;
      const uint8_t* fp = data + 2;
      const size_t fp_len = data_len - 2;
      if (fp_len >= 1) {
        if (fp[0] == 0x00 && fp_len >= 4) {
          // Discoverable/page advertisement: 0x00 header, then the 24-bit
          // Model ID MSB-first.
          out.model_id = (static_cast<uint32_t>(fp[1]) << 16) |
                         (static_cast<uint32_t>(fp[2]) << 8) | fp[3];
          out.model_id_known = true;
        } else if (fp[0] == 0x01) {
          out.account_key_adv = true;
        }
      }
    }
    i += 1 + ad_len;
  }
  return out.has_service;
}

const char* fastPairVerdictName(FastPairVerdict verdict) {
  switch (verdict) {
    case FastPairVerdict::RED:
      return "RED";
    case FastPairVerdict::AMBER:
      return "AMBER";
    case FastPairVerdict::GREEN:
      return "GREEN";
    case FastPairVerdict::SKIP:
    default:
      return "SKIP";
  }
}

FastPairProbeConclusion fastPairConclude(const FastPairProbeFacts& facts) {
  FastPairProbeConclusion conclusion;

  if (!facts.connected) {
    conclusion.verdict = FastPairVerdict::SKIP;
    conclusion.reason = "connection failed or timed out";
    return conclusion;
  }

  if (!facts.has_fp_service) {
    conclusion.verdict = FastPairVerdict::SKIP;
    conclusion.reason = "no Fast Pair service (0xFE2C) in GATT table";
    return conclusion;
  }

  if (!facts.has_kbp_char) {
    conclusion.verdict = FastPairVerdict::SKIP;
    conclusion.reason = "Fast Pair service without key-based pairing "
                        "characteristic (0x1233)";
    return conclusion;
  }

  if (!facts.write_sent) {
    conclusion.verdict = FastPairVerdict::SKIP;
    conclusion.reason = "could not write pairing request";
    return conclusion;
  }

  if (facts.responded) {
    // The target answered a request carrying a garbage ECDSA signature:
    // signature verification is bypassed (the CVE-2025-36911 core). The
    // pairing-mode state decides whether the state predicate was also
    // violated.
    conclusion.verdict = FastPairVerdict::AMBER;
    conclusion.reason = "accepted invalid-signature pairing request";
    if (facts.pairing_mode_known && !facts.pairing_mode) {
      conclusion.verdict = FastPairVerdict::RED;
      conclusion.reason += " while pairing mode was off (WhisperPair)";
    } else if (facts.pairing_mode) {
      conclusion.reason += " while in pairing mode";
    } else {
      conclusion.reason += "; pairing-mode state unknown";
    }
    if (facts.response_len > 0) {
      conclusion.reason += " (response ";
      conclusion.reason += std::to_string(facts.response_len);
      conclusion.reason += " bytes)";
    }
    return conclusion;
  }

  conclusion.verdict = FastPairVerdict::GREEN;
  if (facts.peer_error)
    conclusion.reason = "rejected invalid-signature request (ATT error)";
  else
    conclusion.reason = "ignored invalid-signature request (no response)";
  return conclusion;
}

}  // namespace marauder
