// ========================================
// OpenStu v0.46.1
// Author: github@qibaoseven, bilibili@七宝-Seven
// ========================================
// 单键设置菜单
//
//   Setting
//   ---------
//   > Boot to OTA
//     Card mode
//     Manual add
//     Debug mode
//     WiFi setup
//     Shutdown
//     Quit
//
// 操作：
//   单击           下移一项
//   双击           进入该项
//   按住 2 秒      返回上级（根菜单 = 退出菜单）
//   按住时底部显示 1.2/2.0s 的进度
//
// 页面之间靠 parent 索引连成树；-1 是根。
// 具体动作由外部注入的 handler 执行，菜单只管导航。
// ========================================
#ifndef HOMEWORK_MENU_H
#define HOMEWORK_MENU_H

#include <Arduino.h>

// ---- 硬件功能开关 ----
// 电池电量：A0 读分压后的电池电压，硬件没接分压电阻时读数是浮空噪声。
// 保持 0 会把菜单项和对应的处理代码一起编译掉。
#ifndef ENABLE_BATTERY
#define ENABLE_BATTERY 0
#endif

#define MENU_ACT_BACK        (-1)
#define MENU_LANG_MAX        8      // 语言菜单最多列 8 种

// 业务动作号，由 homework.ino 的 handler 解释
enum {
    ACT_BOOT_OTA = 1,
    ACT_BOOT_CARD,
    ACT_MANUAL_ADD,
    ACT_DEBUG_TOGGLE,
    ACT_WIFI_AP,
    ACT_SHUTDOWN,
    ACT_INFO,
    ACT_MANUAL_SCAN,
    ACT_MANUAL_SUBJ,
    ACT_MANUAL_TYPE,
    ACT_MANUAL_SUBMIT,
    ACT_SYNC_TIME,
    ACT_RESET_CFG,
#if ENABLE_BATTERY
    ACT_BATTERY,
#endif
    ACT_FETCH,
    ACT_OPEN_LANG,
    ACT_LANG_PICK
};

struct MenuItem {
    const char* label;
    int8_t      actionId;
};

struct MenuPage {
    const char*     title;
    const MenuItem* items;
    uint8_t         count;
    int8_t          parent;      // -1 = 根
};

typedef void (*MenuActionFn)(int8_t actionId, int8_t pageIndex);

void     menuInit(MenuActionFn handler);
void     menuLoop();
bool     menuActive();
void     menuOpen();
void     menuClose();
void     menuPush(int8_t pageIndex);
void     menuBack();
void     menuStatus(const char* msg, uint16_t holdMs);
int8_t   menuPage();
void     menuLangScan();
const char* menuLangAt(uint8_t i);
uint8_t  menuCursor();

#endif
