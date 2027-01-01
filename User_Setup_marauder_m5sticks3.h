#define USER_SETUP_INFO "User_Setup"

// M5Stack StickS3: ST7789P3 135x240
#define CGRAM_OFFSET
#define ST7789_2_DRIVER
#define TFT_RGB_ORDER TFT_RGB
#define TFT_WIDTH  135
#define TFT_HEIGHT 240

#define TFT_BACKLIGHT_ON HIGH
#define TFT_BL   38
#define TFT_RST  21
#define TFT_DC   45
#define TFT_MOSI 39
#define TFT_SCLK 40
#define TFT_CS   41
#define TOUCH_CS -1

#define LOAD_GLCD
#define LOAD_FONT2
#define LOAD_FONT4
#define LOAD_FONT6
#define LOAD_FONT7
#define LOAD_FONT8
#define LOAD_GFXFF
#define SMOOTH_FONT

#define SPI_FREQUENCY       20000000
#define SPI_READ_FREQUENCY  20000000
#define SPI_TOUCH_FREQUENCY  2500000
#define USE_HSPI_PORT
