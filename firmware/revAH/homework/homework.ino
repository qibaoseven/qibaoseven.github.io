// ========================================
// OpenStu v0.47.0 · RevAH PCB 硬件端主固件 (ESP32-C6 + PN532 + SSD1306 + 蜂鸣器)
#define FW_VERSION   "0.47.0-pcb"
#ifndef BUILD_NUMBER
#define BUILD_NUMBER 10UL      // 没走 build.sh 时的兜底值
#endif
// RevAH PCB：ESP32-C6-WROOM-1 + 板载 PN532 + SSD1306 I2C + 2048Hz 蜂鸣器 + 电池模块
// ========================================
// 交互：只有刷卡。
//
// 待机：第一行 HH:MM:SS（NTP 授时），第二行 已完成/总数 + 百分比
// 刷卡：先在 07:00~08:00 窗口里判断，再看服务端返回：
//         401 → not this class
//         409 → not needed
//         404 → not registered
//         200 且 changed=true → sent!，进度 +1
//         200 且 changed=false → already today（同一科重复刷不算数）
// 时间：开机授时，之后每 10 分钟重授一次（RC 晶振漂移，不重同步会越走越偏）
//
// 配置：班级 ID 与班级密码在配网页里填（设备自己算 sha256），源码只留服务器地址。
// 配网：网页保存即自动重启，不需要刷卡确认。
// 网页（正常模式）：/log 看日志、/reboot-ota 进 OTA；OTA 模式下 /update 上传固件。
// ========================================
#define CARD_READER_PN532

#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <time.h>
#include <LittleFS.h>
#if defined(ESP32) || defined(ARDUINO_ARCH_ESP32)
#include <esp_system.h>
#endif
#include "logbuf.h"
#include "hardware_pins.h"
#include "buzzer.h"
#include "battery.h"

// ---- 换 OLED 之后 TX(GPIO1)/RX(GPIO3) 空出来了 ----
// 真串口恢复可用（115200），同时仍然把每一行抄一份进 1.4KB 环形日志，
// 网页 /log 照旧能看到，等于"串口 + 网页"双份输出。
struct TeeSerialT {
  void begin(unsigned long b) { ::Serial.begin(b); }
  void printf(const char* fmt, ...) {
    char b[160];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    size_t el = (n < (int)sizeof(b)) ? (size_t)n : sizeof(b) - 1;
    ::Serial.write((const uint8_t*)b, el);
    logAppend(b, el);
  }
  void println(const char* s)  { printf("%s\n", s ? s : ""); }
  void print(const char* s)    { printf("%s", s ? s : ""); }
  void println(const String& s){ printf("%s\n", s.c_str()); }
  void print(const String& s)  { printf("%s", s.c_str()); }
  void println()               { printf("\n"); }
  void print(unsigned long v)   { printf("%lu", v); }
  void println(unsigned long v) { printf("%lu\n", v); }
  void print(int v)             { printf("%d", v); }
  void println(int v)           { printf("%d\n", v); }
  void print(char c)            { printf("%c", c); }
  void println(char c)          { printf("%c\n", c); }
  void print(const IPAddress& ip)   { printf("%s", ip.toString().c_str()); }
  void println(const IPAddress& ip) { printf("%s\n", ip.toString().c_str()); }
  int    available() { return ::Serial.available(); }
  String readStringUntil(char c) { return ::Serial.readStringUntil(c); }
};
static TeeSerialT TeeSerial;
#define Serial TeeSerial

#include "cardreader.h"
#include "input.h"
#include "button.h"
#include "menu.h"
#include "cnfont.h"
#include "lang.h"
#include "bootlogo.h"

// 这几项要提前声明：网页状态页在 ota_web.h 里要用
static int doneItems  = 0;
static int totalItems = 0;
static char fontHost[16] = "192.168.3.54";   // 字库服务器，上次输入过的会覆盖它
static bool fetchFont();                     // 网页「拉取字库」按钮
static void saveFontHostStr(const char* ip); // 网页里手输 IP 后持久化
static void showHome();                      // 网页拉完字库后回主界面

#include "ota_web.h"

// ---------- 服务器 ----------
// 班级 ID / 密码不再写死：配网页里填，设备自己算 sha256(密码)
// 服务器地址改由配网页决定（serverHost，默认 os-stu.netlify.app），见 input.h

// ---------- 行为参数 ----------
#define SUBMIT_HOUR_START    7           // 07:00 开始收
#define SUBMIT_HOUR_END      8           // 08:00 之后不再收，窗口 = [07:00, 08:00)
#define NTP_RESYNC_MS        (10UL * 60UL * 1000UL)
#define REQUIRED_REFRESH_MS  (30UL * 60UL * 1000UL)
#define REQUIRED_RETRY_MS    (60UL * 1000UL)
#define STATUS_HOLD_MS       3000UL
#define STA_IP_HOLD_MS       5000UL   // 开机连上 WiFi 后，把 IP 在屏上停 5 秒
#define HTTP_TIMEOUT_MS      5000
#define CARD_SUBJECT_MAX     16          // 学科数上限，超过只取前 16 科
#define TIME_VALID_EPOCH     1600000000UL  // 2020-09 之后才算授时成功

// 上电自动拉字库：局域网里放 HTTP 服务，根目录丢 ufont.bin
#define FONT_URL_PATH        "/ufont.bin"
#define FONT_BYTES           632276UL
#define FONT_TIMEOUT_MS      15000UL

// ---------- 读卡模式（上电 3 秒窗口） ----------
// D3 / GPIO0 在启动后 3 秒内被拉低 → 不进班级交作业系统，改成"读卡登记模式"：
// 只读卡、只吐串口、只显示最近一张卡的 UID，供网页「硬件登记」把 UID 绑到学号。
// 注意：GPIO0 在复位瞬间被采样，上电前就短接会让板子进 UART 下载模式；
//       所以触发要在板子跑起来之后（3 秒窗口内）再拉低。
// 换 OLED 后 D3 空出来了，读卡登记模式的上电窗口恢复
#define CARD_MODE_PIN        255          // RevAH 无板载按键；禁用上电读卡登记窗口（用网页/串口）
#define CARD_MODE_WINDOW_MS  3000UL
#define CARD_MODE_LED_PIN    LED_R_PIN    // 红灯，低电平点亮
#define CARD_MODE_BLINK_MS   60UL         // 窗口内爆闪间隔

static uint8_t  requiredList[CARD_SUBJECT_MAX];
static char     subjectName[CARD_SUBJECT_MAX][20];

// 作业项（科目·项目）与 Flash 离线队列必须在 showHome/自动原型之前声明
#define HW_ITEM_MAX 24
#define HW_TYPE_MAX 8
#define HW_TYPE_NAME_MAX 20
struct HwItem { uint8_t subject; int8_t type; };   // type=-1 表示整科（无项目/种类）
static HwItem hwItems[HW_ITEM_MAX];
static int    hwItemCount = 0;
static char   typeNames[CARD_SUBJECT_MAX][HW_TYPE_MAX][HW_TYPE_NAME_MAX];
#define CARD_QUEUE_FILE "/cardq.bin"
#define CARD_QUEUE_MAGIC 0x4F535131UL
struct CardQueueRec {
  uint32_t magic;
  uint8_t  len;
  uint8_t  uid[CARD_UID_MAX];
  uint32_t epoch;
  char     date[11];
  uint8_t  nItems;
  uint8_t  subjects[HW_ITEM_MAX];
  int8_t   types[HW_ITEM_MAX];
};
static int      requiredCount = 0;
static int      classStudents = 0;
static uint32_t statusUntil   = 0;        // 0 = 显示时钟
static uint32_t lastClockMs   = 0;
static uint32_t lastNtpMs     = 0;
static uint32_t lastFetchMs   = 0;
static uint32_t lastQueueTryMs = 0;
static uint32_t lastBattMs     = 0;
static int      gBattMv = 0;
static int      gBattPct = -1;

// ========================================
// 时间
// ========================================
static void ntpStart() {
  // 东八区，无夏令时；三个服务器，单个挂了也能授上
  configTime(8 * 3600, 0, "ntp.aliyun.com", "ntp.tencent.com", "pool.ntp.org");
}

static bool readLocalTime(struct tm* out) {
  time_t now = time(nullptr);
  if (now < (time_t)TIME_VALID_EPOCH) return false;
  localtime_r(&now, out);
  return true;
}

static bool waitForTime(uint16_t timeoutMs) {
  uint32_t start = millis();
  while (millis() - start < timeoutMs) {
    if (time(nullptr) >= (time_t)TIME_VALID_EPOCH) return true;
    delay(200);
  }
  return false;
}

static bool inSubmitWindow(const struct tm& t) {
  return t.tm_hour >= SUBMIT_HOUR_START && t.tm_hour < SUBMIT_HOUR_END;
}

