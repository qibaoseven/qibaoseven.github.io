#ifndef OPENSTU_HARDWARE_PINS_H
#define OPENSTU_HARDWARE_PINS_H

// ============================================================
// OpenStu PCB RevAH (ESP32-C6-WROOM-1-N8 + PN532 + SSD1306 + 蜂鸣器 + 电池模块)
// 以 RevAH 铜皮网表为准；与面包板/杜邦线旧版的差异见 PCB_固件差异对照.md
// ============================================================
#define BOARD_NAME                 "OpenStu PCB RevAH"
#define MCU_IS_ESP32C6             1

// I2C：PN532(U2 pin27/28) 与 OLED(J3 pin3/4) 共用；R4/R5=2.7k 上拉
#define I2C_SDA_PIN                6
#define I2C_SCL_PIN                7
#define PN532_IRQ_PIN              3
#define PN532_I2C_ADDR             0x24
#define OLED_I2C_ADDR_PRIMARY      0x3C

// 用户键：板上没有轻触键！J2-5(BOOT/GPIO9) 可外接对地按键/杜邦短接；
// 复位瞬间不要按住，否则会进 UART 下载模式；系统运行后按下才是用户键。
#define BTN_PIN                    9
#define HAS_ONBOARD_BUTTON         0

// 电源/电池模块接口 J5：1=VBUS 2=VSYS 3=GND 4=LATCH 5=CHRG 6=STDBY
#define POWER_LATCH_PIN            1
#define BATT_ADC_PIN               0       // R9=320k(VSYS->ADC) / R10=100k(ADC->GND)，分压比 0.2381
#define CHRG_SENSE_PIN             4       // Q4 反相：高=正在充电
#define STDBY_SENSE_PIN            5       // Q5 反相：高=已充满
#define BATTERY_DIVIDER_MULT       4.2f    // Vbat = analogReadMilliVolts(ADC) * 4.2 (0.1V? see battery.h)

// 蜂鸣器：GPIO10 -> R22 1k -> Q3(S8050) 基极；集电极拉低 BZ1，3V3 供电，高电平响
#define BUZZER_PIN                 10
#define BUZZER_PWM_HZ              2048
#define BUZZER_DUTY_ON             512     // 10-bit 50%

// LED：LED3 红 / LED4 绿，阳极经 1.5k 到 3V3，GPIO 低电平点亮
#define LED_R_PIN                  11
#define LED_G_PIN                  15
#define LED_ON_LEVEL               LOW
#define LED_OFF_LEVEL              HIGH

// 调试串口 J2：1=3V3 2=GND 3=RXD(GPIO17) 4=TXD(GPIO16) 5=BOOT(GPIO9)
#define UART_RX_PIN                17
#define UART_TX_PIN                16

#endif
