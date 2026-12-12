#ifndef OPENSTU_CARDREADER_PN532_H
#define OPENSTU_CARDREADER_PN532_H

// ========================================
// PN532 驱动（I2C）· OpenStu v11 实物 PCB
// ========================================
// 依赖库：Adafruit PN532 1.3.4（+ Adafruit BusIO）
// 接线（OpenStu v11 PCB，U2 = PN5321A3HN，I2C 模式）：
//     PN532 VCC   -> 3V3
//     PN532 GND   -> GND
//     PN532 SDA   -> GPIO4（与屏 J3 共用 I2C 总线）
//     PN532 SCL   -> GPIO5（与屏 J3 共用 I2C 总线）
//     PN532 IRQ   -> GPIO14
//     PN532 RSTPD -> 经 R17(10k) 上拉到 3V3，MCU 不可控
//
// 硬件复位不可用：RSTPD 没有接到 MCU 任何 GPIO，因此：
//   · 禁止调用 pn532.reset()（库内部 begin() 会在 _reset == -1 时跳过，见下）；
//   · 复位只能靠断电重新上电。
//
// 构造函数签名（Adafruit_PN532.h:146，库 1.3.4）：
//     Adafruit_PN532(uint8_t irq, uint8_t reset, TwoWire *theWire = &Wire)
// 注意：两个位置参数是 IRQ / RESET，不是 SDA / SCL。I2C 引脚由 Wire 决定。
// 旧版这里误写成 (SDA, SCL)，语义完全错，已订正。
// ========================================

#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_PN532.h>

#define PN532_SDA_PIN          4
#define PN532_SCL_PIN          5
#define PN532_IRQ_PIN          14          // PCB v11：U1 GPIO14 -> PN532 IRQ
// RSTPD 硬件上拉到 3V3、未接 MCU，传 -1（库内 reset() 检查 _reset != -1 才拉低复位）。
// 传 uint8_t 后 -1 = 255；ESP8266 的 __pinMode 只对 pin < 16 生效，255 被安全忽略。
#define PN532_RESET_PIN        (-1)
#define PN532_I2C_CLOCK_HZ     100000UL
#define PN532_POLL_TIMEOUT_MS  80     // 单次寻卡阻塞上限，越小主循环越跟手

Adafruit_PN532 pn532(PN532_IRQ_PIN, PN532_RESET_PIN, &Wire);

bool cardBegin() {
  // 先显式指定 I2C 引脚。
  // 复核结论（Adafruit_BusIO Adafruit_I2CDevice::begin 第 31 行）：库内部会再调一次
  // `_wire->begin()`（无参）；在 ESP8266 上无参 begin() 用的是 generic 变体默认脚
  // SDA=4 / SCL=5（variants/generic/pins_arduino.h PIN_WIRE_SDA/SCL），与这里显式
  // 指定的 4/5 一致，不会被改到别的引脚；调用顺序保持「先 Wire.begin(4,5)，再
  // pn532.begin()」即可，无需其他 workaround。
  Wire.begin(PN532_SDA_PIN, PN532_SCL_PIN);
  Wire.setClock(PN532_I2C_CLOCK_HZ);

  pn532.begin();
  // 读不到固件版本 = 没通（接线、供电、I2C 模式三处先查）
  if (!pn532.getFirmwareVersion()) return false;

  pn532.SAMConfig();   // 配成 106kbps ISO14443A 读卡模式
  return true;
}

int cardPoll(uint8_t* uid, uint8_t cap) {
  uint8_t buf[CARD_UID_MAX];
  uint8_t len = 0;

  if (!pn532.readPassiveTargetID(PN532_MIFARE_ISO14443A, buf, &len,
                                 PN532_POLL_TIMEOUT_MS)) {
    return 0;                        // 超时即无卡
  }
  if (len == 0 || len > cap) return 0;   // 超过 7 字节的卡后端不收

  memcpy(uid, buf, len);
  return (int)len;
}

// PN532 每次 readPassiveTargetID 都会重新寻卡，不会把卡锁住，
// 这里保持空实现，只为与 RC522 的接口对齐。
void cardRelease() {
}

#endif // OPENSTU_CARDREADER_PN532_H