static void todayString(char* out, size_t cap) {
  struct tm t;
  if (!readLocalTime(&t)) { snprintf(out, cap, "1970-01-01"); return; }
  strftime(out, cap, "%Y-%m-%d", &t);
}

// ========================================
// 屏幕
// ========================================
static void buildProgress(char* out, size_t cap) {
  char left[12];
  snprintf(left, sizeof(left), "%d/%d", doneItems, totalItems);

  int pct = totalItems > 0 ? (int)(((long)doneItems * 100L) / totalItems) : 0;
  char right[8];
  snprintf(right, sizeof(right), "%d%%", pct);

  int pad = LCD_COLS - (int)strlen(left) - (int)strlen(right);
  if (pad < 1) pad = 1;
  snprintf(out, cap, "%s%*s%s", left, pad, "", right);
}

// ---- 科目名（UTF-8，来自 /homework/required 的 subjectNames）----
static int cnLen(const char* s) {
  uint16_t u[32];
  return cnUtf8ToUnicode(s, u, 32);
}

static void parseSubjectNames(const char* payload) {
  for (int i = 0; i < CARD_SUBJECT_MAX; ++i) subjectName[i][0] = 0;
  const char* p = strstr(payload, "\"subjectNames\"");
  if (!p) return;
  const char* q = strchr(p, '{');
  if (!q) return;
  ++q;
  while (*q && *q != '}') {
    while (*q == ' ' || *q == ',') ++q;
    if (*q != '"') break;
    int id = atoi(q + 1);
    const char* k = strchr(q + 1, '"');
    if (!k) break;
    const char* colon = strchr(k, ':');
    if (!colon) break;
    const char* vs = strchr(colon, '"');
    if (!vs) break;
    const char* ve = strchr(vs + 1, '"');
    if (!ve) break;
    if (id >= 0 && id < CARD_SUBJECT_MAX) {
      int n = (int)(ve - vs - 1);
      if (n > 19) n = 19;
      memcpy(subjectName[id], vs + 1, n);
      subjectName[id][n] = 0;
    }
    q = ve + 1;
  }
}

// 主界面：上面轮播今天要交的「科目·项目」，下面时间 + 进度
static void showHome() {
  screenClear();

  if (hwItemCount == 0) {
    screenText(4, 0, tr("home.none"));
  } else {
    int pi = (int)((millis() / 4000UL) % (uint32_t)hwItemCount);
    const char* nm = hwItemLabel(pi);
    if (cnReady() && cnLen(nm) <= 8) {
      int w = cnLen(nm) * 16;
      int c = (128 - w) / 2; if (c < 0) c = 0;
      screenCN((uint8_t)c, 0, nm);
    } else {
      char t[24];
      snprintf(t, sizeof(t), "%s/%s", subjectName[hwItems[pi].subject][0] ? subjectName[hwItems[pi].subject] : "S", "item");
      screenText(0, 0, t);
    }
  }

  screenText(0, 2, "--------------------");

  struct tm t;
  char line[17];
  if (readLocalTime(&t)) strftime(line, sizeof(line), "%H:%M:%S", &t);
  else                   snprintf(line, sizeof(line), "--:--:--");
  screenText((uint8_t)((21 - (int)strlen(line)) / 2), 4, line);

  char pr[17];
  buildProgress(pr, sizeof(pr));
  screenText(0, 6, pr);

  if (gBattPct >= 0) { char bat[17]; snprintf(bat, sizeof(bat), "OpenStu %d%%", gBattPct); screenText(0, 7, bat); }
  else screenText(0, 7, debugMode ? tr("home.debug") : "OpenStu");
  screenFlush();
}

static void showMessage(const char* msg) {
  char line2[17];
  buildProgress(line2, sizeof(line2));
  lcdset(msg, line2);
  statusUntil = millis() + STATUS_HOLD_MS;
}

// ========================================
// 网络：按 /科目/项目 取应交作业（作业种类第四维）
// ========================================
// 服务端 /homework/required 返回：
//   required:[subject,...] 旧字段（只到科目）
//   items:[[subject,type_or_null],...] 新字段（科目·项目/种类）
//   types:{"0":["练习与测试","试卷"],...}
// 本固件优先使用 items；没有 items 时才回退到 required（兼容旧服务端）。

