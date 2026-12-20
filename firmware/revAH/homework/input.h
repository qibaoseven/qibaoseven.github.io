#ifndef HOMEWORK_WIFI_CONFIG
#define HOMEWORK_WIFI_CONFIG

#include <Arduino.h>
#include <string.h>
#include <WiFi.h>
#include <WebServer.h>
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
// WiFi 凭据仓库（多网络）
// ========================================
// 存在 LittleFS：
//   /wifi_list.txt  网络仓库，第 1 条 = 上一次连上的（下次开机优先试它）
//   /wifi.txt       最近一次成功/保存的那条（兼容旧版本，也方便单独查看）
// 旧的只有 /wifi.txt 的板子，首次开机自动迁移进仓库。
// 配网页每保存一个新 SSID 就追加到仓库头部（同名 = 更新密码并提到最前）。
#define WIFI_LIST_FILE      "/wifi_list.txt"
#define WIFI_LIST_TMP       "/wifi_list.tmp"
#define WIFI_LIST_MAGIC     "OSWIFI1"
#define MAX_WIFI_NETS       8
#define WIFI_SSID_MAX       32
#define WIFI_PASS_MAX       63

struct WifiCred {
  char ssid[WIFI_SSID_MAX + 1];
  char pwd[WIFI_PASS_MAX + 1];
};

static WifiCred _wifiRepo[MAX_WIFI_NETS];
static int  _wifiRepoN = 0;
static bool _wifiRepoLoaded = false;

static void _repoSetGlobalsFromHead() {
  if (_wifiRepoN > 0) {
    strncpy(wifiSsid, _wifiRepo[0].ssid, sizeof(wifiSsid) - 1);
    wifiSsid[sizeof(wifiSsid) - 1] = '\0';
    strncpy(wifiPassword, _wifiRepo[0].pwd, sizeof(wifiPassword) - 1);
    wifiPassword[sizeof(wifiPassword) - 1] = '\0';
  } else {
    wifiSsid[0] = '\0';
    wifiPassword[0] = '\0';
  }
}

static int _repoFind(const char* ssid) {
  for (int i = 0; i < _wifiRepoN; ++i) {
    if (strcmp(_wifiRepo[i].ssid, ssid) == 0) return i;
  }
  return -1;
}

// 把 ssid 放到仓库最前面（已有则更新密码并前移；没有则插入头部；满了挤掉最旧的一条）
static void _repoPutFront(const char* ssid, const char* pwd) {
  int idx = _repoFind(ssid);
  WifiCred e;
  memset(&e, 0, sizeof(e));
  strncpy(e.ssid, ssid, WIFI_SSID_MAX); e.ssid[WIFI_SSID_MAX] = '\0';
  strncpy(e.pwd,  pwd,  WIFI_PASS_MAX); e.pwd[WIFI_PASS_MAX] = '\0';
  if (idx >= 0) {
    for (int i = idx; i > 0; --i) _wifiRepo[i] = _wifiRepo[i - 1];
    _wifiRepo[0] = e;
  } else {
    int n = (_wifiRepoN < MAX_WIFI_NETS) ? _wifiRepoN : (MAX_WIFI_NETS - 1);
    for (int i = n; i > 0; --i) _wifiRepo[i] = _wifiRepo[i - 1];
    _wifiRepo[0] = e;
    if (_wifiRepoN < MAX_WIFI_NETS) _wifiRepoN++;
  }
}

// 原子写：先写临时文件再改名，避免写一半掉电把仓库写坏
static bool _repoWrite() {
  if (!ensureFs()) return false;
  File f = LittleFS.open(WIFI_LIST_TMP, "w");
  if (!f) return false;
  f.print(WIFI_LIST_MAGIC); f.print('\n');
  for (int i = 0; i < _wifiRepoN; ++i) {
    f.print(_wifiRepo[i].ssid); f.print('\n');
    f.print(_wifiRepo[i].pwd);  f.print('\n');
  }
  f.close();
  if (LittleFS.exists(WIFI_LIST_FILE)) LittleFS.remove(WIFI_LIST_FILE);
  if (!LittleFS.rename(WIFI_LIST_TMP, WIFI_LIST_FILE)) {
    Serial.println("[wifi] repo rename failed");
    return false;
  }
  return true;
}

static void _repoLoad() {
  if (_wifiRepoLoaded) return;
  _wifiRepoLoaded = true;
  _wifiRepoN = 0;
  if (!ensureFs()) return;
  if (!LittleFS.exists(WIFI_LIST_FILE)) return;

  File f = LittleFS.open(WIFI_LIST_FILE, "r");
  if (!f) return;
  String hdr = f.readStringUntil('\n'); hdr.trim();
  if (hdr != WIFI_LIST_MAGIC) { f.close(); return; }   // 格式不认识就不动它（等同没有仓库）

  while (_wifiRepoN < MAX_WIFI_NETS) {
    String s = f.readStringUntil('\n');
    if (s.length() == 0 && !f.available()) break;
    s.trim();
    if (s.length() == 0 || s.length() > WIFI_SSID_MAX) { if (!f.available()) break; else continue; }
    if (!f.available() && s.length() > 0) { /* 缺密码行：丢掉这条 */ break; }
    String p = f.readStringUntil('\n');
    p.trim();
    if (p.length() > WIFI_PASS_MAX) p = p.substring(0, WIFI_PASS_MAX);
    WifiCred e; memset(&e, 0, sizeof(e));
    strncpy(e.ssid, s.c_str(), WIFI_SSID_MAX);
    strncpy(e.pwd,  p.c_str(), WIFI_PASS_MAX);
    // 重复 SSID 只留先出现的那条
    if (_repoFind(e.ssid) < 0) _wifiRepo[_wifiRepoN++] = e;
  }
  f.close();
  Serial.printf("[wifi] repo loaded %d net(s)\n", _wifiRepoN);
}

