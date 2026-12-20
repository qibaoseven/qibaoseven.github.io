// ========================================
// OpenStu v0.46.1
// Author: github@qibaoseven, bilibili@七宝-Seven
// ========================================
// 单键手势：单击 / 双击 / 长按
//
// 一个按键要干三种活，判定口径：
//   单击   按下 < 600ms，松开后 500ms 内没有第二次按下  → 下移一项
//   双击   两次按下都 < 600ms，间隔 < 500ms            → 进入
//   长按   按住超过 holdMs（默认按页面给：主界面 3s，菜单 2s）
//
// 长按期间 btnHeldMs() 持续返回已按时长，用来在屏幕最下面画
// "1.2/3.0s" 的进度。
// ========================================
#ifndef HOMEWORK_BUTTON_H
#define HOMEWORK_BUTTON_H

#include <Arduino.h>
#include "hardware_pins.h"
// RevAH PCB 没有板载按键；J2-5(BOOT/GPIO9) 可外接对地按键/杜邦线，运行中低电平按下
// #define BTN_PIN is in hardware_pins.h (=9)
#define BTN_DEBOUNCE_MS    20
#define BTN_CLICK_MAX_MS   600
#define BTN_GAP_MAX_MS     500
#define BTN_HOLD_DEFAULT   3000UL

enum BtnEvent : uint8_t {
    BTN_NONE = 0,
    BTN_CLICK,
    BTN_DOUBLE,
    BTN_LONG
};

void     btnBegin();
void     btnPoll();
BtnEvent btnTake();
uint32_t btnHeldMs();
bool     btnDown();
void     btnSetHold(uint32_t ms);

#endif
