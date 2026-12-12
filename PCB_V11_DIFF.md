# OpenStu v11 实物 PCB · 固件差异说明（pcb-hw 分支）

本文件对应分支 **`pcb-hw`**，从面包板分支 `arduino-hardware-code`（HEAD `1b2a96b`）派生，
性质是「复制面包板固件 → 按 v11 实物 PCB 真实接线改到位」，不是重写。
面包板分支 `arduino-hardware-code` 及其 worktree（`.tmp/wt-hw`）在本次改动中**一个字节未动**，
自证命令与输出见文末「面包板分支未动自证」。

板型开关：`homework.ino` 顶部 `#define OPENSTU_PCB_V11`。定义它 = v11 PCB；
不定义 = 面包板 NodeMCU 开发板口径（`#else` 分支仅保留备查，本分支编译目标为 PCB）。

---

## 一、逐条差异

### 1. 读卡器：RC522(SPI) → PN5321A3HN(I2C)　【已改】

**改了什么**
- `homework.ino:14` 由 `#define CARD_READER_RC522` 改为 `#define CARD_READER_PN532`。
- `cardreader_pn532.h` 重写接线与构造逻辑（见下）。
- 编进固件的库：`Adafruit PN532@1.3.4` + `Adafruit BusIO@1.17.4`；编译日志里已无 `MFRC522`（RC522 代码路径被宏排除，未参与链接）。

**为什么 / 硬件依据**
- v11 网表：U2 = PN5321A3HN，I2C 模式；SDA=GPIO4、SCL=GPIO5（与屏 J3 共用 I2C 总线），
  IRQ=GPIO14，RSTPD 经 R17(10k) 上拉到 3V3，**MCU 不可控，硬件复位不可用**。
- 屏 J3 也是 GND/3V3/SCL/SDA，与面包板相同引脚（GPIO4/5），所以总线不用改。

**修掉的库用法 bug（`cardreader_pn532.h`）**
- 旧写法 `Adafruit_PN532 pn532(PN532_SDA_PIN, PN532_SCL_PIN)` 把 SDA/SCL 传进了构造函数的
  `(irq, reset)` 位置，语义完全错。
- 库 1.3.4 的 I2C 构造签名（`/home/user/Arduino/libraries/Adafruit_PN532/Adafruit_PN532.h:146`）：
  `Adafruit_PN532(uint8_t irq, uint8_t reset, TwoWire *theWire = &Wire)`。
  现改为 `Adafruit_PN532 pn532(PN532_IRQ_PIN, PN532_RESET_PIN, &Wire)`：
  - IRQ = GPIO14（`PN532_IRQ_PIN 14`）；
  - reset = `-1`（`PN532_RESET_PIN (-1)`）。库内 `reset()` 检查 `_reset != -1` 才拉低复位，
    因此不会去碰一个不存在的复位脚；`-1` 传到 uint8_t 为 255，ESP8266 的 `__pinMode`
    只对 `pin < 16` 生效，255 被安全忽略。**禁止调用 `pn532.reset()`**，复位只能靠断电重新上电。
- I2C 引脚由 `Wire.begin(4, 5)` 决定，不再走构造函数。

**关于库内部是否再次 `Wire.begin()`（已复核结论）**
- `Adafruit_BusIO` 的 `Adafruit_I2CDevice::begin`（`Adafruit_I2CDevice.cpp:31`）内部会再调一次
  `_wire->begin()`（无参）。在 ESP8266 generic 变体上，无参 `begin()` 用的是默认脚
  `SDA=4 / SCL=5`（`variants/generic/pins_arduino.h` 的 `PIN_WIRE_SDA/SCL`），与我们显式指定
  的 4/5 一致，不会被改到别的引脚。调用顺序保持「先 `Wire.begin(4,5)`，再 `pn532.begin()`」即可，
  无需其他 workaround。该结论已写进 `cardreader_pn532.h` 注释。

**还等用户决定**：无。

---

### 2. 电源自锁：GPIO13 维持供电　【已改】

