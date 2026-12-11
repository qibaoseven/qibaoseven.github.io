#include "cnfont.h"
#include <LittleFS.h>
#include <ESP8266WiFi.h>
#include "hzk16_map.h"

#define CN_FONT_FILE "/hzk16.bin"
#define CN_GLYPH_LEN 32

static File    gFont;
static bool    gOk   = false;
static uint8_t gBuf[CN_GLYPH_LEN];

bool cnReady() { return gOk; }

bool cnBegin() {
    if (gOk) return true;
    if (!LittleFS.begin()) return false;
    gFont = LittleFS.open(CN_FONT_FILE, "r");
    if (!gFont) {
        Serial.println("[font] /hzk16.bin missing");
        return false;
    }
    gOk = true;
    Serial.printf("[font] hzk16 ok, %u glyphs, %u file bytes\n",
                  (unsigned)HZK_MAP_COUNT, (unsigned)gFont.size());
    return true;
}

// Unicode → GB2312 码（0 表示没有）
static int16_t findGb(uint16_t uni) {
    int lo = 0, hi = HZK_MAP_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        uint16_t u = pgm_read_word(&hzk_uni[mid]);
        if (u == uni) return (int16_t)pgm_read_word(&hzk_gb[mid]);
        if (u < uni) lo = mid + 1;
        else         hi = mid - 1;
    }
    return -1;
}

const uint8_t* cnGlyph(uint16_t uni) {
    if (!gOk) return nullptr;

    int16_t gb = findGb(uni);
    if (gb < 0) return nullptr;

    uint8_t hi = (uint8_t)(gb >> 8);
    uint8_t lo = (uint8_t)(gb & 0xFF);
    if (hi < HZK_FIRST_ROW || lo < HZK_FIRST_COL) return nullptr;

    uint32_t idx = (uint32_t)(hi - HZK_FIRST_ROW) * HZK_COLS + (lo - HZK_FIRST_COL);
    uint32_t off = idx * CN_GLYPH_LEN;
    if (off + CN_GLYPH_LEN > gFont.size()) return nullptr;

    if (!gFont.seek(off)) return nullptr;
    if (gFont.read(gBuf, CN_GLYPH_LEN) != CN_GLYPH_LEN) return nullptr;
    return gBuf;
}

// 只解 BMP，够 GB2312 用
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

// 从 http://host:port/path 拉字库，边收边写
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

    File f = LittleFS.open("/hzk16.bin", "w");
    if (!f) { client.stop(); Serial.println("[font] open fail"); return false; }

    uint8_t buf[512];
    int32_t total = 0;
    uint32_t lastData = millis();
    while (true) {
        int n = client.read(buf, sizeof(buf));
        if (n > 0) {
            f.write(buf, n);
            total += n;
            lastData = millis();
        } else {
            if (!client.connected() && !client.available()) break;
            if (millis() - lastData > timeoutMs) break;
            delay(5);
        }
        if (contentLen > 0 && total >= contentLen) break;
    }
    f.close();
    client.stop();

    if (total != (int32_t)261696) {
        Serial.printf("[font] wrong size %ld, drop\n", (long)total);
        LittleFS.remove("/hzk16.bin");
        return false;
    }
    Serial.printf("[font] saved %ld bytes\n", (long)total);
    return true;
}
