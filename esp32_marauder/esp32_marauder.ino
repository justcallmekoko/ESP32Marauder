/* FLASH SETTINGS
Board: LOLIN D32
 Frequency: 80MHz
Partition Scheme: Minimal SPIFFS
https://www.online-utility.org/image/convert/to/XBM
*/

#include "configs.h"
#ifdef MARAUDER_WS_C5_35
  #include "ws_c5_exio.h"  // backlight PWM lives on the I/O expander
#endif

#ifndef HAS_SCREEN
  #define MenuFunctions_h
  #define Display_h
#endif

#include <stdio.h>

#ifdef HAS_GPS
  #include "GpsInterface.h"
#endif

#include "Assets.h"
#include "WiFiScan.h"
#ifdef HAS_SD
  #include "SDInterface.h"
#endif
#include "Buffer.h"

#ifdef HAS_FLIPPER_LED
  #include "flipperLED.h"
#elif defined(XIAO_ESP32_S3) || defined(XIAO_ESP32_C5)
  #include "xiaoLED.h"
#elif defined(MARAUDER_M5STICKC) || defined(MARAUDER_M5STICKCP2)
  #include "stickcLED.h"
#elif defined(HAS_NEOPIXEL_LED) || defined(HAS_T_DONGLE_LED)
  #include "LedInterface.h"
#endif

#include "settings.h"
#include "CommandLine.h"
#include "ReconMission.h"
#if defined(HAS_CSI_MOTION)
  #include "CsiMotionMonitor.h"
#endif
#include "lang_var.h"

#ifdef HAS_T_DONGLE_DISPLAY
  #include "TDongleDisplay.h"
#endif

#ifdef HAS_BATTERY
  #include "BatteryInterface.h"
#endif

#ifdef HAS_SCREEN
  #include "Display.h"
  #include "MenuFunctions.h"
#endif

#ifdef MARAUDER_M5STACK_CORE2_AWS
  static void core2AxpWrite(uint8_t reg, uint8_t value) {
    Wire.beginTransmission(0x34);
    Wire.write(reg);
    Wire.write(value);
    Wire.endTransmission();
  }

  static uint8_t core2AxpRead(uint8_t reg) {
    Wire.beginTransmission(0x34);
    Wire.write(reg);
    Wire.endTransmission(false);
    Wire.requestFrom(0x34, 1);
    return Wire.available() ? Wire.read() : 0;
  }

  static void core2SetBacklight(uint8_t duty) {
    uint8_t outputs = core2AxpRead(0x12);
    if (duty == 0) {
      // Core2 drives the LCD backlight from DCDC3 (bit 1), not LDO2.
      core2AxpWrite(0x12, outputs & ~(1 << 1));
      return;
    }

    const uint16_t millivolts = map(duty, 1, 255, 2500, 3300);
    const uint8_t step = (millivolts - 700) / 25;
    core2AxpWrite(0x27, (core2AxpRead(0x27) & 0x80) | (step & 0x7f));
    core2AxpWrite(0x12, outputs | (1 << 1));
  }

  static void core2PowerInit() {
    Wire.begin(I2C_SDA, I2C_SCL, 400000U);
    // LDO2 supplies LCD logic/SD at 3.3 V. LDO3 is the vibration motor and
    // must remain disabled during normal operation.
    core2AxpWrite(0x28, 0xf2);
    // DCDC3 supplies the Core2 LCD backlight; start at M5Stack's 2.8 V.
    core2AxpWrite(0x27, (core2AxpRead(0x27) & 0x80) | 0x54);
    core2AxpWrite(0x82, 0xff); // battery and power ADCs
    // DCDC1 (ESP32), DCDC3 (backlight), and LDO2 (LCD logic/SD) on;
    // explicitly force LDO3 (vibration) off.
    core2AxpWrite(0x12, (core2AxpRead(0x12) & ~(1 << 3)) | 0x07);

    // GPIO4 resets both the LCD and touch controller on Core2.
    core2AxpWrite(0x95, (core2AxpRead(0x95) & 0x72) | 0x84);
    core2AxpWrite(0x96, core2AxpRead(0x96) & ~0x02);
    delay(100);
    core2AxpWrite(0x96, core2AxpRead(0x96) | 0x02);
    delay(100);
  }
#endif

