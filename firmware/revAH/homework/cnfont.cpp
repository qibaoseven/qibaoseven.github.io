#include "cnfont.h"
#include <LittleFS.h>
#include <WiFi.h>

// ============================================================
//  Unifont 单文件字库  /ufont.bin
//
//  布局（小端）：
//    0    "UF16"                 magic
//    4    uint16 count           字形数
//    6    uint16 reserved
//    8    count × 4 字节 map     { uint16 unicode, uint16 glyph_index }
//    ..   count × 32 字节字形    16 行 × 2 字节，行优先，MSB 在最左
//
//  查找：UTF-8 → Unicode → 页首表二分 → 页内二分 → idx*32 取模
//  页缓存 2KB，同一屏的相邻汉字基本落在同一页，只读一次 flash
// ============================================================
#define CN_FONT_FILE  "/ufont.bin"
#define CN_TMP_FILE   "/ufont.tmp"
#define CN_GLYPH_LEN  32
#define CN_HDR_SIZE   8

#define CN_PAGE_SZ    512                  // 每页 512 条 = 2KB
#define CN_PAGE_MAX   48                   // 17563 / 512 = 35 页

static File     gFont;
static bool     gOk = false;
static uint8_t  gBuf[CN_GLYPH_LEN];

static uint16_t gCount  = 0;
static uint32_t gMapOff = CN_HDR_SIZE;

static uint8_t  gPage[CN_PAGE_SZ * 4];     // 2KB 页缓存
static uint16_t gPageFirst[CN_PAGE_MAX];   // 每页第一条的 unicode
static uint8_t  gPageCnt = 0;
static int8_t   gCurPage = -1;

static CnProgressFn gProgress = nullptr;
void cnSetProgress(CnProgressFn fn) { gProgress = fn; }

bool cnReady() { return gOk; }

bool cnBegin() {
    if (gOk) return true;
    if (!LittleFS.begin()) return false;

    gFont = LittleFS.open(CN_FONT_FILE, "r");
    if (!gFont) {
        Serial.println("[font] /ufont.bin missing");
        return false;
    }

    uint8_t hdr[CN_HDR_SIZE];
    if (gFont.read(hdr, CN_HDR_SIZE) != CN_HDR_SIZE || memcmp(hdr, "UF16", 4) != 0) {
        Serial.println("[font] bad magic");
        gFont.close();
        return false;
    }
    gCount = (uint16_t)(hdr[4] | (hdr[5] << 8));

    uint32_t expect = (uint32_t)CN_HDR_SIZE
                    + (uint32_t)gCount * 4
                    + (uint32_t)gCount * CN_GLYPH_LEN;
    if (!gCount || (uint32_t)gFont.size() != expect) {
        Serial.printf("[font] size %u != %u\n", (unsigned)gFont.size(), (unsigned)expect);
        gFont.close();
        return false;
    }

    gPageCnt = (uint8_t)((gCount + CN_PAGE_SZ - 1) / CN_PAGE_SZ);
    if (gPageCnt > CN_PAGE_MAX) gPageCnt = CN_PAGE_MAX;
    for (uint8_t p = 0; p < gPageCnt; ++p) {
        uint32_t off = gMapOff + (uint32_t)p * CN_PAGE_SZ * 4;
        uint8_t  b[2];
        if (!gFont.seek(off) || gFont.read(b, 2) != 2) { gFont.close(); return false; }
        gPageFirst[p] = (uint16_t)(b[0] | (b[1] << 8));
    }

    gCurPage = -1;
    gOk      = true;
    Serial.printf("[font] ufont ok: %u glyphs, %u pages, %u bytes\n",
                  (unsigned)gCount, (unsigned)gPageCnt, (unsigned)gFont.size());
    return true;
}

static bool loadPage(uint8_t p) {
    if (gCurPage == (int8_t)p) return true;
    uint16_t first = (uint16_t)((uint16_t)p * CN_PAGE_SZ);
    if (first >= gCount) return false;
    uint16_t n = gCount - first;
    if (n > CN_PAGE_SZ) n = CN_PAGE_SZ;
    uint32_t off = gMapOff + (uint32_t)first * 4;
    if (!gFont.seek(off)) return false;
    if (gFont.read(gPage, (size_t)n * 4) != (size_t)n * 4) return false;
    gCurPage = (int8_t)p;
    return true;
}

const uint8_t* cnGlyph(uint16_t uni) {
    if (!gOk) return nullptr;

    // 定位页：最后一个 gPageFirst[p] <= uni
    int lo = 0, hi = (int)gPageCnt - 1, p = -1;
    while (lo <= hi) {
        int m = (lo + hi) >> 1;
        if (gPageFirst[m] <= uni) { p = m; lo = m + 1; }
        else                      { hi = m - 1; }
    }
    if (p < 0) return nullptr;
    if (!loadPage((uint8_t)p)) return nullptr;

    uint16_t first = (uint16_t)((uint16_t)p * CN_PAGE_SZ);
    uint16_t n = gCount - first;
    if (n > CN_PAGE_SZ) n = CN_PAGE_SZ;

    int      a = 0, b = (int)n - 1;
    uint32_t idx = 0xFFFFFFFFu;
    while (a <= b) {
        int m = (a + b) >> 1;
        uint16_t u = (uint16_t)(gPage[m * 4] | (gPage[m * 4 + 1] << 8));
        if (u == uni) {
            idx = (uint16_t)(gPage[m * 4 + 2] | (gPage[m * 4 + 3] << 8));
            break;
        }
        if (u < uni) a = m + 1;
        else         b = m - 1;
    }
    if (idx == 0xFFFFFFFFu) return nullptr;

    uint32_t off = gMapOff + (uint32_t)gCount * 4 + idx * CN_GLYPH_LEN;
    if (!gFont.seek(off)) return nullptr;
    if (gFont.read(gBuf, CN_GLYPH_LEN) != CN_GLYPH_LEN) return nullptr;
    return gBuf;
}

