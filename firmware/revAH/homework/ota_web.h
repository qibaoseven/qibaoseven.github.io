// ========================================
// 网页管理：状态页 / 日志页 / OTA 模式（含上传页）
// 正常模式下 webSrv 常驻；OTA 模式是一个限定 10 分钟的小服务器
// ========================================
#ifndef OPENSTU_OTA_WEB_H
#define OPENSTU_OTA_WEB_H

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <LittleFS.h>
#include <Update.h>
#include "screen.h"
#include "logbuf.h"
#include "webui.h"

#define OTA_FLAG_FILE "/ota.flag"
#define DEBUG_FLAG_FILE "/dbg.on"      // 后门模式开关落盘标记
#define CONFIG_FLAG_FILE "/cfg.flag"   // 请求重新配网的一次性标记
#define CARD_FLAG_FILE   "/card.on"    // 菜单里选了「下次启动进读卡模式」
#define OTA_WINDOW_MS (10UL * 60UL * 1000UL)   // OTA 模式最多开 10 分钟

static WebServer webSrv(80);
static bool               webSrvUp = false;
static bool               debugMode = false;   // true = 刷卡不看提交时间窗口

// 页面公共头（logo + 标题 + 副标题）
static String pageHead(const char* sub) {
  String h = F("<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'>"
               "<meta name='viewport' content='width=device-width,initial-scale=1'>"
               "<link rel='stylesheet' href='/style.css'><title>OpenStu</title></head><body><div class='wrap'>"
               "<div class='head'><div class='logo'>OS</div><div><h1>OpenStu 刷卡终端</h1><div class='sub'>");
  h += sub;
  h += F("</div></div></div>");
  return h;
}

static String fmtUptime() {
  uint32_t s = millis() / 1000UL;
  char b[28];
  if (s >= 3600UL) snprintf(b, sizeof(b), "%lu 小时 %lu 分", (unsigned long)(s / 3600UL), (unsigned long)((s % 3600UL) / 60UL));
  else             snprintf(b, sizeof(b), "%lu 分 %lu 秒", (unsigned long)(s / 60UL), (unsigned long)(s % 60UL));
  return String(b);
}

// ---- 运行状态页 ----
static String buildIndexPage() {
  IPAddress ip = WiFi.localIP();
  char ipbuf[17];
  snprintf(ipbuf, sizeof(ipbuf), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);

  String p = pageHead("运行中 · ESP32-C6 刷卡终端");

  p += F("<div class='note'>设备在线 · 热点 <b>OpenStu-Config</b> 只在配网时开启</div>");

  p += F("<section class='card'><h2>运行状态</h2>");
  p += F("<div class='row'><span class='k'>WiFi</span><span class='v'>");
  p += wifiSsid[0] ? String(wifiSsid) : String("未配置");
  p += F("</span></div><div class='row'><span class='k'>IP 地址</span><span class='v'>");
  p += ipbuf;
  p += F("</span></div><div class='row'><span class='k'>信号</span><span class='v'>");
  p += String(WiFi.RSSI());
  p += F(" dBm</span></div><div class='row'><span class='k'>服务器</span><span class='v'>");
  p += serverHost[0] ? String(serverHost) : String("未配置");
  p += F("</span></div><div class='row'><span class='k'>班级</span><span class='v'>");
  p += classId[0] ? String(classId) : String("未配置");
  p += F("</span></div><div class='row'><span class='k'>今日进度</span><span class='v'>");
  p += String(doneItems);
  p += F(" / ");
  p += String(totalItems);
  p += F("</span></div><div class='row'><span class='k'>已运行</span><span class='v'>");
  p += fmtUptime();
  p += F("</span></div></section>");

  p += F("<section class='card'><h2>调试</h2><div class='row'><span class='k'>后门模式</span><span class='v'>");
  p += debugMode ? F("<span class='pill warn'>已开启 · 忽略时间窗口</span>")
                 : F("<span class='pill ok'>关闭 · 按 07:00~08:00 提交</span>");
  p += F("</span></div>");
  p += F("<form method='POST' action='/debug'><button class='btn2' type='submit'>切换后门模式</button></form>");
  p += F("<form method='POST' action='/font' style='margin-top:10px'>"
         "<div class='row'><span class='k'>字库服务器</span><span class='v'>");
  p += fontHost;
  p += F("</span></div>"
         "<input name='ip' value='");
  p += fontHost;
  p += F("' placeholder='192.168.3.54' inputmode='decimal' "
         "style='width:100%;box-sizing:border-box;padding:10px;margin:8px 0;border:1px solid #ccc;border-radius:8px;font-size:15px'>"
         "<button class='btn2' type='submit'>从该地址拉取字库</button></form>");
  p += F("<form method='POST' action='/reboot-config'><button class='btn2' type='submit'>重新配网（改 WiFi / 班级）</button></form>");
  p += F("<form method='POST' action='/reboot-ota'><button type='submit'>进入 OTA 刷机模式</button></form>");
  p += F("<a class='link' href='/log' style='display:block;text-align:center;margin-top:16px'>查看运行日志 →</a>");
  p += F("</section>");

  p += F("<div class='foot'>固件 v");
  p += FW_VERSION;
  { char b[12]; snprintf(b, sizeof(b), "+%lX", (unsigned long)BUILD_NUMBER); p += b; }
  p += F(" · OTA 模式最多开启 10 分钟</div></div></body></html>");
  return p;
}