#ifdef HAS_BUTTONS
  #include "Switches.h"
  
  #if (U_BTN >= 0)
    Switches u_btn = Switches(U_BTN, 1000, U_PULL);
  #endif
  #if (D_BTN >= 0)
    Switches d_btn = Switches(D_BTN, 1000, D_PULL);
  #endif
  #if (L_BTN >= 0)
    Switches l_btn = Switches(L_BTN, 1000, L_PULL);
  #endif
  #if (R_BTN >= 0)
    Switches r_btn = Switches(R_BTN, 1000, R_PULL);
  #endif
  #if (C_BTN >= 0)
    Switches c_btn = Switches(C_BTN, 1000, C_PULL);
  #endif
  #if defined(MARAUDER_POOM) && (B_BTN >= 0)
    Switches b_btn = Switches(B_BTN, 1000, B_PULL);
  #endif

#endif

WiFiScan wifi_scan_obj;
EvilPortal evil_portal_obj;
Buffer buffer_obj;
Settings settings_obj;
CommandLine cli_obj;
ReconMission recon_obj;
#if defined(HAS_CSI_MOTION)
  CsiMotionMonitor csi_motion_obj;
#endif

#ifdef HAS_T_DONGLE_DISPLAY
  TDongleDisplay t_dongle_display;
#endif

#ifdef HAS_GPS
  GpsInterface gps_obj;
#endif

#ifdef HAS_BATTERY
  BatteryInterface battery_obj;
#endif

#ifdef HAS_SCREEN
  Display display_obj;
  MenuFunctions menu_function_obj;
#endif

#if defined(HAS_SD) && !defined(HAS_C5_SD)
  SDInterface sd_obj;
#endif

#ifdef HAS_FLIPPER_LED
  flipperLED flipper_led;
#elif defined(XIAO_ESP32_S3) || defined(XIAO_ESP32_C5)
  xiaoLED xiao_led;
#elif defined(MARAUDER_M5STICKC) || defined(MARAUDER_M5STICKCP2)
  stickcLED stickc_led;
#elif defined(HAS_NEOPIXEL_LED) || defined(HAS_T_DONGLE_LED)
  LedInterface led_obj;
#endif

const String PROGMEM version_number = MARAUDER_VERSION;

#ifdef HAS_NEOPIXEL_LED
  #ifdef MARAUDER_POOM
    PoomWs2812 strip(Pixels, PIN);
  #elif defined(MARAUDER_C5)
    Ws2812c2020V6 strip(Pixels, PIN);
  #else
    Adafruit_NeoPixel strip = Adafruit_NeoPixel(Pixels, PIN, NEO_GRB + NEO_KHZ800);
  #endif
#endif

uint32_t currentTime  = 0;

// PWM Brightness Control
#ifdef HAS_SCREEN
  #include <Preferences.h>
  #define BL_CHANNEL 0
  #define BL_FREQ 5000
  #define BL_RESOLUTION 8
  const uint8_t BL_LEVELS[] = {26, 51, 77, 102, 128, 153, 179, 204, 230, 255};
  const uint8_t BL_NUM_LEVELS = 10;
  uint8_t bl_level_idx = 9; // default full brightness
  Preferences bl_prefs;
  #ifdef MARAUDER_WS_C5_35
    bool ws_backlight_bus_ready = false;
  #endif
#endif

// Helper macros for LEDC API compatibility (2.x vs 3.x board package)
#ifdef HAS_SCREEN
  #ifndef HAS_MINI_SCREEN
    #if defined(MARAUDER_WS_C5_35)
      // Backlight is the I/O expander's PWM register (0x24 reg 0x05), not a GPIO
      // (TFT_BL is -1 on this board).
      #define BL_SETUP()       do {} while (0)
      #define BL_SET(duty)     do { if (ws_backlight_bus_ready) ws_exio_write(WS_EXIO_PWM_REG, (duty)); } while (0)
    #elif ESP_ARDUINO_VERSION_MAJOR >= 3
      #define BL_SETUP()       ledcAttach(TFT_BL, BL_FREQ, BL_RESOLUTION)
      #define BL_SET(duty)     ledcWrite(TFT_BL, (duty))
    #else
      #define BL_SETUP()       do { ledcSetup(BL_CHANNEL, BL_FREQ, BL_RESOLUTION); ledcAttachPin(TFT_BL, BL_CHANNEL); } while(0)
      #define BL_SET(duty)     ledcWrite(BL_CHANNEL, (duty))
    #endif
  #endif
