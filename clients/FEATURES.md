# 功能对齐清单（网页端 → 各原生端）

网页端（`js/pages/`）目前有 17 个功能页。这份清单把每一页对应到原生端的落地情况与接口，
作为后续逐轮补齐的依据。**别按"有没有写"理解，按"验证状态"理解**：CLI 与 Qt/KDE 两端是真编译过的，Android/Swift/鸿蒙三端代码已写但没有本地工具链（无 Android SDK / 无 Xcode / 无 DevEco），标 🟡。

## 网页端功能盘点

| # | 页面 | 主要能力 | 关键接口 |
|---|---|---|---|
| 1 | `dashboard` 控制台 | 班级概览、今日状态、快捷入口 | `/classes`、`/class/{id}/homework/required` |
| 2 | `myScore` 我的分数 | 个人分数/明细 | `/class/{id}` 的 scores 结构 |
| 3 | `score` 分数管理 | 全班加减分、批量 | `POST /class/{id}` |
| 4 | `group` 分组管理 | 建组、调配成员 | 班级数据的 groups |
| 5 | `rank` 排名管理 | 分数/金币排行榜 | 班级数据 + 计算前端 |
| 6 | `dailyReport` 每日汇报 | 每日汇总文本 | 班级数据 + 前端生成 |
| 7 | `gold` 金币系统 | 加减金币、流水 | 班级数据的 coins |
| 8 | `gacha` 抽奖 | 消耗金币抽卡 | 班级数据 + 前端随机 |
| 9 | `logs` 操作日志 | 查看写操作记录 | 班级数据的 logs |
| 10 | `backup` 数据备份 | 导出/导入 JSON | `/class/{id}/homework/raw`、JsonBin |
| 11 | `autoEvents` 自动事件 | 定时/条件触发减分 | 前端定时 + `POST /class/{id}` |
| 12 | `account` 账号管理 | 改密码、权限 | 班级数据 permissions |
| 13 | `positions` 职位系统 | 职位分配 | 班级数据 positions |
| 14 | `homework` 作业提交 | 初始化、种类、今日、登记 | `/homework/*`、`/uuids/add` |
| 15 | `hardware` 硬件登记 | 串口读 UID、批量绑定、**自动刷录固件** | `/uuids/add` |
| 16 | `journal` 学生历程 | 纯文本追加/导出 | `/class/{id}/journal*` |
| 17 | `exam` 考试分数 | 录入与分析 | 班级数据 exams |

## 各端落地情况

图例：✅ 已有且可用 ｜ 🟡 可编译但未验证 ｜ ⛔ 端上物理不支持 ｜ ⬜ 尚未实现（下一阶段）

