#ifndef Doppelganger_h
#define Doppelganger_h

// Pure verdict logic for the Doppelganger PoC (WPA3-ECC SAE, 802.11-2021
// section 12.4.4.6). The attacker replays a competing SAE Commit using an
// already-associated station's MAC. Vulnerable APs tear down (or overwrite)
// the operating station's state when they accept the clone's exchange,
// without any deauth on air. This module turns the observed radio events per
// victim into a verdict; it is free of Arduino/hardware dependencies so it is
// unit-testable on the host (test/test_doppelganger).

#include <stdint.h>
#include <string.h>

namespace Doppelganger {

// Cadence and windows (milliseconds).
static const uint32_t EXCHANGE_INTERVAL_MS = 2000;  // per-victim recommit cadence
static const uint32_t NO_RESPONSE_MS = 6000;        // AP silent to all commits => AP ignores us
static const uint32_t PROBATION_WINDOW_MS = 10000;  // impact window after first AP accept
static const uint32_t SILENCE_VULNERABLE_MS = 8000; // victim quiet this long after activity => dropped
static const uint32_t SURVIVOR_OBSERVE_MS = 20000;  // victim still alive this long => survived

enum Verdict : uint8_t {
  V_PENDING = 0,    // no commit sent yet
  V_PROBING,        // commits sent, no AP response yet
  V_NO_RESPONSE,    // AP never answered our commits
  V_REJECTED,       // AP refused our commits outright (e.g. status 30): live
                    // session defended; a later accept still upgrades to OBSERVING
  V_OBSERVING,      // AP accepted our competing instance; watching the victim
  V_VULNERABLE,     // victim lost service after the AP accepted our commit
  V_SURVIVED,       // victim stayed associated and active through observation
  V_NO_BASELINE,    // AP accepted but victim traffic never seen: impact unverifiable
};

enum Event : uint8_t {
  E_COMMIT_TX = 0,  // we sent an SAE Commit as the victim
  E_AP_COMMIT_OK,   // AP answered our commit with status 0
  E_AP_COMMIT_ACT,  // AP answered with status 76 (anti-clogging token)
  E_AP_COMMIT_FAIL, // AP answered with any other status
  E_VICTIM_ALIVE,   // data frame seen involving the victim
  E_VICTIM_DISCONNECT, // deauth/disassoc seen between victim and the AP
};

struct Session {
  uint32_t start_ms;
  uint32_t first_tx_ms;
  uint32_t first_ap_ms;   // first AP response to one of our commits
  uint32_t last_alive_ms; // last victim data activity
  uint32_t disconnect_ms; // victim deauth/disassoc observation
  uint32_t commits;
  uint32_t ap_ok;
  uint32_t ap_act;
  uint32_t ap_fail;
  bool had_activity; // victim was ever seen active (needed for impact claims)
  bool terminal;     // verdict latched (VULNERABLE / SURVIVED)
  Verdict verdict;
};

void init_session(Session& s, uint32_t now_ms);

// Apply an observed event. Terminal verdicts are sticky.
void apply_event(Session& s, Event ev, uint32_t now_ms);

// Time-derived verdict. Call periodically; may latch terminal verdicts.
Verdict verdict_of(const Session& s, uint32_t now_ms);

// verdict_of + latch the result into the session (terminal verdicts stick).
Verdict refresh(Session& s, uint32_t now_ms);

const char* verdict_str(Verdict v);

}  // namespace Doppelganger

#endif
