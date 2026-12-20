# OpenStu PCB RevAH（ESP32-C6）与固件

目录：
- `hardware/revAH/`：RevAH KiCad 板文件、BOM、JLCPCB Gerber、匹配仿真脚本/结果图
- `firmware/revAH/`：ESP32-C6 固件源码、数据资源、构建/烧录说明

## 板子摘要

- 4 层板：ESP32-C6-WROOM-1 + 板载 PN532（I²C）+ SSD1306 I²C OLED + 2048Hz 蜂鸣器（S8050）+ 电池模块接口 J5
- 匹配网络：9 段线圈线宽 0.50 mm；C16/C17=200 pF、L2/L3=560 nH、C24/C25=43 pF、
  C32/C33=270 pF、R25/R26=0.806 Ω
- 调谐组：每侧 0–63.5 pF / 0.5 pF 步进；BOM 默认焊 16+8+4+2+0.5 = 30.5 pF/侧
  （C37/C38=32 pF 与 C43/C49=1 pF 默认不焊，其余调谐电容默认焊）
- 仿真：+30% 极端角点 128/128 全过；+30% 10,000 随机样本 100% 通过
  （见 `hardware/revAH/revAH_extreme30.png`）

## 关键引脚

| 功能 | 引脚 |
|---|---|
| I²C SDA / SCL（PN532 + OLED 共用） | GPIO6 / GPIO7 |
| PN532 IRQ | GPIO3 |
| 蜂鸣器 PWM | GPIO10 |
| LED_R / LED_G（低电平亮） | GPIO11 / GPIO15 |
| 电池 ADC / LATCH / CHRG / STDBY | GPIO0 / GPIO1 / GPIO4 / GPIO5 |
| 串口 TX / RX | GPIO16 / GPIO17 |
| BOOT/可选用作按键 | GPIO9（J2-5，复位瞬间不可按住） |

## 生成产物

- JLCPCB 上传包：`hardware/revAH/OpenStu_RevAH_extreme30_JLCPCB.zip`
- BOM：`hardware/revAH/OpenStu_RevAH_BOM.csv`
- KiCad 板：`hardware/revAH/OpenStu_v11_revAH_extreme30.kicad_pcb`

固件编译/烧录见 `firmware/revAH/烧录说明.md`，与面包板 RC522 版差异见
`firmware/revAH/homework/PCB_固件差异对照.md`。
