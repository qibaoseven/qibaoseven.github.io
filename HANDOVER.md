# OpenStu 多端客户端 交接文档

> 本文件放在 master 分支根目录，供接手者快速了解「网页端之外的所有客户端」做到哪一步、还差什么、怎么编译、有哪些坑。

## 1. 目标

把 OpenStu（班级交作业 / 积分系统）的**所有非网页端客户端**做到与网页端：

- 功能对齐（每个页面、每个按钮、每个写操作）；
- 使用逻辑一致（数据流都是「GET 整班 → 本地改 → POST 覆盖」）；
- 内容相同（字段、统计口径、日志文案、兑换率等都读同一份数据，不另造）；
- 样式基本一致（允许因设备屏幕/终端能力造成的布局差异）。

网页端是唯一标准，判断依据永远是 `js/pages/*.js`、`js/data.js`、`js/utils.js`。

## 2. 仓库与分支

| 分支 | 工作树 | 内容 |
|---|---|---|
| `master` | `/tmp/wt-web` | 网页端 + 本文档 |
| `native-clients` | `/tmp/wt-clients` | CLI(Python/C++)、Android、Swift、鸿蒙、Qt/KDE、CI |
| `arduino-hardware-code` | `/tmp/wt-hw` | ESP8266 固件 |

远端别名 `qibaoseven-gh`，仓库 `qibaoseven/qibaoseven.github.io`。

> 注：`/tmp/` 下的工作树是临时目录，重启后可能消失，用 `git worktree add` 重新挂即可，代码都在远端分支上。

## 3. 目录结构（native-clients 分支）

```
clients/
├── README.md                 六端总览 + CI 说明
├── FEATURES.md               页面 × 端 功能矩阵（权威进度表）
├── linux-cli/                C++ CLI（main.cpp / classcmd.hpp / info.hpp / json.hpp / http.hpp / sha256.h / Makefile）
├── python-cli/               Python CLI（openstu.py，纯标准库）
├── android/                  Kotlin + Compose（Ui.kt / MorePages.kt / Api.kt / DevicePage.kt）
├── swift/                    xcodegen 工程，Shared/ 一份代码供 iOS/macOS/tvOS/watchOS/visionOS
│   ├── Shared/{ApiClient,AppModel,DeviceView,SettingsView,MoreView,MacSerial}.swift
│   └── project.yml
├── harmony/                  ArkTS（model/Api.ets、model/Store.ets、pages/Index.ets、pages/MoreSheet.ets）
├── common-cpp/               Qt/KDE 共用（OpenStuApi、OpenStuWindow、OpenStuMoreDialog）
├── qt-windows/               Qt6 前端
└── linux-kde/                KF6 前端（找不到 KF6 自动降级纯 Qt）
.github/workflows/build-native.yml   CI
```

## 4. 各端编译方法

**C++ CLI**

```bash
cd clients/linux-cli && make          # 产物 openstu-cli，无第三方依赖
```

**Python CLI**

```bash
python3 clients/python-cli/openstu.py help
# 配置：~/.config/openstu-cli/config.json（Windows 为 %APPDATA%\openstu-cli\config.json）
```

**Android**

```bash
cd clients/android && ./gradlew assembleDebug   # 无 wrapper，CI 用 gradle-version 8.7
```

**Swift**

```bash
cd clients/swift && xcodegen generate
xcodebuild -project OpenStu.xcodeproj -scheme OpenStuIOS -destination 'generic/platform=iOS' build
```

部署目标：iOS 16 / macOS 13 / tvOS 17 / watchOS 10 / visionOS 1.0。

**鸿蒙**

需要 DevEco Studio（或 commandline-tools）：
`hvigorw assembleHap --mode module -p product=default -p buildMode=debug`

**Qt / KDE**

```bash
cmake -S clients/qt-windows -B /tmp/qbuild && cmake --build /tmp/qbuild -j4
cmake -S clients/linux-kde  -B /tmp/kbuild && cmake --build /tmp/kbuild -j4
```

`common-cpp` 路径在 CMake 里必须是 `${CMAKE_CURRENT_SOURCE_DIR}/../common-cpp`；`OPENSTU_WITH_KDE` 探测失败会降级纯 Qt，两套都能编。

## 5. CI（`.github/workflows/build-native.yml`）

job：`cli` / `python-cli` / `qt` / `android` / `swift-macos` / `swift-ios` / `harmony` / `release`。

