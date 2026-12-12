// ========================================
// OpenStu v0.46.1
// Author: github@qibaoseven, bilibili@七宝-Seven
// ========================================
// 单键手势：单击 / 双击 / 长按
//
// 一个按键要干三种活，判定口径：
//   单击   按下 < 300ms，松开后 500ms 内没有第二次按下  → 下移一项
//   双击   两次按下都 < 300ms，间隔 < 500ms            → 进入
//   长按   按住超过 holdMs（默认按页面给：主界面 3s，菜单 2s）
//
// 长按期间 btnHeldMs() 持续返回已按时长，用来在屏幕最下面画
// "1.2/3.0s" 的进度。
// ========================================
#ifndef HOMEWORK_BUTTON_H
#define HOMEWORK_BUTTON_H

#include <Arduino.h>

// pcb-hw: 已定案——GPIO0 独立轻触键（从 J2 五针排针移出，单独做一个按键）。
// 按键另一端接 GND，低有效；GPIO0 需 10k 外部上拉到 3V3（板上原本无上拉，悬空会
// 导致上电时随机进下载模式或启动失败），可再并 100nF 电容硬件去抖。注意：GPIO0
// 按住 + 复位 = 下载模式；正常开机 GPIO0 必须为高，按键不能做成常闭/带锁开关。
// 本文件的单击 / 双击 / 长按判定逻辑与面包板完全一致，未做功能改动。
#define BTN_PIN            0        // GPIO0，低电平按下
#define BTN_DEBOUNCE_MS    20
#define BTN_CLICK_MAX_MS   300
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
