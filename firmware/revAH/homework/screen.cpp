#include "screen.h"
#include <Wire.h>
#include "mini_font.h"
#include "cnfont.h"

// ------------------------------------------------------------
//  极简 SSD1306 驱动（128x64，I2C）
//  framebuffer 1024B = 8 页 × 128 列，每页 8 像素高
//  字库是 5x7 ASCII(32..127)，每字符 5 字节，共 480B
//  不用 Adafruit_SSD1306/GFX，体积只比原来的 LiquidCrystal 多一点
// ------------------------------------------------------------
#define OLED_W      128
#define OLED_PAGES  8
#define OLED_COLS   (OLED_W / 6)      // 一屏 21 个字符

static uint8_t oledAddr = 0;
static bool    oledOk   = false;
static uint8_t oledBuf[OLED_W * OLED_PAGES];

static bool i2cProbe(uint8_t a) {
  Wire.beginTransmission(a);
  return Wire.endTransmission() == 0;
}

static void oledCmdList(const uint8_t* p, uint8_t n) {
  Wire.beginTransmission(oledAddr);
  Wire.write((uint8_t)0x00);
  for (uint8_t i = 0; i < n; ++i) Wire.write(p[i]);
  Wire.endTransmission();
}

static void oledInitSeq() {
  static const uint8_t seq[] = {
    0xAE,             // display off
    0xD5, 0x80,       // clock divide
    0xA8, 0x3F,       // multiplex 1/64
    0xD3, 0x00,       // display offset
    0x40,             // start line 0
    0x8D, 0x14,       // charge pump on
    0x20, 0x00,       // horizontal addressing
    0xA1,             // segment remap
    0xC8,             // COM scan dec
    0xDA, 0x12,       // COM pins
    0x81, 0xCF,       // contrast
    0xD9, 0xF1,       // precharge
    0xDB, 0x40,       // vcomh
    0xA4,             // resume from RAM
    0xA6,             // normal
    0x2E,             // no scroll
    0xAF              // display on
  };
  oledCmdList(seq, sizeof(seq));
}

static void oledFlush() {
  if (!oledOk) return;
  for (uint8_t page = 0; page < OLED_PAGES; ++page) {
    uint8_t hdr[3] = { (uint8_t)(0xB0 | page), 0x00, 0x10 };
    oledCmdList(hdr, 3);                       // page + column 0
    const uint8_t* p = oledBuf + page * OLED_W;
    for (uint8_t off = 0; off < OLED_W; off += 32) {
      Wire.beginTransmission(oledAddr);
      Wire.write((uint8_t)0x40);
      for (uint8_t i = 0; i < 32; ++i) Wire.write(p[off + i]);
      Wire.endTransmission();
    }
  }
}

static void oledClear() {
  memset(oledBuf, 0, sizeof(oledBuf));
}

static void oledChar(uint8_t col, uint8_t page, char ch) {
  if (ch < FONT_FIRST || ch > FONT_LAST) ch = ' ';
  if (col >= OLED_COLS || page >= OLED_PAGES) return;
  uint8_t* dst = oledBuf + page * OLED_W + col * 6;
  const uint8_t* src = font5x7 + (uint16_t)(ch - FONT_FIRST) * FONT_W;
  for (uint8_t i = 0; i < FONT_W; ++i) dst[i] = pgm_read_byte(src + i);
  dst[FONT_W] = 0;
}

static void oledStr(uint8_t col, uint8_t page, const char* s) {
  while (*s && col < OLED_COLS) oledChar(col++, page, *s++);
}

// 按 21 列居中；调用方给的是 16 字符一行，居中后两侧留白
static void oledStrCentered(uint8_t page, const char* s) {
  uint8_t n = strlen(s);
  if (n > OLED_COLS) n = OLED_COLS;
  oledStr((uint8_t)((OLED_COLS - n) / 2), page, s);
}

void screeninit() {
  Wire.begin(OLED_SDA, OLED_SCL);
  Wire.setClock(100000);            // PN532 会拉伸 SCL 约 0.5~1ms，和 OLED 共用 100kHz 更稳
  Wire.setTimeOut(5);               // ESP32 Wire timeout: 5ms，长于 PN532 拉伸
  if (i2cProbe(0x3C))      oledAddr = 0x3C;
  else if (i2cProbe(0x3D)) oledAddr = 0x3D;
  else {
    Serial.println("[oled] not found (0x3C/0x3D)");
    oledOk = false;
    return;
  }
  oledOk = true;
  oledInitSeq();
  oledClear();
  oledFlush();
  Serial.printf("[oled] addr=0x%02X\n", oledAddr);
}

