#include "screen.h"

// 并口 4 位没有应答可查，初始化成不成功只能看屏幕
static LiquidCrystal lcdDev(LCD_RS_PIN, LCD_EN_PIN, LCD_D4_PIN,
                            LCD_D5_PIN, LCD_D6_PIN, LCD_D7_PIN);

LiquidCrystal* lcd = &lcdDev;

void screeninit() {
  // GPIO1/GPIO3 上电默认是 UART 的 TX/RX，必须先切回普通 GPIO，
  // 否则 digitalWrite 打不动这两根线，D6/D7 永远发不出数据
  pinMode(LCD_D6_PIN, FUNCTION_3);
  pinMode(LCD_D7_PIN, FUNCTION_3);
  lcd->begin(LCD_COLS, LCD_ROWS);
  lcd->clear();
}

// 逐字节打印并截到一行宽度：超长会把第二行挤乱，长 SSID 尤其明显
static void printClipped(const char* s) {
  for (int i = 0; s[i] && i < LCD_COLS; ++i) lcd->write((uint8_t)s[i]);
}

void lcdset(const char* line1, const char* line2) {
  lcd->clear();
  lcd->setCursor(0, 0);
  printClipped(line1);
  lcd->setCursor(0, 1);
  printClipped(line2);
}
