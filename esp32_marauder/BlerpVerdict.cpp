#include "BlerpVerdict.h"

namespace marauder {

const char* blerpVerdictName(BlerpVerdict verdict) {
  switch (verdict) {
    case BlerpVerdict::RED:
      return "RED";
    case BlerpVerdict::AMBER:
      return "AMBER";
    case BlerpVerdict::GREEN:
      return "GREEN";
    case BlerpVerdict::SKIP:
    default:
      return "SKIP";
  }
}

BlerpProbeConclusion blerpConclude(const BlerpProbeFacts& facts) {
  BlerpProbeConclusion conclusion;

  if (!facts.connected) {
    conclusion.verdict = BlerpVerdict::SKIP;
    conclusion.reason = "connection failed or timed out";
    return conclusion;
  }

  if (facts.encrypted) {
    if (facts.authenticated) {
      conclusion.verdict = BlerpVerdict::AMBER;
      conclusion.reason = "stranger pairing completed with authentication";
    } else {
      conclusion.verdict = BlerpVerdict::RED;
      conclusion.reason = "stranger established unauthenticated encryption";
    }
    if (facts.key_size > 0 && facts.key_size < 16) {
      conclusion.reason += ", weak ";
      conclusion.reason += std::to_string(facts.key_size);
      conclusion.reason += "-bit key (legacy downgrade accepted)";
    }
    return conclusion;
  }

  if (facts.timed_out) {
    conclusion.verdict = BlerpVerdict::GREEN;
    conclusion.reason = "no SMP response to security request";
    return conclusion;
  }

  if (facts.peer_rejected) {
    conclusion.verdict = BlerpVerdict::GREEN;
    conclusion.reason = "peer rejected security request; no re-pairing with stranger";
    return conclusion;
  }

  conclusion.verdict = BlerpVerdict::GREEN;
  conclusion.reason = "no unauthenticated re-pairing observed";
  return conclusion;
}

}  // namespace marauder
