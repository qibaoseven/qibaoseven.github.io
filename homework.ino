// ========================================
// OpenStu v0.46 · 硬件端主固件
// ESP8266 + RC522（或 PN532）+ LCD1602（并口 4 位，不用 I2C 背板）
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
#define CARD_READER_RC522

#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecure.h>
#include <time.h>
#include "logbuf.h"

// ---- 串口已被 LCD 占用（D6 接 TX、D7 接 RX），Serial 全部改成"写进内存日志" ----
// 只要不调用真正的 Serial.begin，UART 就不会把 GPIO1 抢回去，屏幕才能正常刷。
// 打印的内容进 1.4KB 环形缓冲，网页 /log 能看到，等于把串口搬到网页上。
struct NullSerialT {
  void begin(unsigned long) {}
  void printf(const char* fmt, ...) {
    char b[160];
    va_list ap; va_start(ap, fmt);
    int n = xfmtv(b, sizeof(b), fmt, ap);
    va_end(ap);
    if (n > 0) logAppend(b, (n < (int)sizeof(b)) ? (size_t)n : sizeof(b) - 1);
  }
  void println(const char* s) { logf("%s\n", s); }
  void print(const char* s)   { logf("%s", s); }
  template <typename... A> void print(A...) {}
  template <typename... A> void println(A...) {}
  int    available() { return 0; }
  String readStringUntil(char c) { return String(); }
};
static NullSerialT NullSerial;
#define Serial NullSerial

#include "cardreader.h"
#include "input.h"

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

// ---------- 读卡模式（上电 3 秒窗口） ----------
// D3 / GPIO0 在启动后 3 秒内被拉低 → 不进班级交作业系统，改成"读卡登记模式"：
// 只读卡、只吐串口、只显示最近一张卡的 UID，供网页「硬件登记」把 UID 绑到学号。
// 注意：GPIO0 在复位瞬间被采样，上电前就短接会让板子进 UART 下载模式；
//       所以触发要在板子跑起来之后（3 秒窗口内）再拉低。
// D3 已被 LCD 的 RS 占用，读卡登记模式的上电窗口取消：置 255 即关闭
#define CARD_MODE_PIN        255
#define CARD_MODE_WINDOW_MS  3000UL
#define CARD_MODE_LED_PIN    2            // 板载 LED = D4/GPIO2，低电平点亮
#define CARD_MODE_BLINK_MS   60UL         // 窗口内爆闪间隔

static uint8_t  requiredList[CARD_SUBJECT_MAX];
static int      requiredCount = 0;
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
  if (!readLocalTime(&t)) { xfmt(out, cap, "1970-01-01"); return; }
  xfmt(out, cap, "%04d-%02d-%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
}

// ========================================
// 屏幕
// ========================================
static void buildProgress(char* out, size_t cap) {
  char left[12];
  xfmt(left, sizeof(left), "%d/%d", doneItems, totalItems);

  int pct = totalItems > 0 ? (int)(((long)doneItems * 100L) / totalItems) : 0;
  char right[8];
  xfmt(right, sizeof(right), "%d%%", pct);

  int pad = LCD_COLS - (int)strlen(left) - (int)strlen(right);
  if (pad < 1) pad = 1;
  if (pad > 16) pad = 16;
  char sp[17];
  memset(sp, ' ', pad); sp[pad] = '\0';
  xfmt(out, cap, "%s%s%s", left, sp, right);
}

static void showClock() {
  struct tm t;
  char line1[17];
  if (readLocalTime(&t)) {
    if (debugMode) xfmt(line1, sizeof(line1), "%02d:%02d:%02d DBG", t.tm_hour, t.tm_min, t.tm_sec);
    else           xfmt(line1, sizeof(line1), "%02d:%02d:%02d",      t.tm_hour, t.tm_min, t.tm_sec);
  } else {
    xfmt(line1, sizeof(line1), debugMode ? "nodbg clock" : "time sync..");
  }

  char line2[17];
  buildProgress(line2, sizeof(line2));
  lcdset(line1, line2);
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
  xfmt(url, sizeof(url),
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

  int studentCount = 0;
  const char* p = strstr(payload.c_str(), "\"studentCount\"");
  if (p) { p = strchr(p, ':'); if (p) studentCount = atoi(p + 1); }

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

  totalItems = studentCount * requiredCount;
  doneItems  = submitted;                // 以服务端为准：重启后不会重复计数
  if (doneItems > totalItems) doneItems = totalItems;

  Serial.printf("[hw] date=%s students=%d required=%d submitted=%d total=%d\n",
                date, studentCount, requiredCount, submitted, totalItems);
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
  xfmt(body, sizeof(body),
           "{\"uid\":%s,\"target_date\":\"%s\",\"subject_id\":%u}",
           uidJson, date, subjectId);

  char url[160];
  xfmt(url, sizeof(url), "https://%s/api/class/%s/homework/update", serverHost, classId);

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
    xfmt(b, sizeof(b), "%02X", uid[i]);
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

void setup() {
  screeninit();
  Serial.begin(115200);
  delay(200);
  Serial.println();
  Serial.println("=== OpenStu card reader ===");

  // 先给 3 秒窗口：D3(GPIO0) 被拉低 → 读卡登记模式；否则继续走原系统
  lcdset("OpenStu boot", "D3 low, LED on");
  if (cardModeRequested()) {
    runCardMode();      // 不返回
  }

  lcdset("OpenStu boot", "");

  // 1) 读卡芯片
  if (!cardBegin()) {
    lcdset("Card init failed");
    Serial.println("[card] init failed, reboot in 3s");
    delay(3000);
    ESP.restart();
  }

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
    xfmt(ipbuf, sizeof(ipbuf), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    lcdset("STA ok  http://", ipbuf);
    Serial.printf("[net] ip shown on lcd: %s\n", ipbuf);
    delay(STA_IP_HOLD_MS);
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
    showClock();
  }

  lastNtpMs   = millis();
  lastFetchMs = millis();
  lastClockMs = 0;
  statusUntil = 0;

  webBegin();           // /log 与 /reboot-ota 常驻
}

void loop() {
  uint32_t now = millis();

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
  if (statusUntil && (int32_t)(now - statusUntil) >= 0) statusUntil = 0;
  if (!statusUntil && (now - lastClockMs >= 1000UL)) {
    lastClockMs = now;
    showClock();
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