- `release` 依赖 cli+python-cli+qt+android+swift-macos，产物挂 `native-latest`。
- `swift-ios` 只做编译验证（`CODE_SIGNING_ALLOWED=NO` 出的是未签名 .app，装不上真机）。要出 .ipa 必须在 Secrets 配开发者证书 `.p12`、描述文件 `.mobileprovision`、Team ID。
- `harmony` 是 `continue-on-error: true`：先装 `@ohos/hvigor`（华为 npm 源 `https://repo.harmonyos.com/npm/`），再尝试下载 command-line-tools。**HarmonyOS SDK 在华为开发者站，要登录同意协议，公开 runner 拉不到**；要真编就配 Secret `HOS_CLI_URL` 指向可直链的 zip，或用预装 DevEco 的自托管 runner。
- Android 相关的坑（都已在 workflow 里绕过）：`setup-android` 不可用 → 用 runner 预装 SDK；`macos-14` 会被 cancel → 用 `macos-latest`；debug keystore 不可写 → 建 `$HOME/.android`、`$HOME/.config/.android` 并 chmod，设 `ANDROID_USER_HOME`（**不要**设 `ANDROID_SDK_HOME`，会让 AGP 崩）；Gradle 9.9 与 AGP 8.5 不兼容 → 固定 `gradle-version: "8.7"`。

## 6. 功能矩阵（第二轮补全后）

图例：✅ 与网页逻辑一致（含本轮补全）；🟡 只读/部分；❌ 无

| 页面 | CLI | Qt/KDE | Android | Swift | 鸿蒙 |
|---|---|---|---|---|---|
| 控制台 | ✅ info | ✅ | 🟡 | 🟡 | 🟡 |
| 我的分数 | ✅ | 🟡 | 🟡 | 🟡 | 🟡 |
| 分数管理 | ✅ | ✅ | ✅ | ✅ | ✅ |
| 分组 | ✅ | ✅ | ✅ | ✅ | ✅ |
| 排名（组榜 + 分布） | ✅ info rank | ✅ 排名页 | ✅ | ✅ | ✅ |
| 每日汇报 | ✅ | ✅ | ✅ | ✅ | ✅ |
| 金币（含兑换/汇率/流水） | ✅ exchange | ✅ 兑换 | ✅ | ✅ | ✅ |
| 抽奖（含记录/奖励池） | ✅ | ✅ | ✅ | ✅ | ✅ |
| 日志 | ✅ | ✅ 筛选 | ✅ 筛选 | ✅ 筛选 | ✅ 筛选 |
| 备份（导出 + 导入） | ✅ restore | ✅ 导入 | ✅ | ✅ | ✅ |
| 账号（改名 / 改密） | ✅ | ✅ | ✅ | ✅ | ✅ |
| 职位 | ✅ | ✅ | 🟡 | 🟡 | 🟡 |
| 作业（初始化 + 科目/种类增删） | ✅ init --types | ✅ | ✅ | ✅ | ✅ |
| 硬件 | ✅ | ✅ | ✅ | ✅ macOS 串口 | ✅ |
| 历程 | ✅ 全班 | ✅ | ✅ | ✅ | ✅ |
| 考试 | ✅ | ✅ | ✅ | ✅ | 🟡 |
| 惩罚（抽/完成/池） | ✅ punish | ✅ | ✅ | ✅ | ✅ |
| 自动事件 | ✅ | ✅ | ✅ | ✅ | 🟡 |
| 选班 | ✅ | ✅ | ✅ | ✅ | ✅ |

> 本轮把原第 7 节的 7 类缺口全部补齐（见下）。C++ CLI 与 Python CLI 已在本机编译/语法验证并做了离线逻辑测试；
> Qt6、Android、Swift、鸿蒙四端本轮改动因本机没有对应工具链（Qt6 dev / Android SDK / Xcode / DevEco），
> **代码已写但没有本地编译**，上表按「逻辑已对齐」记 ✅，编译验证仍需在各自环境跑一遍。

## 7. 本轮补全记录与剩余验证

已完成（对应原 7 类缺口）：

1. **惩罚管理**：Android `MoreViewModel.drawPunishment/completePunishment` + `PunishmentPanel`；Swift `MoreStore` 同名方法 + `PunishmentPage`；鸿蒙 `ClassApi.drawPunishment/completePunishment` + 「惩罚」tab；CLI 新增 `punish`（`--student` 抽、`--complete ID` 完成）。算法与网页一致：`<100` 分才能抽、按 `probability` 权重抽、`time[0]` 为 `Nd` 则按天否则 1 小时、成功/失败金币 = `score[i] * 10`。
2. **金币兑换/历史**：三端补兑换 UI（学分↔金币，读 `exchangeRate`，每次兑换后 0.95~1.05 抖动并写 `last_updated`）；抽奖记录与奖励池预览见第 7 条。
3. **账号改名/改密**：五端齐。密码统一写 `hashed:<sha256>`，校验兼容旧明文。CLI 用 `account-name` / `account-pass`；Qt 在「其它」页加表单。
4. **作业科目/种类增删**：初始化接口补 `types` 字段（`{科目索引: [种类名]}`）。Android 可增删科目并逐科填种类；Swift 同；鸿蒙用「每行 科目=种类1,种类2」文本；Qt 初始化页加一行 `科目=种类1,种类2;...`；CLI `init --types`。
5. **备份导入**：Android/Swift/鸿蒙补「粘贴 JSON → 合并 → 整包保存」，兼容 `{data:{...}}`，日志按 `timestamp` 倒序合并并截 2000；CLI 新增 `restore`（Python/C++）。
6. **排名组榜 + 分数分布**：Qt 新增「排名」页（个人 TOP20 / 分组均分 / 组内 / 9 档分布）；Android `RankPanel`、Swift `RankPage`、鸿蒙 `rankLines` 同口径。
7. **抽奖记录 / 奖励池预览**：三端在金币页补 logs 过滤（`抽奖消耗` / `十连抽消耗`）与 `rewards` 列表（含 `hidden_rewards`）。

