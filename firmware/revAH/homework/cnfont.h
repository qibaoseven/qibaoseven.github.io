// ========================================
// OpenStu v0.46.1
// 16x16 点阵字库（LittleFS 里的 /ufont.bin，GNU Unifont 子集）
//
// 文件布局：8 字节头 + count×4 字节映射表 + count×32 字节字形
//   "UF16" | uint16 count | uint16 rsv | {unicode, index} × count | glyph × count
// 每字 32 字节，16 行，每行 2 字节，MSB 在最左
//
// 查找路径：UTF-8 → Unicode → 页首表二分 → 页内二分 → index×32
// ========================================
#ifndef HOMEWORK_CNFONT_H
#define HOMEWORK_CNFONT_H

#include <Arduino.h>

bool           cnBegin();
bool           cnReady();
const uint8_t* cnGlyph(uint16_t uni);                 // 32 字节，静态缓冲
int            cnUtf8ToUnicode(const char* s, uint16_t* out, int max);

// 拉取进度回调：0..100，nullptr 表示不报进度
typedef void (*CnProgressFn)(int pct);
void           cnSetProgress(CnProgressFn fn);

// 从局域网 HTTP 拉字库并写入 /ufont.bin，成功返回 true
bool           cnFetch(const char* host, uint16_t port, const char* path, uint32_t timeoutMs);

#endif
