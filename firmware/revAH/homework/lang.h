// ========================================
// OpenStu v0.46.1 — 语言资源
// ========================================
// 屏幕上的所有文案都不写死在代码里，改成 /lang/<code>.txt 里的 key=value。
// 文件缺失时退回内置英文表，所以就算 FS 里一个语言文件都没有，设备也能正常跑。
//
// 文件格式（UTF-8，一行一条）：
//   # 注释
//   boot.splash=OpenStu boot
//   msg.sent=已登记
//
// 中文行会走 16x16 点阵渲染（hzk16.bin），一行最多 8 个汉字；
// 英文行走 5x7 字库，一行最多 16 个字符。
// ========================================
#ifndef OPENSTU_LANG_H
#define OPENSTU_LANG_H

#include <Arduino.h>

// 加载 /lang/<code>.txt；成功返回 true，失败时已退回内置英文表
bool        langBegin(const char* code);
const char* langCurrent();

// 查表；找不到就原样返回 key（方便一眼看出哪个词没翻译）
const char* tr(const char* key);

// 当前语言代码，如 "en" / "zh"
const char* langCurrent();

#endif
