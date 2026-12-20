#include "menu.h"
#include "button.h"
#include "screen.h"
#include "lang.h"
#include <LittleFS.h>

// ---------------- 页面树 ----------------
static const MenuItem rootItems[] = {
    { "menu.boot_ota",  ACT_BOOT_OTA     },
    { "menu.boot_card", ACT_BOOT_CARD    },
    { "menu.manual_add",   ACT_MANUAL_ADD   },
    { "menu.sync_time",    ACT_SYNC_TIME    },
    { "menu.fetch",        ACT_FETCH        },
    { "menu.lang",         ACT_OPEN_LANG    },
#if ENABLE_BATTERY
    { "menu.battery",      ACT_BATTERY      },
#endif
    { "menu.debug",   ACT_DEBUG_TOGGLE },
    { "menu.wifi",   ACT_WIFI_AP      },
    { "menu.reset", ACT_RESET_CFG    },
    { "menu.shutdown",     ACT_SHUTDOWN     },
    { "menu.info",         ACT_INFO         },
    { "menu.quit",         MENU_ACT_BACK    },
};

static const MenuItem manualItems[] = {
    { "menu.scan_card",  ACT_MANUAL_SCAN   },
    { "menu.subject",    ACT_MANUAL_SUBJ   },
    { "menu.type",       ACT_MANUAL_TYPE   },
    { "menu.submit",     ACT_MANUAL_SUBMIT },
    { "menu.quit",       MENU_ACT_BACK     },
};

// 语言页：条目在运行时从 /lang/*.txt 扫出来
static char     langCodes[MENU_LANG_MAX][8];
static char     langLabels[MENU_LANG_MAX][16];
static MenuItem langItems[MENU_LANG_MAX + 1];
static uint8_t  langCount = 0;

static MenuPage pages[] = {
    { "menu.setting",    rootItems,     sizeof(rootItems) / sizeof(rootItems[0]),     -1 },
    { "menu.manual_add", manualItems,   sizeof(manualItems) / sizeof(manualItems[0]),  0 },
    { "menu.lang",       langItems,     1,                                             0 },
};
#define PAGE_LANG 2
#define PAGE_COUNT ((int8_t)(sizeof(pages) / sizeof(pages[0])))

// ---------------- 状态 ----------------
#define MENU_ROWS       5           // 英文布局：8px 行高，可见 5 行
#define MENU_ROWS_CN    4           // 中文布局：16px 行高，满屏 4 行
#define MENU_HOLD_MS    2000UL      // 菜单里长按返回的阈值

static int8_t        curPage   = -1;
static uint8_t       cursor    = 0;
static uint8_t       top       = 0;
static bool          prevDown  = false;
static uint32_t      lastDraw  = 0;
static MenuActionFn  onAction  = nullptr;

static uint32_t      statusUntil = 0;
static char          statusMsg[SCREEN_COLS + 1];

void menuInit(MenuActionFn handler) {
    onAction = handler;
    btnBegin();
    btnSetHold(BTN_HOLD_DEFAULT);
}

bool menuActive() { return curPage >= 0; }

int8_t menuPage() { return curPage; }

void menuStatus(const char* msg, uint16_t holdMs) {
    snprintf(statusMsg, sizeof(statusMsg), "%-21.21s", msg ? msg : "");
    for (int i = (int)strlen(statusMsg) - 1; i >= 0 && statusMsg[i] == ' '; --i) statusMsg[i] = 0;
    statusUntil = millis() + (holdMs ? holdMs : 1500);
    lastDraw = 0;
}

// ---------------- 绘制 ----------------
// 一行文字：含多字节就走 16px 汉字渲染（col 按像素算），纯 ASCII 走 5x7（col 按字符算）
static void drawUtf8(uint8_t col, uint8_t page, const char* s) {
    if (!s) return;
    bool wide = false;
    for (const char* q = s; *q; ++q) {
        if ((uint8_t)*q & 0x80) { wide = true; break; }
    }
    if (wide) screenCN(col, page, s);
    else      screenText(col / 6, page, s);
}

