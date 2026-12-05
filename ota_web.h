// ========================================
// 网页管理：/log 看日志、/reboot-ota 进 OTA、/update 上传固件
// 正常模式下 webSrv 常驻，OTA 模式是一个限定 10 分钟的小服务器
// ========================================
#ifndef OPENSTU_OTA_WEB_H
#define OPENSTU_OTA_WEB_H

#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <LittleFS.h>
#include <Updater.h>
#include "screen.h"
#include "logbuf.h"

#define OTA_FLAG_FILE "/ota.flag"
#define DEBUG_FLAG_FILE "/dbg.on"      // 调试/后门模式开关落盘标记
static bool debugMode = false;         // true = 刷卡不看提交时间窗口
#define OTA_WINDOW_MS (10UL * 60UL * 1000UL)   // OTA 模式最多开 10 分钟

static ESP8266WebServer webSrv(80);
static bool               webSrvUp = false;

// 刷机页
static const char OTA_PAGE[] PROGMEM =
  "<!doctype html><html><meta charset='utf-8'><title>OpenStu OTA</title>"
  "<body style='font-family:sans-serif;padding:20px'>"
  "<h3>固件升级</h3>"
  "<form method='POST' action='/update' enctype='multipart/form-data'>"
  "<input type='file' name='f' accept='.bin'><button>上传并刷写</button>"
  "</form><p>选 homework.ino.bin，上传完设备会自动重启。"
  "<a href='/log'>看日志</a></p></body></html>";

// 日志页：纯文本，3 秒自动刷新
static void webServeLog(bool withRefresh) {
  String page;
  page.reserve(logLen + 220);
  page += F("<!doctype html><meta charset='utf-8'>");
  if (withRefresh) page += F("<meta http-equiv='refresh' content='3'>");
  page += F("<title>OpenStu Log</title><p>debug: <a href='/debug'>");
  page += debugMode ? F("ON (跳过时间窗口)") : F("OFF");
  page += F("</a></p><body style='background:#111;color:#ddd'>"
            "<pre style='font:13px/1.45 monospace;white-space:pre-wrap'>");
  page += logRing;
  page += F("</pre>");
  webSrv.send(200, "text/html; charset=utf-8", page);
}

// 正常模式首页：所有会改状态的入口都用 POST 按钮，避免浏览器预取/恢复标签页误触发
static const char INDEX_PAGE[] PROGMEM =
  "<!doctype html><meta charset='utf-8'><title>OpenStu</title>"
  "<body style='font-family:sans-serif;padding:18px;max-width:520px'>"
  "<h3>OpenStu 刷卡终端</h3>"
  "<form method='POST' action='/reboot-ota' style='margin:14px 0'>"
  "<button style='padding:10px 16px'>进入 OTA 刷机模式</button></form>"
  "<form method='POST' action='/debug' style='margin:14px 0'>"
  "<button style='padding:10px 16px'>切换后门模式（跳过时间窗口）</button></form>"
  "<p><a href='/log'>查看日志</a></p></body>";

// ---- 正常模式：常驻小服务器 ----
static void webBegin() {
  webSrv.on("/", HTTP_GET, []() { webSrv.send_P(200, "text/html", INDEX_PAGE); });
  webSrv.on("/log", HTTP_GET, []() { webServeLog(true); });
  webSrv.on("/debug", HTTP_GET, []() {
    webSrv.send(200, "text/plain; charset=utf-8",
      debugMode ? "debug ON (POST /debug 关闭)" : "debug OFF (POST /debug 开启)");
  });
  webSrv.on("/debug", HTTP_POST, []() {
    debugMode = !debugMode;
    if (debugMode) {
      File f = LittleFS.open(DEBUG_FLAG_FILE, "w");
      if (f) { f.print('1'); f.close(); }
      logf("[dbg] backdoor ON\n");
    } else {
      LittleFS.remove(DEBUG_FLAG_FILE);
      logf("[dbg] backdoor OFF\n");
    }
    webSrv.send(200, "text/plain; charset=utf-8", debugMode ? "debug ON" : "debug OFF");
  });
  auto toOta = []() {
    webSrv.send_P(200, "text/plain; charset=utf-8", "rebooting to OTA mode");
    File f = LittleFS.open(OTA_FLAG_FILE, "w");
    if (f) { f.print('1'); f.close(); }
    delay(400);
    ESP.restart();
  };
  webSrv.on("/reboot-ota", HTTP_POST, toOta);   // 只认 POST：GET 不触发重启
  webSrv.onNotFound([]() {
    webSrv.send_P(404, "text/plain; charset=utf-8", "not found\n");
  });
  webSrv.begin();
  webSrvUp = true;
}