| 功能 | 网页 | CLI (C++/Python) | Windows/KDE (Qt6) | Android | Swift(iOS/macOS/tvOS/watchOS/visionOS) | 鸿蒙 |
|---|---|---|---|---|---|---|
| 连接班级/鉴权 | ✅ | ✅ | ✅ | 🟡 | 🟡 | 🟡 |
| 今日应交 + 进度 | ✅ | ✅ | ✅ | 🟡 | 🟡 | 🟡 |
| 名册 × 科目矩阵 | ✅ | ✅ | ✅ | 🟡 | 🟡 | 🟡 |
| 交作业登记 | ✅ | ✅ | ✅ | 🟡 | 🟡 | 🟡 |
| 设备管理：手动填 UID | ✅ | ✅（uid） | ✅ | 🟡 | 🟡 | 🟡 |
| 设备管理：串口看 UID | ✅ | ⛔ | ⛔ | ⛔ | ⛔（macOS 例外） | ⛔ |
| 设备管理：自动刷录 | ✅ | ⛔ | ⛔ | ⛔（给 Termux 脚本兜底） | ⛔ | ⛔ |
| 作业初始化向导（含科目/种类增删） | ✅ | ✅（init --types） | ✅（可填种类） | 🟡 | 🟡 | 🟡 |
| 作业种类（type_id） | ✅ | ✅ | ✅ | 🟡 | 🟡 | 🟡 |
| 我的分数 / 分数管理 | ✅ | ✅ | ✅ | 🟡 | 🟡 | 🟡 |
| 金币 / 抽奖（含兑换与汇率） | ✅ | ✅（exchange） | ✅ | 🟡 | 🟡 | 🟡 |
| 抽奖记录 / 奖励池预览 | ✅ | ✅（gacha 记录） | ✅ | 🟡 | 🟡 | 🟡 |
| 惩罚管理（抽取 / 完成 / 惩罚池） | ✅ | ✅（punish） | ✅ | 🟡 | 🟡 | 🟡 |
| 排名（个人 / 分组 / 组内 / 分数分布） | ✅ | ✅（info rank） | ✅ | 🟡 | 🟡 | 🟡 |
| 学生历程 | ✅ | ✅ | ✅ | 🟡 | 🟡 | 🟡 |
| 排名 / 分组 / 日志 | ✅ | ✅ | ✅ | 🟡 | 🟡 | 🟡 |
| 备份导出 / 导入 | ✅ | ✅（backup / restore） | ✅ | 🟡 | 🟡 | 🟡 |
| 账号：显示名 / 改密码 | ✅ | ✅（account-name / account-pass） | ✅ | 🟡 | 🟡 | 🟡 |
| 备份 / 职位 / 考试 / 每日汇报 / 账号 | ✅ | ✅ | ✅ | 🟡 | 🟡 | 🟡 |

> 说明：Android / Swift / 鸿蒙三端本轮新增代码同样没有本地工具链可编译，仍按 🟡 记；
> Qt6 本轮改动（排名页、初始化填种类、账号改名改密）在本机没有 Qt6 开发库，未做本地编译验证。
> 已在本机编译通过的只有 C++ CLI（`make`）与 Python CLI（`py_compile`），并对 Python 的
> `restore` / `punish` 做了离线逻辑测试。

## 为什么刷录/串口只留在网页端

| 端 | 能否读 Web Serial / 原生串口 | 结论 |
|---|---|---|
| 桌面 Chrome / Edge | ✅ Web Serial + WebUSB | 网页端用 **esp-web-tools**（Espressif 官方）一键刷；已接 Release 里的 `hw-latest` 资产 |
| Linux CLI / Qt 桌面 | ✅ 有 `/dev/ttyUSB*`，能直接调 `esptool.py` | 未接 UI，但命令行天然可用 |
| Android | ❌ Chrome for Android 没有 Web Serial；原生要自研 USB-Serial + esptool 协议 | 端上提示"无法刷录"，给 Termux 脚本兜底（`clients/android/tools/flash-termux.sh`） |
| iOS / iPadOS | ❌ 系统不开放 USB 串口 | 明确写"无法使用" |
| 鸿蒙 / tvOS / watchOS / visionOS | ❌ 无串口栈 | 明确写"无法使用" |

## 后续补齐顺序（建议）

- **P0**（一次做完）：Android / 鸿蒙 / Swift 四端补 初始化向导、作业种类、学生历程 —— 这三块和"交作业"强相关，老师日常就要用
- **P1**：分数 / 金币 / 抽奖 / 排名 —— 都是「读班级数据 + 改一个数值」，结构简单，可复制同一套页面骨架
- **P2**：日志 / 备份 / 职位 / 考试 / 每日汇报 / 自动事件 —— 低频甚至管理员专用，放最后；部分（备份、自动事件）建议仍只在网页端做

每加一页都要同步：
1. 该端 `Api` 层加对应方法（四套后端的路径一致）
2. 权限：网页版每个页面有 `permission` 字段（如"分数管理"），客户端要把当前用户角色一起拉下来再决定显不显示
3. 写操作一律二次确认（现有 UI 都遵循这个习惯）
