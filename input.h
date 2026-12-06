#ifndef HOMEWORK_WIFI_CONFIG
#define HOMEWORK_WIFI_CONFIG

#include <Arduino.h>
#include <string.h>
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <LittleFS.h>
#include "screen.h"
#include "sha256.h"
#include "webui.h"

// ========================================
// 配网 + 班级配置（无按键版）
// ========================================
// 一次 AP 配网同时收两样东西：
//   1) WiFi 名称 / 密码          -> /wifi.txt
//   2) 班级 ID / 班级密码        -> /class.txt，哈希由本机 sha256 自己算
// 凭据落在 LittleFS，重启不丢。
// ========================================

#define WIFI_CONFIG_FILE   "/wifi.txt"
#define CLASS_CONFIG_FILE  "/class.txt"
#define AP_SSID            "OpenStu-Config"
#define AP_PASSWORD        "openstu1234"   // 至少 8 位；改成 "" 就是开放热点
#define AP_CARD_POLL_MS    20              // 配网期间轮询读卡的间隔
#define AP_REPLY_DELAY_MS  800             // 响应发完再拆热点，否则手机端报错
// 不再有超时：热点一直开着，直到「保存成功 + 刷一次卡」才退出。
// 这样配网中途手抖不会被打断；刷卡即锁定，再改只能按 RST 重来。

char wifiSsid[51]     = {0};
char wifiPassword[51] = {0};

// 班级配置：密码明文也留一份（配网页回填/校验用），哈希开机时现算
// 服务器地址：默认官方 Netlify，可在配网页改（自建 / 本地 / 别人部署的都行）
#define DEFAULT_SERVER_HOST "os-stu.netlify.app"
char serverHost[64] = DEFAULT_SERVER_HOST;

char classId[40]           = {0};
char classPassword[40]     = {0};
char classPasswordHash[65] = {0};

static bool _fsReady = false;

static bool ensureFs() {
  if (_fsReady) return true;
  _fsReady = LittleFS.begin();
  if (!_fsReady) Serial.println("[fs] LittleFS mount failed");
  return _fsReady;
}

// ========================================
// WiFi 凭据
// ========================================
bool loadWifiConfig() {
  if (!ensureFs()) return false;
  File f = LittleFS.open(WIFI_CONFIG_FILE, "r");
  if (!f) return false;

  String s = f.readStringUntil('\n'); s.trim();
  String p = f.readStringUntil('\n'); p.trim();
  f.close();

  if (s.length() == 0) return false;
  s.toCharArray(wifiSsid, sizeof(wifiSsid));
  p.toCharArray(wifiPassword, sizeof(wifiPassword));
  Serial.printf("[wifi] loaded ssid=%s\n", wifiSsid);
  return true;
}

bool saveWifiConfig(const char* ssid, const char* pwd) {
  if (!ensureFs()) return false;
  File f = LittleFS.open(WIFI_CONFIG_FILE, "w");
  if (!f) return false;
  f.print(ssid); f.print('\n');
  f.print(pwd);  f.print('\n');
  f.close();

  strncpy(wifiSsid, ssid, sizeof(wifiSsid) - 1);
  wifiSsid[sizeof(wifiSsid) - 1] = '\0';
  strncpy(wifiPassword, pwd, sizeof(wifiPassword) - 1);
  wifiPassword[sizeof(wifiPassword) - 1] = '\0';
  Serial.printf("[wifi] saved ssid=%s\n", wifiSsid);
  return true;
}

void clearWifiConfig() {
  if (ensureFs()) LittleFS.remove(WIFI_CONFIG_FILE);
  wifiSsid[0] = '\0';
  wifiPassword[0] = '\0';
}

// ========================================
// 服务器地址（只存 host[:port]，不带 https:// 和结尾斜杠）
// ========================================
#define SERVER_CONFIG_FILE "/server.txt"

static bool serverHostLooksOk(const String& h) {
  if (h.length() < 3 || h.length() >= (int)sizeof(serverHost)) return false;
  for (size_t i = 0; i < h.length(); ++i) {
    char c = h[i];
    if (!(isalnum(c) || c == '.' || c == '-' || c == ':' || c == '_')) return false;
  }
  if (h.indexOf('.') < 0 && h != "localhost") return false;
  return true;
}