**改了什么**
- 新增 `#define POWER_HOLD_PIN 13`（`homework.ino:115`，仅 PCB 板型）。
- `setup()` 最开头（`homework.ino:866-867`，`#if` 块自 862 行起；在 `Serial.begin` /
  `screeninit` 之前）第一时间：先 `digitalWrite(POWER_HOLD_PIN, HIGH)`（866 行）写输出寄存器，
  再 `pinMode(POWER_HOLD_PIN, OUTPUT)`（867 行），避免 `pinMode` 之后短暂输出低电平把自锁打断。
- 菜单 `Shutdown`（`homework.ino:803-804`，`#if` 块自 799 行起）由原来的空壳改成真正关机：
  屏幕提示 1.2s 后拉低 GPIO13（803 行 `digitalWrite(..., LOW)`，804 行 `pinMode(..., OUTPUT)`），
  之后不再做任何耗时动作。旧的「恒显示 No power ctrl」分支在 PCB 板型下拆掉；
  面包板 `#else` 仍保留原提示备查。

**SPI 未初始化，自锁脚不被抢占**
- PCB 构建下 RC522 驱动被 `CARD_READER_PN532` 宏排除，`SPI.begin()` 只出现在被排除的
  `cardreader_rc522.h:36`，不参与编译（编译日志未链入 `SPI.cpp.o`）。SPI 总线未初始化，
  面包板 RC522 的 MOSI=GPIO13 在本板不会被 SPI 复用，电源自锁脚不被抢占。

**为什么 / 硬件依据**
- 上电链条：USB-C → TP4056(U3) → BAT → F1(PTC) → BATP → Q1(AO3401 P-MOS) → VSYS →
  SY8089(U4) → 3V3。
- SW1(WAKE 键) 按下把 GATE 拉低使 Q1 导通上电；R15(100k) 把 GATE 上拉到 BATP，松开即关断。
- 保持供电由 MCU 完成：GPIO13 → R16(10k) → Q2(S8050 NPN) 基极，Q2 集电极=GATE、发射极=GND。
  GPIO13 置高 → Q2 导通 → GATE 持续拉低 → Q1 保持导通；拉低 GPIO13 → Q2 截止 →
  GATE 被 R15 拉高 → Q1 截止 → 断电。
- **时序窗口很窄**：上电后必须第一时间拉高 GPIO13，晚于屏幕/串口初始化才拉高，Q1 可能已经
  截止，整机直接掉电。这一点写进了 `setup()` 顶部注释。

**还等用户决定**：无。关机走 GPIO13 自锁，与 GPIO0 按键不是一回事，二者互不影响。

---

### 3. 电量换算：按板型区分满量程　【已改】

**改了什么**
- `homework.ino:138-152` 用板型宏分开两套常量：
  - PCB：`ADC_REF_V=1.0f`、`ADC_DIVIDER=100/420≈0.2381`；
  - 面包板（备查）：`ADC_REF_V=3.3f`、`ADC_DIVIDER=100/320`。
- 电量读数（`homework.ino:826`）改为
  `v = raw * ADC_REF_V / 1023.0f / ADC_DIVIDER`，百分比按 `BATTERY_FULL_V(4.2) / BATTERY_EMPTY_V(3.2)` 归一化。

**为什么 / 硬件依据**
- PCB v11：裸 ESP-12F 的 TOUT/A0 满量程 **1.0V**；VSYS → R9(320k) → ADC → R10(100k) → GND，
  分压比 100/(320+100)≈0.2381，4.2V 正好分到 1.0V。代入后 `Vbat = raw/1023 * 1.0 / 0.2381 = raw*4.2/1023`，
  与旧固件公式在 PCB 上数值一致，但口径写明了参考电压与分压比，不再是一刀切。
- 面包板 NodeMCU 开发板：板载 220k/100k 分压，A0 满量程 3.3V；旧固件按 `raw*4.2/1023` 直算会
  高估电压，故在 `#else` 里用 3.3V 参考 + 100/320 分压修正（仅备查路径）。