static bool hasWide(const char* s) {
    if (!s) return false;
    for (const char* q = s; *q; ++q) if ((uint8_t)*q & 0x80) return true;
    return false;
}

// 中文布局：16px 行高，一屏 4 行，无标题栏，右侧竖条作滚动/长按指示
static void drawCN(const MenuPage& p) {
    const uint8_t ROWS = MENU_ROWS_CN;

    if (cursor < top) top = cursor;
    if (cursor >= top + ROWS) top = (uint8_t)(cursor - ROWS + 1);
    if (p.count > ROWS && top > (uint8_t)(p.count - ROWS)) top = (uint8_t)(p.count - ROWS);

    for (uint8_t i = 0; i < ROWS && (top + i) < p.count; ++i) {
        uint8_t idx = (uint8_t)(top + i);
        uint8_t pg  = (uint8_t)(i * 2);
        screenText(0, pg, (idx == cursor) ? ">" : " ");
        drawUtf8(8, pg, tr(p.items[idx].label));
    }

    // 滚动条
    if (p.count > ROWS) {
        int barH = (int)((uint32_t)64 * ROWS / p.count);
        if (barH < 6) barH = 6;
        int barT = (int)((uint32_t)(64 - barH) * top / (p.count - ROWS));
        for (int y = barT; y < barT + barH && y < 64; ++y)
            for (int x = 126; x < 128; ++x) screenPixel((uint8_t)x, (uint8_t)y, true);
    }

    // 长按退出进度：右下角往上长的竖条
    if (btnDown() && btnHeldMs() >= 400) {
        int h = (int)((uint32_t)btnHeldMs() * 64 / (MENU_HOLD_MS + 1));
        if (h > 64) h = 64;
        for (int y = 64 - h; y < 64; ++y)
            for (int x = 124; x < 128; ++x) screenPixel((uint8_t)x, (uint8_t)y, true);
    }
}

static void draw() {
    if (curPage < 0 || curPage >= PAGE_COUNT) return;
    const MenuPage& p = pages[curPage];

    screenClear();

    bool cn = hasWide(tr(p.title)) || (p.count && hasWide(tr(p.items[0].label)));
    if (cn) {
        drawCN(p);
        // 临时状态短暂压在最后一行上
        if (statusUntil && (int32_t)(millis() - statusUntil) < 0)
            drawUtf8(0, 6, statusMsg);
    } else {
        drawUtf8(0, 0, tr(p.title));
        screenText(0, 1, "---------------------");

        if (cursor < top) top = cursor;
        if (cursor >= top + MENU_ROWS) top = cursor - MENU_ROWS + 1;
        if (top > 0 && p.count > MENU_ROWS) top = (top > p.count - MENU_ROWS) ? p.count - MENU_ROWS : top;

        for (uint8_t i = 0; i < MENU_ROWS && (top + i) < p.count; ++i) {
            uint8_t idx = top + i;
            char pre[3] = { (char)((idx == cursor) ? '>' : ' '), ' ', 0 };
            screenText(0, 2 + i, pre);
            drawUtf8(12, 2 + i, tr(p.items[idx].label));
        }

        char foot[SCREEN_COLS + 1];
        if (btnDown() && btnHeldMs() >= 1000) {
            snprintf(foot, sizeof(foot), "hold %.1f/%.1fs",
                     btnHeldMs() / 1000.0, MENU_HOLD_MS / 1000.0);
        } else if (statusUntil && (int32_t)(millis() - statusUntil) < 0) {
            snprintf(foot, sizeof(foot), "%-21.21s", statusMsg);
        } else {
            snprintf(foot, sizeof(foot), "1x next  2x ok");
        }
        screenText(0, 7, foot);
    }

    screenFlush();
    lastDraw = millis();
}

