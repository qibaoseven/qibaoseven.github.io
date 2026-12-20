#ifndef HOMEWORK_SCREEN_H
#define HOMEWORK_SCREEN_H

#include <Arduino.h>

// ------------------------------------------------------------
//  SSD1306 128x64 OLED，I2C 总线（RevAH PCB：J3 四针，和 PN532 共用 I2C）
//    GND -> GND, VCC -> 3V3, SCL -> GPIO7, SDA -> GPIO6
//
//  换屏之后 D0、D3、TX(GPIO1)、RX(GPIO3) 全部空出来，
//  串口调试恢复可用，也不再需要把 TX/RX 切成 FUNCTION_3。
//  模块地址 0x3C 或 0x3D，程序自动探测。
// ------------------------------------------------------------
#include "hardware_pins.h"
#define OLED_SDA    I2C_SDA_PIN   // RevAH PCB: U1 pin6/IO6
#define OLED_SCL    I2C_SCL_PIN   // RevAH PCB: U1 pin7/IO7

// 保留原来的两行语义：调用方仍按 16 字符一行组织内容
#define LCD_COLS   16
#define LCD_ROWS   2

// 必须在 setup() 最开始调用一次
void screeninit();

void lcdset(const char* line1, const char* line2 = "");

// 底层绘图（菜单用）：列 0..20，页 0..7，每页 8 像素高
#define SCREEN_COLS  21
#define SCREEN_PAGES 8
void screenClear();
void screenText(uint8_t col, uint8_t page, const char* s);
void screenFlush();
void screenGB(uint8_t col, uint8_t page, const uint8_t* bmp);
void screenPixel(uint8_t x, uint8_t y, bool on);
int  screenCN(uint8_t col, uint8_t page, const char* utf8);

#endif
