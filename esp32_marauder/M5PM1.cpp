#include "M5PM1.h"

#ifdef HAS_M5PM1

#include <Wire.h>

static int m5pm1Read(uint8_t reg) {
  Wire.beginTransmission(M5PM1_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(M5PM1_ADDR, 1) != 1)
    return -1;
  return Wire.read();
}

static bool m5pm1Write(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(M5PM1_ADDR);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

static bool m5pm1Update(uint8_t reg, uint8_t clear_mask, uint8_t set_mask) {
  int value = m5pm1Read(reg);
  if (value < 0)
    return false;
  return m5pm1Write(reg, (value & ~clear_mask) | set_mask);
}

bool m5pm1PowerInit() {
  Wire.begin(I2C_SDA, I2C_SCL, 100000);

  // The chip sleeps when the bus is idle and drops the first transaction.
  bool found = false;
  for (uint8_t attempt = 0; attempt < 10 && !found; attempt++) {
    found = m5pm1Write(M5PM1_REG_I2C_CFG, 0x00);  // keep I2C awake
    if (!found)
      delay(20);
  }
  if (!found)
    return false;

  bool ok = m5pm1Write(M5PM1_REG_WDT_CNT, 0x00);
  // Charger, DCDC and LDO on. The 5 V boost output is left as it is.
  ok &= m5pm1Update(M5PM1_REG_PWR_CFG, 0x00, 0x07);
  // PM1 GPIO2 powers the LCD: plain GPIO, push-pull output, high.
  ok &= m5pm1Update(M5PM1_REG_GPIO_FUNC, 0x30, 0x00);
  ok &= m5pm1Update(M5PM1_REG_GPIO_MODE, 0x00, 0x04);
  ok &= m5pm1Update(M5PM1_REG_GPIO_DRV, 0x04, 0x00);
  ok &= m5pm1Update(M5PM1_REG_GPIO_OUT, 0x00, 0x04);
  delay(100);
  return ok;
}

int m5pm1BatteryMillivolts() {
  int low = m5pm1Read(M5PM1_REG_VBAT_L);
  int high = m5pm1Read(M5PM1_REG_VBAT_L + 1);
  if (low < 0 || high < 0)
    return -1;
  return (high << 8) | low;
}

#endif  // HAS_M5PM1
