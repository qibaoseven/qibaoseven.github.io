# 面包板（RC522 + ESP8266）→ RevAH PCB（PN532 + ESP32‑C6）差异对照

| 项目 | 面包板旧版 | RevAH PCB 实现 |
|---|---|---|
| MCU / 工具链 | ESP8266，`esp8266:esp8266` | ESP32‑C6‑WROOM‑1，`esp32:esp32:esp32c6`（RISC‑V `esp-rv32`） |
| 读卡器 | RC522，SPI 接口 | PN532（U2），I²C 地址 0x24；固件定义 `CARD_READER_PN532` |
| PN532 构造 | `Adafruit_PN532(SDA, SCL)`（面包板遗留错误） | `Adafruit_PN532(IRQ=GPIO3, reset=255, &Wire)` |
| I²C | OLED 单独 I²C：SDA=GPIO4，SCL=GPIO5 | OLED(J3) 与 PN532(U2) 共用：SDA=GPIO6，SCL=GPIO7；100kHz，Wire timeout 5ms |
| 屏幕 | SSD1306 I²C | 同左，改到 I²C 共用总线；主屏轮播 /科目/项目 |
| 蜂鸣器 | 无 | GPIO10 → 1k → S8050 低端开关 → 2048Hz 无源蜂鸣器；固件按事件鸣叫 |
| 按键 | GPIO0 板载按键 / 菜单 | PCB 无实体按键；J2‑5(BOOT/GPIO9) 可外接对地键（复位瞬间不可按住）；默认禁用上电读卡登记窗口 |
| 电池采样 | `analogRead(A0) * 4.2 / 1023` | GPIO0 ADC；R9=320k/R10=100k，分压 ×4.2；`analogReadMilliVolts()`；每 30s 刷新 |
| 充电/充满 | 无可控检测 | CHRG_SENSE=GPIO4、STDBY_SENSE=GPIO5（Q4/Q5 反相开集，高=有效） |
| 电源自锁 | 无（或旧板 GPIO13） | LATCH=GPIO1，setup 开头先置高；模块接口 J5 |
| LED | 板载 LED GPIO2 低电平亮 | LED_R=GPIO11、LED_G=GPIO15，低电平亮；红灯兼状态提示 |
| 调试串口 | TX/RX 被旧 LCD 占用 | GPIO16(TX)/GPIO17(RX)，115200，J2 |
| 作业维度 | 只按科目 | 优先解析 `items:[[subject,type],...]` + `types`，提交带 `type_id`，旧服务端回退 `required` |
| 刷卡队列 | 无，断网即失败 | `/cardq.bin` 先落 Flash 再上传；失败保留，loop 每 8s 重试 |
| 配网 | WiFi 仓库 `/wifi_list.txt` | 保留仓库；开机先连上次网络 → 扫描附近同名仓库网络 → 盲试剩余 → 全失败进 AP，不清空仓库 |

## 蜂鸣器定义（`buzzer.h`）
- 开机自检完成 `BUZZ_BOOT_OK`：2 声 55ms / 2048Hz
- 刷到卡并写入 Flash `BUZZ_CARD_SAVED`：1 声 70ms / 2048Hz
- 上传成功 `BUZZ_UPLOAD_OK`：2 声 35ms / 2600Hz
- 重复 / 已交 `BUZZ_DUPLICATE`：160ms + 45ms / 1600Hz
- 错误 `BUZZ_ERROR`：3 声 120ms / 1300Hz
- 低电（≤15%）`BUZZ_LOW_BATT`：1 声 400ms / 1800Hz
