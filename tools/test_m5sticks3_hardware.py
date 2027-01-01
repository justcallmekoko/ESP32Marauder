import json
import pathlib
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


class M5StickS3HardwareTests(unittest.TestCase):
    def test_pins(self):
        config = (ROOT / "esp32_marauder/configs.h").read_text()
        for contract in (
            "#define C_BTN 11",
            "#define D_BTN 12",
            "#define SD_CS   7",
            "#define SD_SCK  5",
            "#define SD_MISO 4",
            "#define SD_MOSI 6",
            "#define I2C_SDA 47",
            "#define I2C_SCL 48",
        ):
            self.assertIn(contract, config)

    def test_display_setup_matches_config(self):
        setup = (ROOT / "User_Setup_marauder_m5sticks3.h").read_text()
        for contract in ("TFT_MOSI 39", "TFT_SCLK 40", "TFT_CS   41",
                         "TFT_DC   45", "TFT_RST  21", "TFT_BL   38",
                         "#define USE_HSPI_PORT"):
            self.assertIn(contract, setup)

    def test_lcd_power_is_enabled_before_the_display(self):
        sketch = (ROOT / "esp32_marauder/esp32_marauder.ino").read_text()
        setup = sketch[sketch.index("void setup()"):]
        self.assertLess(setup.index("m5pm1PowerInit()"),
                        setup.index("display_obj.RunSetup()"))

    def test_build_and_installer_registration(self):
        registry = json.loads((ROOT / "installer/targets.json").read_text())
        self.assertIn("m5sticks3", {t["id"] for t in registry["targets"]})
        for workflow in ("build_parallel.yml", "nightly_build.yml"):
            contents = (ROOT / ".github/workflows" / workflow).read_text()
            self.assertIn("MARAUDER_M5STICKS3", contents)
            self.assertIn("User_Setup_marauder_m5sticks3.h", contents)


if __name__ == "__main__":
    unittest.main()
