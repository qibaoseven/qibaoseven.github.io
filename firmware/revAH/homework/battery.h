#ifndef OPENSTU_BATTERY_H
#define OPENSTU_BATTERY_H
#include <Arduino.h>
#include "hardware_pins.h"

// RevAH 电池采样：VSYS -> R9 320k -> ADC(GPIO0) -> R10 100k -> GND
// Vbat(mV) = analogReadMilliVolts(GPIO0) * (320+100)/100 = adc_mV * 4.2
static inline void batteryInit() {
  pinMode(BATT_ADC_PIN, INPUT);
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  analogSetPinAttenuation(BATT_ADC_PIN, ADC_11db);
#else
  analogSetPinAttenuation(BATT_ADC_PIN, ADC_11db);
#endif
  analogReadResolution(12);
  pinMode(CHRG_SENSE_PIN, INPUT);
  pinMode(STDBY_SENSE_PIN, INPUT);
}

static inline int batteryReadMilliVolts() {
  uint32_t acc = 0;
  for (int i = 0; i < 8; ++i) { acc += (uint32_t)analogReadMilliVolts(BATT_ADC_PIN); delay(2); }
  float adc = (float)acc / 8.0f;
  return (int)(adc * BATTERY_DIVIDER_MULT + 0.5f);
}

static inline int batteryPercentFromMv(int mv) {
  // 单节 18650：4.20V=100%，3.30V=0%，线性估算（只做低电提示/界面显示）
  int pct = (int)(((long)mv - 3300L) * 100L / 900L);
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  return pct;
}

// 返回 0=未接电池/仅USB（或模块未插），1=充电中，2=已充满
static inline int batteryChargeState() {
  bool chrg  = digitalRead(CHRG_SENSE_PIN) == HIGH;  // Q4 反相后的逻辑
  bool stdby = digitalRead(STDBY_SENSE_PIN) == HIGH; // Q5 反相后的逻辑
  if (chrg)  return 1;
  if (stdby) return 2;
  return 0;
}
#endif
