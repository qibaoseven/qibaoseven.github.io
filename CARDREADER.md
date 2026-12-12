# OpenStu 硬件端（pcb-hw 分支 · OpenStu v11 实物 PCB）

ESP8266（裸 ESP-12F）+ PN532（I2C）+ SSD1306 128x64 OLED。本版保留「刷卡」为主交互，
另保留一个 GPIO0 独立轻触键做菜单/登记触发。

> PCB v11 与面包板的逐条差异、硬件依据、已知风险见同目录 **`PCB_V11_DIFF.md`**。
> 下文接线表里标注「面包板 / LCD1602」的段落是 NodeMCU 开发板遗留口径，仅供对照。

## 文件

| 文件 | 作用 |
|---|---|
| `homework.ino` | 主固件：自检 → 配网 → 连 WiFi → 轮询读卡 |
| `input.h` | WiFi 配网（凭据存 LittleFS） |
| `screen.h` / `screen.cpp` | SSD1306 OLED（I2C），`screeninit()` 必须在 `setup()` 最开头调用 |
| `cardreader.h` | 读卡统一入口：选驱动、UID 转十六进制/JSON、同卡去重 |
| `cardreader_pn532.h` | PN532（I2C）驱动，**PCB v11 当前硬件** |
| `cardreader_rc522.h` | RC522（SPI）驱动，面包板备用路径 |

## 换芯片

`homework.ino` 顶部一行：

```cpp
#define CARD_READER_PN532    // PCB v11：PN532(I2C)；面包板备用口径为 CARD_READER_RC522(SPI)
```

## 接线

**RC522（SPI）**

| RC522 | NodeMCU |
|---|---|
| VCC | **3.3V**（5V 会烧） |
| GND | GND |
| SCK | D5 / GPIO14 |
| MISO | D6 / GPIO12 |
| MOSI | D7 / GPIO13 |
| SDA(SS) | D8 / GPIO15 |
| RST | **3.3V**（不用 GPIO，D0 让给 LCD；库内走软复位） |
| IRQ | 不接 |

**LCD1602（并口 4 位，不用 I2C 背板）—— 面包板遗留口径，PCB v11 为 SSD1306 OLED，无此并口接线**

| LCD 脚 | 接到 |
|---|---|
| 1 VSS | GND |
| 2 VDD | 5V（VU） |
| 3 V0 | GND（太黑就串 1k~4.7k） |
| 4 RS | D3 / GPIO0 |
| 5 RW | GND |
| 6 E | D0 / GPIO16 |
| 7~10 D0~D3 | 悬空（4 位模式不用） |
| 11 D4 | D1 / GPIO5 |
| 12 D5 | D2 / GPIO4 |
| 13 D6 | TX / GPIO1 |
| 14 D7 | RX / GPIO3 |
| 15 A | 5V |
| 16 K | GND（背光太亮可串 100~330Ω） |

> D6/D7 占了 UART 的 TX/RX，**串口调试因此不可用**，日志靠配网页；
> 需要用 esptool 救砖时，先把这两根线拔掉。

**PN532（I2C）**：VCC→3.3V、GND→GND、SDA→D2/GPIO4、SCL→D1/GPIO5。
注意 D2/D1 现在是 LCD 的 D5/D4，**PN532 与并口 LCD 不能同时接**。

## 已空出的引脚

| 原按键 | 引脚 | 现在 |
|---|---|---|
| BUTTON1 | GPIO0 | 现在给 LCD 的 RS（RS 是输入脚，上电不会拉低，不影响启动） |
| BUTTON2 | GPIO2 | 空出（上电必须为高，本身就不适合挂按键） |
| BUTTON3 | GPIO3 | 空出，**RX 交还串口**，可以用串口发命令了 |

## 配网（无按键）

开机流程：

1. `loadWifiConfig()` 读 `/wifi.txt`（两行：SSID、密码），`loadClassConfig()` 读 `/class.txt`（两行：班级 ID、班级密码）
2. **任一缺失** → `getWifi()` 开热点 **`OpenStu-Config`**，密码 **`openstu1234`**
3. 手机连上后访问 `http://192.168.4.1/`，一页填完 WiFi + 班级四项
4. **保存后刷一次卡** → 设备退出配网、重启、连 WiFi 开始工作（不刷卡就一直停在配网页）
5. 重启后 15 秒连不上 WiFi → **清空 WiFi 凭据并重启**，自动回到配网

配网细节：

- 热点起不来（`softAP()` 返回 false）直接重启，不会假装成功
- **没有超时**：热点一直开着，随便你改几次。第一张卡刷上来才算确认 —— 这是为了防手残：改到一半不会被打断
- 配网不限次数：点保存只是写盘，可以反复改、反复存
- 刷卡即进系统：配网模式下随时刷一张卡就退出并重启，不管之前保存过几次（一次没存也能刷出去，但配置不全会再次回到配网页）
- 还没保存成功就刷卡不算确认，屏幕提示 `Card seen / save first`，热点继续开
- 轮询读卡间隔 20 ms，配网页照样能秒开（`cardPoll` 本身不阻塞）
- 响应发完后 `delay(800)` 才拆热点，手机端不会再「提交了但页面报无法访问」
- SSID 为空会被拒绝，提示重填
- AP 名/密码/超时都在 `input.h` 顶部 `#define`，密码少于 8 位会自动降级成开放热点（`""` 即开放）