static int jsonIntAfter(const char* payload, const char* key, int defVal) {
  const char* p = strstr(payload, key);
  if (!p) return defVal;
  p += strlen(key);
  while (*p == ':' || *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
  if (!(*p == '-' || (*p >= '0' && *p <= '9'))) return defVal;
  return atoi(p);
}

static void parseTypeNames(const char* payload) {
  for (int i = 0; i < CARD_SUBJECT_MAX; ++i)
    for (int j = 0; j < HW_TYPE_MAX; ++j) typeNames[i][j][0] = 0;
  const char* p = strstr(payload, "\"types\":");
  if (!p) return;
  p = strchr(p, '{'); if (!p) return; ++p;
  while (*p && *p != '}') {
    while (*p == ' ' || *p == ',' || *p == '\n' || *p == '\r') ++p;
    if (*p != '"') break;
    int sid = atoi(p + 1);
    const char* q = strchr(p + 1, '"'); if (!q) break;
    const char* arr = strchr(q, '['); if (!arr) break;
    ++arr;
    int ti = 0;
    while (*arr && *arr != ']' && ti < HW_TYPE_MAX) {
      while (*arr == ' ' || *arr == ',' || *arr == '\n' || *arr == '\r') ++arr;
      if (*arr != '"') break;
      const char* ve = strchr(arr + 1, '"'); if (!ve) break;
      int n = (int)(ve - arr - 1);
      if (n >= HW_TYPE_NAME_MAX) n = HW_TYPE_NAME_MAX - 1;
      if (sid >= 0 && sid < CARD_SUBJECT_MAX) {
        memcpy(typeNames[sid][ti], arr + 1, n);
        typeNames[sid][ti][n] = 0;
      }
      ++ti;
      arr = ve + 1;
    }
    const char* close = strchr(arr, ']');
    if (!close) break;
    p = strchr(close, ',');
    if (!p) p = close + 1;
    else ++p;
  }
}

static void parseHwItems(const char* payload) {
  hwItemCount = 0;
  parseTypeNames(payload);
  const char* p = strstr(payload, "\"items\":");
  if (p) {
    p = strchr(p, '[');
    if (p) {
      ++p;
      while (*p && *p != ']' && hwItemCount < HW_ITEM_MAX) {
        while (*p == ' ' || *p == ',' || *p == '\n' || *p == '\r') ++p;
        if (*p == ']' || !*p) break;
        if (*p == '[') {
          ++p;
          int subj = atoi(p);
          const char* comma = strchr(p, ',');
          int type = -1;
          if (comma) {
            const char* tp = comma + 1;
            while (*tp == ' ' || *tp == '\t') ++tp;
            if (*tp != 'n' && *tp != 'N') type = atoi(tp);
            const char* close = strchr(tp, ']');
            if (!close) break;
            p = close + 1;
          } else {
            const char* close = strchr(p, ']');
            if (!close) break;
            p = close + 1;
          }
          if (subj >= 0 && subj < 255) {
            hwItems[hwItemCount].subject = (uint8_t)subj;
            hwItems[hwItemCount].type = (int8_t)type;
            ++hwItemCount;
          }
        } else if (*p == '{') {
          // 兼容对象形式 {"s":0,"t":1} / {"subject":0,"type":1}
          const char* close = strchr(p, '}'); if (!close) break;
          char buf[128]; int n = (int)(close - p); if (n > 127) n = 127;
          memcpy(buf, p, n); buf[n] = 0;
          int subj = jsonIntAfter(buf, "\"s\"", jsonIntAfter(buf, "\"subject\"", -1));
          int type = jsonIntAfter(buf, "\"t\"", jsonIntAfter(buf, "\"type\"", -1));
          if (subj >= 0) {
            hwItems[hwItemCount].subject = (uint8_t)subj;
            hwItems[hwItemCount].type = (int8_t)type;
            ++hwItemCount;
          }
          p = close + 1;
        } else break;
      }
    }
  }
  // 兼容旧服务端：没有 items 字段，只有 required 科目数组 → 每科一个整科项
  if (hwItemCount == 0) {
    const char* q = strstr(payload, "\"required\":");
    if (q) {
      q = strchr(q, '[');
      if (q) {
        ++q;
        while (*q && *q != ']' && hwItemCount < HW_ITEM_MAX) {
          while (*q == ' ' || *q == ',') ++q;
          if (!*q || *q == ']') break;
          int v = atoi(q);
          if (v >= 0 && v < 255) {
            hwItems[hwItemCount].subject = (uint8_t)v;
            hwItems[hwItemCount].type = -1;
            ++hwItemCount;
          }
          while (*q && *q != ',' && *q != ']') ++q;
        }
      }
    }
  }
}

static const char* hwItemLabel(int idx) {
  static char lab[64];
  if (idx < 0 || idx >= hwItemCount) { lab[0] = 0; return lab; }
  HwItem it = hwItems[idx];
  const char* sn = subjectName[it.subject];
  if (!sn[0]) sn = "?";
  if (it.type >= 0 && it.type < HW_TYPE_MAX && typeNames[it.subject][it.type][0]) {
    snprintf(lab, sizeof(lab), "%s·%s", sn, typeNames[it.subject][it.type]);
  } else if (it.type >= 0) {
    snprintf(lab, sizeof(lab), "%s·#%u", sn, (unsigned)it.type);
  } else {
    snprintf(lab, sizeof(lab), "%s", sn);
  }
  return lab;
}

static int fetchRequired() {
  if (classId[0] == '\0') return -1;

  char date[11];
  todayString(date, sizeof(date));

  char url[192];
  snprintf(url, sizeof(url),
           "https://%s/api/class/%s/homework/required?date=%s",
           serverHost, classId, date);

  WiFiClientSecure client;
  client.setInsecure();                 // 没带根证书，省 RAM；校园内网够用
  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  if (!http.begin(client, url)) return -1;
  http.addHeader("X-Password", classPassword);
  http.addHeader("X-Password-Hash", classPasswordHash);

  int code = http.GET();
  if (code != 200) { http.end(); return code; }

  String payload = http.getString();
  http.end();                            // 连接立刻释放，别占着 RAM

  classStudents = jsonIntAfter(payload.c_str(), "\"studentCount\"", 0);
  parseSubjectNames(payload.c_str());
  parseHwItems(payload.c_str());

  requiredCount = 0;
  for (int i = 0; i < hwItemCount; ++i) {
    bool found = false;
    for (int j = 0; j < requiredCount; ++j)
      if (requiredList[j] == hwItems[i].subject) { found = true; break; }
    if (!found && requiredCount < CARD_SUBJECT_MAX) requiredList[requiredCount++] = hwItems[i].subject;
  }

  int itemsTotal = jsonIntAfter(payload.c_str(), "\"itemsTotal\"", -1);
  int itemsSubmitted = jsonIntAfter(payload.c_str(), "\"itemsSubmitted\"", -1);
  int plainSubmitted = jsonIntAfter(payload.c_str(), "\"submitted\"", 0);
  if (itemsTotal >= 0) totalItems = itemsTotal;
  else totalItems = classStudents * hwItemCount;
  doneItems = (itemsSubmitted >= 0) ? itemsSubmitted : plainSubmitted;
  if (doneItems > totalItems) doneItems = totalItems;

  Serial.printf("[hw] date=%s students=%d items=%d subjects=%d submitted=%d total=%d\n",
                date, classStudents, hwItemCount, requiredCount, doneItems, totalItems);
  for (int i = 0; i < hwItemCount; ++i)
    Serial.printf("[hw] item[%d]=%s (s=%u t=%d)\n", i, hwItemLabel(i), (unsigned)hwItems[i].subject, (int)hwItems[i].type);
  return 0;
}

// 取 JSON 里某个布尔字段，容忍空格：{"changed": true} / {"changed":true}
static bool jsonBoolField(const char* payload, const char* key) {
  const char* p = strstr(payload, key);
  if (!p) return false;
  p += strlen(key);
  while (*p == ':' || *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
  return *p == 't' || *p == 'T' || *p == '1';
}

// 返回 HTTP 状态码；<=0 表示没连上/超时
// 传 type >= 0 时带 type_id（只登记该科目下的这个项目/种类）；type < 0 时不带（整科）
static int postUpdate(const uint8_t* uid, uint8_t len, const char* date,
                      uint8_t subjectId, int type, bool* changed) {
  char uidJson[4 * CARD_UID_MAX + 4];
  uidToJson(uid, len, uidJson);

  char body[160];
  if (type >= 0) {
    snprintf(body, sizeof(body),
             "{\"uid\":%s,\"target_date\":\"%s\",\"subject_id\":%u,\"type_id\":%d}",
             uidJson, date, subjectId, type);
  } else {
    snprintf(body, sizeof(body),
             "{\"uid\":%s,\"target_date\":\"%s\",\"subject_id\":%u}",
             uidJson, date, subjectId);
  }

  char url[160];
  snprintf(url, sizeof(url), "https://%s/api/class/%s/homework/update", serverHost, classId);

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  if (!http.begin(client, url)) return -1;
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Password", classPassword);
  http.addHeader("X-Password-Hash", classPasswordHash);

  int code = http.POST((uint8_t*)body, strlen(body));
  *changed = false;
  if (code == 200) {
    String payload = http.getString();
    *changed = jsonBoolField(payload.c_str(), "\"changed\"");
  }
  http.end();
  return code;
}

// ========================================
// 刷卡离线队列：先落 Flash，再上传
// ========================================
static int queueCount() {
  if (!ensureFs()) return 0;
  File f = LittleFS.open(CARD_QUEUE_FILE, "r");
  if (!f) return 0;
  int n = f.size() / (int)sizeof(CardQueueRec);
  f.close();
  return n;
}

static bool queueEnqueue(const uint8_t* uid, uint8_t len, time_t epoch, const char* date) {
  if (!ensureFs()) return false;
  CardQueueRec r; memset(&r, 0, sizeof(r));
  r.magic = CARD_QUEUE_MAGIC; r.len = len;
  memcpy(r.uid, uid, len);
  r.epoch = (uint32_t)epoch;
  strncpy(r.date, date, sizeof(r.date) - 1);
  r.nItems = (uint8_t)hwItemCount;
  if (r.nItems > HW_ITEM_MAX) r.nItems = HW_ITEM_MAX;
  for (int i = 0; i < r.nItems; ++i) {
    r.subjects[i] = hwItems[i].subject;
    r.types[i] = hwItems[i].type;
  }
  File f = LittleFS.open(CARD_QUEUE_FILE, "a");
  if (!f) return false;
  size_t w = f.write((const uint8_t*)&r, sizeof(r));
  f.flush(); f.close();
  if (w != sizeof(r)) { Serial.println("[queue] write failed"); return false; }
  Serial.printf("[queue] saved uid len=%u items=%u queue=%d\n", (unsigned)len, (unsigned)r.nItems, queueCount());
  return true;
}

static bool queuePeek(CardQueueRec* out) {
  if (!ensureFs()) return false;
  File f = LittleFS.open(CARD_QUEUE_FILE, "r");
  if (!f) return false;
  size_t n = f.read((uint8_t*)out, sizeof(*out));
  f.close();
  return n == sizeof(*out) && out->magic == CARD_QUEUE_MAGIC;
}

// 删除队首一条：拷贝后面所有记录到 /cardq.tmp，再原子替换
static bool queuePop() {
  if (!ensureFs()) return false;
  File in = LittleFS.open(CARD_QUEUE_FILE, "r");
  if (!in) return false;
  in.seek(sizeof(CardQueueRec));
  File out = LittleFS.open("/cardq.tmp", "w");
  if (!out) { in.close(); return false; }
  uint8_t buf[256];
  while (in.available()) {
    size_t n = in.read(buf, sizeof(buf));
    if (n) out.write(buf, n);
  }
  out.flush(); out.close(); in.close();
  LittleFS.remove(CARD_QUEUE_FILE);
  return LittleFS.rename("/cardq.tmp", CARD_QUEUE_FILE);
}

// 上传一条队列记录：
//   0  = 服务端已处理（changed 或全科 today already/409），记录可删除
//   1  = 网络/超时失败，保留重试
//   2 = 401/404 等业务拒绝：保留但提示（避免误删唯一离线记录）
//   3 = 数据格式错误，删除
static int uploadRecord(const CardQueueRec& r, bool* changedAny) {
  *changedAny = false;
  if (r.nItems == 0) return 3;
  bool sawRejected = false;
  for (int i = 0; i < r.nItems; ++i) {
    bool changed = false;
    int type = (int)r.types[i];
    int code = postUpdate(r.uid, r.len, r.date, r.subjects[i], type, &changed);
    if (code == 200) {
      if (changed) { *changedAny = true; if (doneItems < totalItems) ++doneItems; return 0; }
      sawRejected = true; // changed=false: 这一项已交，继续下一项
      continue;
    }
    if (code == 409) { sawRejected = true; continue; }
    if (code == 401 || code == 404) { Serial.printf("[queue] HTTP %d\n", code); return 2; }
    Serial.printf("[queue] net err %d\n", code);
    return 1;
  }
  return sawRejected ? 0 : 1;
}

static void handleCard(const uint8_t* uid, uint8_t len) {
  struct tm t;
  if (!readLocalTime(&t))   { buzzerPlay(BUZZ_ERROR); showMessage(tr("msg.no_time")); return; }
  if (!debugMode && !inSubmitWindow(t)) { buzzerPlay(BUZZ_ERROR); showMessage(tr("msg.time_err")); return; }
  if (hwItemCount == 0)     { buzzerPlay(BUZZ_ERROR); showMessage(tr("msg.not_needed")); return; }

  char date[11];
  todayString(date, sizeof(date));
  clock_t cnow = time(nullptr);

  // 1) 刷到卡：无条件先写 Flash 队列（原子 append + flush）
  if (!queueEnqueue(uid, len, (time_t)cnow, date)) {
    buzzerPlay(BUZZ_ERROR); showMessage("Flash save fail"); return;
  }
  buzzerPlay(BUZZ_CARD_SAVED);
  showMessage("Saved, uploading...");

  // 2) 再尝试上传；失败就留在 Flash，loop 里定时重试
  CardQueueRec r;
  if (!queuePeek(&r)) return;
  bool changed = false;
  int st = uploadRecord(r, &changed);
  if (st == 0) {
    queuePop();
    buzzerPlay(BUZZ_UPLOAD_OK);
    showMessage(changed ? tr("msg.sent") : tr("msg.already"));
    Serial.printf("[queue] uploaded; remain=%d\n", queueCount());
  } else if (st == 2) {
    buzzerPlay(BUZZ_ERROR);
    showMessage("Rejected, kept flash");
  } else {
    buzzerPlay(BUZZ_DUPLICATE);
    char b[24]; snprintf(b, sizeof(b), "Queued %d, retry", queueCount());
    showMessage(b);
  }
}

// ========================================
// 开机
// ========================================
// 单条尝试：连上返回 true；超时 / 认证失败 / 找不到 SSID 提前退出
static bool connectWifiOne(const char* ssid, const char* pwd, uint32_t timeoutMs) {
  WiFi.disconnect();
  delay(60);
  WiFi.begin(ssid, pwd);
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED) {
    uint32_t el = millis() - start;
    wl_status_t st = WiFi.status();
    // 连不上/找不到信号：别干等满超时（刚 begin 的 2 秒内不判死，给关联留时间）
    if (el > 2000 && (st == WL_CONNECT_FAILED || st == WL_NO_SSID_AVAIL)) break;
    if (el >= timeoutMs) break;
    delay(30);
  }
  delay(40);
  return WiFi.status() == WL_CONNECTED;
}

// 多网络连接（用户要求）：
//   0) 先直接连仓库第 1 条 = 上一次连上的网络（不用先等扫描）；
//   1) 失败则扫描附近 AP，按仓库顺序试“附近能看到”的网络（同名匹配），连上提到第 1；
//   2) 还不行就按仓库顺序盲试剩余网络（照顾隐藏 SSID）；
//   3) 全失败返回 false，调用方开 AP 配网，但保留仓库不清空。
static bool connectWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  int cnt = wifiRepoCount();
  if (cnt <= 0) {
    Serial.println("[wifi] repo empty");
    return false;
  }

  bool tried[MAX_WIFI_NETS];
  memset(tried, 0, sizeof(tried));

  // 0) 先连上次连上的（第 1 条），不先花 2 秒扫描
  {
    char ssid[WIFI_SSID_MAX + 1], pwd[WIFI_PASS_MAX + 1];
    if (wifiRepoGet(0, ssid, sizeof(ssid), pwd, sizeof(pwd))) {
      tried[0] = true;
      Serial.printf("[wifi] try #0 (last) ssid=%s\n", ssid);
      if (connectWifiOne(ssid, pwd, 12000)) {
        Serial.printf("[wifi] connected ssid=%s ip=", wifiSsid);
        Serial.println(WiFi.localIP());
        return true;
      }
    }
  }

  int n = WiFi.scanNetworks(false, false);      // 阻塞约 2 秒；n<0 表示扫描失败
  bool scanOk = (n >= 0);
  Serial.printf("[wifi] repo=%d scan=%d\n", cnt, n);

  // 1) 附近能看到、且在仓库里的，按仓库顺序试
  if (scanOk) {
    for (int i = 0; i < cnt; ++i) {
      if (tried[i]) continue;
      char ssid[WIFI_SSID_MAX + 1], pwd[WIFI_PASS_MAX + 1];
      if (!wifiRepoGet(i, ssid, sizeof(ssid), pwd, sizeof(pwd))) continue;
      bool seen = false;
      for (int k = 0; k < n; ++k) {
        if (WiFi.SSID(k) == String(ssid)) { seen = true; break; }
      }
      if (!seen) continue;
      tried[i] = true;
      Serial.printf("[wifi] try #%d (nearby) ssid=%s\n", i, ssid);
      if (connectWifiOne(ssid, pwd, 12000)) {
        WiFi.scanDelete();
        wifiRepoPromote(i);
        Serial.printf("[wifi] connected ssid=%s ip=", wifiSsid);
        Serial.println(WiFi.localIP());
        return true;
      }
    }
  }

  // 2) 没看到信号的（可能是隐藏 SSID / 扫描失败）按仓库顺序盲试
  for (int i = 0; i < cnt; ++i) {
    if (tried[i]) continue;
    char ssid[WIFI_SSID_MAX + 1], pwd[WIFI_PASS_MAX + 1];
    if (!wifiRepoGet(i, ssid, sizeof(ssid), pwd, sizeof(pwd))) continue;
    Serial.printf("[wifi] try #%d (blind) ssid=%s\n", i, ssid);
    if (connectWifiOne(ssid, pwd, scanOk ? 6000 : 12000)) {
      WiFi.scanDelete();
      wifiRepoPromote(i);
      Serial.printf("[wifi] connected ssid=%s ip=", wifiSsid);
      Serial.println(WiFi.localIP());
      return true;
    }
  }
  WiFi.scanDelete();
  Serial.println("[wifi] all saved networks failed");
  return false;
}

