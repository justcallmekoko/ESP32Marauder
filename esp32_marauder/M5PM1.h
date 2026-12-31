#pragma once

#ifndef M5PM1_h
#define M5PM1_h

#include <Arduino.h>

#include "configs.h"

#ifdef HAS_M5PM1

// M5Stack M5PM1 power management chip (StickS3). Only what Marauder needs:
// power up the peripheral rails and the LCD, and read the battery voltage.
#define M5PM1_ADDR          0x6E
#define M5PM1_REG_PWR_CFG   0x06
#define M5PM1_REG_I2C_CFG   0x09
#define M5PM1_REG_WDT_CNT   0x0A
#define M5PM1_REG_GPIO_MODE 0x10
#define M5PM1_REG_GPIO_OUT  0x11
#define M5PM1_REG_GPIO_DRV  0x13
#define M5PM1_REG_GPIO_FUNC 0x16
#define M5PM1_REG_VBAT_L    0x22

// Returns false if the chip does not answer.
bool m5pm1PowerInit();

// Battery voltage in millivolts, or -1 if the read fails.
int m5pm1BatteryMillivolts();

#endif  // HAS_M5PM1

#endif  // M5PM1_h