**还等用户决定**：无。

---

### 4. 按键：已定案——GPIO0 独立轻触键（从 J2 排针移出）　【已定案，固件零功能改动】

**定案结论（用户拍板）**：GPIO0 直接作为一个独立轻触键，**从 J2 五针排针上把 GPIO0 这一路拿掉、
不再复用**，单独做一个按键出来。刷机姿势：按住该键同时复位进下载模式；RXD/TXD 仍走 J2 外接
USB-TTL（板上没有 USB-UART 桥，USB-C 只充电）。

**固件侧处理**
- 按键相关逻辑**一律原样保留，没有删、没有改成串口命令**：
  - `button.h` / `button.cpp`：单击 / 双击 / 长按状态机（`BTN_PIN 0`，低有效）；
  - `menu.h` / `menu.cpp`：单键树形菜单导航；
  - `homework.ino:479` `cardModeRequested()`：上电 3 秒 GPIO0 登记窗口；
  - `homework.ino:646` `runManualAdd()`：手动补登记入口（长按 2s 退出）。
- 原来的「TODO 待定」注释全部换成定案注释，统一措辞：
  `pcb-hw: 已定案——GPIO0 独立轻触键（从 J2 排针移出），按下接 GND、低有效，与原面包板逻辑一致`。
  落点：`button.h` 顶部、`button.cpp` 顶部、`menu.cpp` 顶部、`homework.ino` 读卡窗口注释、
  手动补登记注释。

**硬件要求（必须在改板时落实，已写进注释与本文）**
- GPIO0 必须配一个 **10k 外部上拉到 3V3**。这块板 GPIO0 原本只到 J2、板上无上拉；悬空会导致
  上电时随机进下载模式或启动失败。既然做独立按键，顺带把这个上拉补上，按键另一端接 GND。
- 建议按键两端并联 **100nF** 电容做硬件去抖（软件已有 20ms 去抖，叠加更稳）。
- **GPIO0 按住 + 复位 = 下载模式**；正常开机时 GPIO0 必须为高，所以按键不能做成常闭触点
  或带锁开关。
- 关机仍走第 2 条的 GPIO13 自锁，和这个键不是一回事。

**改动面（板级，不属于固件）**
- 板上去掉 J2 的 GPIO0 针位；
- 加独立按键位 + 10k 上拉 + 可选 100nF；
- 外壳对应开孔。

**固件对两种情况都兼容，不需要另开分支**：现有 v11 实物板若已打样，只能靠飞线临时验证；
下一版 PCB 再把按键、上拉、去抖电容做上去。

**还等用户决定**：无（方案已定）。遗留提醒见「待用户/试产注意」第 1 条。

---

### 5. 指示灯：MCU 可控爆闪 → 屏幕提示　【已改】

**改了什么**
- PCB 板型下不再操作 `CARD_MODE_LED_PIN`。读卡登记窗口的提示改由屏幕给出
  （`cardModeRequested()` 里 `lcdset("OpenStu boot", "press key for card")`）；
  LED 爆闪代码用 `#if !defined(OPENSTU_PCB_V11)` 包住，只在面包板 `#else` 路径编译。

**为什么 / 硬件依据**
- v11 三颗指示灯全部**不受 MCU 控制**：D2 蓝 = 3V3 经 R11(1k) 常亮电源灯；
  D3 绿 = 3V3 经 R12(1k) 接 TP4056 STDBY；D4 红 = 3V3 经 R13(1k) 接 TP4056 CHRG。
- GPIO2 在板上仅 10k 上拉、没有接灯。原来 `CARD_MODE_LED_PIN=2` 的爆闪提示在 PCB 上无对应灯，
  故改为屏上提示（读卡登记模式下屏幕本来就空闲）。

**还等用户决定**：无。

---

### 6. 注释与构建脚本订正　【已改】