#endif

#ifndef HAS_MINI_SCREEN
  void brightnessInit() {
    #ifdef HAS_SCREEN
      bl_prefs.begin("backlight", false);
      bl_level_idx = bl_prefs.getUChar("level", 9);
      if (bl_level_idx >= BL_NUM_LEVELS) bl_level_idx = 9;
      #ifdef MARAUDER_M5STACK_CORE2_AWS
        core2SetBacklight(BL_LEVELS[bl_level_idx]);
      #else
        BL_SETUP();
        BL_SET(BL_LEVELS[bl_level_idx]);
      #endif
    #endif
  }

  void brightnessCycle() {
    #ifdef HAS_SCREEN
      bl_level_idx = (bl_level_idx + 1) % BL_NUM_LEVELS;
      #ifdef MARAUDER_M5STACK_CORE2_AWS
        core2SetBacklight(BL_LEVELS[bl_level_idx]);
      #else
        BL_SET(BL_LEVELS[bl_level_idx]);
      #endif
      bl_prefs.putUChar("level", bl_level_idx);
      Serial.print(F("[Brightness] Level "));
      Serial.print(bl_level_idx + 1);
      Serial.print(F("/"));
      Serial.print(BL_NUM_LEVELS);
      Serial.print(F(" ("));
      Serial.print(BL_LEVELS[bl_level_idx] * 100 / 255);
      Serial.println(F("%)"));
    #endif
  }

  uint8_t getBrightnessLevel() {
    #ifdef HAS_SCREEN
      return bl_level_idx;
    #else
      return 0;
    #endif
  }

  void brightnessSave(uint8_t level) {
    #ifdef HAS_SCREEN
      if (level >= BL_NUM_LEVELS) level = BL_NUM_LEVELS - 1;
      bl_level_idx = level;
      #ifdef MARAUDER_M5STACK_CORE2_AWS
        core2SetBacklight(BL_LEVELS[bl_level_idx]);
      #else
        BL_SET(BL_LEVELS[bl_level_idx]);
      #endif
      bl_prefs.putUChar("level", bl_level_idx);
    #endif
  }

  void backlightOn() {
    #ifdef HAS_SCREEN
      // TFT_eSPI::init() reconfigures the backlight pin. Reattach PWM before
      // restoring the saved duty so display reinitialization cannot force the
      // backlight to full brightness.
      #ifdef MARAUDER_M5STACK_CORE2_AWS
        core2SetBacklight(BL_LEVELS[bl_level_idx]);
      #else
        BL_SETUP();
        BL_SET(BL_LEVELS[bl_level_idx]);
      #endif
    #endif
  }

  void backlightOff() {
    #ifdef HAS_SCREEN
      #ifdef MARAUDER_M5STACK_CORE2_AWS
        core2SetBacklight(0);
      #else
        BL_SET(0);
      #endif
    #endif
  }
#else
  void backlightOn() {
    #ifdef HAS_SCREEN
      #if defined(MARAUDER_MINI) || defined(MARAUDER_MINI_V3)
        digitalWrite(TFT_BL, LOW);
      #elif !defined(MARAUDER_POOM)
        digitalWrite(TFT_BL, HIGH);
      #endif
    #endif
  }

  void backlightOff() {
    #ifdef HAS_SCREEN
      #if defined(MARAUDER_MINI) || defined(MARAUDER_MINI_V3)
        digitalWrite(TFT_BL, HIGH);
      #elif !defined(MARAUDER_POOM)
        digitalWrite(TFT_BL, LOW);
      #endif
    #endif
  }
#endif

#ifdef HAS_C5_SD
  SPIClass sharedSPI(SPI);
  SDInterface sd_obj = SDInterface(&sharedSPI, SD_CS);
#endif

