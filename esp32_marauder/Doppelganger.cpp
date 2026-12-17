#include "Doppelganger.h"

namespace Doppelganger {

void init_session(Session& s, uint32_t now_ms) {
  s.start_ms = now_ms;
  s.first_tx_ms = 0;
  s.first_ap_ms = 0;
  s.last_alive_ms = 0;
  s.disconnect_ms = 0;
  s.commits = 0;
  s.ap_ok = 0;
  s.ap_act = 0;
  s.ap_fail = 0;
  s.had_activity = false;
  s.terminal = false;
  s.verdict = V_PENDING;
}

void apply_event(Session& s, Event ev, uint32_t now_ms) {
  switch (ev) {
    case E_COMMIT_TX:
      s.commits++;
      if (s.first_tx_ms == 0) s.first_tx_ms = now_ms;
      if (!s.terminal && s.verdict == V_PENDING) s.verdict = V_PROBING;
      break;
    case E_AP_COMMIT_OK:
      s.ap_ok++;
      if (s.first_ap_ms == 0) s.first_ap_ms = now_ms;
      if (!s.terminal && (s.verdict == V_PROBING || s.verdict == V_NO_RESPONSE ||
                          s.verdict == V_REJECTED || s.verdict == V_PENDING))
        s.verdict = V_OBSERVING;
      break;
    case E_AP_COMMIT_ACT:
      s.ap_act++;
      if (s.first_ap_ms == 0) s.first_ap_ms = now_ms;
      if (!s.terminal && (s.verdict == V_PROBING || s.verdict == V_NO_RESPONSE ||
                          s.verdict == V_REJECTED || s.verdict == V_PENDING))
        s.verdict = V_OBSERVING;
      break;
    case E_AP_COMMIT_FAIL:
      s.ap_fail++;
      if (s.first_ap_ms == 0) s.first_ap_ms = now_ms;
      // A refusal is only the story while nothing has been accepted; OBSERVING
      // (a real accept happened) keeps its own trajectory.
      if (!s.terminal && (s.verdict == V_PROBING || s.verdict == V_NO_RESPONSE))
        s.verdict = V_REJECTED;
      break;
    case E_VICTIM_ALIVE:
      s.had_activity = true;
      s.last_alive_ms = now_ms;
      break;
    case E_VICTIM_DISCONNECT:
      s.disconnect_ms = now_ms;
      // A drop while our competing instance is live is the kill signature.
      // Terminal verdicts stay latched: a much later deauth is likely an
      // unrelated roam.
      if (!s.terminal && (s.verdict == V_OBSERVING || s.verdict == V_NO_BASELINE)) {
        s.verdict = V_VULNERABLE;
        s.terminal = true;
      }
      break;
  }
}

Verdict verdict_of(const Session& s, uint32_t now_ms) {
  if (s.terminal) return s.verdict;

  if (s.verdict == V_OBSERVING || s.verdict == V_NO_BASELINE) {
    if (s.had_activity && s.last_alive_ms != 0) {
      if (now_ms - s.last_alive_ms > SILENCE_VULNERABLE_MS) {
        // Const cast is fine: latching on a const view mirrors the mutable
        // path the caller takes through apply_event-driven copies.
        return V_VULNERABLE;
      }
      if (s.first_ap_ms != 0 && now_ms - s.first_ap_ms > SURVIVOR_OBSERVE_MS)
        return V_SURVIVED;
      // Recent activity: still watching (also recovers from NO_BASELINE).
      return V_OBSERVING;
    } else if (s.first_ap_ms != 0 && now_ms - s.first_ap_ms > PROBATION_WINDOW_MS) {
      return V_NO_BASELINE;
    }
  }

  if (s.verdict == V_PROBING && s.commits > 0 && s.ap_ok == 0 && s.ap_act == 0 &&
      s.ap_fail == 0 && now_ms - s.first_tx_ms > NO_RESPONSE_MS)
    return V_NO_RESPONSE;

  return s.verdict;
}

Verdict refresh(Session& s, uint32_t now_ms) {
  const Verdict v = verdict_of(s, now_ms);
  s.verdict = v;
  if (v == V_VULNERABLE || v == V_SURVIVED) s.terminal = true;
  return v;
}

const char* verdict_str(Verdict v) {
  switch (v) {
    case V_PENDING: return "PENDING";
    case V_PROBING: return "PROBING";
    case V_NO_RESPONSE: return "NO RESPONSE";
    case V_REJECTED: return "REJECTED";
    case V_OBSERVING: return "OBSERVING";
    case V_VULNERABLE: return "VULNERABLE";
    case V_SURVIVED: return "SURVIVED";
    case V_NO_BASELINE: return "NO BASELINE";
  }
  return "PENDING";
}

}  // namespace Doppelganger