**改了什么**
- `homework.ino` 顶部旧注释「ESP8266 + RC522（或 PN532）+ LCD1602（并口 4 位）」订正为
  裸 ESP-12F + PN532(I2C) + SSD1306 OLED，并写明板型开关。
- `.github/workflows/build-firmware.yml`：
  - 触发分支加上 `pcb-hw`（`branches: [arduino-hardware-code, pcb-hw]`）；
  - 清掉并口 LCD 时代遗留的 `LiquidCrystal@1.0.7` 安装行；
  - 依赖库为 `Adafruit PN532@1.3.4` + `Adafruit BusIO@1.17.4`；`MFRC522@1.4.12` 保留，
    仅面包板 RC522 备用路径回编译时用到。
- `CARDREADER.md`（硬件分支 README）：屏/芯片/库安装口径同步订正；并口 LCD1602 接线表标注为
  「面包板遗留口径，PCB v11 为 SSD1306 OLED」；库安装命令去掉 LiquidCrystal。
- `cardreader.h` 顶部接线注释把「与 LCD1602 共用总线」订正为与 SSD1306 OLED 共用总线。

**还等用户决定**：无。

---

## 二、顺手修 / 标注的既有问题

### OTA 上传与 Content-Length　【已标注，未重写状态机】

- 位置：`ota_web.h:203` `otaTotal`、`ota_web.h:246` 从 `Content-Length` 取总量。
- 现象：iOS/iPadOS Safari 上传常走 chunked，不带 `Content-Length`，此时 `otaTotal=0`。
- 本源码的处理：**成败判定不依赖 Content-Length**。总量只用于屏幕进度百分比；`otaTotal=0` 时
  `otaLcdProgress()` 退化为只显示已收字节；写盘仍由 `Update.begin` 空间校验 + `Update.write`
  逐包收满、`UPLOAD_FILE_END` 收束。改进方向（不依赖 `Content-Length`、收满即止）已在注释里写明。
- **版本不一致风险（重要）**：实机日志里出现过 `[ota] start a.bin total=0` 和
  `no content-length, abort` 两句，但本源码里**没有** abort 那句——说明当时烧进板子的固件与
  本源码不是同一版。排查 OTA 问题时不要按「源码即实物」推理（详见「已知风险」）。

### 手动补登记 `target_date` 空串　【已改】

- 位置：`homework.ino:615` `manualPost()`。
- 旧代码请求体里 `target_date` 传的是空串 `""`；改为取当天日期（`todayString()`，`YYYY-MM-DD`）。
- 语义：这条手动补登记归属哪一天的作业。空串会让服务端按「无日期」处理，可能对不上当天的应交清单。

---

## 三、编译验收（真跑，非估算）

环境：`arduino-cli 1.1.1`（`/home/user/tools`，不在默认 PATH），内核 `esp8266:esp8266@3.1.2`，
库 `Adafruit PN532 1.3.4` / `Adafruit BusIO 1.17.4` / `MFRC522 1.4.12`。
产物在仓库 worktree 之外：`/home/user/Doubao/chats/38457170842906370/.tmp/build-pcb/`，
worktree 内只留源码与文档，`git status` 干净。

| 布局 | FQBN / 优化 | 链接脚本 | sketch 段长（链接脚本上限） | `.bin` 字节 | 余量（段长 − bin） | 结论 |
|---|---|---|---|---|---|---|
| 1M64 | `esp8266:esp8266:generic:eesz=1M64`，`-Os -DMINI_UI` | `eagle.flash.1m64.ld`（`irom0_0_seg len=0xe9ff0`） | **958,448 B** | **497,008 B** | **461,440 B** | 编译通过（rc=0）；无 OTA 暂存区，OTA 不可用（见风险 5） |
| 4M1M | `esp8266:esp8266:generic:eesz=4M1M`，`-Os` | `eagle.flash.4m1m.ld`（`irom0_0_seg len=0xfeff0`） | **1,044,464 B** | **497,008 B** | **547,456 B** | 编译通过（rc=0）；预留 OTA 槽，余量充足 |

