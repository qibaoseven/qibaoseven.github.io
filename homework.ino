// ========================================
// OpenStu v0.46.1 · 硬件端主固件（pcb-hw 分支 · OpenStu v11 实物 PCB）
// 主控 = 裸 ESP-12F（非 NodeMCU 开发板）；读卡 = PN5321A3HN（I2C）；
// 屏 = SSD1306 128x64 OLED（I2C，GPIO4/GPIO5）。
// ========================================
// 板型开关：
//   · 定义 OPENSTU_PCB_V11 → OpenStu v11 实物 PCB：PN532(I2C)、GPIO13 电源自锁、
//     裸模组 A0 满量程 1.0V、无 MCU 可控指示灯；
//   · 不定义            → 面包板 NodeMCU 开发板：RC522(SPI)、板载 LED 爆闪。
// pcb-hw 分支按 PCB v11 构建；#else 分支只是保留面包板口径备查，不在本分支编译目标内。
#define OPENSTU_PCB_V11

// 读卡芯片：PCB v11 用 PN532（I2C）。面包板口径为 CARD_READER_RC522(SPI)。
#define CARD_READER_PN532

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

#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecure.h>
#include <time.h>
#include "logbuf.h"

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

// 这两项要提前声明：网页状态页在 ota_web.h 里要用
static int doneItems  = 0;
static int totalItems = 0;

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

// 上电自动拉字库：局域网里放 HTTP 服务，根目录丢 hzk16.bin
#define FONT_HOST            "192.168.3.54"
#define FONT_URL_PATH        "/hzk16.bin"
#define FONT_BYTES           261696UL
#define FONT_TIMEOUT_MS      15000UL

// ---------- 电源自锁（PCB v11） ----------
// 上电链条：USB-C → TP4056(U3) → BAT → F1(PTC) → BATP → Q1(AO3401 P-MOS) → VSYS
//           → SY8089(U4) → 3V3。
// SW1(WAKE 键) 按下把 GATE 拉低使 Q1 导通上电；R15(100k) 把 GATE 上拉到 BATP，
// 松开即回到关断。保持供电由 MCU 完成：GPIO13 → R16(10k) → Q2(S8050 NPN) 基极，
// Q2 集电极=GATE、发射极=GND；GPIO13 置高 → Q2 导通 → GATE 持续拉低 → Q1 保持导通。
// 关机 = 把 GPIO13 拉低，Q2 截止 → GATE 被 R15 拉高 → Q1 截止 → 断电。
// 时序窗口很窄：上电后必须第一时间把 GPIO13 拉高，否则自锁维持不住、会立刻掉电。
#if defined(OPENSTU_PCB_V11)
#define POWER_HOLD_PIN       13
#endif

// ---------- 读卡模式（上电 3 秒窗口） ----------
// pcb-hw: 已定案——GPIO0 独立轻触键（从 J2 五针排针移出，单独做一个按键）。
// 按键另一端接 GND，低有效；GPIO0 必须配 10k 外部上拉到 3V3（这块板 GPIO0 原本只到
// J2、板上无上拉，悬空会导致上电时随机进下载模式或启动失败）；建议再并 100nF 电容
// 硬件去抖（软件已有 20ms 去抖，叠加更稳）。
// 注意：GPIO0 按住 + 复位 = ESP8266 下载模式；正常开机时 GPIO0 必须为高，所以按键
// 不能做成常闭触点或带锁开关。刷机姿势：按住该键同时复位进下载模式，RXD/TXD 仍走
// J2 外接 USB-TTL（板上没有 USB-UART 桥，USB-C 只充电）。
// 3 秒窗口内 GPIO0 被拉低 → 不进班级交作业系统，改成"读卡登记模式"：只读卡、只吐
// 串口、只显示最近一张卡的 UID，供网页「硬件登记」把 UID 绑到学号。GPIO0 在复位瞬间
// 被采样，上电前就短接会进下载模式，所以触发要在板子跑起来之后再拉低。
#define CARD_MODE_PIN        0
#define CARD_MODE_WINDOW_MS  3000UL