static inline void webLoop() { if (webSrvUp) webSrv.handleClient(); }

// ---- OTA 模式 ----
static bool otaWriting = false;

static void otaUploadDone() {
  if (otaWriting) {
    webSrv.send_P(200, "text/plain; charset=utf-8", "flashed, rebooting...");
    delay(600);
    LittleFS.remove(OTA_FLAG_FILE);
    ESP.restart();
  } else {
    webSrv.send_P(500, "text/plain; charset=utf-8", "update failed");
    lcdset("OTA failed", "check file");
  }
}

static void otaUploadData() {
  HTTPUpload& up = webSrv.upload();
  if (up.status == UPLOAD_FILE_START) {
    lcdset("OTA writing", "...");
    logf("[ota] start %s\n", up.filename.c_str());
    otaWriting = Update.begin((size_t)-1);
    if (!otaWriting) logf("[ota] begin failed err=%d\n", Update.getError());
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (otaWriting) {
      if (Update.write(up.buf, up.currentSize) != up.currentSize) {
        otaWriting = false;
        logf("[ota] write failed err=%d\n", Update.getError());
      }
    }
  } else if (up.status == UPLOAD_FILE_END) {
    if (otaWriting) {
      otaWriting = Update.end(true);
      logf("[ota] end %u bytes %s\n", (unsigned)up.totalSize, otaWriting ? "ok" : "fail");
    }
  }
}

// 不返回：要么刷完重启，要么超时重启
static void otaRunMode() {
  LittleFS.remove(OTA_FLAG_FILE);      // 一次性标记：进来就清掉，断电/重启不会反复进 OTA
  logf("[ota] enter ota mode\n");
  lcdset("OTA mode", "wifi...");

  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.begin(wifiSsid, wifiPassword);

  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000UL) delay(50);

  char ipbuf[17];
  if (WiFi.status() == WL_CONNECTED) {
    IPAddress a = WiFi.localIP();
    snprintf(ipbuf, sizeof(ipbuf), "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
    logf("[ota] http://%s/\n", ipbuf);
  } else {
    strcpy(ipbuf, "no wifi");
    logf("[ota] wifi failed, still serving on old ip\n");
  }
  lcdset("OTA mode", ipbuf);

  webSrv.on("/", HTTP_GET, []() { webSrv.send_P(200, "text/html", OTA_PAGE); });
  webSrv.on("/update", HTTP_POST, otaUploadDone, otaUploadData);
  webSrv.on("/log", HTTP_GET, []() { webServeLog(false); });
  webSrv.onNotFound([]() {
    webSrv.send_P(200, "text/html", OTA_PAGE);
  });
  webSrv.begin();

  uint32_t t = millis();
  while (millis() - t < OTA_WINDOW_MS) {
    webSrv.handleClient();
    delay(2);
  }

  webSrv.stop();
  LittleFS.remove(OTA_FLAG_FILE);
  lcdset("OTA timeout", "reboot");
  logf("[ota] timeout, reboot\n");
  delay(1500);
  ESP.restart();
}

#endif // OPENSTU_OTA_WEB_H