// ========================================
// 读卡模式
// ========================================
// 启动后 3 秒内轮询 D3/GPIO0，低电平即进入读卡模式
// 板载 LED 在窗口内爆闪（亮-灭-亮-灭），窗口结束熄灭，提示"现在可以按了"
static bool cardModeRequested() {
  if (CARD_MODE_PIN == 255) return false;   // 窗口已关闭（D3 让给了 LCD RS）
  pinMode(CARD_MODE_PIN, INPUT_PULLUP);
  pinMode(CARD_MODE_LED_PIN, OUTPUT);
  uint32_t start     = millis();
  uint32_t lastBlink = start;
  bool     ledOn     = false;
  while (millis() - start < CARD_MODE_WINDOW_MS) {
    if (millis() - lastBlink >= CARD_MODE_BLINK_MS) {
      lastBlink = millis();
      ledOn = !ledOn;
      digitalWrite(CARD_MODE_LED_PIN, ledOn ? LOW : HIGH);
    }
    if (digitalRead(CARD_MODE_PIN) == LOW) {
      digitalWrite(CARD_MODE_LED_PIN, HIGH);   // 按下即熄灭，别晃眼
      return true;
    }
    delay(5);
  }
  digitalWrite(CARD_MODE_LED_PIN, HIGH);       // 窗口关闭，灯灭
  return false;
}

// UID -> 紧凑 14 字符（去掉冒号，正好塞满一行 1602）
static void uidToCompact(const uint8_t* uid, uint8_t len, char* out) {
  out[0] = '\0';
  for (uint8_t i = 0; i < len; ++i) {
    char b[3];
    snprintf(b, sizeof(b), "%02X", uid[i]);
    strcat(out, b);
  }
}

// 读卡模式主循环：永不返回，只能靠串口命令/断电退出
static void runCardMode() {
  Serial.println("=== OpenStu card mode ===");
  lcdset(tr("card.mode"), tr("card.mode2"));

  if (!cardBegin()) {
    Serial.println("[card] init failed");
    lcdset(tr("card.fail"), "");
    delay(3000);
    ESP.restart();
  }

  uint8_t lastUid[CARD_UID_MAX];
  uint8_t lastLen = 0;
  uint32_t count = 0;

  while (true) {
    // 串口命令：boot / exit → 回正常交作业系统
    if (Serial.available() > 0) {
      String cmd = Serial.readStringUntil('\n');
      cmd.trim();
      if (cmd.equalsIgnoreCase("boot") || cmd.equalsIgnoreCase("exit")) {
        Serial.println("[mode] reboot to normal");
        lcdset(tr("card.reboot"), tr("card.reboot2"));
        delay(600);
        ESP.restart();
      }
    }

    uint8_t uid[CARD_UID_MAX];
    uint8_t len = 0;
    if (cardReadNew(uid, len, 1500)) {
      ++count;
      char hex[3 * CARD_UID_MAX + 1];
      uidToHex(uid, len, hex);
      // 网页「硬件登记」按这一行解析；格式固定为 UID:AA:BB:...
      Serial.print("UID:");
      Serial.println(hex);

      char compact[2 * CARD_UID_MAX + 1];
      uidToCompact(uid, len, compact);
      lcdset(tr("card.last"), compact);

      memcpy(lastUid, uid, len);
      lastLen = len;
      Serial.printf("[mode] card #%lu\n", (unsigned long)count);
    }
    delay(5);
  }
}



