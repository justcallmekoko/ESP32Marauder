#!/usr/bin/env python3
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HEADER = (ROOT / "esp32_marauder" / "Ws2812c2020V6.h").read_text()
SOURCE = (ROOT / "esp32_marauder" / "Ws2812c2020V6.cpp").read_text()
LED_HEADER = (ROOT / "esp32_marauder" / "LedInterface.h").read_text()
SKETCH = (ROOT / "esp32_marauder" / "esp32_marauder.ino").read_text()


def constant(name: str) -> int:
    match = re.search(rf"{name}\s*=\s*(\d+)", HEADER)
    if not match:
        raise AssertionError(f"missing {name}")
    return int(match.group(1))


class C5Ws2812cTimingTests(unittest.TestCase):
    def test_rmt_waveform_stays_inside_v6_datasheet_windows(self):
        tick_ns = 1_000_000_000 // constant("RMT_FREQUENCY_HZ")
        self.assertTrue(220 <= constant("T0H_TICKS") * tick_ns <= 380)
        self.assertTrue(580 <= constant("T1H_TICKS") * tick_ns <= 1000)
        self.assertTrue(580 <= constant("T0L_TICKS") * tick_ns <= 1000)
        self.assertTrue(580 <= constant("T1L_TICKS") * tick_ns <= 1000)
        self.assertGreaterEqual(constant("RESET_TIME_US"), 280)

    def test_custom_driver_is_scoped_to_marauder_c5(self):
        self.assertRegex(
            LED_HEADER,
            r"#elif defined\(MARAUDER_C5\)\s+#include \"Ws2812c2020V6.h\"",
        )
        self.assertRegex(
            SKETCH,
            r"#elif defined\(MARAUDER_C5\)\s+Ws2812c2020V6 strip\(Pixels, PIN\);",
        )
        self.assertIn("#include <Adafruit_NeoPixel.h>", LED_HEADER)
        self.assertTrue(SOURCE.startswith('#include "configs.h"'))
        self.assertIn("#ifdef MARAUDER_C5", SOURCE)
        self.assertIn("#endif  // MARAUDER_C5", SOURCE)


if __name__ == "__main__":
    unittest.main()