void setup()
{
  randomSeed(esp_random());
  
  #ifndef DEVELOPER
    esp_log_level_set("*", ESP_LOG_NONE);
  #endif
  
  #if defined(XIAO_ESP32_S3_TOUCH) && ARDUINO_USB_CDC_ON_BOOT
    // Startup logging must not delay the screen while USB is unavailable.
    // Restore the normal bounded CLI timeout once initialization finishes.
    Serial.setTxTimeoutMs(0);
  #endif
  Serial.begin(115200);

  #ifdef HAS_ACT_LED
    pinMode(ACT_LED_PIN, OUTPUT);
    delay(100);
    digitalWrite(ACT_LED_PIN, LOW);
  #endif

  #ifdef HAS_C5_SD
    sharedSPI.begin(SD_SCK, SD_MISO, SD_MOSI);
    delay(100);
  #endif

  #if defined(MARAUDER_M5STICKCP2) // Prevent StickCP2 from turning off when disconnect USB cable
    pinMode(POWER_HOLD_PIN, OUTPUT);
    digitalWrite(POWER_HOLD_PIN, HIGH);
  #endif
  
  #if defined(HAS_SCREEN) && !defined(MARAUDER_POOM) && !defined(MARAUDER_M5STACK_CORE2_AWS) && !defined(MARAUDER_WS_C5_35)
    pinMode(TFT_BL, OUTPUT);
  #endif

  #ifdef MARAUDER_M5STACK_CORE2_AWS
    core2PowerInit();
  #endif
  
  backlightOff();
  #if BATTERY_ANALOG_ON == 1
    pinMode(BATTERY_PIN, OUTPUT);
    pinMode(CHARGING_PIN, INPUT);
  #endif
  
  // Preset SPI CS pins to avoid bus conflicts
  #ifdef XIAO_ESP32_S3_TOUCH
    // The unused card slot still shares the LCD bus. Keep any inserted card
    // deselected even though this target does not initialize the SD driver.
    pinMode(XIAO_SD_CS, OUTPUT);
    digitalWrite(XIAO_SD_CS, HIGH);
  #endif
  #if defined(HAS_SCREEN) && !defined(MARAUDER_POOM)
    digitalWrite(TFT_CS, HIGH);
  #endif
  
  #if defined(HAS_SD) && !defined(HAS_C5_SD)
    pinMode(SD_CS, OUTPUT);

    delay(10);
  
    digitalWrite(SD_CS, HIGH);

    delay(10);
  #endif

  Serial.println("ESP-IDF version is: " + String(esp_get_idf_version()));

  #ifdef HAS_PSRAM
    if (!psramInit()) {
      Serial.println(F("PSRAM not available"));
    }
  #endif

  #ifdef HAS_SIMPLEX_DISPLAY
    #if defined(HAS_SD)
      // Do some SD stuff
      if(!sd_obj.initSD())
        Serial.println(F("SD Card NOT Supported"));

    #endif
  #endif

  #ifdef HAS_SCREEN
    display_obj.RunSetup();
    display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
  #endif

  // Init PWM brightness AFTER display init (so ledcAttach overrides TFT_eSPI's pinMode)
  #ifndef HAS_MINI_SCREEN
    brightnessInit();
    backlightOff();
  #endif

  #ifdef HAS_SCREEN
    display_obj.drawBootSplash();
  #endif


  #ifdef MARAUDER_WS_C5_35
    // Keep the expander backlight off until the splash is on the glass. Enabling
    // it earlier lets brightnessInit() light the panel while it still shows its
    // own memory (static after power-on, the previous picture after reset). The
    // glass lags panel memory by a few frames, hence the short wait.
    delay(150);
    ws_backlight_bus_ready = true;
  #endif
  backlightOn(); // Need this

  #ifdef HAS_SCREEN
    // Do some stealth mode stuff
    #if defined(HAS_BUTTONS) && (C_BTN >= 0)
      if (c_btn.justPressed()) {
        display_obj.headless_mode = true;

        backlightOff();
      }
    #endif
  #endif

  settings_obj.begin();

  const char* type = settings_obj.getSettingType("wu");

  if (type == nullptr || type[0] == '\0') {
    Serial.println(F("Current settings format not supported. Installing new default settings..."));
    settings_obj.createDefaultSettings(SPIFFS);
  }

  #ifndef HAS_SIMPLEX_DISPLAY
    #if defined(HAS_SD)
      // Do some SD stuff
      if(!sd_obj.initSD())
        Serial.println(F("SD Card NOT Supported"));

    #endif
  #endif

  wifi_scan_obj.RunSetup();

  #ifdef HAS_T_DONGLE_DISPLAY
    t_dongle_display.begin();
  #endif

  evil_portal_obj.setup();

  #ifdef HAS_BATTERY
    battery_obj.RunSetup();
  #endif

  #ifdef HAS_BATTERY
    battery_obj.battery_level = battery_obj.getBatteryLevel();
  #endif

  // Do some LED stuff
  #ifdef HAS_FLIPPER_LED
    flipper_led.RunSetup();
  #elif defined(XIAO_ESP32_S3) || defined(XIAO_ESP32_C5)
    xiao_led.RunSetup();
  #elif defined(MARAUDER_M5STICKC)
    stickc_led.RunSetup();
  #elif defined(HAS_NEOPIXEL_LED) || defined(HAS_T_DONGLE_LED)
    led_obj.RunSetup();
  #endif

  #ifdef HAS_GPS
    gps_obj.begin();
  #endif

  #ifdef HAS_SCREEN  
    display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
  #endif

  #ifdef HAS_SCREEN
    #if defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV)
      display_obj.clearScreen();
    #endif
    menu_function_obj.RunSetup();
  #endif

  /*char ssidBuf[64] = {0};  // or prefill with existing SSID
  if (keyboardInput(ssidBuf, sizeof(ssidBuf), "Enter SSID")) {
    // user pressed OK
    Serial.println(ssidBuf);
  } else {
    Serial.println(F("User exited keyboard"));
  }

  menu_function_obj.changeMenu(menu_function_obj.current_menu);*/

  wifi_scan_obj.StartScan(WIFI_SCAN_OFF);
  
  cli_obj.RunSetup();

  #if defined(XIAO_ESP32_S3_TOUCH) && ARDUINO_USB_CDC_ON_BOOT
    // Preserve complete runtime CLI replies when a connected host needs time
    // to drain its FIFO. These are Arduino-ESP32 3.3.12's native defaults;
    // restoring them does not wait for a serial connection.
    #if ARDUINO_USB_MODE
      Serial.setTxTimeoutMs(100);  // Hardware USB Serial/JTAG
    #else
      Serial.setTxTimeoutMs(250);  // TinyUSB CDC
    #endif
  #endif
}