剩余（需要在各自环境验证/收尾）：

- [ ] Android：`./gradlew assembleDebug`（本机无 Android SDK/Gradle）。
- [ ] Swift：`xcodegen generate && xcodebuild`（本机无 Xcode）。
- [ ] 鸿蒙：DevEco 构建（本机无 SDK，且 CI 编不起来）。
- [ ] Qt6：`cmake -S clients -B build && cmake --build build`（本机缺 Qt6 开发库）。
- [ ] 真机回归：惩罚/兑换/改密三条写路径都要在真实班级数据上跑一遍（都是整包 POST，写坏会覆盖整班）。
## 8. 关键数据与接口

- 鉴权：`X-Password` + `X-Password-Hash`（sha256 hex）。
- `GET /api/class/{id}` → `{data:{...}}`；`POST /api/class/{id}` 覆盖整包。
- `/api/class/{id}/uuids`（读）、`/uuids/add`（绑定，`{uid, student_id}`）。
- `/api/class/{id}/homework/meta|init|status|required|update|day|raw`
- `/api/class/{id}/journal/{sid}`、`/journals?ids=`、`/journal`（POST 追加）。
- 数据键：`scores`（`[姓名,分]` 或 `{name,score}`）、`gold{sid:{amount}}`、`logs`（unshift 截 2000）、`groups{组名:[学号]}`、`exchangeRate`、`rewards`/`hidden_rewards`/`gachaHistory`、`positions`、`examScores{sid:[{id,date,name,score,full,subject}]}`、`dailyReport{日期:{allReported,lastReportTime}}`、`autoEvents`。

## 9. 已知坑

- **自动事件**必须照 `js/data.js` 的 `runAutoEvents()`：daily 每天；weekly 比 `dayOfWeek`（0=周日）；monthly 比 `date`；`lastRun[今天]` 为真就跳过；`targets` 解析 `all`/`group:组名`/学号；写完打点并整包保存。
- **iOS 不能串口**：Apple 不开放 USB 串口给第三方 App，端内只能手填 UID。**macOS 例外**：`/dev/cu.*` 可用，`Shared/MacSerial.swift` 已实现枚举、连接、按 `UID:` 前缀解析、发命令。
- **Android 不能刷固件**：没有维护中的原生 esptool 库，Chrome for Android 也没有 Web Serial。刷固件走网页端（esp-web-tools + `firmware-manifest.json`）。
- **GitHub API 对本机出口 IP 常 429**，`gh` 未登录，CI 状态多半靠用户贴日志。
- 本地能验证的只有 C++ CLI、Python CLI、Qt；Android/Swift/鸿蒙改动只能靠 CI 或用户设备验证。

## 10. 固件（arduino-hardware-code 分支）

- 芯片 1MB Flash → `fqbn esp8266:esp8266:generic:eesz=1M64`。
- 引脚：RC522 RST=D0/GPIO16、SS=D8/GPIO15、SCK=D5、MISO=D6、MOSI=D7、IRQ 不接；1602 SDA=D2/SCL=D1，地址 0x27/0x3F 自动探测。
- 配网页含「服务器地址」输入框（`%SERVER%`），存 `/server.txt`，运行时用 `serverHost`，不再写死。
- CI 一次编 `-Os/-O2/-O3` 三档，挂同一个 `hw-latest` Release；网页 `firmware-manifest.json` 指向 `openstu-v0.47-1M64-os.bin`。
- 上电 3 秒内板载 LED（GPIO2）每 60ms 爆闪提示可刷卡进入读卡模式。

## 11. 接手第一件事

1. `git worktree add /tmp/wt-clients native-clients`
2. `cd clients/linux-cli && make` 确认基线可编。
3. 打开 `clients/FEATURES.md` 与第 6 节矩阵，从「第 7 节第 1 条 惩罚管理」开始补，每补一端就更新 `FEATURES.md`。
4. 每端改完必须本地编译（能编的）或推上去看 CI，别只凭读代码判断。

---

有任何和本文件不一致的地方，以代码和 `js/pages/*.js` 为准；发现偏差请直接改本文件。