// ---------------- 导航 ----------------
void menuLangScan() {
    langCount = 0;
    if (LittleFS.begin()) {
        File dir = LittleFS.open("/lang");
        while (dir && langCount < MENU_LANG_MAX) {
            File f = dir.openNextFile();
            if (!f) break;
            String n = f.name();
            int slash = n.lastIndexOf('/');
            if (slash >= 0) n = n.substring(slash + 1);
            f.close();
            if (n.length() < 5 || !n.endsWith(".txt")) continue;
            String code = n.substring(0, n.length() - 4);
            if (code.length() == 0 || code.length() >= 8) continue;
            code.toCharArray(langCodes[langCount], 8);
            if      (code == "en")      strncpy(langLabels[langCount], "English", 16);
            else if (code == "en-GB")   strncpy(langLabels[langCount], "English UK", 16);
            else if (code == "zh")      strncpy(langLabels[langCount], "简体中文", 16);
            else if (code == "zh-TW")   strncpy(langLabels[langCount], "繁體中文", 16);
            else if (code == "ja")      strncpy(langLabels[langCount], "日本語", 16);
            else if (code == "ja-kana") strncpy(langLabels[langCount], "かな", 16);
            else if (code == "fr")      strncpy(langLabels[langCount], "Français", 16);
            else                        code.toCharArray(langLabels[langCount], 16);
            langItems[langCount].label    = langLabels[langCount];
            langItems[langCount].actionId = ACT_LANG_PICK;
            langCount++;
        }
        if (dir) dir.close();
    }
    if (langCount == 0) {
        strcpy(langCodes[0], "en");
        strcpy(langLabels[0], "English");
        langItems[0].label    = langLabels[0];
        langItems[0].actionId = ACT_LANG_PICK;
        langCount = 1;
    }
    langItems[langCount].label    = "menu.quit";
    langItems[langCount].actionId = MENU_ACT_BACK;
    pages[PAGE_LANG].count = (uint8_t)(langCount + 1);
}

const char* menuLangAt(uint8_t i) { return (i < langCount) ? langCodes[i] : "en"; }
uint8_t     menuCursor()          { return cursor; }

void menuPush(int8_t pageIndex) {
    if (pageIndex < 0 || pageIndex >= PAGE_COUNT) return;
    if (pageIndex == PAGE_LANG) menuLangScan();
    curPage = pageIndex;
    cursor = 0;
    top = 0;
    statusUntil = 0;
    btnSetHold(MENU_HOLD_MS);
    draw();
}

void menuOpen() { menuPush(0); }

void menuBack() {
    if (curPage < 0) return;
    int8_t parent = pages[curPage].parent;
    if (parent < 0) {
        menuClose();
        return;
    }
    curPage = parent;
    cursor = 0;
    top = 0;
    draw();
}

void menuClose() {
    curPage = -1;
    btnSetHold(BTN_HOLD_DEFAULT);
}

// ---------------- 主循环 ----------------
void menuLoop() {
    if (curPage < 0) return;

    BtnEvent e = btnTake();
    if (e == BTN_CLICK) {
        uint8_t n = pages[curPage].count;
        if (n) {
            cursor = (uint8_t)((cursor + 1) % n);
            draw();
        }
    } else if (e == BTN_DOUBLE) {
        const MenuItem& it = pages[curPage].items[cursor];
        if (it.actionId == MENU_ACT_BACK) {
            menuBack();
        } else if (onAction) {
            onAction(it.actionId, curPage);
            if (curPage >= 0 && (int32_t)(millis() - lastDraw) > 50) draw();
        }
    } else if (e == BTN_LONG) {
        menuBack();
    }

    // 按住时刷进度，松开时擦掉
    bool down = btnDown();
    if (down) {
        if (millis() - lastDraw >= 100) draw();
    } else if (prevDown) {
        draw();
    }
    prevDown = down;
    (void)PAGE_COUNT;
}