## 上电 3 秒窗口 / 读卡登记模式（v0.46-hw4）

开机后固件先给 **3 秒窗口**：每 5ms 读一次 D3（GPIO0，`INPUT_PULLUP`），同时板载 LED（D4/GPIO2，低电平点亮）**每 60ms 翻转一次**，也就是"亮-灭-亮-灭"爆闪，窗口一结束就熄灭——灯在闪 = 现在可以按，灯灭了 = 来不及了。

- 3 秒内检测到低电平 → 进入 **读卡模式**，完全不联网、不交作业
- 3 秒内一直是高电平 → 继续原来的班级交作业流程

读卡模式做什么：

| 动作 | 表现 |
|---|---|
| 屏 | 第一行 `CARD MODE`，第二行显示最近一张卡的 UID（去掉冒号共 14 字符，正好满 1602 一行） |
| 串口 | 每读到一张**新卡**就打印一行 `UID:12:34:56:78:9A:BC:DE`（115200），网页「硬件登记」按这行解析 |
| 串口命令 | 发送 `boot` 或 `exit` → 重启回到正常交作业系统 |
| 去重 | 同一张卡 1.5 秒内只上报一次 |

⚠️ **触发方式**：GPIO0 在复位瞬间被采样，**上电前就短接 D3 到 GND 会让板子进 UART 下载模式，程序根本不跑**。
所以要在板子已经跑起来之后（那 3 秒窗口内）再把 D3 拉低，例如用一个复位后接通的开关/跳线帽。

## 网页管理接口（v0.46-hw6）

正常运行时，设备自己的站点（`http://<STA IP>/`）上有：

| 路径 | 方法 | 作用 |
|---|---|---|
| `/` | GET | 简单状态文本 |
| `/log` | GET | 内存日志（1.4KB 环形缓冲，3 秒自动刷新） |
| `/reboot-ota` | GET / POST | 打标记并重启，进入 OTA 模式 |
| `/debug` | GET | 开关后门模式（跳过 07:00~08:00 提交窗口），状态落盘 `/dbg.on` |

OTA 模式（重启后自动进入，最多开 10 分钟）：

| 路径 | 方法 | 作用 |
|---|---|---|
| `/` | GET | 上传固件的页面 |
| `/update` | POST | multipart 上传 `homework.ino.bin`，写完自动重启回正常模式 |
| `/log` | GET | 同上，静态不刷新 |

串口被 LCD 占用后日志不再走 UART，`Serial.print*` 全部写进这块环形缓冲，`/log` 就是以前的"网页串口"。

## 开机显示已连上的 IP（v0.46-hw5）

连上 WiFi 后，LCD 会显示 `STA ok  http://` / `192.168.x.x` 并停留 **5 秒**，之后才进入授时和拉作业。找不到 IP 时不用再翻 `/log`，开机盯着屏幕就行。

## 固件行为（v0.46-hw3）

开机：屏亮 → 读卡自检 → 读 WiFi 凭据（没有就 AP 配网）→ 连 WiFi → NTP 授时 → 拉「今天要交哪些科目」。

待机：第一行 `HH:MM:SS`，第二行 `已完成/总数` + 右对齐百分比（`3/12    25%`）。

刷卡流程：

1. 时间无效 → `time not set`，不发请求
2. 不在 `07:00~08:00` → `time error`，不发请求
3. 逐科 POST `/homework/update`，按状态码分流：

| 状态 | 屏幕 |
|---|---|
| 401 | `not this class` |
| 404（UID 未绑定） | `not registered` |
| 409（今天不用交这科） | 试下一科，全都这样显示 `not needed` |
| 200 且 `changed:true` | `sent!`，进度 +1 |
| 200 且 `changed:false`（重复刷） | 试下一科，全交完显示 `already today` |
| 连不上/超时 | `net error` |

多学科：一次刷卡提交一科，同一天再刷一次会把剩下没交的科目补上；服务端用 `changed` 保证不会重复计数。

时间：开机授时一次，之后**每 10 分钟重授一次**（RC 晶振漂移，不重同步会越走越偏）；`configTime(8*3600, 0, ...)` 东八区，无夏令时。

进度分母：`studentCount × required.length`，来自 `GET /api/class/{id}/homework/required`；开机时 `doneItems` 取服务端的 `submitted`，所以重启不会把已完成的清零。

需要改的配置：只剩服务器地址（`homework.ino` 顶部）

```cpp
服务器地址在配网页填（默认 os-stu.netlify.app），源码里不再写死
```

班级 ID、班级密码**不再写死在源码里**，改到配网页里填（见下一节）。

## 配网页（WiFi + 班级，一次填完）