// ---- 日志页 ----
static void webServeLog(bool withRefresh) {
  String p;
  p.reserve(logLen + 1200);
  p = F("<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'>"
        "<meta name='viewport' content='width=device-width,initial-scale=1'>");
  if (withRefresh) p += F("<meta http-equiv='refresh' content='3'>");
  p += F("<link rel='stylesheet' href='/style.css'><title>OpenStu 日志</title></head><body><div class='wrap'>");
  p += pageHead(withRefresh ? "运行日志 · 每 3 秒刷新" : "运行日志");
  p += F("<section class='card'><h2>最近输出</h2><pre class='log'>");
  p += logRing;
  p += F("</pre></section>");
  p += F("<div class='foot'><a class='link' href='/'>&larr; 返回状态页</a></div>");
  p += F("</div></body></html>");
  webSrv.send(200, "text/html; charset=utf-8", p);
}

// ---- OTA 上传页 ----
static const char OTA_PAGE[] PROGMEM = R"html(
<!DOCTYPE html><html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<link rel="stylesheet" href="/style.css"><title>OpenStu OTA</title></head><body><div class="wrap">
<div class="head"><div class="logo">OS</div><div><h1>OpenStu 刷卡终端</h1>
<div class="sub">OTA 刷机模式</div></div></div>
<div class="note">选 <b>homework.ino.bin</b> 上传，写完后设备自动重启。本模式最多开 10 分钟。</div>
<form id="up" method="POST" action="/update" enctype="multipart/form-data">
  <section class="card"><h2>固件文件</h2>
    <input id="f" type="file" name="f" accept=".bin" style="padding:10px;font-size:13px">
    <p class="hint">上传期间不要断电，设备屏幕同步显示 <code>OTA writing</code>。</p>
    <p id="pg" class="prog">等待选择文件</p>
  </section>
  <button id="go" type="submit">上传并刷写</button>
</form>
<script>
var f=document.getElementById('f'),pg=document.getElementById('pg'),go=document.getElementById('go');
document.getElementById('up').onsubmit=function(e){
  e.preventDefault();
  if(!f.files.length){pg.textContent='先选一个 .bin 文件';return;}
  var fd=new FormData(),x=new XMLHttpRequest(),t0=Date.now();
  fd.append('f',f.files[0]);
  go.disabled=true;go.textContent='上传中…';
  var shown=0,target=0,total=0,timer=null;
  function drawProg(){
    var t=total||1,p=Math.min(100,Math.floor(shown*100/t));
    var sec=(Date.now()-t0)/1000,sp=(sec>0.3&&shown>0)?(shown/1024/sec):0;
    pg.textContent=Math.round(shown/1024)+'K / '+Math.round(t/1024)+'K  ·  '+p+'%'+(sp>0?'  ·  '+Math.round(sp)+' KB/s':'');
  }
  // 浏览器上报的 loaded 是攒够一批才来一次（Chrome 常见 128KB 一跳），
  // 这里攒到 target，再用 70ms 定时器每次至少补 1KB 往 target 靠，看起来就是连续的
  timer=setInterval(function(){
    if(shown<target){
      shown+=Math.max(1024,(target-shown)*0.25);
      if(shown>target)shown=target;
      drawProg();
    }
  },70);
  x.upload.onprogress=function(ev){ target=ev.loaded; total=ev.total||ev.loaded; };
  x.upload.onload=function(){ clearInterval(timer); shown=target; drawProg(); };
  x.onload=function(){
    clearInterval(timer);
    document.open();document.write(x.responseText);document.close();
  };
  x.onerror=function(){clearInterval(timer);pg.textContent='上传失败，重试一次';go.disabled=false;go.textContent='上传并刷写';};
  x.open('POST','/update',true);
  x.send(fd);
};
</script>
<div class="foot"><a class="link" href="/log">查看日志</a> · 校验失败不会写入</div>
</div></body></html>
)html";

