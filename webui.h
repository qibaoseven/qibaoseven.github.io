// ========================================
// 网页外观：所有页面共用的一份 CSS（PROGMEM，各服务器的 /style.css 直接吐这串）
// ========================================
#ifndef OPENSTU_WEBUI_H
#define OPENSTU_WEBUI_H

#include <Arduino.h>
#include <ESP8266WebServer.h>

#ifdef MINI_UI
// ---- 精简外观：1M64 版用，只保留能用得上的基础样式 ----
static const char WEB_CSS[] PROGMEM =
"body{margin:0;padding:16px;font:15px/1.6 -apple-system,sans-serif;color:#222;background:#fff}"
"h1{font-size:19px;margin:0 0 4px}h2{font-size:14px;margin:16px 0 6px;color:#555}"
"label{display:block;margin:10px 0 4px;font-size:13px;color:#555}"
"input{width:100%;box-sizing:border-box;padding:10px;font-size:15px;border:1px solid #bbb;border-radius:6px}"
"button{width:100%;box-sizing:border-box;padding:13px;margin-top:16px;font-size:16px;border:0;border-radius:6px;background:#f0f0f0}"
"button:disabled{opacity:.5}.btn2{background:#e2e2e2}"
".row{display:flex;justify-content:space-between;padding:6px 0;border-bottom:1px solid #eee;font-size:14px}"
".row .k{color:#666}.row .v{font-weight:600;text-align:right;word-break:break-all}"
".prog{font:600 13px monospace;margin-top:10px;padding:8px;background:#f5f5f5;border-radius:6px;text-align:center}"
".hint,.note,.foot,.sub{font-size:12px;color:#666;margin:6px 0}"
".pill{padding:2px 8px;border-radius:10px;background:#eee;font-size:12px}"
".link{color:#06c}"
"pre{font:12px monospace;white-space:pre-wrap;word-break:break-all;background:#f7f7f7;padding:8px;max-height:60vh;overflow:auto}";
#else
static const char WEB_CSS[] PROGMEM = R"css(
*{box-sizing:border-box;-webkit-tap-highlight-color:transparent}
body{margin:0;background:#0d1014;color:#e9ecf2;font:15px/1.65 -apple-system,BlinkMacSystemFont,"PingFang SC","Microsoft YaHei",sans-serif;
background-image:radial-gradient(680px 320px at 82% -8%,rgba(255,143,78,.16),transparent 60%),radial-gradient(520px 300px at 0% 110%,rgba(78,140,255,.10),transparent 60%);
background-attachment:fixed}
.wrap{max-width:560px;margin:0 auto;padding:26px 16px 44px}
.head{display:flex;align-items:center;gap:12px;margin-bottom:6px}
.logo{width:38px;height:38px;border-radius:12px;background:linear-gradient(135deg,#ffb06b,#ff7a2f);
box-shadow:0 8px 22px rgba(255,130,60,.35);display:flex;align-items:center;justify-content:center;
font-weight:800;color:#241305;font-size:17px;letter-spacing:.5px}
h1{font-size:19px;margin:0;font-weight:650;letter-spacing:.2px}
.sub{color:#8b93a4;font-size:12.5px;margin-top:2px}
.note{margin-top:14px;padding:10px 14px;border-radius:12px;background:rgba(255,143,78,.10);
border:1px solid rgba(255,143,78,.28);color:#ffcfae;font-size:12.5px}
.note b{color:#ffb684;font-weight:600}
.card{background:#151a21;border:1px solid #232a35;border-radius:16px;padding:16px 16px 6px;margin-top:14px}
.card h2{font-size:13px;margin:0 0 4px;color:#ff9d63;font-weight:650;letter-spacing:.4px}
label{display:block;font-size:12.5px;color:#98a1b3;margin:12px 0 6px}
input{width:100%;padding:12px 13px;border-radius:11px;border:1px solid #2a3140;background:#0e1218;
color:#e9ecf2;font-size:15px;outline:none;transition:border-color .15s,box-shadow .15s}
input::placeholder{color:#586072}
input:focus{border-color:#ff8f4e;box-shadow:0 0 0 3px rgba(255,143,78,.16)}
.prog{margin:14px 0 0;padding:11px 13px;border-radius:10px;background:#0e1319;border:1px solid #232b37;color:#ffb27a;font:600 13px ui-monospace,SFMono-Regular,Menlo,monospace;letter-spacing:.4px;text-align:center}
button:disabled{opacity:.55;cursor:default}
.hint{font-size:12px;color:#78808f;margin:8px 0 12px;line-height:1.55}
.hint code{background:#0e1218;border:1px solid #262d3a;border-radius:6px;padding:1px 5px;font-size:11.5px;color:#b9c2d2}
button{width:100%;margin-top:16px;padding:14px;border:0;border-radius:12px;cursor:pointer;
background:linear-gradient(135deg,#ffa25f,#ff7a2f);color:#1c1105;font-weight:700;font-size:16px;
box-shadow:0 10px 24px rgba(255,125,50,.22)}
button:active{transform:translateY(1px)}
.btn2{background:#1b212b;border:1px solid #2c3441;color:#dfe5ef;box-shadow:none;font-weight:600}
.row{display:flex;justify-content:space-between;gap:12px;padding:11px 0;border-bottom:1px dashed #232a35;font-size:14px}
.row:last-child{border-bottom:0}
.row .k{color:#8b93a4;font-size:13px}
.row .v{color:#e9ecf2;font-weight:600;text-align:right;word-break:break-all}
.pill{display:inline-block;padding:3px 10px;border-radius:999px;font-size:12px;font-weight:600}
.ok{background:rgba(70,200,140,.14);color:#5fdc9e;border:1px solid rgba(70,200,140,.3)}
.warn{background:rgba(255,190,70,.13);color:#ffc861;border:1px solid rgba(255,190,70,.3)}
.link{color:#ff9d63;text-decoration:none}
pre.log{margin:14px 0 0;padding:14px;border-radius:14px;background:#0b0e12;border:1px solid #1f2530;
font:12.5px/1.6 ui-monospace,SFMono-Regular,Menlo,monospace;color:#c9d2e0;white-space:pre-wrap;word-break:break-all;max-height:62vh;overflow:auto}
.foot{color:#6d7484;font-size:11.5px;text-align:center;margin-top:18px}
 )css";
#endif

static inline void webServeCss(ESP8266WebServer& srv) {
  srv.send_P(200, "text/css; charset=utf-8", WEB_CSS);
}

#endif // OPENSTU_WEBUI_H