#if defined(OPENSTU_PCB_V11)
// PCB v11：D2 蓝(电源常亮) / D3 绿(TP4056 STDBY) / D4 红(TP4056 CHRG) 全部不受
// MCU 控制；GPIO2 仅 10k 上拉、没有接灯。读卡登记模式的提示改由屏幕给出。
#else
#define CARD_MODE_LED_PIN    2            // 板载 LED = D4/GPIO2，低电平点亮
#define CARD_MODE_BLINK_MS   60UL         // 窗口内爆闪间隔
#endif

// ---------- 电量换算（板型区分满量程） ----------
#if defined(OPENSTU_PCB_V11)
// PCB v11：裸 ESP-12F 的 TOUT/A0 满量程 1.0V；VSYS → R9(320k) → ADC → R10(100k) → GND，
// 分压比 100/(320+100) ≈ 0.2381，4.2V 正好分到 1.0V。
//   Vbat = raw/1023 * 1.0 / 0.2381 = raw * 4.2 / 1023
#define ADC_REF_V       1.0f
#define ADC_DIVIDER     (100.0f / 420.0f)
#else
// 面包板 NodeMCU 开发板：板载 220k/100k 分压，A0 满量程 3.3V（VREF=3.3）。
// 旧固件按 raw*4.2/1023 直算会高估电压，这里按板型把参考电压与分压比分开。
#define ADC_REF_V       3.3f
#define ADC_DIVIDER     (100.0f / 320.0f)
#endif
#define BATTERY_FULL_V   4.2f              // 满电（锂电 4.2V）
#define BATTERY_EMPTY_V  3.2f              // 电量百分比下限对应的电压

static uint8_t  requiredList[CARD_SUBJECT_MAX];
static char     subjectName[CARD_SUBJECT_MAX][20];
static int      requiredCount = 0;
static int      classStudents = 0;
static uint32_t statusUntil   = 0;        // 0 = 显示时钟
static uint32_t lastClockMs   = 0;
static uint32_t lastNtpMs     = 0;
static uint32_t lastFetchMs   = 0;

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