bool loadServerConfig() {
  if (!ensureFs()) return false;
  File f = LittleFS.open(SERVER_CONFIG_FILE, "r");
  if (!f) return true;                  // 没写过 = 用默认
  String h = f.readStringUntil('\n'); h.trim();
  f.close();
  if (!serverHostLooksOk(h)) return true;
  h.toCharArray(serverHost, sizeof(serverHost));
  Serial.printf("[srv] %s\n", serverHost);
  return true;
}

bool saveServerConfig(const char* host) {
  String h = String(host);
  h.trim();
  // 允许直接粘完整 URL：去掉 https:// / http:// 和结尾的 /
  if (h.startsWith("https://")) h = h.substring(8);
  if (h.startsWith("http://"))  h = h.substring(7);
  while (h.endsWith("/")) h.remove(h.length() - 1);
  h.toLowerCase();
  if (!serverHostLooksOk(h)) return false;
  if (!ensureFs()) return false;
  File f = LittleFS.open(SERVER_CONFIG_FILE, "w");
  if (!f) return false;
  f.println(h);
  f.close();
  h.toCharArray(serverHost, sizeof(serverHost));
  return true;
}

// ========================================
// 班级配置（哈希自己算，用户只输明文）
// ========================================
static bool computeClassHash() {
  if (classPassword[0] == '\0') return false;
  sha256_hex(classPassword, classPasswordHash);
  return true;
}

// 班级 ID 形状：class_ + 数字，长度别超缓冲
static bool classIdLooksOk(const String& id) {
  if (id.length() < 7 || id.length() >= (int)sizeof(classId)) return false;
  if (!id.startsWith("class_")) return false;
  for (size_t i = 6; i < id.length(); ++i) {
    if (id[i] < '0' || id[i] > '9') return false;
  }
  return true;
}

bool loadClassConfig() {
  if (!ensureFs()) return false;
  File f = LittleFS.open(CLASS_CONFIG_FILE, "r");
  if (!f) return false;

  String id  = f.readStringUntil('\n'); id.trim();
  String pwd = f.readStringUntil('\n'); pwd.trim();
  f.close();

  if (!classIdLooksOk(id) || pwd.length() == 0) return false;

  id.toCharArray(classId, sizeof(classId));
  pwd.toCharArray(classPassword, sizeof(classPassword));
  if (!computeClassHash()) return false;

  Serial.printf("[class] loaded id=%s hash=%.8s...\n", classId, classPasswordHash);
  return true;
}

bool saveClassConfig(const char* id, const char* pwd) {
  if (!classIdLooksOk(String(id)) || strlen(pwd) == 0) return false;
  if (strlen(pwd) >= sizeof(classPassword)) return false;
  if (!ensureFs()) return false;

  File f = LittleFS.open(CLASS_CONFIG_FILE, "w");
  if (!f) return false;
  f.print(id);  f.print('\n');
  f.print(pwd); f.print('\n');
  f.close();

  strncpy(classId, id, sizeof(classId) - 1);
  classId[sizeof(classId) - 1] = '\0';
  strncpy(classPassword, pwd, sizeof(classPassword) - 1);
  classPassword[sizeof(classPassword) - 1] = '\0';
  computeClassHash();

  Serial.printf("[class] saved id=%s hash=%.8s...\n", classId, classPasswordHash);
  return true;
}

void clearClassConfig() {
  if (ensureFs()) LittleFS.remove(CLASS_CONFIG_FILE);
  classId[0] = '\0';
  classPassword[0] = '\0';
  classPasswordHash[0] = '\0';
}

// ========================================
// 配网页
// ========================================
static String escapeHtml(const String& in) {
  String out;
  out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); ++i) {
    char c = in[i];
    switch (c) {
      case '&':  out += "&amp;";  break;
      case '<':  out += "&lt;";   break;
      case '>':  out += "&gt;";   break;
      case '"':  out += "&quot;"; break;
      case '\'': out += "&#39;";  break;
      default:   out += c;        break;
    }
  }
  return out;
}