开机时只要 **WiFi 凭据或班级配置任一缺失**，就自动开热点 `OpenStu-Config`（密码 `openstu1234`），手机连上访问 `http://192.168.4.1/`，一页填四项：

| 字段 | 说明 |
|---|---|
| WiFi 名称 | 必填，最多 32 字节（约 10 个汉字） |
| WiFi 密码 | 留空 = 沿用已保存的值 |
| 班级 ID | 必填，形如 `class_1780399937423`，网页端地址栏里能复制 |
| 班级密码 | 留空 = 沿用；**明文保存，哈希设备自己算** |

保存后：`/wifi.txt` 存 WiFi，`/class.txt` 存班级 ID + 明文密码，`sha256.h` 在需要时算出 `sha256(密码)` 用于 `X-Password-Hash`。用户不需要知道哈希是什么。**保存不等于退出，刷一次卡才退出并锁定。**

开机连上后会先拉一次 `required`：如果返回 **401**，说明班级 ID 或密码不对，设备会清掉班级配置（保留 WiFi）、重启回配网页重填，屏幕提示 `Class config bad`。

## 编译（已实测通过）

已在 `arduino-cli 1.6.0` + `esp8266:esp8266@3.1.2` 上编译通过（RC522 与 PN532 两个变体都过，零编译警告）：

```bash
arduino-cli core install esp8266:esp8266 \
  --additional-urls https://arduino.esp8266.com/stable/package_esp8266com_index.json
arduino-cli lib install "Adafruit PN532" "Adafruit BusIO" "MFRC522"
# LiquidCrystal@1.0.7 是并口 LCD 时代遗留，现屏为 SSD1306 OLED，已不再安装
arduino-cli compile --fqbn esp8266:esp8266:nodemcuv2 homework   # 目录名需为 homework
```

**1MB 板子用这个 FQBN**（重要：`nodemcuv2` 这个板型没有 1MB 选项，要选 `generic`）：

```bash
arduino-cli compile --fqbn esp8266:esp8266:generic:eesz=1M64 homework
```

`1M64` = 1MB Flash、文件系统 64KB。对应布局：代码区到 `0xEB000`（`irom0_0_seg` 长度 `0xe9ff0` ≈ 936KB），文件系统 `0xEB000~0xFB000`（正好 64KB，块 4KB），最后 `0xFC000` 放 RF 校准。当前固件 470544 字节，占代码区一半，64KB 的文件系统存两个几百字节的配置文件绰绰有余。Arduino IDE 里对应选 **Generic ESP8266 Module / 1MB (FS:64KB OTA:~470KB)**。

占用（`nodemcuv2` 与 `generic:eesz=1M64` 代码量一致，1MB flash / 80KB RAM）：

| 项 | 用量 |
|---|---|
| RAM（全局） | 33412 / 80192 字节（41%） |
| IRAM | 28755 / 65536（93%，含 32KB cache 预留，属正常） |
| Flash 代码 | 430,952 字节；1M64 布局的实际上限是 958,448（约 936KB），占 45%，bin 470,544 字节 |

注意：`homework.ino` 里的本地取时函数必须叫 `readLocalTime`（原名 `getLocalTime` 会和 ESP8266 core 的 `getLocalTime(tm*, ms)` 二义性冲突）。并口 LCD 的 `LiquidCrystal` 库在 PCB v11 已不再使用。

## 本地联调（真后端，已实测通过）

固件已在主机侧用桩件接**本地 python/v0.46 Flask** 跑过端到端（不是只看编译）：

| 场景 | 结果 |
|---|---|
| 无配置开机 → AP 配网（未保存就刷卡） | `Card seen / save first`，热点不断 |
| 保存 → 刷卡确认 | `Config locked` → 重启 → 连 WiFi |
| 开机拉 required | `30 人 × 2 科 = 60`，`0/60 0%` |
| 1 号刷卡 | `POST update → 200 changed:true` → `sent!` `1/60 1%` |
| 服务端改成只交数学，2 号刷卡 | 科0 `409` → 科1 `200 changed:true` → `sent!` `2/60 3%` |
| 3 号刷卡 | `sent!` `3/60 5%`；服务端 `submitted` 也为 3，库里三人记录正确 |
| 未绑定卡 | `404 UID_NOT_BOUND` → `not registered` |
| 08:10 刷卡 | `time error`，服务端日志无请求 |
| 班级密码填错 → 401 | `Class config bad` → 清班级配置 → 回配网重填 706 → 正常 `sent!` |

仿真器在 `firmware-sim/`，跑真后端的命令写在它的 README 里。

## 依赖的后端接口

| 接口 | 用途 |
|---|---|
| `GET /api/class/{id}/homework/required?date=` | 开机取应交科目、人数、已交条数 |
| `POST /api/class/{id}/homework/update` | 刷卡提交，返回 `changed` 区分首次/重复 |

对应的服务端改动在 `master` 的 `netlify/functions/*` 与 `python/v0.46` 的 `backend/*` 两个分支上，均已实现。

