#include "lang.h"
#include <LittleFS.h>

// ========================================
// 语言表：内置默认（英文） + 可选的 FS 覆盖
// ========================================
// 条目数按 72 算，每条 20 + 44 字节，一共约 4.6 KB RAM。
// ESP8266 可用 heap ~40 KB，这个量级没问题；真要再省可以把表挪进 PROGMEM，
// 但那样每次 tr() 都要 pgm_read，屏幕刷新时会被拖慢，不划算。

#define LANG_MAX 72
#define LANG_KEY 20
#define LANG_VAL 44

struct LangEntry {
    char k[LANG_KEY];
    char v[LANG_VAL];
};

static LangEntry tbl[LANG_MAX];
static uint8_t   tblN = 0;
static char      curLang[8] = "en";

// ---------------- 内置英文（文件缺失时的兜底） ----------------
static const char DEFAULTS[] =
    "boot.splash=OpenStu boot\n"
    "boot.card_fail=Card init failed\n"
    "boot.ap=Config AP mode\n"
    "boot.ap2=wifi + class\n"
    "boot.cfg_fail=Config failed\n"
    "boot.wifi_to=WiFi time out\n"
    "boot.wifi_to2=back to config\n"
    "boot.sta=STA ok  http://\n"
    "boot.font=Font fetch\n"
    "boot.no_font=No font\n"
    "boot.no_font2=show blocks\n"
    "boot.time=Time sync\n"
    "boot.loading=Loading homework\n"
    "boot.class_bad=Class config bad\n"
    "boot.class_bad2=re-enter\n"
    "boot.no_data=No homework data\n"
    "boot.no_data2=retry later\n"
    "boot.no_hw=No homework today\n"
    "card.mode=CARD MODE\n"
    "card.mode2=insert card\n"
    "card.fail=Card init fail\n"
    "card.reboot=Rebooting\n"
    "card.reboot2=to homework\n"
    "card.last=LAST CARD\n"
    "card.scan=Scan card\n"
    "card.scan2=hold 2s exit\n"
    "card.read=Card\n"
    "card.submit=Submitting\n"
    "home.none=No homework\n"
    "home.debug=DEBUG\n"
    "msg.no_time=time not set\n"
    "msg.time_err=time error\n"
    "msg.not_needed=not needed\n"
    "msg.not_class=not this class\n"
    "msg.not_reg=not registered\n"
    "msg.net_err=net error\n"
    "msg.sent=sent!\n"
    "msg.already=already today\n"
    "menu.setting=Setting\n"
    "menu.boot_ota=Boot to OTA\n"
    "menu.boot_card=Boot to card\n"
    "menu.manual_add=Manual add\n"
    "menu.sync_time=Sync time\n"
    "menu.fetch=Fetch resources\n"
    "menu.battery=Battery\n"
    "menu.debug=Debug mode\n"
    "menu.wifi=WiFi setup\n"
    "menu.reset=Reset config\n"
    "menu.shutdown=Shutdown\n"
    "menu.info=Info\n"
    "menu.quit=Quit\n"
    "menu.scan_card=Scan card\n"
    "menu.subject=Subject\n"
    "menu.type=Type\n"
    "menu.submit=Submit\n"
    "ip.ask=Server IP\n"
    "ip.hint=short=0 hold=1\n"
    "ip.bit=bit\n"
    "ip.ok=Font updated\n"
    "ip.fail=Fetch failed\n"
    "ip.cancel=Cancelled\n"
    "ip.quick=Quick 8-bit\n"
    "ip.title=FS Fetch\n"
    "ip.hint2=S0 L1 2x=auto 3s=Q\n";

// ---------------- 内部 ----------------
static void setEntry(const char* k, const char* v) {
    if (!k || !v || !k[0]) return;
    for (uint8_t i = 0; i < tblN; ++i) {
        if (!strcmp(tbl[i].k, k)) {          // 同 key：覆盖
            strncpy(tbl[i].v, v, LANG_VAL - 1);
            tbl[i].v[LANG_VAL - 1] = 0;
            return;
        }
    }
    if (tblN >= LANG_MAX) return;
    strncpy(tbl[tblN].k, k, LANG_KEY - 1);
    tbl[tblN].k[LANG_KEY - 1] = 0;
    strncpy(tbl[tblN].v, v, LANG_VAL - 1);
    tbl[tblN].v[LANG_VAL - 1] = 0;
    tblN++;
}

static void loadDefaults() {
    tblN = 0;
    char buf[64];
    const char* p = DEFAULTS;
    while (*p) {
        const char* nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len && len < sizeof(buf)) {
            memcpy(buf, p, len);
            buf[len] = 0;
            char* eq = strchr(buf, '=');
            if (eq) { *eq = 0; setEntry(buf, eq + 1); }
        }
        if (!nl) break;
        p = nl + 1;
    }
}

// ---------------- 对外 ----------------
bool langBegin(const char* code) {
    if (!code || !code[0]) code = "en";
    strncpy(curLang, code, sizeof(curLang) - 1);
    curLang[sizeof(curLang) - 1] = 0;

    loadDefaults();                            // 先把英文铺底

    char path[24];
    snprintf(path, sizeof(path), "/lang/%s.txt", curLang);

    if (!LittleFS.begin()) {
        Serial.println("[lang] fs mount fail, use defaults");
        return false;
    }
    File f = LittleFS.open(path, "r");
    if (!f) {
        Serial.printf("[lang] %s not found, use defaults\n", path);
        return false;
    }

    char line[80];
    uint8_t loaded = 0;
    while (f.available()) {
        size_t n = f.readBytesUntil('\n', line, sizeof(line) - 1);
        line[n] = 0;
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
        if (!line[0] || line[0] == '#') continue;
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        setEntry(line, eq + 1);
        loaded++;
    }
    f.close();
    Serial.printf("[lang] %s loaded, %u lines\n", path, (unsigned)loaded);
    return true;
}

const char* tr(const char* key) {
    if (!key) return "";
    for (uint8_t i = 0; i < tblN; ++i) {
        if (!strcmp(tbl[i].k, key)) return tbl[i].v;
    }
    return key;                                // 没翻译：原样显示 key
}

const char* langCurrent() { return curLang; }