#ifdef MINI_UI
// ---- 精简版配置页（1M64）：只有输入框和保存按钮 ----
static const char PAGE_HTML[] PROGMEM = R"rawliteral(<!DOCTYPE html><html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>OpenStu 配网</title>
<link rel="stylesheet" href="/style.css"></head><body>
<h1>OpenStu 配网</h1>
<p class="note">热点 OpenStu-Config · 地址 192.168.4.1 · 保存只写盘，刷一次卡进系统</p>
<form method="POST" action="/save">
<label>WiFi 名称</label><input name="ssid" maxlength="32" value="%SSID%" required>
<label>WiFi 密码</label><input type="password" name="pwd" maxlength="63" placeholder="留空=不改">
<label>服务器</label><input name="server_host" maxlength="62" value="%SERVER%" required placeholder="os-stu.netlify.app">
<p class="hint">填域名，可整段粘 https://…，不要带 /api</p>
<label>班级 ID</label><input name="class_id" maxlength="39" value="%CLASSID%" required placeholder="class_1781508340702">
<label>班级密码</label><input type="password" name="class_pwd" maxlength="39" placeholder="留空=不改">
<button type="submit">保存配置</button>
</form>
<p class="foot">OpenStu · ESP8266</p>
</body></html>)rawliteral";
#else
static const char PAGE_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>OpenStu 配网</title>
<link rel="stylesheet" href="/style.css">
</head>
<body>
<div class="wrap">
  <div class="head">
    <div class="logo">OS</div>
    <div>
      <h1>OpenStu 刷卡终端</h1>
      <div class="sub">配网 · 首次设置或重新配置</div>
    </div>
  </div>

  <div class="note">当前热点 <b>OpenStu-Config</b> · 本页地址 <b>192.168.4.1</b></div>

  <form method="POST" action="/save">
    <section class="card">
      <h2>01 · WiFi</h2>
      <label>WiFi 名称</label>
      <input name="ssid" maxlength="32" value="%SSID%" required placeholder="七宝的家">
      <label>WiFi 密码</label>
      <input type="password" name="pwd" maxlength="63" placeholder="留空 = 保持原密码">
    </section>

    <section class="card">
      <h2>02 · 服务器</h2>
      <label>服务器地址</label>
      <input name="server_host" maxlength="62" value="%SERVER%" required placeholder="os-stu.netlify.app">
      <p class="hint">填实际部署的域名，可整段粘 <code>https://…</code>，会自动去掉协议头；<b>不要带 /api</b>。</p>
    </section>

    <section class="card">
      <h2>03 · 班级</h2>
      <label>班级 ID</label>
      <input name="class_id" maxlength="39" value="%CLASSID%" required placeholder="class_1781508340702">
      <label>班级密码</label>
      <input type="password" name="class_pwd" maxlength="39" placeholder="留空 = 保持原密码">
      <p class="hint">ID 在网页端班级页可见；密码哈希由这块板子自己算，不用手填。</p>
    </section>

    <button type="submit">保存配置</button>
    <p class="hint" style="text-align:center">保存只写盘，可以反复改；随时<b>刷一次卡</b>就进入系统</p>
  </form>

  <div class="foot">OpenStu · ESP8266 刷卡终端</div>
</div>
</body>
</html>
)rawliteral";
#endif