// ========================================
// 手动补登记：刷卡 -> 选学号 -> 选科目 -> 提交
// 全程用同一个按钮，长按 2 秒随时退出
// ========================================
static int pickValue(const char* title, int min, int max, const char* (*label)(int)) {
  int v = min;
  uint16_t guard = 0;
  while (true) {
    char a[LCD_COLS + 1], b[LCD_COLS + 1];
    snprintf(a, sizeof(a), "%s", title);
    const char* lb = label ? label(v) : nullptr;
    if (lb && lb[0]) snprintf(b, sizeof(b), "%d %s", v, lb);
    else             snprintf(b, sizeof(b), "%d", v);
    lcdset(a, b);

    btnPoll();
    BtnEvent e = btnTake();
    if (e == BTN_CLICK) {
      ++v;
      if (v > max) v = min;
    } else if (e == BTN_DOUBLE) {
      return v;
    } else if (e == BTN_LONG) {
      return -1;
    }
    if (++guard == 0) break;
    delay(20);
  }
  return -1;
}

static const char* sidLabel(int v) { return ""; }
static const char* subjLabel(int v) {
  if (v < 0 || v >= requiredCount) return "";
  return subjectName[requiredList[v]];
}

static int manualPost(const uint8_t* uid, uint8_t len, int sid, int subjIdx) {
  char hex[3 * CARD_UID_MAX + 1];
  uidToHex(uid, len, hex);

  char url[192];
  snprintf(url, sizeof(url), "https://%s/api/class/%s/uuids/add", serverHost, classId);

  char body[256];
  snprintf(body, sizeof(body),
           "{\"student_id\":%d,\"uid\":\"%s\",\"subject_id\":%d,\"target_date\":\"%s\"}",
           sid, hex, requiredList[subjIdx], "");

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  if (!http.begin(client, url)) return -1;
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Password", classPassword);
  http.addHeader("X-Password-Hash", classPasswordHash);
  int code = http.POST((uint8_t*)body, strlen(body));
  http.end();
  return code;
}

static void runManualAdd() {
  if (classStudents <= 0 || requiredCount == 0) {
    menuStatus("No data", 1800);
    return;
  }

  lcdset(tr("card.scan"), tr("card.scan2"));
  uint8_t uid[CARD_UID_MAX];
  uint8_t len = 0;
  uint32_t t0 = millis();
  bool got = false;
  while (millis() - t0 < 30000UL) {
    if (cardReadNew(uid, len, 300)) { got = true; break; }
    btnPoll();
    if (btnTake() == BTN_LONG || btnDown()) {
      if (btnHeldMs() > 2000) return;
    }
    delay(10);
  }
  if (!got) { menuStatus("No card", 1500); return; }

  char hex[3 * CARD_UID_MAX + 1];
  uidToHex(uid, len, hex);
  lcdset(tr("card.read"), hex);
  delay(600);

  int sid = pickValue("Student", 1, classStudents, sidLabel);
  if (sid < 0) return;

  int si = pickValue("Subject", 0, requiredCount - 1, subjLabel);
  if (si < 0) return;

  lcdset(tr("card.submit"), "");
  int code = manualPost(uid, len, sid, si);
  if (code == 200)      menuStatus("Saved", 2000);
  else if (code < 0)    menuStatus("Net error", 2000);
  else {
    char b[SCREEN_COLS + 1];
    snprintf(b, sizeof(b), "HTTP %d", code);
    menuStatus(b, 2000);
  }
}


// ========================================
// 上电从局域网拉字库
// ========================================
// ========================================
// 字库服务器 IP：用 D3 按键二进制输入
// ========================================
// 短按 < 1 秒 = 0，长按 >= 1 秒 = 1，低位先输入（LSB first），32 次输完一个 IPv4。
// 屏幕实时显示第几位、当前地址、这次按住的时长。
static void saveFontIp(const IPAddress& ip) {
  if (!ensureFs()) return;
  File f = LittleFS.open("/font_ip.txt", "w");
  if (f) { f.print(ip.toString()); f.close(); }
}

static void saveFontHostStr(const char* ip) {
  if (!ip || !ip[0] || !ensureFs()) return;
  File f = LittleFS.open("/font_ip.txt", "w");
  if (f) { f.print(ip); f.close(); }
}

static bool loadFontIp(IPAddress& ip) {
  if (!ensureFs()) return false;
  File f = LittleFS.open("/font_ip.txt", "r");
  if (!f) return false;
  String s = f.readString();
  f.close();
  s.trim();
  unsigned a = 0, b = 0, c = 0, d = 0;
  if (sscanf(s.c_str(), "%u.%u.%u.%u", &a, &b, &c, &d) != 4) return false;
  ip = IPAddress((uint8_t)a, (uint8_t)b, (uint8_t)c, (uint8_t)d);
  return true;
}

