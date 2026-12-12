#include "button.h"

// pcb-hw: 已定案——GPIO0 独立轻触键（从 J2 排针移出），按下接 GND、低有效，
// 与原面包板逻辑一致。本文件的单击/双击/长按状态机原样保留，未删未改；
// 硬件要求见 button.h 顶部注释（10k 上拉、可选 100nF 去抖、按住+复位进下载模式）。

static bool     stableDown   = false;   // 去抖后的电平
static bool     lastRaw      = false;
static uint32_t lastChangeMs = 0;
static uint32_t pressStart   = 0;
static uint32_t lastRelease  = 0;
static bool     pendingClick = false;   // 第一击已松手，等第二击
static bool     secondArmed  = false;   // 第二击已按下
static bool     longFired    = false;   // 本次按压的长按事件已发
static uint32_t holdMs       = BTN_HOLD_DEFAULT;
static BtnEvent queued       = BTN_NONE;

void btnSetHold(uint32_t ms) { holdMs = ms ? ms : BTN_HOLD_DEFAULT; }

bool btnDown() { return stableDown; }

uint32_t btnHeldMs() {
    if (!stableDown) return 0;
    if (longFired) return millis() - pressStart;   // 超时后继续计时，方便显示 3.4/3.0
    return millis() - pressStart;
}

BtnEvent btnTake() {
    BtnEvent e = queued;
    queued = BTN_NONE;
    return e;
}

void btnBegin() {
    pinMode(BTN_PIN, INPUT_PULLUP);
    lastRaw = digitalRead(BTN_PIN) == LOW;
    stableDown = lastRaw;
    lastChangeMs = millis();
    if (stableDown) pressStart = millis();
}

void btnPoll() {
    uint32_t now = millis();
    bool raw = digitalRead(BTN_PIN) == LOW;

    // 去抖：电平稳定 20ms 才认
    if (raw != lastRaw) {
        lastRaw = raw;
        lastChangeMs = now;
        return;
    }
    if (raw == stableDown) {
        // 电平没变，处理长按超时
        if (stableDown && !longFired && (now - pressStart) >= holdMs) {
            longFired = true;
            queued = BTN_LONG;
        }
        return;
    }
    if (now - lastChangeMs < BTN_DEBOUNCE_MS) return;

    // 电平翻转生效
    stableDown = raw;
    if (stableDown) {
        // ---- 按下 ----
        pressStart = now;
        longFired = false;
        if (pendingClick && (now - lastRelease) <= BTN_GAP_MAX_MS) {
            secondArmed = true;
        } else {
            pendingClick = false;
            secondArmed = false;
        }
    } else {
        // ---- 松开 ----
        uint32_t dur = now - pressStart;
        lastRelease = now;

        if (longFired) {
            // 长按已经发过事件，松手什么都不做
            longFired = false;
            pendingClick = false;
            secondArmed = false;
        } else if (secondArmed && dur < BTN_CLICK_MAX_MS) {
            queued = BTN_DOUBLE;
            pendingClick = false;
            secondArmed = false;
        } else if (dur < BTN_CLICK_MAX_MS) {
            pendingClick = true;        // 等 500ms 看有没有第二击
            secondArmed = false;
        } else {
            // 300ms ~ holdMs 之间：既不算单击也不算长按，丢掉
            pendingClick = false;
            secondArmed = false;
        }
        pressStart = 0;
    }

    // 单击超时判定：松手 500ms 无第二击 → CLICK
    if (pendingClick && !stableDown && (now - lastRelease) > BTN_GAP_MAX_MS) {
        queued = BTN_CLICK;
        pendingClick = false;
    }
}
