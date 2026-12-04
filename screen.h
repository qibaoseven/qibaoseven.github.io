#ifndef HOMEWORK_SCREEN_H
#define HOMEWORK_SCREEN_H

#include <Arduino.h>
#include <LiquidCrystal.h>

// LCD1602 并口 4 位：RS / E / D4~D7 直接由 GPIO 驱动，不用 I2C 背板。
// 接线（NodeMCU）：
//    VSS GND | VDD 5V | V0 GND | RW GND
//    RS D3(0) | E D0(16) | D4 D1(5) | D5 D2(4) | D6 TX(1) | D7 RX(3)
//    A 5V | K GND
// 注意：D6/D7 占了 TX/RX，串口调试因此不可用；救砖烧录前拔掉这两根。
#define LCD_RS_PIN 0     // D3
#define LCD_EN_PIN 16    // D0
#define LCD_D4_PIN 5     // D1
#define LCD_D5_PIN 4     // D2
#define LCD_D6_PIN 1     // TX
#define LCD_D7_PIN 3     // RX
#define LCD_COLS   16
#define LCD_ROWS   2

// 对象在 screen.cpp，这里只做声明
extern LiquidCrystal* lcd;

// 必须在 setup() 最开始调用一次
void screeninit();

void lcdset(const char* line1, const char* line2 = "");

#endif
