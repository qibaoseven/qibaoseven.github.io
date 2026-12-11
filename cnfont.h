// ========================================
// OpenStu v0.47
// 16x16 GB2312 点阵字库（LittleFS 里的 /hzk16.bin）
//
// 文件布局：8178 个槽位 × 32 字节，槽位号 = (区-0xA1)*94 + (位-0xA1)
// 每字 32 字节，16 行，每行 2 字节（左 8 像素、右 8 像素，MSB 在左）
//
// 查找路径：UTF-8 → Unicode → 二分 hzk16_map.h → GB2312 码 → 槽位偏移
// ========================================
#ifndef HOMEWORK_CNFONT_H
#define HOMEWORK_CNFONT_H

#include <Arduino.h>

bool           cnBegin();
bool           cnReady();
const uint8_t* cnGlyph(uint16_t uni);                 // 32 字节，静态缓冲
int            cnUtf8ToUnicode(const char* s, uint16_t* out, int max);

// 从局域网 HTTP 拉字库并写入 /hzk16.bin，成功返回 true
bool           cnFetch(const char* host, uint16_t port, const char* path, uint32_t timeoutMs);

#endif