// ----------------------------------------
// 开 AP 配网：保存成功即自动重启，不再要求刷一次卡确认
// ----------------------------------------
bool getWifi() {
  WiFi.persistent(false);
  WiFi.disconnect(true);
  delay(100);
  WiFi.mode(WIFI_AP);
  delay(100);

  bool apOk = (strlen(AP_PASSWORD) >= 8)
                ? WiFi.softAP(AP_SSID, AP_PASSWORD)
                : WiFi.softAP(AP_SSID);
  if (!apOk) {
    Serial.println("[ap] softAP() failed");
    return false;
  }

  String ip = WiFi.softAPIP().toString();
  Serial.printf("[ap] %s started, http://%s\n", AP_SSID, ip.c_str());
  lcdset("AP: OpenStu", ip.c_str());

  ESP8266WebServer server(80);

  bool saved    = false;                 // 本次配网有没有成功保存过
  bool wantExit = false;                 // 保存成功 → 本轮回合结束，重启进正常流程

  server.on("/style.css", HTTP_GET, [&server]() { webServeCss(server); });

  server.on("/", HTTP_GET, [&server]() {
    String page = FPSTR(PAGE_HTML);
    page.replace("%SSID%", escapeHtml(String(wifiSsid)));
    page.replace("%SERVER%", escapeHtml(String(serverHost)));
    page.replace("%CLASSID%", escapeHtml(String(classId)));
    server.send(200, "text/html; charset=utf-8", page);
  });

  server.on("/save", HTTP_POST, [&server, &saved, &wantExit]() {
    String ssid = server.arg("ssid");   ssid.trim();
    String pwd  = server.arg("pwd");    pwd.trim();
    String srv  = server.arg("server_host"); srv.trim();
    String cid  = server.arg("class_id"); cid.trim();
    String cpwd = server.arg("class_pwd"); cpwd.trim();

    // 长度按字节校验：SSID 上限 32 字节，中文一字 3 字节
    if (ssid.length() == 0 || ssid.length() > 32 || pwd.length() > 63) {
      server.send_P(200, "text/html; charset=utf-8",
        "<meta charset='utf-8'><h3>WiFi 名称或密码不合法</h3>"
        "<p>名称最多 32 字节（约 10 个汉字），密码最多 63 字节。</p><a href='/'>返回</a>");
      return;
    }
    if (!saveServerConfig(srv.c_str())) {
      server.send_P(200, "text/html; charset=utf-8",
        "<meta charset='utf-8'><h3>服务器地址不合法</h3>"
        "<p>填域名或 IP[:端口]，例如 os-stu.netlify.app、ostu.kdnd.fr、192.168.1.5:5000。</p><a href='/'>返回</a>");
      return;
    }
    if (!classIdLooksOk(cid)) {
      server.send_P(200, "text/html; charset=utf-8",
        "<meta charset='utf-8'><h3>班级 ID 不合法</h3>"
        "<p>应该形如 class_1780399937423。</p><a href='/'>返回</a>");
      return;
    }

    // 留空 = 沿用已保存的值，方便只改其中一项
    if (pwd.length() == 0 && wifiPassword[0] != '\0')  pwd  = String(wifiPassword);
    if (cpwd.length() == 0 && classPassword[0] != '\0') cpwd = String(classPassword);
    if (cpwd.length() == 0) {
      server.send_P(200, "text/html; charset=utf-8",
        "<meta charset='utf-8'><h3>班级密码不能为空</h3><a href='/'>返回</a>");
      return;
    }

    bool wifiOk  = saveWifiConfig(ssid.c_str(), pwd.c_str());
    bool classOk = saveClassConfig(cid.c_str(), cpwd.c_str());
    saved = wifiOk && classOk;

    server.send_P(200, "text/html; charset=utf-8",
      saved
        ? "<meta charset='utf-8'><h3>已保存。</h3>"
          "<p>可以继续修改并再次保存；<b>随时刷一次卡</b>就进入系统，"
          "不管之前保存过几次（一次没保存也可以刷出去）。</p><a href='/'>返回</a>"
        : "<meta charset='utf-8'><h3>写入失败（存储异常），请重试。</h3>");
  });

  server.onNotFound([&server]() {
    server.send(200, "text/html; charset=utf-8",
      "<meta charset='utf-8'><a href='/'>前往配置页面</a>");
  });

  server.begin();

  // 配网期间网页随便改、随便存；任何时候刷一次卡就进系统
  // （用最近一次保存的配置；一次没存就刷卡会直接重启，配置缺了下次开机还会回这里）
  uint8_t  uid[CARD_UID_MAX];
  uint32_t lastPoll = 0;
  while (true) {
    server.handleClient();

    if (millis() - lastPoll >= AP_CARD_POLL_MS) {
      lastPoll = millis();
      int n = cardPoll(uid, CARD_UID_MAX);
      if (n > 0) {
        char hex[3 * CARD_UID_MAX + 1];
        uidToHex(uid, (uint8_t)n, hex);
        Serial.printf("[ap] card=%s, leave config\n", hex);
        lcdset("Card seen", "booting");
        break;                       // 刷卡即走，不检查是否保存过
      }
    }

    delay(2);
  }

  delay(AP_REPLY_DELAY_MS);              // 让最后一次网页响应先发完
  server.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  return true;
}

#endif // HOMEWORK_WIFI_CONFIG
