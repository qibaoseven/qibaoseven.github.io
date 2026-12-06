// ========================================
// 迷你格式化：替代 snprintf / vsnprintf
// 只用到很少几种格式，自带实现可避免把 newlib 的 printf 全家桶
// （含 _printf_float / _dtoa_r / _strtod_l 等约 9KB）链进固件。
// 支持：%s %c %d %i %u %x %X %%，数字宽度、'0' 补零、'l' 修饰
// ========================================
#ifndef OPENSTU_FMT_H
#define OPENSTU_FMT_H

#include <stddef.h>
#include <stdarg.h>
#include <stdbool.h>

static inline char* fmtNum(char* p, char* end, unsigned long v, unsigned base, bool upper, int width, char pad) {
  char tmp[16];
  int  n = 0;
  const char* dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
  if (v == 0) tmp[n++] = '0';
  while (v && n < (int)sizeof(tmp)) { tmp[n++] = dig[v % base]; v /= base; }
  for (int i = n; i < width && i < (int)sizeof(tmp); i++) tmp[i] = pad;   // 左侧补位
  if (n < width) n = width;
  while (n > 0) { if (p < end) *p++ = tmp[--n]; else n--; }
  return p;
}

static inline int xfmtv(char* dst, size_t cap, const char* fmt, va_list ap) {
  if (!dst || cap == 0) return 0;
  char* p   = dst;
  char* end = dst + cap - 1;              // 末尾留 \0
  for (; *fmt; fmt++) {
    if (*fmt != '%') { if (p < end) *p++ = *fmt; continue; }
    fmt++;
    bool zero = false;
    int  w    = 0;
    bool isL  = false;
    if (*fmt == '0') { zero = true; fmt++; }
    while (*fmt >= '0' && *fmt <= '9') { w = w * 10 + (*fmt - '0'); fmt++; }
    if (*fmt == 'l') { isL = true; fmt++; }
    char pad = zero ? '0' : ' ';
    switch (*fmt) {
      case 'd': case 'i': {
        long v = isL ? va_arg(ap, long) : (long)va_arg(ap, int);
        if (v < 0) { if (p < end) *p++ = '-'; v = -v; }
        p = fmtNum(p, end, (unsigned long)v, 10, false, w, pad);
        break;
      }
      case 'u': p = fmtNum(p, end, isL ? va_arg(ap, unsigned long) : (unsigned long)va_arg(ap, unsigned int), 10, false, w, pad); break;
      case 'x': p = fmtNum(p, end, isL ? va_arg(ap, unsigned long) : (unsigned long)va_arg(ap, unsigned int), 16, false, w, pad); break;
      case 'X': p = fmtNum(p, end, isL ? va_arg(ap, unsigned long) : (unsigned long)va_arg(ap, unsigned int), 16, true,  w, pad); break;
      case 'c': { int c = va_arg(ap, int); if (p < end) *p++ = (char)c; break; }
      case 's': {
        const char* s = va_arg(ap, const char*);
        if (!s) s = "(null)";
        while (*s) { if (p < end) *p++ = *s; s++; }
        break;
      }
      case '%': if (p < end) *p++ = '%'; break;
      case 0:   if (p < end) *p++ = '%'; break;
      default:  if (p < end) *p++ = '%'; if (p < end) *p++ = *fmt; break;
    }
  }
  *p = '\0';
  return (int)(p - dst);
}

static inline int xfmt(char* dst, size_t cap, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int n = xfmtv(dst, cap, fmt, ap);
  va_end(ap);
  return n;
}

#endif // OPENSTU_FMT_H