// ---------------- 输入界面 ----------------
// OLED 128x64 八页，布局：
//   页 0-1  标题：FS 拉取
//   页 2    IP（边输边变）
//   页 3    空
//   页 4-5  32 位输入串，每行 16 位，没输到的位显示 -
//   页 6-7  操作提示
static void drawIpScreen(const uint8_t b[4], const char* bits) {
  char ip[17];
  snprintf(ip, sizeof(ip), "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);

  screenClear();
  screenCN(0, 0, tr("ip.title"));                        // 标题
  screenText((uint8_t)((16 - strlen(ip)) / 2), 2, ip);   // IP 居中
  screenText(0, 4, bits);                                // 前 16 位
  screenText(0, 5, bits + 16);                           // 后 16 位
  screenCN(0, 6, tr("ip.hint2"));                        // 提示，占 6-7 页
  screenFlush();
}

// 返回 false = 按住 3 秒主动退出，或输成全 0
// 短按 0 / 长按 1 秒=1 / 双击=补全 192.168.<本机子网> / 按住 3 秒=退出
static bool askIpByButton(IPAddress& out) {
  uint8_t b[4] = { 0, 0, 0, 0 };
  char bits[33];
  memset(bits, '-', 32);
  bits[32] = 0;
  uint8_t bit = 0;

  while (bit < 32) {
    drawIpScreen(b, bits);

    // 等按下
    while (true) {
      btnPoll();
      if (btnDown()) break;
      delay(10);
    }
    uint32_t downAt = millis();

    // 等松开，按住期间实时显示这一位的判定
    while (true) {
      btnPoll();
      bool d = btnDown();
      uint32_t held = millis() - downAt;
      if (!d) break;
      bits[bit] = (held >= 3000) ? 'X' : (held >= 1000) ? '1' : '0';
      drawIpScreen(b, bits);
      delay(10);
    }
    uint32_t held = millis() - downAt;

    // 按住 3 秒 = 退出
    if (held >= 3000) return false;

    // 长按 1 秒 = 这一位是 1
    if (held >= 1000) {
      bits[bit] = '1';
      b[bit >> 3] |= (uint8_t)(1u << (bit & 7));
      bit++;
      continue;
    }

    // 短按 = 这一位候选 0，等 500ms 看有没有第二下
    bits[bit] = '0';
    drawIpScreen(b, bits);

    bool     dbl      = false;
    bool     advanced = false;
    uint32_t waitAt   = millis();

    while (millis() - waitAt < 500) {
      btnPoll();
      if (!btnDown()) { delay(5); continue; }

      uint32_t d2 = millis();
      while (true) {
        btnPoll();
        if (!btnDown()) break;
        delay(10);
      }
      uint32_t h2 = millis() - d2;

      if (h2 >= 3000) return false;

      if (h2 >= 1000) {
        // 第二下是长按：先把这一位落 0，再落 1
        b[bit >> 3] &= (uint8_t)~(1u << (bit & 7));
        bit++;
        if (bit < 32) {
          bits[bit] = '1';
          b[bit >> 3] |= (uint8_t)(1u << (bit & 7));
          bit++;
        }
        advanced = true;
      } else {
        dbl = true;
      }
      break;
    }

    // 双击：前缀补成 192.168.<本机子网>，最后一段重新输
    if (dbl) {
      IPAddress me = WiFi.localIP();
      b[0] = 192;
      b[1] = 168;
      b[2] = (me[2] != 0) ? me[2] : 3;
      for (uint8_t i = 0; i < 24; ++i) {
        bits[i] = ((b[i >> 3] >> (i & 7)) & 1) ? '1' : '0';
      }
      for (uint8_t i = 24; i < 32; ++i) bits[i] = '-';
      bit = 24;
      drawIpScreen(b, bits);
      delay(400);
      continue;
    }

    if (!advanced) {
      b[bit >> 3] &= (uint8_t)~(1u << (bit & 7));
      bit++;
    }
  }

  drawIpScreen(b, bits);
  out = IPAddress(b[0], b[1], b[2], b[3]);
  return !(b[0] == 0 && b[1] == 0 && b[2] == 0 && b[3] == 0);
}

// 通用下载：URL -> 本地文件。expectSize > 0 时校验精确长度，残缺就删掉
static bool httpGetToFile(const char* url, const char* path, long expectSize) {
  if (WiFi.status() != WL_CONNECTED) return false;
  if (!ensureFs()) return false;

  WiFiClient client;
  HTTPClient http;
  http.setTimeout(8000);
  if (!http.begin(client, url)) return false;

  int code = http.GET();
  if (code != 200) { http.end(); return false; }

  int len = http.getSize();
  if (len <= 0) { http.end(); return false; }
  if (expectSize > 0 && len != (int)expectSize) {
    Serial.printf("[res] %s size %d != %ld\n", url, len, expectSize);
    http.end();
    return false;
  }

  File f = LittleFS.open(path, "w");
  if (!f) { http.end(); return false; }

  WiFiClient* stream = http.getStreamPtr();
  uint8_t buf[512];
  uint32_t written  = 0;
  uint32_t lastData = millis();

  while (written < (uint32_t)len) {
    size_t avail = stream->available();
    if (avail) {
      size_t n = stream->readBytes(buf, avail > sizeof(buf) ? sizeof(buf) : avail);
      if (n) { f.write(buf, n); written += n; lastData = millis(); }
    } else {
      if (!http.connected() || millis() - lastData > 5000UL) break;
      delay(5);
    }
  }
  f.close();
  http.end();

  bool ok = (written == (uint32_t)len);
  Serial.printf("[res] %s %lu/%d %s\n", path, (unsigned long)written, len, ok ? "ok" : "FAIL");
  if (!ok) LittleFS.remove(path);
  return ok;
}

// 本地是否已有完整字库
static bool fontPresent() {
  if (!ensureFs()) return false;
  File f = LittleFS.open("/ufont.bin", "r");
  bool ok = f && f.size() == (size_t)FONT_BYTES;
  if (f) f.close();
  return ok;
}

static bool fetchFont() {
  // 走 cnFetch：先写 /ufont.tmp，校验 magic + 长度自洽再 rename，
  // 中途断网不会把原来的字库铲掉
  return cnFetch(fontHost, 80, FONT_URL_PATH, FONT_TIMEOUT_MS);
}

// 语言包：FS 里没有就走网络补，失败继续用内置表
static bool langPresent() {
  if (!ensureFs()) return false;
  File f = LittleFS.open("/lang/en.txt", "r");
  bool ok = f && f.size() > 0;
  if (f) f.close();
  return ok;
}

static void fetchLangFiles() {
  if (!ensureFs()) return;
  LittleFS.mkdir("/lang");

  char url[64];
  snprintf(url, sizeof(url), "http://%s/lang/en.txt", fontHost);
  httpGetToFile(url, "/lang/en.txt", 0);
  snprintf(url, sizeof(url), "http://%s/lang/zh.txt", fontHost);
  httpGetToFile(url, "/lang/zh.txt", 0);

  langBegin(langCurrent());   // 立即生效，下次上电也读新的
}

// 拉全部资源：字库 + 语言包。只有字库是必须的
static bool syncResources() {
  bool ok = fetchFont();
  fetchLangFiles();
  return ok;
}

// ========================================
// INFO 页：两屏，单击翻页，长按退出
// ========================================
static void drawInfoPage(uint8_t page) {
  char l[SCREEN_COLS + 1];
  screenClear();

  if (page == 0) {
    screenText(0, 0, "OpenStu      INFO1/2");
    snprintf(l, sizeof(l), "ver " FW_VERSION "+%lX", (unsigned long)BUILD_NUMBER);
    screenText(0, 1, l);
    snprintf(l, sizeof(l), "fw %s", FW_VERSION);
    screenText(0, 2, l);
    snprintf(l, sizeof(l), "sdk %.13s", ESP.getSdkVersion());
    screenText(0, 3, l);
    snprintf(l, sizeof(l), "cpu %uMHz flash %uM", ESP.getCpuFreqMHz(), (unsigned)(ESP.getFlashChipSize() >> 20));
    screenText(0, 4, l);
    snprintf(l, sizeof(l), "build %s", __DATE__);
    screenText(0, 5, l);
    snprintf(l, sizeof(l), "rst %d", (int)esp_reset_reason());
    screenText(0, 6, l);
    screenText(0, 7, "tap next  hold quit");
  } else {
    screenText(0, 0, "OpenStu       NET2/2");
    IPAddress ip = WiFi.localIP();
    snprintf(l, sizeof(l), "%u.%u.%u.%u:80", ip[0], ip[1], ip[2], ip[3]);
    screenText(0, 1, l);
    IPAddress gw = WiFi.gatewayIP();
    snprintf(l, sizeof(l), "gw %u.%u.%u.%u", gw[0], gw[1], gw[2], gw[3]);
    screenText(0, 2, l);
    snprintf(l, sizeof(l), "mac %s", WiFi.macAddress().c_str());
    screenText(0, 3, l);
    snprintf(l, sizeof(l), "ssid %.13s", WiFi.SSID().c_str());
    screenText(0, 4, l);
    snprintf(l, sizeof(l), "rssi %d dBm", WiFi.RSSI());
    screenText(0, 5, l);
    if (ensureFs()) {
      snprintf(l, sizeof(l), "fs %uK/%uK  heap %uK",
               (unsigned)(LittleFS.usedBytes() >> 10), (unsigned)(LittleFS.totalBytes() >> 10),
               (unsigned)(ESP.getFreeHeap() >> 10));
    } else {
      snprintf(l, sizeof(l), "fs mount fail heap %uK", (unsigned)(ESP.getFreeHeap() >> 10));
    }
    screenText(0, 6, l);
    snprintf(l, sizeof(l), "up %lum  build +%lX", (unsigned long)(millis() / 60000UL), (unsigned long)BUILD_NUMBER);
    screenText(0, 7, l);
  }
  screenFlush();
}

static void showInfoPage() {
  uint8_t  page    = 0;
  bool     wasDown = false;
  uint32_t downAt  = 0;

  btnTake();                 // 清掉进菜单那次的事件
  drawInfoPage(page);

  while (true) {
    btnPoll();
    bool d = btnDown();
    if (d && !wasDown) downAt = millis();
    if (!d && wasDown) {
      uint32_t dur = millis() - downAt;
      if (dur >= 1000) return;        // 长按 1 秒退出
      page ^= 1;
      drawInfoPage(page);
    }
    wasDown = d;
    delay(10);
  }
}

// ========================================
// 设置菜单动作
// ========================================
static void flagSave(const char* path) {
  if (!ensureFs()) return;
  File f = LittleFS.open(path, "w");
  if (f) { f.print("1"); f.close(); }
}

static void flagClear(const char* path) {
  if (ensureFs()) LittleFS.remove(path);
}

static void menuAction(int8_t id, int8_t page) {
  (void)page;
  switch (id) {
    case ACT_BOOT_OTA:
      flagClear(CARD_FLAG_FILE);
      flagSave(OTA_FLAG_FILE);
      menuStatus("Next boot: OTA", 2000);
      break;

    case ACT_BOOT_CARD:
      flagClear(OTA_FLAG_FILE);
      flagSave(CARD_FLAG_FILE);
      menuStatus("Next boot: card", 2000);
      break;

    case ACT_MANUAL_ADD:
      menuPush(1);
      break;

    case ACT_DEBUG_TOGGLE:
      debugMode = !debugMode;
      if (debugMode) flagSave(DEBUG_FLAG_FILE);
      else           flagClear(DEBUG_FLAG_FILE);
      menuStatus(debugMode ? "Debug ON" : "Debug OFF", 1500);
      break;

    case ACT_WIFI_AP:
      flagSave(CONFIG_FLAG_FILE);
      menuStatus("Reboot to setup", 2000);
      break;

    case ACT_SHUTDOWN:
      menuStatus("Power off...", 1200);
      delay(1200);
#ifdef POWER_HOLD_PIN
      pinMode(POWER_HOLD_PIN, OUTPUT);
      digitalWrite(POWER_HOLD_PIN, LOW);
      while (true) delay(1000);
#else
      menuStatus("No power ctrl", 2000);
#endif
      break;

    case ACT_INFO:
      showInfoPage();
      break;

    case ACT_FETCH: {
      lcdset(tr("ip.ask"), tr("ip.hint"));
      IPAddress ip;
      if (askIpByButton(ip)) {
        ip.toString().toCharArray(fontHost, sizeof(fontHost));
        saveFontIp(ip);
        lcdset(tr("boot.font"), fontHost);
        showMessage(syncResources() ? tr("ip.ok") : tr("ip.fail"));
      } else {
        menuStatus(tr("ip.cancel"), 1500);
      }
      break;
    }

    case ACT_OPEN_LANG:
      menuPush(2);
      break;

    case ACT_LANG_PICK: {
      const char* code = menuLangAt(menuCursor());
      char keep[8];
      strncpy(keep, code, sizeof(keep) - 1);
      keep[sizeof(keep) - 1] = 0;
      if (ensureFs()) {
        File f = LittleFS.open("/lang.cfg", "w");
        if (f) { f.print(keep); f.close(); }
      }
      bool okLang = langBegin(keep);
      menuStatus(okLang ? keep : "lang fail", 1500);
      menuBack();
      break;
    }

    case ACT_SYNC_TIME:
      ntpStart();
      menuStatus("Sync started", 2000);
      break;

#if ENABLE_BATTERY
    case ACT_BATTERY: {
      int mv = batteryReadMilliVolts();
      int pct = batteryPercentFromMv(mv);
      int cs = batteryChargeState();
      char b[SCREEN_COLS + 1];
      snprintf(b, sizeof(b), "%.2fV %d%% %s", mv / 1000.0f, pct,
               cs == 1 ? "CHG" : cs == 2 ? "FULL" : "BAT");
      menuStatus(b, 3000);
      break;
    }
#endif

    case ACT_RESET_CFG:
      clearWifiConfig();                  // 清掉 WiFi 仓库 + wifi.txt
      if (ensureFs()) {
        LittleFS.remove("/class.txt");
        LittleFS.remove("/server.txt");
      }
      menuStatus("Reset, rebooting", 1500);
      delay(1500);
      ESP.restart();
      break;

    case ACT_MANUAL_SCAN:
      runManualAdd();
      break;
    case ACT_MANUAL_SUBJ:
    case ACT_MANUAL_TYPE:
    case ACT_MANUAL_SUBMIT:
      menuStatus("Font not ready", 1500);
      break;

    default:
      break;
  }
}

// ========================================
// 开机动效：Logo + 圆角进度条（无文字）
// ========================================
static float bootP = 0.0f;

static void bootPixel(int x, int y, bool on) {
  if (x < 0 || x >= 128 || y < 0 || y >= 64) return;
  screenPixel((uint8_t)x, (uint8_t)y, on);
}

static void bootDisc(int cx, int cy, int r, bool on) {
  for (int dy = -r; dy <= r; ++dy)
    for (int dx = -r; dx <= r; ++dx)
      if (dx * dx + dy * dy <= r * r) bootPixel(cx + dx, cy + dy, on);
}

// 胶囊形：两端半圆，中间矩形
static void bootCapsule(int x, int y, int w, int h, bool on) {
  if (w <= 0) return;
  int r = h / 2;
  if (w <= h) { bootDisc(x + w / 2, y + r, w / 2, on); return; }
  bootDisc(x + r, y + r, r, on);
  bootDisc(x + w - r - 1, y + r, r, on);
  for (int i = r; i < w - r; ++i)
    for (int j = 0; j < h; ++j) bootPixel(x + i, y + j, on);
}

static void bootDraw() {
  screenClear();

  // Logo 48x48，水平居中，纵向 0..47
  const int lx = (128 - 48) / 2;
  for (int y = 0; y < 48; ++y) {
    for (int x = 0; x < 48; ++x) {
      uint8_t v = pgm_read_byte(&BOOT_LOGO[y * 6 + (x >> 3)]);
      if (v & (uint8_t)(0x80 >> (x & 7))) screenPixel((uint8_t)(lx + x), (uint8_t)y, true);
    }
  }

  // 进度条 y 54..57，高 4px（原 8px，改细），左右仍是 8..119 不变
  int w = (int)(bootP * 112.0f + 0.5f);
  if (w > 0) bootCapsule(8, 54, w, 4, true);

  screenFlush();
}

// ease-out 三次曲线推进到目标值，避免跳变
static void bootProgress(float target, uint16_t ms = 350) {
  float    from = bootP;
  uint32_t t0   = millis();

  while (true) {
    uint32_t el = millis() - t0;
    float    t  = ms ? (float)el / (float)ms : 1.0f;
    if (t >= 1.0f) break;
    float e = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
    bootP = from + (target - from) * e;
    bootDraw();
    delay(12);
  }
  bootP = target;
  bootDraw();
}

// 拉字库时的屏幕反馈：标题 + 4px 细条 + 百分比
static void fontProgress(int pct) {
  if (pct < 0)   pct = 0;
  if (pct > 100) pct = 100;

  screenClear();
  screenCN(0, 0, tr("boot.font"));                 // 正在拉取字库

  int w = (int)((long)pct * 112 / 100);
  if (w > 0) bootCapsule(8, 54, w, 4, true);       // 跟开机条同一条基线

  char b[8];
  snprintf(b, sizeof(b), "%d%%", pct);
  screenText((uint8_t)((21 - (int)strlen(b)) / 2), 6, b);
  screenFlush();
}

void setup() {
  // RevAH：先锁住电池模块电源（LATCH=GPIO1 高电平保持开机），再点亮蜂鸣器/LED/ADC
  pinMode(POWER_LATCH_PIN, OUTPUT);
  digitalWrite(POWER_LATCH_PIN, HIGH);
  delay(20);
  buzzerInit();
  batteryInit();
  pinMode(LED_R_PIN, OUTPUT); digitalWrite(LED_R_PIN, LED_OFF_LEVEL);
  pinMode(LED_G_PIN, OUTPUT); digitalWrite(LED_G_PIN, LED_OFF_LEVEL);
  gBattMv = batteryReadMilliVolts();
  gBattPct = batteryPercentFromMv(gBattMv);
  lastBattMs = millis();

  Serial.begin(115200);        // 先开串口，屏幕初始化的日志才看得见
  screeninit();
  delay(200);
  Serial.println();
  Serial.println("=== OpenStu card reader ===");
  Serial.printf("[pwr] RevAH LATCH=1 Vbat=%dmV (%d%%) charge=%d\n", gBattMv, gBattPct, batteryChargeState());
  if (gBattPct <= 15 && gBattMv > 2500) buzzerPlay(BUZZ_LOW_BATT);

  // 开机画面：Logo + 进度条，全程不显示文字
  bootP = 0.0f;
  bootDraw();

  // 菜单里选过「下次启动进读卡模式」：一次性，进了就清
  if (ensureFs() && LittleFS.exists(CARD_FLAG_FILE)) {
    LittleFS.remove(CARD_FLAG_FILE);
    runCardMode();      // 不返回
  }

  // 1) 读卡芯片
  bootProgress(0.06f, 200);
  if (!cardBegin()) {
    lcdset(tr("boot.card_fail"));
    Serial.println("[card] init failed, reboot in 3s");
    delay(3000);
    ESP.restart();
  }

  // 语言：/lang.cfg 记住上次选的，没有就用 en
  {
    char langCode[8] = "en";
    if (ensureFs()) {
      File lf = LittleFS.open("/lang.cfg", "r");
      if (lf) {
        String s = lf.readString();
        lf.close();
        s.trim();
        if (s.length() >= 2 && s.length() < 8) s.toCharArray(langCode, sizeof(langCode));
      }
    }
    langBegin(langCode);
  }
  cnSetProgress(fontProgress);
  cnBegin();
  menuInit(menuAction);

  bootProgress(0.12f, 200);

  // 2) 配网：网页点过"重新配网"就强制进 AP；否则配置任一缺失也进 AP
  bool forceConfig = ensureFs() && LittleFS.exists(CONFIG_FLAG_FILE);
  if (forceConfig) {
    LittleFS.remove(CONFIG_FLAG_FILE);      // 一次性，进一次就清
    Serial.println("[cfg] force config mode by web request");
  }
  if (forceConfig || !loadWifiConfig() || !loadServerConfig() || !loadClassConfig()) {
    lcdset(tr("boot.ap"), tr("boot.ap2"));
    Serial.println("[cfg] missing wifi or class config, entering AP");
    if (!getWifi()) {
      lcdset(tr("boot.cfg_fail"));
      delay(3000);
      ESP.restart();
    }
    delay(500);
    ESP.restart();
  }

  bootProgress(0.18f, 250);
  if (!connectWifi()) {
    // 仓库里所有网络都没连上：保留仓库，直接进 AP 配网（可加新网络/改密码），刷卡后重启
    lcdset(tr("boot.wifi_to"), tr("boot.wifi_to2"));
    Serial.println("[wifi] no network reachable, entering AP config");
    delay(2000);
    if (!getWifi()) {
      lcdset(tr("boot.cfg_fail"));
      delay(3000);
      ESP.restart();
    }
    delay(500);
    ESP.restart();
  }

  // 连上了：IP 只写日志，屏幕上继续走开机动画
  {
    char ipbuf[17];
    IPAddress ip = WiFi.localIP();
    snprintf(ipbuf, sizeof(ipbuf), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    Serial.printf("[net] ip: %s\n", ipbuf);
  }
  bootProgress(0.45f, 400);

  // 上电先拉字库：上次保存的服务器 → 默认 192.168.3.54 → 都不通就让用户按键输入
  {
    IPAddress saved;
    if (loadFontIp(saved)) saved.toString().toCharArray(fontHost, sizeof(fontHost));

    bool got = true;
    if (fontPresent()) {
      Serial.println("[font] local ok, skip download");
    } else {
      got = false;
      lcdset(tr("boot.font"), fontHost);
      got = syncResources();          // 首次上电：字库和语言包一起拉
    }

    // 字库在、语言包不在（比如旧版本只拉过字库）：补一次
    if (got && WiFi.status() == WL_CONNECTED && !langPresent()) {
      Serial.println("[lang] missing in fs, fetching");
      fetchLangFiles();
    }

    if (!got && WiFi.status() == WL_CONNECTED) {
      lcdset(tr("ip.ask"), tr("ip.hint"));
      IPAddress ip;
      if (askIpByButton(ip)) {
        ip.toString().toCharArray(fontHost, sizeof(fontHost));
        saveFontIp(ip);
        lcdset(tr("boot.font"), fontHost);
        got = fetchFont();
      }
    }
    Serial.println(got ? "[font] ready" : "[font] lan fetch failed, use local");
    bootProgress(0.68f, 300);
  }
  if (!cnBegin()) {
    lcdset(tr("boot.no_font"), tr("boot.no_font2"));
    Serial.println("[font] no local font, drawing blocks");
    delay(1200);
  }

  // 网页上点过"进 OTA"：带标记重启后直接进刷机模式，刷完自动回正常流程
  debugMode = ensureFs() && LittleFS.exists(DEBUG_FLAG_FILE);
  if (debugMode) Serial.println("[cfg] debug/backdoor mode ON");

  bool otaFlag = ensureFs() && LittleFS.exists(OTA_FLAG_FILE);
  Serial.printf("[boot] ota flag=%d\n", (int)otaFlag);
  if (otaFlag) otaRunMode();       // 不返回

  // 3) NTP 授时
  bootProgress(0.75f, 250);
  ntpStart();
  if (!waitForTime(20000)) {
    Serial.println("[ntp] sync timeout, will retry in loop");
  }
  bootProgress(0.82f, 250);

  // 4) 拉今天要交哪些科目
  bootProgress(0.88f, 250);
  int rc = fetchRequired();
  if (rc == 401) {
    // 班级 ID 或密码不对：清掉班级配置，重启后重新配
    lcdset(tr("boot.class_bad"), tr("boot.class_bad2"));
    Serial.println("[hw] 401 from server, class config rejected");
    clearClassConfig();
    delay(3000);
    ESP.restart();
  } else if (rc != 0) {
    lcdset(tr("boot.no_data"), tr("boot.no_data2"));
  } else if (requiredCount == 0) {
    lcdset(tr("boot.no_hw"), "");
  } else {
    bootProgress(1.0f, 300);
    delay(150);
    showHome();
  }

  lastNtpMs   = millis();
  lastFetchMs = millis();
  lastClockMs = 0;
  statusUntil = 0;

  webBegin();           // /log 与 /reboot-ota 常驻
  buzzerPlay(BUZZ_BOOT_OK);
}

void loop() {
  uint32_t now = millis();

  btnPoll();

  // 设置菜单优先；菜单自己处理按键和重绘
  static bool ignorePress = false;   // 从菜单长按退出来的那次按压，计时起点在菜单里
  static bool wasMenu     = false;
  if (menuActive()) {
    wasMenu = true;
    menuLoop();
    delay(5);
    return;
  }
  if (wasMenu) {
    // 菜单是长按 2 秒退出来的，手往往还按着。这次按压的起点在菜单里，
    // 直接接着算就会 1 秒后满 3 秒、又进设置——所以整段忽略。
    if (btnDown()) ignorePress = true;
    wasMenu = false;
  }

  // 主界面：按住 3 秒进设置，期间在屏幕上画进度
  {
    BtnEvent e = btnTake();
    static bool     mainDown    = false;
    static uint32_t lastHoldDraw = 0;
    bool d = btnDown();

    if (!d) ignorePress = false;

    if (e == BTN_LONG && ignorePress) {
      e = BTN_NONE;                       // 吃掉这次长按
    }
    if (e == BTN_LONG) {
      menuOpen();
      lastClockMs = 0;
      mainDown = d;
      return;
    }
    if (d && !ignorePress) {
      lastClockMs = now;          // 长按期间压住每秒一次的 showHome，否则 HOLD 界面会被盖掉再抢回来，看着就是闪
      if (now - lastHoldDraw >= 100) {
        lastHoldDraw = now;
        char a[LCD_COLS + 1], b[LCD_COLS + 1];
        snprintf(a, sizeof(a), "HOLD %.1fs", btnHeldMs() / 1000.0);
        snprintf(b, sizeof(b), "%.1f / 3.0", btnHeldMs() / 1000.0);
        lcdset(a, b);
      }
    } else if (mainDown) {
      lastClockMs = 0;      // 松开，下一拍重绘时钟
      statusUntil = 0;
    }
    mainDown = d;
  }

  webLoop();            // 处理 /log、/reboot-ota

  // 定期重授时：RC 晶振会漂，必须持续校
  if (now - lastNtpMs >= NTP_RESYNC_MS) {
    lastNtpMs = now;
    ntpStart();
  }

  // 定期刷新「今天要交哪些科目」；没数据就 1 分钟重试
  uint32_t refresh = (totalItems > 0) ? REQUIRED_REFRESH_MS : REQUIRED_RETRY_MS;
  if (now - lastFetchMs >= refresh) {
    lastFetchMs = now;
    if (WiFi.status() == WL_CONNECTED) {
      int rc = fetchRequired();
      if (rc == 401) {
        // 班级凭据被拒（改了班级密码之类）：清配置，回配网重填
        showMessage(tr("msg.not_class"));
        clearClassConfig();
        delay(2000);
        ESP.restart();
      }
    }
  }

  // 状态消息到期回时钟
  if (statusUntil && (int32_t)(now - statusUntil) >= 0) { statusUntil = 0; lastClockMs = 0; }
  if (!statusUntil && (now - lastClockMs >= 1000UL)) {
    lastClockMs = now;
    showHome();
  }

  // 电池电压每 30 秒刷新一次（界面右下角百分比）
  if (now - lastBattMs >= 30000UL) {
    lastBattMs = now;
    gBattMv = batteryReadMilliVolts();
    gBattPct = batteryPercentFromMv(gBattMv);
  }

  // 离线刷卡队列：每 8 秒尝试上传队首记录（网络恢复后自动补传）
  if (WiFi.status() == WL_CONNECTED && (now - lastQueueTryMs >= 8000UL)) {
    lastQueueTryMs = now;
    int qn = queueCount();
    if (qn > 0) {
      CardQueueRec qr;
      if (queuePeek(&qr)) {
        bool changed = false;
        int st = uploadRecord(qr, &changed);
        if (st == 0) {
          queuePop();
          buzzerPlay(changed ? BUZZ_UPLOAD_OK : BUZZ_DUPLICATE);
          char qb[24]; snprintf(qb, sizeof(qb), changed ? "Uploaded %d" : "Already %d", qn - 1);
          showMessage(changed ? tr("msg.sent") : tr("msg.already"));
          Serial.printf("[queue] retry uploaded; remain=%d\n", queueCount());
          statusUntil = millis() + STATUS_HOLD_MS;
        }
      }
    }
  }

  // 刷卡
  uint8_t uid[CARD_UID_MAX];
  uint8_t len = 0;
  if (cardReadNew(uid, len, 3000)) {
    char hex[3 * CARD_UID_MAX + 1];
    uidToHex(uid, len, hex);
    Serial.printf("[card] uid=%s\n", hex);
    handleCard(uid, len);
    lastClockMs = now;
  }

  delay(10);
}