void loop()
{
  currentTime = millis();
  bool mini = false;

  #ifdef SCREEN_BUFFER
    #ifndef HAS_ILI9341
      mini = true;
    #endif
  #endif

  #if (defined(HAS_ILI9341) && !defined(MARAUDER_CYD_2USB) && !defined(XIAO_ESP32_S3_TOUCH))
    #if defined(HAS_BUTTONS) && (C_BTN >= 0)
      if (c_btn.isHeld()) {
        if (menu_function_obj.disable_touch)
          menu_function_obj.disable_touch = false;
        else
          menu_function_obj.disable_touch = true;

        menu_function_obj.updateStatusBar();

        while (!c_btn.justReleased())
          delay(1);
      }
    #endif
  #endif

  // Update all of our objects
  cli_obj.main(currentTime);
  wifi_scan_obj.main(currentTime);
  recon_obj.main(currentTime);
  #if defined(HAS_CSI_MOTION)
    csi_motion_obj.main(currentTime);
  #endif

  #ifdef HAS_T_DONGLE_DISPLAY
    t_dongle_display.update(currentTime, wifi_scan_obj);
  #endif

  #ifdef HAS_GPS
    gps_obj.main();
  #endif

  // Save buffer to SD and/or serial
  buffer_obj.save();

  #ifdef HAS_BATTERY
    battery_obj.main(currentTime);
  #endif
  if ((wifi_scan_obj.currentScanMode != WIFI_PACKET_MONITOR) ||
      (mini)) {
    #ifdef HAS_SCREEN
      menu_function_obj.main(currentTime);
    #endif
  }
  #ifdef HAS_FLIPPER_LED
    flipper_led.main();
  #elif defined(XIAO_ESP32_S3) || defined(XIAO_ESP32_C5)
    xiao_led.main();
  #elif defined(MARAUDER_M5STICKC)
    stickc_led.main();
  #elif defined(HAS_T_DONGLE_LED)
    // The LED shares GPIO2/GPIO7 with the display/SD bus. Always make it the
    // final writer so later SPI activity cannot leave it latched white.
    led_obj.refresh();
  #elif defined(HAS_NEOPIXEL_LED)
    led_obj.main(currentTime);
  #endif

  #ifdef MARAUDER_POOM
    display_obj.tft.display();
  #endif

  #ifdef HAS_SCREEN
    delay(1);
  #else
    delay(50);
  #endif
}