附：RAM 全局/静态 39,224 / 80,192 B（48%）；指令 RAM 61,523 / 65,536 B（93%），IRAM 代码段 28,755 B；IROM（flash 代码段）454,824 B。

说明：
- 两个布局都真编出 `.bin`，链接阶段无 overflow / too big 报错。体积对比口径：`.bin` 为实际烧录镜像，
  与链接脚本 `irom0_0_seg` sketch 段长比较；IROM 是代码段统计值，`.bin` 另含镜像头与对齐填充。
- **上限口径订正**：CI 注释里旧写的「1M64 OTA 上限 481,280 / 4M1M 1,044,480」与实际链接脚本不符，
  已按 ld 订正为 958,448 / 1,044,464（481,280 是遗留数字，勿再引用）。
- **MINI_UI 当前为空操作**：在基线 `1b2a96b` 上 `git grep MINI_UI` 零命中——精简网页的守卫分支在
  v0.46.1 同步时已经丢了。两套 `.bin` 体积相同（497,008 B）但 md5 不同：
  `1M64=9354eeb61f27ae5ae8ae5b99ebef0bcc`、`4M1M=b7658ea69608706e46ad2e4427807961`，
  体积差为 0。`-DMINI_UI` 目前不产生任何代码裁剪，属面包板分支既有问题，本分支未重写网页，
  建议后续单独处理（要么补回守卫、要么去掉这个 CI 宏）。
- 编译日志：`build-pcb/build-1M64.log`、`build-pcb/build-4M1M.log`。

产物绝对路径：
- `/home/user/Doubao/chats/38457170842906370/.tmp/build-pcb/1M64/homework.ino.bin`（497,008 B）
- `/home/user/Doubao/chats/38457170842906370/.tmp/build-pcb/4M1M/homework.ino.bin`（497,008 B）

---

## 四、已知风险

1. **烧录固件与源码可能不是同一版**：实机出现过本源码里不存在的 `no content-length, abort`
   日志。不要默认板子上跑的就是这份源码；排查前先核对固件版本/重新烧录本分支产物。
2. **PN532 硬件复位不可用**：RSTPD 经 R17 硬上拉到 3V3、未接 MCU，不能软复位。`reset=-1`
   已让库跳过复位；若 PN532 上电状态异常，只能断电重新上电，不要在固件里调用 `pn532.reset()`。
3. **GPIO13 自锁时序窗口窄**：上电后必须第一时间拉高 GPIO13；若后续在 `setup()` 最开头插入
   长延时/阻塞初始化，可能自锁维持不住、整机掉电。关机拉低后不要再做耗时动作。
4. **无板载 USB-UART 桥**：USB-C 只充电，烧录/看串口必须在 J2（3V3/GND/RXD/TXD/GPIO0）
   外接 USB-TTL；首次烧录要按住 GPIO0 键 + 复位进下载模式。
5. **1M64 布局无 OTA 暂存区，OTA 不可用；实机烧 4M1M**：
   - 对照链接脚本：`1m64.ld` sketch 之后是 `empty @0x402E9FF0 (~4KB, 4,112B)`，只剩约 4KB，
     放不下第二份约 497KB 的镜像；`4m1m.ld` 是 `empty @0x402FEFF0 (~2052KB, 2,101,264B)`，
     这块预留区才是 OTA 第二槽。据链接脚本推断，1M64 布局下 Updater 无处落第二份镜像、
     eboot 也无槽可切，OTA 升级不可用（此条据 ld 推断，需上板实测确认）。
   - v11 的 U1 是 ESP-12F、BOM 为 4MB 模组，实机应当烧 **4M1M**；1M64 只是给 1MB 模组的
     降级版，代价是放弃 OTA。烧录前先用 esptool `flash_id` 确认模组实际容量（见「待试产注意」）。

## 五、待用户 / 试产注意

