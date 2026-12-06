// ========================================
// 日志环形缓冲（/log 用）
// 串口被 LCD 占用，所以日志不往 UART 走，改存 RAM 里给网页看
// ========================================
#ifndef OPENSTU_LOGBUF_H
#define OPENSTU_LOGBUF_H

#include <Arduino.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "fmt.h"

#define LOGRING_SZ 1400

static char     logRing[LOGRING_SZ + 1];   // 多留 1 字节放 \0
static uint16_t logLen = 0;

static void logAppend(const char* s, size_t n) {
  if (n == 0) return;
  if (n >= LOGRING_SZ) {              // 一次就超了：只留最后一段
    s += (n - LOGRING_SZ);
    n  = LOGRING_SZ;
    logLen = 0;
  }
  if ((size_t)logLen + n > LOGRING_SZ) {
    uint16_t drop = (uint16_t)((size_t)logLen + n - LOGRING_SZ);
    memmove(logRing, logRing + drop, logLen - drop);
    logLen -= drop;
  }
  memcpy(logRing + logLen, s, n);
  logLen += (uint16_t)n;
  logRing[logLen] = '\0';
}

static void logf(const char* fmt, ...) {
  char buf[128];
  va_list ap;
  va_start(ap, fmt);
  int n = xfmtv(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (n > 0) logAppend(buf, (n < (int)sizeof(buf)) ? (size_t)n : sizeof(buf) - 1);
}

#endif // OPENSTU_LOGBUF_H