// 画一行文案：含 UTF-8 多字节就走 16px 汉字渲染，纯 ASCII 走 5x7 字库
static void lcdLine(uint8_t page, const char* s) {
  if (!s || !s[0]) return;

  bool wide = false;
  for (const char* p = s; *p; ++p) {
    if ((uint8_t)*p & 0x80) { wide = true; break; }
  }

  if (wide) {
    int w = 0;
    for (const char* p = s; *p; ) {
      if ((uint8_t)*p < 0x80) { w += 6; p++; }
      else                   { w += 16; p += 3; }   // 汉字 UTF-8 三字节
    }
    int col = (128 - w) / 2;
    if (col < 0) col = 0;
    screenCN((uint8_t)col, page, s);
  } else {
    char a[LCD_COLS + 1];
    snprintf(a, sizeof(a), "%-16.16s", s);
    for (int i = (int)strlen(a) - 1; i >= 0 && a[i] == ' '; --i) a[i] = 0;
    oledStrCentered(page, a);
  }
}

// 保留两行语义，但屏幕上排成：第 0 行 / 第 3 行，底部留版本号
void lcdset(const char* line1, const char* line2) {
  if (!oledOk) return;

  oledClear();
  lcdLine(0, line1);
  lcdLine(3, line2);
  // 底部状态行：屏幕型号 + 固件尾号
  char foot[16];
  snprintf(foot, sizeof(foot), "C6 %s 0x%02X", BOARD_NAME, oledAddr);
  oledStr(0, 7, foot);
  oledFlush();
}

// 菜单用的底层接口
void screenPixel(uint8_t x, uint8_t y, bool on) {
  if (x >= OLED_W || y >= 64) return;
  uint8_t* p = &oledBuf[(y >> 3) * OLED_W + x];
  if (on) *p |=  (uint8_t)(1u << (y & 7));
  else    *p &= (uint8_t)~(1u << (y & 7));
}

void screenClear() { oledClear(); }
void screenText(uint8_t col, uint8_t page, const char* s) { oledStr(col, page, s); }
void screenFlush() { oledFlush(); }

// ---- 中文：16x16 汉字占 2 页，ASCII 占 6 列 ----
static void oledCharPx(uint8_t col, uint8_t page, char ch) {
  if (ch < FONT_FIRST || ch > FONT_LAST) ch = ' ';
  if (col >= OLED_W || page >= OLED_PAGES) return;
  uint8_t* dst = oledBuf + page * OLED_W + col;
  const uint8_t* src = font5x7 + (uint16_t)(ch - FONT_FIRST) * FONT_W;
  for (uint8_t i = 0; i < FONT_W; ++i) dst[i] = pgm_read_byte(src + i);
}

void screenGB(uint8_t col, uint8_t page, const uint8_t* bmp) {
  if (!bmp) return;
  for (uint8_t y = 0; y < 16; ++y) {
    uint8_t pg  = page + (y >> 3);
    uint8_t bit = y & 7;
    if (pg >= OLED_PAGES) break;
    uint8_t left  = bmp[y * 2];
    uint8_t right = bmp[y * 2 + 1];
    uint8_t* row = oledBuf + pg * OLED_W;
    for (uint8_t x = 0; x < 8; ++x) {
      if (left  & (0x80 >> x)) { if (col + x < OLED_W) row[col + x] |= (uint8_t)(1 << bit); }
      if (right & (0x80 >> x)) { if (col + 8 + x < OLED_W) row[col + 8 + x] |= (uint8_t)(1 << bit); }
    }
  }
}

int screenCN(uint8_t col, uint8_t page, const char* utf8) {
  uint16_t uni[32];
  int n = cnUtf8ToUnicode(utf8, uni, 32);
  uint8_t c = col;
  for (int i = 0; i < n; ++i) {
    if (uni[i] < 0x80) {
      if (c + 6 > OLED_W) break;
      oledCharPx(c, page, (char)uni[i]);
      c += 6;
    } else {
      if (c + 16 > OLED_W) break;
      const uint8_t* g = cnGlyph(uni[i]);
      if (g) {
        screenGB(c, page, g);
      } else {
        static const uint8_t BOX[32] = {
          0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
          0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF
        };
        screenGB(c, page, BOX);
      }
      c += 16;
    }
  }
  return c;
}