// 主界面：上面轮播今天要交的科目，下面时间 + 进度
static void showHome() {
  screenClear();

  if (requiredCount == 0) {
    screenText(4, 0, "No homework");
  } else {
    const int PER = 2;
    int pages = (requiredCount + PER - 1) / PER;
    int pi = pages > 1 ? (int)((millis() / 4000UL) % (uint32_t)pages) : 0;
    int first = pi * PER;
    int last  = first + PER;
    if (last > requiredCount) last = requiredCount;

    int totalW = 0;
    for (int i = first; i < last; ++i) {
      const char* nm = subjectName[requiredList[i]];
      totalW += nm[0] ? cnLen(nm) * 16 : 16;
      if (i + 1 < last) totalW += 8;
    }
    int c = (128 - totalW) / 2;
    if (c < 0) c = 0;
    for (int i = first; i < last; ++i) {
      const char* nm = subjectName[requiredList[i]];
      if (nm[0] && cnReady()) {
        c = screenCN((uint8_t)c, 0, nm);
      } else {
        char t[8];
        snprintf(t, sizeof(t), "S%d", requiredList[i]);
        screenText((uint8_t)(c / 6), 0, t);
        c += 16;
      }
      c += 8;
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

  screenText(0, 7, debugMode ? "DEBUG" : "OpenStu");
  screenFlush();
}

static void showMessage(const char* msg) {
  char line2[17];
  buildProgress(line2, sizeof(line2));
  lcdset(msg, line2);
  statusUntil = millis() + STATUS_HOLD_MS;
}

// ========================================
// 网络：取应交科目 / 提交一条
// ========================================
// 返回 HTTP 状态码：0 = 成功，401/4xx = 服务端拒绝，<0 = 没连上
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
  client.setBufferSizes(1024, 1024);

  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  if (!http.begin(client, url)) return -1;
  http.addHeader("X-Password", classPassword);
  http.addHeader("X-Password-Hash", classPasswordHash);

  int code = http.GET();
  if (code != 200) { http.end(); return code; }

  String payload = http.getString();
  http.end();                            // 连接立刻释放，别占着 RAM

  classStudents = 0;
  const char* p = strstr(payload.c_str(), "\"studentCount\"");
  if (p) { p = strchr(p, ':'); if (p) classStudents = atoi(p + 1); }

  int submitted = 0;
  p = strstr(payload.c_str(), "\"submitted\"");
  if (p) { p = strchr(p, ':'); if (p) submitted = atoi(p + 1); }

  requiredCount = 0;
  p = strstr(payload.c_str(), "\"required\"");
  if (p) {
    p = strchr(p, '[');
    if (p) {
      ++p;
      while (*p && *p != ']' && requiredCount < CARD_SUBJECT_MAX) {
        while (*p == ' ' || *p == ',') ++p;
        if (!*p || *p == ']') break;
        int v = atoi(p);
        if (v >= 0 && v < 255) requiredList[requiredCount++] = (uint8_t)v;
        while (*p && *p != ',' && *p != ']') ++p;
      }
    }
  }

  parseSubjectNames(payload.c_str());

  totalItems = classStudents * requiredCount;
  doneItems  = submitted;                // 以服务端为准：重启后不会重复计数
  if (doneItems > totalItems) doneItems = totalItems;

  Serial.printf("[hw] date=%s students=%d required=%d submitted=%d total=%d\n",
                date, classStudents, requiredCount, submitted, totalItems);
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
static int postUpdate(const uint8_t* uid, uint8_t len, uint8_t subjectId, bool* changed) {
  char uidJson[4 * CARD_UID_MAX + 4];
  uidToJson(uid, len, uidJson);

  char date[11];
  todayString(date, sizeof(date));

  char body[96];
  snprintf(body, sizeof(body),
           "{\"uid\":%s,\"target_date\":\"%s\",\"subject_id\":%u}",
           uidJson, date, subjectId);

  char url[160];
  snprintf(url, sizeof(url), "https://%s/api/class/%s/homework/update", serverHost, classId);

  WiFiClientSecure client;
  client.setInsecure();
  client.setBufferSizes(1024, 1024);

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
  http.end();                            // 请求体/响应立刻丢掉，不驻留内存
  return code;
}

// ========================================
// 刷卡
// ========================================
static void handleCard(const uint8_t* uid, uint8_t len) {
  struct tm t;
  if (!readLocalTime(&t))   { showMessage("time not set"); return; }
  if (!debugMode && !inSubmitWindow(t)) { showMessage("time error"); return; }
  if (requiredCount == 0)  { showMessage("not needed");   return; }

  // 逐科尝试：服务端用 changed 告诉我们这一科是不是今天第一次交
  bool sawRejected = false;
  for (int i = 0; i < requiredCount; ++i) {
    bool changed = false;
    int code = postUpdate(uid, len, requiredList[i], &changed);

    if (code == 401) { showMessage("not this class"); return; }
    if (code == 404) { showMessage("not registered"); return; }
    if (code == 409) { sawRejected = true; continue; }   // 这科今天不用交，试下一科
    if (code != 200) { showMessage("net error"); return; }

    if (changed) {
      if (doneItems < totalItems) ++doneItems;
      showMessage("sent!");
      return;
    }
  }

  showMessage(sawRejected ? "not needed" : "already today");
}

// ========================================
// 开机
// ========================================
static bool connectWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.begin(wifiSsid, wifiPassword);

  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (millis() - start >= 15UL * 1000UL) {
      Serial.printf("[wifi] connect timeout, status=%d\n", (int)WiFi.status());
      return false;
    }
    delay(30);
  }
  Serial.print("[wifi] ip=");
  Serial.println(WiFi.localIP());
  return true;
}

