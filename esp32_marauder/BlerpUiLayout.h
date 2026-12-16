#ifndef BLERP_UI_LAYOUT_H
#define BLERP_UI_LAYOUT_H

#include <cstdint>

namespace marauder {

// Coordinates are in the display's current rotation, not the panel's
// unrotated TFT_WIDTH/TFT_HEIGHT. This covers portrait and Cardputer layouts.
struct BlerpUiLayout {
  int16_t width = 0;
  int16_t height = 0;
  int16_t header_y = 0;
  int16_t header_h = 0;
  int16_t activity_y = 0;
  int16_t activity_h = 0;
  int16_t findings_y = 0;
  int16_t findings_h = 0;
  int16_t list_y = 0;
  int16_t list_bottom = 0;
  int16_t footer_y = 0;
  int16_t row_h = 0;
  uint8_t visible_rows = 0;
  bool touch_exit = false;
};

inline BlerpUiLayout blerpUiLayout(int16_t width, int16_t height,
                                  int16_t status_h, bool touch_exit,
                                  uint8_t finding_capacity) {
  BlerpUiLayout layout;
  layout.width = width;
  layout.height = height;
  layout.header_y = status_h;
  layout.touch_exit = touch_exit;
  const bool tiny = height < 100;
  layout.header_h = tiny ? 8 : 16;
  layout.activity_y = status_h + layout.header_h + (touch_exit ? 16 : 0);
  const bool roomy = height >= 200;
  layout.activity_h = tiny ? 28 : (roomy ? 80 : 48);
  layout.findings_y = layout.activity_y + layout.activity_h;
  layout.findings_h = tiny ? 0 : (roomy ? 18 : 12);
  layout.list_y = layout.findings_y + layout.findings_h;
  layout.footer_y = height - (tiny ? 8 : (roomy ? 16 : 12));
  layout.list_bottom = layout.footer_y;
  layout.row_h = tiny ? 12 : (roomy ? 30 : 24);
  int16_t rows = (layout.list_bottom - layout.list_y) / layout.row_h;
  if (rows < 0) rows = 0;
  if (rows > finding_capacity) rows = finding_capacity;
  layout.visible_rows = static_cast<uint8_t>(rows);
  return layout;
}

}  // namespace marauder

#endif