int wifiRepoCount() {
  _repoLoad();
  return _wifiRepoN;
}

// 按 SSID 查仓库里已有的密码（供配网页“密码留空=沿用该网络旧密码”）
bool wifiRepoFindPwd(const char* ssid, char* pwd, size_t ps) {
  _repoLoad();
  int i = _repoFind(ssid);
  if (i < 0) return false;
  strncpy(pwd, _wifiRepo[i].pwd, ps - 1); pwd[ps - 1] = '\0';
  return true;
}

bool wifiRepoGet(int idx, char* ssid, size_t ss, char* pwd, size_t ps) {
  _repoLoad();
  if (idx < 0 || idx >= _wifiRepoN) return false;
  strncpy(ssid, _wifiRepo[idx].ssid, ss - 1); ssid[ss - 1] = '\0';
  strncpy(pwd,  _wifiRepo[idx].pwd,  ps - 1); pwd[ps - 1]  = '\0';
  return true;
}

// 某条连上了：把它提到仓库第 1 位并落盘，下次开机先试它
void wifiRepoPromote(int idx) {
  _repoLoad();
  if (idx <= 0 || idx >= _wifiRepoN) { _repoSetGlobalsFromHead(); return; }
  WifiCred e = _wifiRepo[idx];
  for (int i = idx; i > 0; --i) _wifiRepo[i] = _wifiRepo[i - 1];
  _wifiRepo[0] = e;
  _repoWrite();
  _repoSetGlobalsFromHead();
  Serial.printf("[wifi] promoted ssid=%s\n", wifiSsid);
}

// 旧接口：读“最近用的那条”，没有仓库时从旧 /wifi.txt 迁移
bool loadWifiConfig() {
  _repoLoad();
  if (_wifiRepoN == 0 && ensureFs()) {
    File f = LittleFS.open(WIFI_CONFIG_FILE, "r");
    if (f) {
      String s = f.readStringUntil('\n'); s.trim();
      String p = f.readStringUntil('\n'); p.trim();
      f.close();
      if (s.length() > 0 && s.length() <= WIFI_SSID_MAX) {
        _repoPutFront(s.c_str(), p.c_str());
        _repoWrite();
        Serial.printf("[wifi] migrated legacy wifi.txt -> repo (%s)\n", s.c_str());
      }
    }
  }
  if (_wifiRepoN == 0) return false;
  _repoSetGlobalsFromHead();
  Serial.printf("[wifi] loaded primary ssid=%s (repo=%d)\n", wifiSsid, _wifiRepoN);
  return true;
}

bool saveWifiConfig(const char* ssid, const char* pwd) {
  if (!ensureFs()) return false;
  _repoLoad();
  _repoPutFront(ssid, pwd);
  if (!_repoWrite()) return false;
  _repoSetGlobalsFromHead();

  // 兼容镜像：最近一条仍写一份 /wifi.txt
  File f = LittleFS.open(WIFI_CONFIG_FILE, "w");
  if (f) {
    f.print(wifiSsid);     f.print('\n');
    f.print(wifiPassword); f.print('\n');
    f.close();
  }
  Serial.printf("[wifi] saved ssid=%s (repo=%d)\n", wifiSsid, _wifiRepoN);
  return true;
}

void clearWifiConfig() {
  if (ensureFs()) {
    LittleFS.remove(WIFI_CONFIG_FILE);
    LittleFS.remove(WIFI_LIST_FILE);
    LittleFS.remove(WIFI_LIST_TMP);
  }
  _wifiRepoN = 0;
  _wifiRepoLoaded = true;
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
      <p class="hint">已收藏网络（开机按顺序自动尝试，最多 8 个）：<b>%WIFINETS%</b><br>填<b>新名称</b> = 追加进仓库并设为优先；填<b>已有名称</b> = 更新密码并提到最前。</p>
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

  <div class="foot">OpenStu · ESP32-C6 刷卡终端</div>
</div>
</body>
</html>
)rawliteral";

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

  WebServer server(80);

  bool saved    = false;                 // 本次配网有没有成功保存过
  bool wantExit = false;                 // 保存成功 → 本轮回合结束，重启进正常流程

  server.on("/style.css", HTTP_GET, [&server]() { webServeCss(server); });

  server.on("/", HTTP_GET, [&server]() {
    String page = FPSTR(PAGE_HTML);
    String nets;
    int rn = wifiRepoCount();
    for (int i = 0; i < rn; ++i) {
      char ns[WIFI_SSID_MAX + 1], np[WIFI_PASS_MAX + 1];
      if (!wifiRepoGet(i, ns, sizeof(ns), np, sizeof(np))) continue;
      if (i) nets += " / ";
      nets += escapeHtml(String(ns));
    }
    if (rn == 0) nets = "（无）";
    page.replace("%SSID%", escapeHtml(String(wifiSsid)));
    page.replace("%WIFINETS%", nets);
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

    // 密码留空：该 SSID 已在仓库里 → 沿用它的旧密码；是全新 SSID → 要求填密码
    if (pwd.length() == 0) {
      char oldp[WIFI_PASS_MAX + 1];
      if (wifiRepoFindPwd(ssid.c_str(), oldp, sizeof(oldp))) {
        pwd = String(oldp);
      } else {
        server.send_P(200, "text/html; charset=utf-8",
          "<meta charset='utf-8'><h3>新网络需要填 WiFi 密码</h3>"
          "<p>只有仓库里已有的网络才能留空沿用旧密码。</p><a href='/'>返回</a>");
        return;
      }
    }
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