// ========================================
// 读卡模式
// ========================================
// 启动后 3 秒内轮询 GPIO0，低电平即进入读卡模式。
// pcb-hw: 按键方案已定案——GPIO0 独立轻触键（从 J2 五针排针移出、单独做按键），
// 按下接 GND、低有效，与原面包板逻辑一致；本函数只把提示载体从 LED 换成屏幕。
static bool cardModeRequested() {
  if (CARD_MODE_PIN == 255) return false;   // 窗口已关闭（引脚未接）
  pinMode(CARD_MODE_PIN, INPUT_PULLUP);
#if defined(OPENSTU_PCB_V11)
  // PCB v11 无 MCU 可控指示灯：窗口提示直接画到屏幕上（此刻屏幕空闲）。
  lcdset("OpenStu boot", "press key for card");
#else
  pinMode(CARD_MODE_LED_PIN, OUTPUT);
#endif
  uint32_t start     = millis();
  uint32_t lastBlink = start;
  bool     ledOn     = false;
  while (millis() - start < CARD_MODE_WINDOW_MS) {
#if !defined(OPENSTU_PCB_V11)
    if (millis() - lastBlink >= CARD_MODE_BLINK_MS) {
      lastBlink = millis();
      ledOn = !ledOn;
      digitalWrite(CARD_MODE_LED_PIN, ledOn ? LOW : HIGH);
    }
#endif
    if (digitalRead(CARD_MODE_PIN) == LOW) {
#if !defined(OPENSTU_PCB_V11)
      digitalWrite(CARD_MODE_LED_PIN, HIGH);   // 按下即熄灭，别晃眼
#endif
      return true;
    }
    delay(5);
  }
#if !defined(OPENSTU_PCB_V11)
  digitalWrite(CARD_MODE_LED_PIN, HIGH);       // 窗口关闭，灯灭
#endif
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
  lcdset("CARD MODE", "insert card");

  if (!cardBegin()) {
    Serial.println("[card] init failed");
    lcdset("Card init fail", "");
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
        lcdset("Rebooting", "to homework");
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
      lcdset("LAST CARD", compact);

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
// pcb-hw: 已定案——这里的「按钮」就是 GPIO0 独立轻触键（从 J2 排针移出），
// 流程与按键判定原样保留，未改串口命令；硬件要求见 button.h 顶部注释。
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

  // target_date 语义：这条手动补登记归属哪一天的作业，取当天日期（YYYY-MM-DD），
  // 不能再传空串——空串会让服务端按「无日期」处理，可能对不上当天的应交清单。
  char date[11];
  todayString(date, sizeof(date));

  char url[192];
  snprintf(url, sizeof(url), "https://%s/api/class/%s/uuids/add", serverHost, classId);

  char body[256];
  snprintf(body, sizeof(body),
           "{\"student_id\":%d,\"uid\":\"%s\",\"subject_id\":%d,\"target_date\":\"%s\"}",
           sid, hex, requiredList[subjIdx], date);

  WiFiClientSecure client;
  client.setInsecure();
  client.setBufferSizes(1024, 1024);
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

  lcdset("Scan card", "hold 2s exit");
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
  lcdset("Card", hex);
  delay(600);

  int sid = pickValue("Student", 1, classStudents, sidLabel);
  if (sid < 0) return;

  int si = pickValue("Subject", 0, requiredCount - 1, subjLabel);
  if (si < 0) return;

  lcdset("Submitting", "");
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
static bool fetchFont() {
  if (WiFi.status() != WL_CONNECTED) return false;
  if (!ensureFs()) return false;

  char url[64];
  snprintf(url, sizeof(url), "http://%s%s", FONT_HOST, FONT_URL_PATH);

  WiFiClient client;
  HTTPClient http;
  http.setTimeout(8000);
  if (!http.begin(client, url)) {
    Serial.printf("[font] begin fail %s\n", url);
    return false;
  }
  int code = http.GET();
  if (code != 200) {
    Serial.printf("[font] GET %s -> %d\n", url, code);
    http.end();
    return false;
  }
  int len = http.getSize();
  Serial.printf("[font] size=%d expect=%lu\n", len, (unsigned long)FONT_BYTES);
  if (len != (int)FONT_BYTES) {
    http.end();
    return false;
  }

  File f = LittleFS.open("/hzk16.bin", "w");
  if (!f) { http.end(); return false; }

  WiFiClient* stream = http.getStreamPtr();
  uint8_t buf[512];
  uint32_t written = 0;
  uint32_t lastData = millis();

  while (written < FONT_BYTES) {
    size_t avail = stream->available();
    if (avail) {
      size_t n = stream->readBytes(buf, avail > sizeof(buf) ? sizeof(buf) : avail);
      if (n) {
        f.write(buf, n);
        written += n;
        lastData = millis();
      }
    } else {
      if (!http.connected() || millis() - lastData > 5000UL) break;
      delay(5);
    }
  }
  f.close();
  http.end();

  bool ok = (written == FONT_BYTES);
  Serial.printf("[font] wrote %lu / %lu -> %s\n",
                (unsigned long)written, (unsigned long)FONT_BYTES, ok ? "ok" : "FAIL");
  if (!ok) LittleFS.remove("/hzk16.bin");   // 残缺文件别留着
  return ok;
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
#if defined(OPENSTU_PCB_V11)
      // 拉低电源自锁脚：Q2 截止 → GATE 被 R15(100k) 上拉到 BATP → Q1 截止 → 断电。
      // 先写输出寄存器再切方向，避免 pinMode 瞬间短暂输出低电平之外的抖动；
      // 拉低后不要再做任何耗时动作（日志 / 网络 / 延时都不要）。
      digitalWrite(POWER_HOLD_PIN, LOW);
      pinMode(POWER_HOLD_PIN, OUTPUT);
      while (true) delay(1000);
#else
      menuStatus("No power ctrl", 2000);
#endif
      break;

    case ACT_INFO: {
      IPAddress ip = WiFi.localIP();
      char buf[SCREEN_COLS + 1];
      snprintf(buf, sizeof(buf), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
      menuStatus(buf, 2500);
      break;
    }

    case ACT_SYNC_TIME:
      ntpStart();
      menuStatus("Sync started", 2000);
      break;

    case ACT_BATTERY: {
      int raw = analogRead(A0);
      float v = raw * ADC_REF_V / 1023.0f / ADC_DIVIDER;
      int pct = (int)((v - BATTERY_EMPTY_V) * 100.0f / (BATTERY_FULL_V - BATTERY_EMPTY_V));
      if (pct < 0) pct = 0;
      if (pct > 100) pct = 100;
      char b[SCREEN_COLS + 1];
      snprintf(b, sizeof(b), "%.2fV  %d%%", v, pct);
      menuStatus(b, 3000);
      break;
    }

    case ACT_RESET_CFG:
      if (ensureFs()) {
        LittleFS.remove("/wifi.txt");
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

void setup() {
#if defined(OPENSTU_PCB_V11)
  // 电源自锁必须第一时间维持：先写输出寄存器为高，再切 OUTPUT，避免 pinMode 之后
  // 短暂输出低把自锁打断。时序窗口很窄——若晚于屏幕/串口初始化才拉高，Q1 可能已经
  // 截止，整机直接掉电。GPIO13 -> R16(10k) -> Q2(S8050) 基极，Q2 导通把 GATE 拉低。
  digitalWrite(POWER_HOLD_PIN, HIGH);
  pinMode(POWER_HOLD_PIN, OUTPUT);
#endif

  Serial.begin(115200);        // 先开串口，屏幕初始化的日志才看得见
  screeninit();
  delay(200);
  Serial.println();
  Serial.println("=== OpenStu card reader ===");

  // 先给 3 秒窗口：GPIO0 独立键被拉低 → 读卡登记模式；否则继续走原系统
  lcdset("OpenStu boot", "");

  // 菜单里选过「下次启动进读卡模式」：一次性，进了就清
  if (ensureFs() && LittleFS.exists(CARD_FLAG_FILE)) {
    LittleFS.remove(CARD_FLAG_FILE);
    runCardMode();      // 不返回
  }

  // 1) 读卡芯片
  if (!cardBegin()) {
    lcdset("Card init failed");
    Serial.println("[card] init failed, reboot in 3s");
    delay(3000);
    ESP.restart();
  }

  cnBegin();
  menuInit(menuAction);

  // 2) 配网：网页点过"重新配网"就强制进 AP；否则配置任一缺失也进 AP
  bool forceConfig = ensureFs() && LittleFS.exists(CONFIG_FLAG_FILE);
  if (forceConfig) {
    LittleFS.remove(CONFIG_FLAG_FILE);      // 一次性，进一次就清
    Serial.println("[cfg] force config mode by web request");
  }
  if (forceConfig || !loadWifiConfig() || !loadServerConfig() || !loadClassConfig()) {
    lcdset("Config AP mode", "wifi + class");
    Serial.println("[cfg] missing wifi or class config, entering AP");
    if (!getWifi()) {
      lcdset("Config failed");
      delay(3000);
      ESP.restart();
    }
    delay(500);
    ESP.restart();
  }

  if (!connectWifi()) {
    lcdset("WiFi time out", "back to config");
    delay(2000);
    clearWifiConfig();
    ESP.restart();
  }

  // 连上了：把 STA 的 IP 在屏上亮 5 秒，方便找 /log 和配网页
  {
    char ipbuf[17];
    IPAddress ip = WiFi.localIP();
    snprintf(ipbuf, sizeof(ipbuf), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    lcdset("STA ok  http://", ipbuf);
    Serial.printf("[net] ip shown on lcd: %s\n", ipbuf);
    delay(STA_IP_HOLD_MS);
  }

  // 上电先拉字库：192.168.3.54 上有 hzk16.bin 就用它，没有就用本地缓存
  lcdset("Font fetch", FONT_HOST);
  if (fetchFont()) {
    Serial.println("[font] downloaded from lan");
  } else {
    Serial.println("[font] lan fetch failed, use local");
  }
  if (!cnBegin()) {
    lcdset("No font", "show blocks");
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
  lcdset("Time sync", "");
  ntpStart();
  if (!waitForTime(20000)) {
    Serial.println("[ntp] sync timeout, will retry in loop");
  }

  // 4) 拉今天要交哪些科目
  lcdset("Loading homework", "");
  int rc = fetchRequired();
  if (rc == 401) {
    // 班级 ID 或密码不对：清掉班级配置，重启后重新配
    lcdset("Class config bad", "re-enter");
    Serial.println("[hw] 401 from server, class config rejected");
    clearClassConfig();
    delay(3000);
    ESP.restart();
  } else if (rc != 0) {
    lcdset("No homework data", "retry later");
  } else if (requiredCount == 0) {
    lcdset("No homework today", "");
  } else {
    showHome();
  }

  lastNtpMs   = millis();
  lastFetchMs = millis();
  lastClockMs = 0;
  statusUntil = 0;

  webBegin();           // /log 与 /reboot-ota 常驻
}

void loop() {
  uint32_t now = millis();

  btnPoll();

  // 设置菜单优先；菜单自己处理按键和重绘
  if (menuActive()) {
    menuLoop();
    delay(5);
    return;
  }

  // 主界面：按住 3 秒进设置，期间在屏幕上画进度
  {
    BtnEvent e = btnTake();
    static bool     mainDown = false;
    static uint32_t lastHoldDraw = 0;
    bool d = btnDown();
    if (e == BTN_LONG) {
      menuOpen();
      lastClockMs = 0;
      mainDown = d;
      return;
    }
    if (d) {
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
        showMessage("class config bad");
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