1. **GPIO0 独立按键属于改板动作**：现有 v11 实物板若已打样，板上没有独立按键位和 10k 上拉，
   只能飞线临时验证；固件这一版对「飞线验证」和「下一版 PCB 板载按键」都兼容，不需要分支。
   改板时记得：10k 上拉到 3V3、可选 100nF 去抖、按键另一端接 GND、不可用常闭/带锁开关。
2. 三态指示灯（蓝/绿/红）只反映电源与充电状态，固件不能控制；需要「状态提示」一律走屏幕。
3. 其余未在本次改动范围内的行为（NTP 10 分钟重授、30 分钟拉 required、AP 配网、OTA 10 分钟窗口、
   字库上电拉取等）保持面包板原逻辑不变。
4. **先确认模组容量再选布局**：烧录前用 esptool 读 `flash_id` / 实际容量；4MB 模组走 4M1M（保留
   OTA），仅 1MB 模组才走 1M64（且放弃 OTA）。不要在 4MB 板上误烧 1M64 镜像。

---

## 六、面包板分支未动自证

下面命令在收尾时实际执行（worktree 只读，未在其中改文件、未切分支），输出如实记录：

```bash
$ git -C /home/user/Doubao/chats/38457170842906370/.tmp/wt-hw status --porcelain
（空，无输出 —— 工作区干净，无改动）

$ git -C /home/user/Doubao/chats/38457170842906370/.tmp/wt-hw rev-parse HEAD
1b2a96b737bf1a0ea00f3cec9b544339d68ec364

$ git -C /home/user/Doubao/chats/38457170842906370/.tmp/wt-hw branch --show-current
arduino-hardware-code
```

结论：面包板分支 `arduino-hardware-code` 仍为 `1b2a96b737bf1a0ea00f3cec9b544339d68ec364`，
工作区 `status --porcelain` 为空，本次改动未触碰该 worktree 与该分支。

对照 `pcb-hw` 收尾状态（工作区 `status --porcelain` 为空，分支为 `pcb-hw`，
HEAD 哈希以 `git -C .../wt-pcb log --oneline` 为准，提交均在 `1b2a96b` 之上）：

```bash
$ git -C /home/user/Doubao/chats/38457170842906370/.tmp/wt-pcb status --porcelain
（空，无输出 —— 工作区干净）

$ git -C /home/user/Doubao/chats/38457170842906370/.tmp/wt-pcb branch --show-current
pcb-hw

$ git -C /home/user/Doubao/chats/38457170842906370/.tmp/wt-pcb log --oneline
（本分支提交，起点 1b2a96b）
```

本次新建的 worktree 与分支：
- worktree：`/home/user/Doubao/chats/38457170842906370/.tmp/wt-pcb`
- 分支：`pcb-hw`，起点 `arduino-hardware-code`（`1b2a96b`）。
- 全程未执行 `git push`；未 checkout / commit 到 master、python/v0.46、cpp/v0.46、rust/v0.46、
  native-clients 任何一条。

## 七、本次改动文件清单（pcb-hw）

| 文件 | 改动 |
|---|---|
| `homework.ino` | 板型开关、PN532 选择、GPIO13 自锁、电量板型常量、LED 屏显化、按键定案注释、manualPost 日期、顶部注释订正 |
| `cardreader_pn532.h` | 修正构造函数 (IRQ, reset, Wire)、IRQ=14、reset=-1、I2C begin 复核注释 |
| `cardreader.h` | 顶部接线注释订正（OLED 共用总线） |
| `button.h` | GPIO0 独立键定案注释 + 硬件要求 |
| `button.cpp` | 按键定案注释（状态机未改） |
| `menu.cpp` | 菜单按键定案注释（导航逻辑未改） |
| `ota_web.h` | Content-Length/chunked 风险标注 + 版本不一致风险注释 |
| `.github/workflows/build-firmware.yml` | 触发分支加 pcb-hw；移除 LiquidCrystal；依赖库订正 |
| `CARDREADER.md` | README 口径同步订正（OLED、PN532、去 LiquidCrystal） |
| `PCB_V11_DIFF.md` | 本文件（新增） |