// ---- 正常模式 ----
static void webBegin() {
  webSrv.on("/style.css", HTTP_GET, []() { webServeCss(webSrv); });
  webSrv.on("/", HTTP_GET, []() { webSrv.send(200, "text/html; charset=utf-8", buildIndexPage()); });
  webSrv.on("/log", HTTP_GET, []() { webServeLog(true); });
  webSrv.on("/debug", HTTP_GET, []() {
    webSrv.send(200, "text/plain; charset=utf-8",
      debugMode ? "debug ON (POST /debug 关闭)" : "debug OFF (POST /debug 开启)");
  });
  webSrv.on("/font", HTTP_POST, []() {
    String ip = webSrv.arg("ip");
    ip.trim();
    if (ip.length() >= 7 && ip.length() < 16) {
      ip.toCharArray(fontHost, sizeof(fontHost));
      saveFontHostStr(fontHost);
    }
    bool ok = fetchFont();
    showHome();                       // 拉取期间屏幕被进度条占了，拉完回主界面
    String p = pageHead(ok ? "字库已写入" : "字库拉取失败");
    if (ok) {
      p += F("<div class='note'>/ufont.bin 已保存。设备已重新挂载字库，中文菜单不用重启就能显示。</div>");
    } else {
      p += F("<div class='note'>连不上 ");
      p += fontHost;
      p += F("。检查电脑上 python -m http.server 80 是否在跑、防火墙是否放行、固件里存的 IP 对不对。</div>");
    }
    p += F("<div class='foot'><a class='link' href='/'>返回状态页</a> · <a class='link' href='/reboot-config'>重新配网改 IP</a></div></div></body></html>");
    webSrv.send(200, "text/html; charset=utf-8", p);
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
    webSrv.sendHeader("Location", "/", true);
    webSrv.send(303, "text/plain", "");
  });
  auto toOta = []() {
    webSrv.send_P(200, "text/plain; charset=utf-8", "rebooting to OTA mode");
    File f = LittleFS.open(OTA_FLAG_FILE, "w");
    if (f) { f.print('1'); f.close(); }
    delay(400);
    ESP.restart();
  };
  webSrv.on("/reboot-config", HTTP_POST, []() {
    webSrv.send_P(200, "text/plain; charset=utf-8", "rebooting to config mode");
    File f = LittleFS.open(CONFIG_FLAG_FILE, "w");
    if (f) { f.print('1'); f.close(); }
    delay(400);
    ESP.restart();
  });
  webSrv.on("/reboot-ota", HTTP_POST, toOta);   // 只认 POST：GET 不触发重启
  webSrv.onNotFound([]() {
    webSrv.send_P(404, "text/plain; charset=utf-8", "not found\n");
  });
  webSrv.begin();
  webSrvUp = true;
}

static inline void webLoop() { if (webSrvUp) webSrv.handleClient(); }

// ---- OTA 模式 ----
static bool     otaWriting = false;
static bool     otaNoLen   = false;   // 请求没有 Content-Length（Safari 的 chunked）
static uint32_t otaGot     = 0;        // 已收字节
static uint32_t otaTotal   = 0;        // 总字节（取 Content-Length，含 multipart 边界开销，误差 <1%）
static uint32_t otaShownK  = 0xFFFFFFFF; // 上一次刷到屏幕的 K 数，避免每包都重画

// 屏幕第二行：已收/总量 + 百分比，例如 481K/481K 100%；总量未知时只显示已收
static void otaLcdProgress() {
  char l2[17];
  uint32_t gotK = (otaGot + 512UL) / 1024UL;
  if (otaTotal > 0 && !otaNoLen) {
    uint32_t totK = (otaTotal + 512UL) / 1024UL;
    uint32_t pct  = (uint32_t)(((uint64_t)otaGot * 100ULL) / otaTotal);
    if (pct > 100) pct = 100;
    snprintf(l2, sizeof(l2), "%luK/%luK %lu%%",
             (unsigned long)gotK, (unsigned long)totK, (unsigned long)pct);
  } else {
    snprintf(l2, sizeof(l2), "%luK", (unsigned long)gotK);
  }
  lcdset("OTA writing", l2);
}

static void otaUploadDone() {
  if (otaWriting) {
    webSrv.send(200, "text/html; charset=utf-8",
      String(pageHead("刷写成功")) +
      F("<div class='note'>固件已写入，设备正在重启，等屏幕回到时钟界面即可。</div>"
        "<div class='foot'>可以关闭本页了</div></div></body></html>"));
    delay(800);
    LittleFS.remove(OTA_FLAG_FILE);
    ESP.restart();
  } else {
    webSrv.send(500, "text/html; charset=utf-8",
      String(pageHead("刷写失败")) +
      F("<div class='note'>固件没有写入。检查文件是不是 .bin、体积是否超过分区上限。</div>"
        "<div class='foot'><a class='link' href='/'>重试</a></div></div></body></html>"));
    char lb[17];
    if (Update.hasError()) snprintf(lb, sizeof(lb), "err %d %luK", Update.getError(), (unsigned long)((otaGot + 512UL) / 1024UL));
    else                   snprintf(lb, sizeof(lb), "%luK only", (unsigned long)((otaGot + 512UL) / 1024UL));
    lcdset("OTA failed", lb);
    Update.end();
  }
}

