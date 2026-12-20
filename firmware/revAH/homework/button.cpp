#include "button.h"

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

    // 去抖：电平变化后要稳定 BTN_DEBOUNCE_MS 才算数
    if (raw != lastRaw) {
        lastRaw = raw;
        lastChangeMs = now;
    }

    if (raw != stableDown && (now - lastChangeMs) >= BTN_DEBOUNCE_MS) {
        stableDown = raw;

        if (stableDown) {
            // ---- 按下 ----
            pressStart = now;
            longFired = false;
            if (pendingClick && (now - lastRelease) <= BTN_GAP_MAX_MS) {
                secondArmed = true;      // 第二击，等松手判双击
            } else {
                pendingClick = false;
                secondArmed = false;
            }
        } else {
            // ---- 松开 ----
            uint32_t dur = now - pressStart;
            lastRelease = now;

            if (longFired) {
                // 长按事件已发过，松手什么都不做
                longFired = false;
                pendingClick = false;
                secondArmed = false;
            } else if (secondArmed && dur < BTN_CLICK_MAX_MS) {
                queued = BTN_DOUBLE;
                pendingClick = false;
                secondArmed = false;
            } else if (dur < BTN_CLICK_MAX_MS) {
                pendingClick = true;     // 第一击，等 500ms 看有没有第二击
                secondArmed = false;
            } else {
                // 600ms ~ holdMs 之间：既不算单击也不算长按
                pendingClick = false;
                secondArmed = false;
            }
            pressStart = 0;
        }
    }

    // 长按超时：必须每轮都查，不能只在电平变化时查
    if (stableDown && !longFired && (now - pressStart) >= holdMs) {
        longFired = true;
        queued = BTN_LONG;
    }

    // 单击超时：松手 500ms 内没有第二击。这一段以前被上面的 return 挡住，
    // 导致 CLICK 永远发不出来——菜单只能双击进入，单击完全失灵。
    if (pendingClick && !stableDown && (now - lastRelease) > BTN_GAP_MAX_MS) {
        queued = BTN_CLICK;
        pendingClick = false;
    }
}