// 只解 BMP，够用
int cnUtf8ToUnicode(const char* s, uint16_t* out, int max) {
    if (!s) return 0;
    const uint8_t* p = (const uint8_t*)s;
    int n = 0;
    while (*p && n < max) {
        uint16_t u;
        if (*p < 0x80) {
            u = *p++;
        } else if ((*p & 0xE0) == 0xC0) {
            if (!p[1]) break;
            u = (uint16_t)(((p[0] & 0x1F) << 6) | (p[1] & 0x3F));
            p += 2;
        } else if ((*p & 0xF0) == 0xE0) {
            if (!p[1] || !p[2]) break;
            u = (uint16_t)(((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F));
            p += 3;
        } else {
            p++; continue;
        }
        out[n++] = u;
    }
    return n;
}

// 从 http://host:port/path 拉 /ufont.bin，先写临时文件，校验通过再替换
bool cnFetch(const char* host, uint16_t port, const char* path, uint32_t timeoutMs) {
    if (WiFi.status() != WL_CONNECTED) return false;

    WiFiClient client;
    client.setTimeout(timeoutMs / 1000);
    Serial.printf("[font] fetch http://%s:%u%s\n", host, port, path);
    if (!client.connect(host, port)) {
        Serial.println("[font] connect fail");
        return false;
    }

    client.printf("GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", path, host);

    uint32_t t0 = millis();
    while (!client.available()) {
        if (millis() - t0 > timeoutMs) { client.stop(); Serial.println("[font] header timeout"); return false; }
        delay(10);
    }
    String status = client.readStringUntil('\n');
    status.trim();
    if (status.indexOf(" 200") < 0) {
        Serial.printf("[font] bad status: %s\n", status.c_str());
        client.stop();
        return false;
    }

    int32_t contentLen = -1;
    while (true) {
        if (!client.available() && !client.connected()) break;
        if (!client.available()) { delay(5); continue; }
        String line = client.readStringUntil('\n');
        line.trim();
        if (!line.length()) break;
        if (line.startsWith("Content-Length:")) contentLen = line.substring(15).toInt();
    }

    File f = LittleFS.open(CN_TMP_FILE, "w");
    if (!f) { client.stop(); Serial.println("[font] open fail"); return false; }

    uint8_t buf[512];
    int32_t total = 0;
    int     lastPct = -1;
    uint32_t lastData = millis();
    while (true) {
        int n = client.read(buf, sizeof(buf));
        if (n > 0) {
            f.write(buf, n);
            total += n;
            lastData = millis();
            if (gProgress && contentLen > 0) {
                int pct = (int)((int32_t)total * 100 / contentLen);
                if (pct != lastPct) { lastPct = pct; gProgress(pct); }
            }
        } else {
            if (!client.connected() && !client.available()) break;
            if (millis() - lastData > timeoutMs) break;
            delay(5);
        }
        if (contentLen > 0 && total >= contentLen) break;
    }
    f.close();
    client.stop();

    // 校验：magic + 长度自洽
    File v = LittleFS.open(CN_TMP_FILE, "r");
    uint8_t hdr[CN_HDR_SIZE];
    bool ok = false;
    if (v && total > CN_HDR_SIZE) {
        if (v.read(hdr, CN_HDR_SIZE) == CN_HDR_SIZE && memcmp(hdr, "UF16", 4) == 0) {
            uint16_t cnt = (uint16_t)(hdr[4] | (hdr[5] << 8));
            uint32_t expect = (uint32_t)CN_HDR_SIZE + (uint32_t)cnt * 4 + (uint32_t)cnt * CN_GLYPH_LEN;
            if ((uint32_t)total == expect) ok = true;
            else Serial.printf("[font] size %ld != %u\n", (long)total, (unsigned)expect);
        } else {
            Serial.println("[font] bad magic");
        }
    }
    if (v) v.close();

    if (!ok) {
        LittleFS.remove(CN_TMP_FILE);
        return false;
    }

    gOk = false;
    if (gFont) gFont.close();
    LittleFS.remove(CN_FONT_FILE);
    if (!LittleFS.rename(CN_TMP_FILE, CN_FONT_FILE)) {
        Serial.println("[font] rename fail");
        return false;
    }
    gCurPage = -1;
    gFont    = LittleFS.open(CN_FONT_FILE, "r");
    gOk      = (bool)gFont;
    Serial.printf("[font] saved %ld bytes\n", (long)total);
    return gOk;
}
