#include "menu.h"
#include "button.h"
#include "screen.h"

// pcb-hw: 已定案——菜单导航仍由 GPIO0 独立轻触键操作（从 J2 排针移出的那个键），
// 单击下移 / 双击进入 / 长按返回的交互与面包板一致，本文件原样保留，未改成串口命令。

// ---------------- 页面树 ----------------
static const MenuItem rootItems[] = {
    { "Boot to OTA",  ACT_BOOT_OTA     },
    { "Boot to card", ACT_BOOT_CARD    },
    { "Manual add",   ACT_MANUAL_ADD   },
    { "Sync time",    ACT_SYNC_TIME    },
    { "Battery",      ACT_BATTERY      },
    { "Debug mode",   ACT_DEBUG_TOGGLE },
    { "WiFi setup",   ACT_WIFI_AP      },
    { "Reset config", ACT_RESET_CFG    },
    { "Shutdown",     ACT_SHUTDOWN     },
    { "Info",         ACT_INFO         },
    { "Quit",         MENU_ACT_BACK    },
};

static const MenuItem manualItems[] = {
    { "Scan card",  ACT_MANUAL_SCAN   },
    { "Subject",    ACT_MANUAL_SUBJ   },
    { "Type",       ACT_MANUAL_TYPE   },
    { "Submit",     ACT_MANUAL_SUBMIT },
    { "Quit",       MENU_ACT_BACK     },
};

static const MenuPage pages[] = {
    { "Setting",   rootItems,   sizeof(rootItems) / sizeof(rootItems[0]),     -1 },
    { "Manual add", manualItems, sizeof(manualItems) / sizeof(manualItems[0]), 0 },
};
#define PAGE_COUNT ((int8_t)(sizeof(pages) / sizeof(pages[0])))

// ---------------- 状态 ----------------
#define MENU_ROWS       5           // 列表可见行数（页 2..6）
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
static void draw() {
    if (curPage < 0 || curPage >= PAGE_COUNT) return;
    const MenuPage& p = pages[curPage];

    screenClear();
    screenText(0, 0, p.title);
    screenText(0, 1, "---------------------");

    if (cursor < top) top = cursor;
    if (cursor >= top + MENU_ROWS) top = cursor - MENU_ROWS + 1;
    if (top > 0 && p.count > MENU_ROWS) top = (top > p.count - MENU_ROWS) ? p.count - MENU_ROWS : top;

    for (uint8_t i = 0; i < MENU_ROWS && (top + i) < p.count; ++i) {
        uint8_t idx = top + i;
        char line[SCREEN_COLS + 1];
        snprintf(line, sizeof(line), "%c %-18.18s",
                 (idx == cursor) ? '>' : ' ', p.items[idx].label);
        screenText(0, 2 + i, line);
    }

    // 最下面一栏：按住时显示长按进度，否则显示按键提示 / 临时状态
    char foot[SCREEN_COLS + 1];
    if (btnDown() && btnHeldMs() > 0) {
        snprintf(foot, sizeof(foot), "hold %.1f/%.1fs",
                 btnHeldMs() / 1000.0, MENU_HOLD_MS / 1000.0);
    } else if (statusUntil && (int32_t)(millis() - statusUntil) < 0) {
        snprintf(foot, sizeof(foot), "%-21.21s", statusMsg);
    } else {
        snprintf(foot, sizeof(foot), "1x next  2x ok");
    }
    screenText(0, 7, foot);
    screenFlush();
    lastDraw = millis();
}

// ---------------- 导航 ----------------
void menuPush(int8_t pageIndex) {
    if (pageIndex < 0 || pageIndex >= PAGE_COUNT) return;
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