static void otaUploadData() {
  HTTPUpload& up = webSrv.upload();
  if (up.status == UPLOAD_FILE_START) {
    otaGot    = 0;
    // 本核心的 header("Content-Length") 永远是空串：collectHeaders() 只注册了
    // Authorization 和 ETag 两个键，_collectHeader 只填这两个槽，其它头一律丢弃。
    // 唯一可靠的长度在 HTTPUpload::contentLength 里（_parseForm 里赋的 len）。
    otaTotal  = (uint32_t)up.contentLength;
    otaShownK = 0xFFFFFFFF;
    otaLcdProgress();
    logf("[ota] start %s total=%lu\n", up.filename.c_str(), (unsigned long)otaTotal);
    // 大小必须用真实 Content-Length。传 (size_t)-1 会溢出成 roundedSize=0，
    // Updater 把起始地址算成 FS_start（0x300000），固件直接写进 LittleFS 区，
    // 每刷一次就把配置和作业记录铲平——这就是 OTA 后丢数据、掉 AP 的原因。
    otaNoLen = (otaTotal == 0);
    if (otaNoLen) {
      // Safari 的 XHR+FormData 偶尔走 Transfer-Encoding: chunked，压根没有
      // Content-Length。不能因此拒收，用 OTA 区实际可用大小兜底，
      // 最后 Update.end(true) 会按真实写入量收尾。
      otaTotal = ESP.getFreeSketchSpace();
      logf("[ota] no content-length, use free=%lu\n", (unsigned long)otaTotal);
      if (otaTotal < 65536UL) {
        otaWriting = false;
        logf("[ota] free space too small\n");
        lcdset("OTA failed", "no space");
        return;
      }
    }
    // 上一次失败可能留下 _size>0，不清掉的话 begin 直接返回 false，
    // 数据照收但不写 flash，最后就报一个 "496K only"
    Update.end();
    otaWriting = Update.begin(otaTotal);
    if (!otaWriting) {
      int e1 = Update.getError();
      // Content-Length 里含 multipart 边界，比真文件大几百字节，
      // 有些分区布局下会把 roundedSize 顶到下一档，按可用空间再试一次
      uint32_t freeSp = ESP.getFreeSketchSpace();
      logf("[ota] begin(%lu) err=%d, retry free=%lu\n", (unsigned long)otaTotal, e1, (unsigned long)freeSp);
      Update.end();
      otaWriting = Update.begin(freeSp);
      if (!otaWriting) {
        int e2 = Update.getError();
        logf("[ota] begin(free=%lu) err=%d\n", (unsigned long)freeSp, e2);
        char eb[17];
        snprintf(eb, sizeof(eb), "err %d / %d", e1, e2);
        lcdset("OTA failed", eb);
      }
    }
  } else if (up.status == UPLOAD_FILE_WRITE) {
    otaGot += up.currentSize;
    uint32_t k = (otaGot + 512UL) / 1024UL;
    if (k != otaShownK) { otaShownK = k; otaLcdProgress(); }   // 每涨 1KB 刷新一次
    if (otaWriting) {
      if (Update.write(up.buf, up.currentSize) != up.currentSize) {
        otaWriting = false;
        logf("[ota] write failed err=%d\n", Update.getError());
      }
    }
  } else if (up.status == UPLOAD_FILE_END) {
    if (otaWriting) {
      otaWriting = Update.end(true);
      if (otaWriting) { char lt[17]; snprintf(lt, sizeof(lt), "%luK ok", (unsigned long)((otaGot + 512UL) / 1024UL)); lcdset("OTA done", lt); }
      logf("[ota] end %lu bytes %s\n", (unsigned long)up.totalSize, otaWriting ? "ok" : "fail");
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
    logf("[ota] wifi failed, still serving\n");
  }
  lcdset("OTA mode", ipbuf);

  webSrv.on("/style.css", HTTP_GET, []() { webServeCss(webSrv); });
  webSrv.on("/", HTTP_GET, []() { webSrv.send_P(200, "text/html; charset=utf-8", OTA_PAGE); });
  webSrv.on("/update", HTTP_POST, otaUploadDone, otaUploadData);
  webSrv.on("/log", HTTP_GET, []() { webServeLog(false); });
  webSrv.onNotFound([]() { webSrv.send_P(200, "text/html; charset=utf-8", OTA_PAGE); });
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
