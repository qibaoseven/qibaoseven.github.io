#ifndef OPENSTU_BUZZER_H
#define OPENSTU_BUZZER_H
#include <Arduino.h>
#include "hardware_pins.h"

// 蜂鸣器用途（自己定的交互约定）：
//   BOOT_OK     开机自检完成：两声短鸣（2 kHz）
//   CARD_SAVED  刷到卡、已先落 Flash 队列：一声短鸣
//   UPLOAD_OK   队列上传成功：两声更短高音
//   DUPLICATE   重复刷/今天不用交：一长一短
//   ERROR       读卡失败/网络失败/时间错/班级错：三声急促
//   LOW_BATT    开机电压 <=15%：一声 400ms 长鸣
enum BuzzPattern { BUZZ_BOOT_OK, BUZZ_CARD_SAVED, BUZZ_UPLOAD_OK, BUZZ_DUPLICATE, BUZZ_ERROR, BUZZ_LOW_BATT };

static inline void buzzerInit() {
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(BUZZER_PIN, BUZZER_PWM_HZ, 10);
  ledcWrite(BUZZER_PIN, 0);
#else
  ledcSetup(0, BUZZER_PWM_HZ, 10);
  ledcAttachPin(BUZZER_PIN, 0);
  ledcWrite(0, 0);
#endif
}

static inline void buzzerTone(uint16_t ms, uint16_t freq = BUZZER_PWM_HZ) {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcChangeFrequency(BUZZER_PIN, freq, 10);
  ledcWrite(BUZZER_PIN, BUZZER_DUTY_ON);
  delay(ms);
  ledcWrite(BUZZER_PIN, 0);
  ledcChangeFrequency(BUZZER_PIN, BUZZER_PWM_HZ, 10);
#else
  ledcWriteTone(0, freq); ledcWrite(0, BUZZER_DUTY_ON); delay(ms); ledcWrite(0, 0); ledcWriteTone(0, 0);
#endif
}

static inline void buzzerPlay(BuzzPattern p) {
  switch (p) {
    case BUZZ_BOOT_OK:    buzzerTone(55, 2048); delay(70); buzzerTone(55, 2048); break;
    case BUZZ_CARD_SAVED: buzzerTone(70, 2048); break;
    case BUZZ_UPLOAD_OK:  buzzerTone(35, 2600); delay(45); buzzerTone(35, 2600); break;
    case BUZZ_DUPLICATE:  buzzerTone(160, 1600); delay(70); buzzerTone(45, 1600); break;
    case BUZZ_ERROR:      buzzerTone(120, 1300); delay(70); buzzerTone(120, 1300); delay(70); buzzerTone(120, 1300); break;
    case BUZZ_LOW_BATT:   buzzerTone(400, 1800); break;
  }
}
#endif
