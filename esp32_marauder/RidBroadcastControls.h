#pragma once
#include <stdint.h>
#include "MenuInputRepeat.h"

// Input state shared by the joystick and keyboard front ends. Actions retain
// the touch toolbar IDs; 7 enters placement and 8 places at the cursor.
class RidBroadcastControls {
 public:
  bool placing = false;
  uint8_t selected = 0;
  int16_t cursorX = 500;
  int16_t cursorY = 500;

  uint8_t action() const {
    static const uint8_t actions[] = {7, 1, 2, 3, 4, 5, 6, 0};
    return actions[selected];
  }

  int update(bool up, bool down, bool left, bool right, bool select,
             bool back, uint32_t now) {
    if (waitingForRelease) {
      if (!(up || down || left || right || select || back)) waitingForRelease = false;
      return -1;
    }
    const bool goBack = back && !backDown;
    backDown = back;
    if (goBack) {
      placing = false;
      selectDown = false;
      waitingForRelease = true;
      return -1;
    }
    if (select && !selectDown) {
      selectAt = now;
      held = false;
    }
    if (select && placing && !held && uint32_t(now - selectAt) >= 700) {
      placing = false;
      held = true;
    }
    const bool activate = !select && selectDown && !held;
    selectDown = select;
    if (activate) {
      if (placing) return 8;
      if (action() == 7) { placing = true; return -1; }
      return action();
    }
    const bool u = repeat[0].update(up, now);
    const bool d = repeat[1].update(down, now);
    const bool l = repeat[2].update(left, now);
    const bool r = repeat[3].update(right, now);
    if (placing) {
      cursorX += (int(r) - int(l)) * 25;
      cursorY += (int(d) - int(u)) * 25;
      if (cursorX < 0) cursorX = 0;
      if (cursorX > 1000) cursorX = 1000;
      if (cursorY < 0) cursorY = 0;
      if (cursorY > 1000) cursorY = 1000;
    } else {
      if (l || u) selected = (selected + 7) % 8;
      else if (r || d) selected = (selected + 1) % 8;
    }
    return -1;
  }

 private:
  bool waitingForRelease = true;
  bool selectDown = false;
  bool backDown = false;
  bool held = false;
  uint32_t selectAt = 0;
  MenuInputRepeat repeat[4];
};
