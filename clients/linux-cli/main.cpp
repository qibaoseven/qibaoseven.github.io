// openstu-cli —— OpenStu 交作业系统的 Linux 命令行客户端
// 用法见 usage() 或 README.md
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include <chrono>
#include <ctime>
#include <thread>
#include <fstream>
#include <sstream>
#include <iostream>
#include <algorithm>
#include <set>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "http.hpp"
#include "json.hpp"
#include "hwitem.hpp"
#include "sha256.h"

using js::Value;

// ============================ 配置 ============================
struct Config {
    std::string server = "https://os-stu.netlify.app";
    std::string classId;
    std::string password;
};

static std::string configPath() {
    const char* home = getenv("HOME");
    return std::string(home ? home : ".") + "/.config/openstu-cli/config.json";
}

static void ensureConfigDir() {
    const char* home = getenv("HOME");
    std::string dir = std::string(home ? home : ".") + "/.config/openstu-cli";
    mkdir(dir.c_str(), 0700);
}

static Config loadConfig() {
    Config c;
    std::ifstream in(configPath());
    if (!in) return c;
    std::stringstream ss; ss << in.rdbuf();
    try {
        Value v = js::parse(ss.str());
        if (!v["server"].asStr().empty())   c.server   = v["server"].asStr();
        if (!v["class_id"].asStr().empty()) c.classId  = v["class_id"].asStr();
        if (!v["password"].asStr().empty()) c.password = v["password"].asStr();
    } catch (...) {}
    if (!c.server.empty() && c.server.back() == '/') c.server.pop_back();
    return c;
}

static void saveConfig(const Config& c) {
    ensureConfigDir();
    std::ofstream out(configPath());
    Value v = Value::obj()
        .set("server", Value::str(c.server))
        .set("class_id", Value::str(c.classId))
        .set("password", Value::str(c.password));
    out << v.dump() << "\n";
}

// ============================ 工具 ============================
static std::string today() {
    time_t t = time(nullptr);
    struct tm lt {};
    localtime_r(&t, &lt);
    char buf[32];
    snprintf(buf, sizeof buf, "%04d-%02d-%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
    return buf;
}

static int daysBetween(const std::string& a, const std::string& b) {
    auto pd = [](const std::string& s) {
        struct tm t {};
        sscanf(s.c_str(), "%d-%d-%d", &t.tm_year, &t.tm_mon, &t.tm_mday);
        t.tm_year -= 1900; t.tm_mon -= 1;
        return mktime(&t);
    };
    return (int)((pd(b) - pd(a)) / 86400);
}

static std::string utf8Pad(const std::string& s, size_t width) {
    // 按“显示宽度”：ASCII 算 1，UTF-8 多字节算 2（粗略够用）
    size_t w = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = s[i];
        if (c < 0x80) w += 1;
        else if ((c & 0xE0) == 0xC0) { w += 2; ++i; }
        else if ((c & 0xF0) == 0xE0) { w += 2; i += 2; }
        else { w += 2; i += 3; }
    }
    std::string r = s;
    while (w < width) { r += ' '; ++w; }
    return r;
}

static void die(const std::string& msg) {
    std::cerr << "错误: " << msg << "\n";
    exit(1);
}

// ============================ 接口 ============================
struct Client {
    Config cfg;

    std::vector<std::pair<std::string, std::string>> headers(bool auth, bool jsonBody) const {
        std::vector<std::pair<std::string, std::string>> h;
        if (jsonBody) h.push_back({"Content-Type", "application/json"});
        h.push_back({"Accept", "application/json"});
        if (auth) {
            if (!cfg.password.empty()) {
                h.push_back({"X-Password", cfg.password});
                h.push_back({"X-Password-Hash", sha::hex256(cfg.password)});
            }
        }
        return h;
    }

    Value get(const std::string& path, bool auth) const {
        auto r = http::request("GET", cfg.server + path, headers(auth, false));
        if (!r.ok()) throw std::runtime_error(httpError(r));
        return js::parse(r.body);
    }

    Value post(const std::string& path, const Value& body, bool auth) const {
        auto r = http::request("POST", cfg.server + path, headers(auth, true), body.dump());
        if (!r.ok()) throw std::runtime_error(httpError(r));
        return js::parse(r.body);
    }

    static std::string httpError(const http::Response& r) {
        std::string msg = "HTTP " + std::to_string(r.code);
        try {
            Value v = js::parse(r.body);
            std::string e = v["error"].asStr();
            if (!e.empty()) msg += " · " + e;
            std::string code = v["code"].asStr();
            if (!code.empty()) msg += " (" + code + ")";
            const Value& req = v["required"];
            if (req.isArr()) {
                msg += " · 今日应交:";
                for (auto& x : req.a) msg += " " + x.fmtNum();
            }
        } catch (...) {}
        return msg;
    }

    Value classes() const { return get("/api/classes", false); }
    Value students() const { return get("/api/class/" + cfg.classId + "/students", true); }
    Value required(const std::string& date) const {
        return get("/api/class/" + cfg.classId + "/homework/required?date=" + (date.empty() ? today() : date), true);
    }
    Value allHomework() const { return get("/api/class/" + cfg.classId + "/homework", true); }
    Value meta() const { return get("/api/class/" + cfg.classId + "/homework/meta", true); }

    // 当天「每人每项」的已交矩阵，项级展示靠它精确置灰
    Value itemMarks(const std::string& date) const {
        return get("/api/class/" + cfg.classId + "/homework/items?date=" + (date.empty() ? today() : date), true);
    }

    // 刷卡登记：一张卡绑死一格「学号 × 科目 × 种类」，只发 uid
    Value submitSwipe(const std::string& uid) const {
        Value b = Value::obj().set("uid", Value::str(uid));
        return post("/api/class/" + cfg.classId + "/homework/update", b, true);
    }

    // 布置作业：按项登记当天应交清单。dayRows 是当天真实数据
    // （后端 /day 整日覆盖写库，不带真实数据会把别人已交的刷掉）
    Value arrange(const std::string& date, const std::vector<hw::Item>& items,
                  int studentCount, int subjectCount, const Value& dayRows) const {
        std::set<int> subjectKeys;
        Value reqItems = Value::arr();
        for (const auto& it : items) {
            subjectKeys.insert(it.subject);
            reqItems.push(it.toJson());
        }
        const int stuCount = studentCount > 0 ? studentCount : 1;
        const int subjCount = subjectCount > 0 ? subjectCount : 1;
        Value dayData = Value::arr();
        for (int i = 0; i <= stuCount; ++i) {          // 0..stuCount，含 0 号哨兵行
            const Value& src = dayRows.at((size_t)i);
            Value row = Value::arr();
            for (int sj = 0; sj < subjCount; ++sj) {
                int v = src.at((size_t)sj).asInt();
                if (subjectKeys.count(sj)) v = 0;      // 布置 = 记为未提交
                row.push(Value::num(v));
            }
            dayData.push(row);
        }
        Value b = Value::obj()
            .set("target_date", Value::str(date))
            .set("day_data", dayData)
            .set("required_items", reqItems);
        return post("/api/class/" + cfg.classId + "/homework/day", b, true);
    }

    Value submit(int studentId, int subjectId, int typeId, const std::string& date) const {
        Value b = Value::obj()
            .set("student_id", Value::num(studentId))
            .set("target_date", Value::str(date.empty() ? today() : date))
            .set("subject_id", Value::num(subjectId));
        if (typeId >= 0) b.set("type_id", Value::num(typeId));
        return post("/api/class/" + cfg.classId + "/homework/update", b, true);
    }
};

#include "classcmd.hpp"
#include "info.hpp"

// ============================ 展示 ============================
static void printProgress(int done, int total) {
    int width = 30;
    int fill = total > 0 ? (int)((long long)done * width / total) : 0;
    std::printf("[");
    for (int i = 0; i < width; ++i) std::printf(i < fill ? "█" : "·");
    std::printf("] %d/%d", done, total);
    if (total > 0) std::printf(" (%.0f%%)", 100.0 * done / total);
    std::printf("\n");
}

static void printRequired(const Value& req) {
    std::printf("日期: %s\n", req["date"].asStr().c_str());
    const Value& names = req["subjectNames"];
    const Value& types = req["types"];
    // 作业按项（科目·种类）来，不是按科目
    const std::vector<hw::Item> items = hw::requiredItemsOf(req);
    if (items.empty()) {
        std::printf("今天没有要交的作业。\n");
        return;
    }
    std::printf("应交作业（%zu 项，下标可用于 submit --item / arrange --items）:\n", items.size());
    for (size_t i = 0; i < items.size(); ++i)
        std::printf("  [%zu] %-20s (%s)\n", i, items[i].label(names, types).c_str(), items[i].key().c_str());
    printProgress(req["submitted"].asInt(), req["total"].asInt());
    if (req["itemsTotal"].asInt() > 0)
        std::printf("按项统计: %d/%d 项\n", req["itemsSubmitted"].asInt(), req["itemsTotal"].asInt());
    std::printf("班级: %s · 学生 %d 人\n", req["class_id"].asStr().c_str(), req["studentCount"].asInt());
}

// 列出 meta 摊平出的全部可选作业项，布置作业前先看这个
static void printAllItems(const Value& meta) {
    const Value& names = meta["subjectNames"];
    const Value& types = meta["types"];
    const std::vector<hw::Item> all = hw::flattenItems(names, types);
    if (all.empty()) { std::printf("还没初始化作业系统。\n"); return; }
    std::printf("全部作业项（共 %zu 项）:\n", all.size());
    for (size_t i = 0; i < all.size(); ++i)
        std::printf("  [%zu] %-20s (%s)\n", i, all[i].label(names, types).c_str(), all[i].key().c_str());
}

static void printRosterWithToday(const Client& c) {
    Value req = c.required("");
    Value st  = c.students();

    const Value& names = st["students"];
    std::vector<std::pair<int, std::string>> roster;
    for (auto& kv : names.o) roster.push_back({atoi(kv.first.c_str()), kv.second.asStr()});
    std::sort(roster.begin(), roster.end());

    // 一列 = 一项作业（科目·种类）
    const std::vector<hw::Item> items = hw::requiredItemsOf(req);
    const Value& types = req["types"];
    const Value im = c.itemMarks(req["date"].asStr());
    const Value& marks = im["marks"];

    std::printf("%-6s %-10s", "学号", "姓名");
    for (size_t i = 0; i < items.size(); ++i)
        std::printf(" %-8s", utf8Pad(items[i].label(req["subjectNames"], types), 8).c_str());
    std::printf("\n");

    int totalDone = 0, totalSlots = 0;
    for (auto& p : roster) {
        std::printf("%-6d %-10s", p.first, utf8Pad(p.second, 10).c_str());
        const Value& row = marks[std::to_string(p.first)];
        for (size_t i = 0; i < items.size(); ++i) {
            const bool done = row.at(i).asBool();
            std::printf(" %-8s", done ? "✓" : "·");
            totalDone += done ? 1 : 0;
            totalSlots += 1;
        }
        std::printf("\n");
    }
    std::printf("\n");
    printProgress(totalDone, totalSlots);
}

// ============================ 命令 ============================
static void usage() {
    std::printf(
        "openstu-cli —— OpenStu 交作业系统命令行客户端\n\n"
        "用法:\n"
        "  openstu-cli config --server URL --class CID --password PASS   写配置\n"
        "  openstu-cli config                                            查看配置\n"
        "  openstu-cli classes                                           列出所有班级\n"
        "  openstu-cli status [--date YYYY-MM-DD]                        今日应交 + 进度\n"
        "  openstu-cli list                                              名册 × 今日科目矩阵\n"
        "  openstu-cli submit <学号> --subject N [--type N] [--date D]    登记已交（按科目）\n"
        "  openstu-cli submit <学号> --item N [--date D]                  登记已交（按项，推荐）\n"
        "  openstu-cli items                                             全部可选作业项（科目·种类）\n"
        "  openstu-cli arrange --items 0,3:1 [--date D]                   布置作业（按项）\n"
        "  openstu-cli arrange --all [--date D]                           布置全部项\n"
        "  openstu-cli swipe <UID>                                        刷卡登记（卡自带学号·科目·种类）\n"
        "  openstu-cli watch [--interval 3]                              持续刷新进度\n"
        "  openstu-cli whoami                                            打印当前配置（不显示密码）\n\n"
        "班级数据 / 分数 / 金币（对应网页端「控制台 / 分数管理 / 金币系统 / 排名」）:\n"
        "  openstu-cli classinfo                                         班级概览（人数/均分/金币/分组/日志数）\n"
        "  openstu-cli scores [--top 10] [--gold]                         分数或金币排行\n"
        "  openstu-cli score <学号> +2 [--reason 说明]                    加/减分（写日志）\n"
        "  openstu-cli gold  <学号> +50 [--reason 说明]                   加/减金币\n"
        "  openstu-cli gacha <学号> [--times 10]                         抽奖（周五 12:00 后开放，160/1600 金币）\n\n"
        "学生历程 / 日志 / 分组（对应「学生历程 / 操作日志 / 分组管理」）:\n"
        "  openstu-cli journal <学号>                                    读历程\n"
        "  openstu-cli journal-add <学号> \"内容\" [--operator 姓名]       追加历程\n"
        "  openstu-cli journal-export                                    导出全班历程纯文本\n"
        "  openstu-cli logs [--n 30]                                      最近操作日志\n"
        "  openstu-cli groups                                            分组与组均分\n\n"
        "作业初始化 / 种类 / 绑卡（对应「作业初始化 / 硬件登记」）:\n"
        "  openstu-cli init --students 51 --subjects 语文,数学 [--start 2026-09-01] [--types \"语文=单元卷,练习册;数学=口算\"]\n"
        "  openstu-cli types                                             已配置的作业种类\n"
        "  openstu-cli uid 12:34:56:78:9A:BC:DE 23 [--subject 0] [--type 1]\n"
        "  openstu-cli uids                                              全班卡号字典\n\n"
        "  职位 / 考试 / 汇报 / 备份 / 账号\n"
        "  openstu-cli positions                                         职位列表与工资\n"
        "  openstu-cli position-add 班长 --salary 5                      添加职位\n"
        "  openstu-cli position-join 班长 23                             登记任职\n"
        "  openstu-cli pay                                               给所有班干发工资（加金币）\n"
        "  openstu-cli exam [学号]                                       考试记录\n"
        "  openstu-cli exam-add 23 数学 期中 92 --full 100               录入考试成绩\n"
        "  openstu-cli report                                            今日汇报状态\n"
        "  openstu-cli backup openstu-backup.json                        导出整班 JSON\n"
        "  openstu-cli restore openstu-backup.json                       导入备份（合并后保存）\n"
        "  openstu-cli account                                           显示服务器/班级/账号\n"
        "  openstu-cli account-name --user root --name 老师                改显示名称\n"
        "  openstu-cli account-pass --user root --old 旧 --new 新 --confirm 新  改密码\n\n"
        "  自动事件（对应网页 autoEvents）\n"
        "  openstu-cli events                                            事件列表\n"
        "  openstu-cli event-add \"每周一加分\" --freq weekly:1 --targets all --change +1\n"
        "  openstu-cli event-run                                         执行到期的活动\n"
        "  openstu-cli event-del 0                                       删除第 0 个\n\n"
        "  金币兑换与分组\n"
        "  openstu-cli exchange 23 s2g 50                                50 学分换金币\n"
        "  openstu-cli exchange 23 g2s 200                               200 金币换学分\n"
        "  openstu-cli group-create 第一组                               建组\n"
        "  openstu-cli group-add 第一组 23                               加人\n"
        "  openstu-cli group-remove 第一组 23                            移人\n\n"
        "  信息页（终端渲染网页内容，带字符图表）\n"
        "  openstu-cli info                                                控制台总览\n"
        "  openstu-cli info score|rank|group|gold|gacha|logs|exam         分数/排名/分组/金币/抽奖/日志/考试\n"
        "  openstu-cli info daily|positions|events|account|backup         汇报/职位/自动事件/账号/备份\n"
        "  openstu-cli info punishment|journal|homework|hardware          惩罚/历程/作业/硬件\n"
        "  也可以写成 openstu-cli rank info（等价于 info rank）\n\n"
        "选项:\n"
        "  --subject 用索引（0 起），也可 --subject-name 语文\n"
        "  --type    作业种类索引（配了种类才有意义）\n"
        "  --item    作业项下标（见 status / items），一项 = 科目 + 种类\n"
        "  --items   布置用的项列表：下标或 科目:种类，逗号分隔；--all 表示全选\n"
        "  --json    机器可读输出\n");
}

static std::map<std::string, std::string> parseFlags(int argc, char** argv, std::vector<std::string>& positional) {
    std::map<std::string, std::string> f;
    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if (a.rfind("--", 0) == 0) {
            std::string key = a.substr(2);
            if (key == "json" || key == "help") { f[key] = "1"; continue; }
            if (i + 1 < argc) f[key] = argv[++i];
        } else positional.push_back(a);
    }
    return f;
}

int main(int argc, char** argv) {
    if (argc < 2) { usage(); return 0; }
    std::string cmd = argv[1];
    if (cmd == "-h" || cmd == "--help" || cmd == "help") { usage(); return 0; }

    Config cfg = loadConfig();

    if (cmd == "config") {
        std::vector<std::string> pos;
        auto f = parseFlags(argc, argv, pos);
        if (f.count("server") || f.count("class") || f.count("password")) {
            if (f.count("server")) cfg.server = f["server"];
            if (f.count("class")) cfg.classId = f["class"];
            if (f.count("password")) cfg.password = f["password"];
            if (!cfg.server.empty() && cfg.server.back() == '/') cfg.server.pop_back();
            saveConfig(cfg);
            std::printf("已保存到 %s\n", configPath().c_str());
        }
        std::printf("server   : %s\nclass_id : %s\npassword : %s\n",
                    cfg.server.c_str(),
                    cfg.classId.empty() ? "(未设置)" : cfg.classId.c_str(),
                    cfg.password.empty() ? "(未设置)" : "(已设置)");
        return 0;
    }

    Client c{cfg};

    try {
        if (cmd == "classes") {
            Value v = c.classes();
            for (auto& x : v.a)
                std::printf("%-28s %-16s %s\n", x["id"].asStr().c_str(), x["name"].asStr().c_str(), x["created_at"].asStr().c_str());
            return 0;
        }

        const bool needCfg = cmd == "status" || cmd == "list" || cmd == "submit" || cmd == "watch" ||
            cmd == "positions" || cmd == "position-add" || cmd == "position-join" || cmd == "pay" ||
            cmd == "exam" || cmd == "exam-add" || cmd == "report" || cmd == "backup" || cmd == "restore" || cmd == "account" || cmd == "account-name" || cmd == "account-pass" ||
            cmd == "events" || cmd == "event-add" || cmd == "event-del" || cmd == "event-run" ||
            cmd == "exchange" || cmd == "group-create" || cmd == "group-add" || cmd == "group-remove" ||
                             cmd == "classinfo" || cmd == "scores" || cmd == "score" || cmd == "gold" ||
                             cmd == "gacha" || cmd == "journal" || cmd == "journal-add" || cmd == "journal-export" ||
                             cmd == "logs" || cmd == "groups" || cmd == "types" || cmd == "init" ||
                             cmd == "uid" || cmd == "uids" || cmd == "items" || cmd == "arrange" || cmd == "swipe";
        if (!cfg.classId.empty() && !cfg.password.empty() && needCfg) {
            // 正常分支
        } else if (needCfg) {
            die("还没配好，先跑: openstu-cli config --server ... --class ... --password ...");
        }

        if (cmd == "whoami") {
            std::printf("server: %s\nclass: %s\npassword: %s\n",
                        cfg.server.c_str(), cfg.classId.c_str(), cfg.password.empty() ? "(空)" : "(已隐藏)");
            return 0;
        }

        if (cmd == "status") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            Value req = c.required(f.count("date") ? f["date"] : "");
            if (f.count("json")) { std::printf("%s\n", req.dump().c_str()); return 0; }
            printRequired(req);
            return 0;
        }

        if (cmd == "list") {
            printRosterWithToday(c);
            return 0;
        }

        // 全部可选作业项（布置前先看这个）
        if (cmd == "items") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            Value meta = c.meta();
            if (f.count("json")) { std::printf("%s\n", meta.dump().c_str()); return 0; }
            printAllItems(meta);
            return 0;
        }

        // 布置作业：按项写当天应交清单
        if (cmd == "arrange") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            const std::string date = f.count("date") ? f["date"] : today();
            Value meta = c.meta();
            const std::vector<hw::Item> all = hw::flattenItems(meta["subjectNames"], meta["types"]);
            if (all.empty()) die("还没初始化作业系统，先跑 openstu-cli init");

            std::vector<hw::Item> picked;
            std::string err;
            const std::string spec = f.count("items") ? f["items"] : (f.count("all") ? "all" : "");
            if (spec.empty())
                die("要用 --items 指定项（下标或 科目:种类，逗号分隔），或 --all 全选。先看 openstu-cli items");
            if (!hw::parseItemList(spec, all, picked, err)) die(err);

            // 后端 /day 整日覆盖写库：先拿当天真实数据，别把别人已交的刷掉
            Value dayRows;
            Value full = c.allHomework();
            const std::string from = full["dateFrom"].asStr();
            if (!from.empty()) {
                const int idx = daysBetween(from, date);
                if (idx >= 0 && idx < (int)full["data"].a.size()) dayRows = full["data"].a[idx];
            }
            Value r = c.arrange(date, picked, meta["studentCount"].asInt(),
                                meta["subjectCount"].asInt(), dayRows);
            if (f.count("json")) { std::printf("%s\n", r.dump().c_str()); return 0; }
            std::printf("✓ 已布置 %s 的作业（%zu 项）\n", date.c_str(), picked.size());
            for (const auto& it : picked)
                std::printf("  · %s\n", it.label(meta["subjectNames"], meta["types"]).c_str());
            return 0;
        }

        // 刷卡登记：只发 uid，服务端按卡绑定的那一格记
        if (cmd == "swipe") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            if (pos.empty()) die("用法: swipe <UID>   例: swipe 12:34:56:78:9A:BC:DE");
            Value r = c.submitSwipe(pos[0]);
            if (f.count("json")) { std::printf("%s\n", r.dump().c_str()); return 0; }
            std::printf("✓ 学号 %d · %s · 科目 %d%s · %s\n",
                        r["student_id"].asInt(), r["target_date"].asStr().c_str(),
                        r["subject_id"].asInt(),
                        r["type_id"].isNum() ? (" · 种类 " + r["type_id"].fmtNum()).c_str() : "",
                        r["changed"].asBool() ? "已登记" : "这一项之前就交过了");
            return 0;
        }

        if (cmd == "submit") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            if (pos.empty()) die("要指定学号: openstu-cli submit 23 --subject 0");
            int sid = atoi(pos[0].c_str());
            if (sid <= 0) die("学号必须是正整数");

            Value req = c.required(f.count("date") ? f["date"] : "");
            const Value& names = req["subjectNames"];

            // --item：直接按「项」登记（项下标见 status / items），一项 = 科目 + 种类
            if (f.count("item")) {
                const std::vector<hw::Item> items = hw::requiredItemsOf(req);
                char* end = nullptr;
                const long idx = strtol(f["item"].c_str(), &end, 10);
                if (end == f["item"].c_str() || *end != '\0' || idx < 0 || idx >= (long)items.size())
                    die("非法的项下标，先看 openstu-cli status");
                const hw::Item& it = items[(size_t)idx];
                Value r = c.submit(sid, it.subject, it.type, f.count("date") ? f["date"] : "");
                std::printf("✓ 学号 %d · %s · %s · %s\n",
                            r["student_id"].asInt(), r["target_date"].asStr().c_str(),
                            it.label(names, req["types"]).c_str(),
                            r["changed"].asBool() ? "已登记" : "原本就已交（未重复计分）");
                return 0;
            }

            int subject = -1;
            if (f.count("subject")) subject = atoi(f["subject"].c_str());
            else if (f.count("subject-name")) {
                std::string want = f["subject-name"];
                for (auto& kv : names.o) if (kv.second.asStr() == want) subject = atoi(kv.first.c_str());
                if (subject < 0) die("找不到科目: " + want);
            }
            if (subject < 0) {
                // 没给科目：今日只有一门就直接用它
                if (req["required"].a.size() == 1) subject = req["required"].a[0].asInt();
                else die("请用 --subject 指定科目索引（或 --subject-name 科目名）");
            }
            int type = f.count("type") ? atoi(f["type"].c_str()) : -1;

            Value r = c.submit(sid, subject, type, f.count("date") ? f["date"] : "");
            std::string nm = names[std::to_string(subject)].asStr();
            std::string subjLabel = nm.empty() ? ("科目" + std::to_string(subject)) : nm;
            std::printf("✓ 学号 %d · %s · %s · %s\n",
                        r["student_id"].asInt(),
                        r["target_date"].asStr().c_str(),
                        subjLabel.c_str(),
                        r["changed"].asBool() ? "已登记" : "原本就已交（未重复计分）");
            return 0;
        }

        if (cmd == "watch") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            int interval = f.count("interval") ? atoi(f["interval"].c_str()) : 3;
            if (interval < 1) interval = 1;
            while (true) {
                std::printf("\033[2J\033[H");  // 清屏
                std::printf("OpenStu · %s · 每 %d 秒刷新（Ctrl-C 退出）\n\n", cfg.classId.c_str(), interval);
                try {
                    printRequired(c.required(""));
                } catch (const std::exception& e) {
                    std::printf("刷新失败: %s\n", e.what());
                }
                std::fflush(stdout);
                std::this_thread::sleep_for(std::chrono::seconds(interval));
            }
        }

        if (cmd == "classinfo") return extra::cmdClassInfo(c);
        if (cmd == "scores") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            int top = f.count("top") ? atoi(f["top"].c_str()) : 0;
            return extra::cmdScores(c, top, f.count("gold") > 0);
        }
        if (cmd == "score") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            if (pos.size() < 2) die("用法: score <学号> <变化，如 +2 / -1.5> [--reason 说明]");
            int sid = atoi(pos[0].c_str());
            double delta = atof(pos[1].c_str());
            return extra::cmdScore(c, sid, delta, f.count("reason") ? f["reason"] : "");
        }
        if (cmd == "gold") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            if (pos.size() < 2) die("用法: gold <学号> <变化> [--reason 说明]");
            return extra::cmdGold(c, atoi(pos[0].c_str()), atof(pos[1].c_str()), f.count("reason") ? f["reason"] : "");
        }
        if (cmd == "gacha") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            if (pos.empty()) die("用法: gacha <学号> [--times 10]");
            return extra::cmdGacha(c, atoi(pos[0].c_str()), f.count("times") ? atoi(f["times"].c_str()) : 1);
        }
        if (cmd == "journal") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            if (pos.empty()) die("用法: journal <学号>");
            return extra::cmdJournal(c, atoi(pos[0].c_str()));
        }
        if (cmd == "journal-add") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            if (pos.size() < 2) die("用法: journal-add <学号> \"内容\" [--operator 李老师]");
            return extra::cmdJournalAdd(c, atoi(pos[0].c_str()), pos[1], f.count("operator") ? f["operator"] : "");
        }
        if (cmd == "journal-export") return extra::cmdJournalExport(c);
        if (cmd == "logs") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            return extra::cmdLogs(c, f.count("n") ? atoi(f["n"].c_str()) : 30);
        }
        if (cmd == "groups") return extra::cmdGroups(c);
        if (cmd == "types") return extra::cmdTypes(c);
        if (cmd == "init") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            int students = f.count("students") ? atoi(f["students"].c_str()) : 0;
            if (students <= 0) die("用法: init --students 51 --subjects 语文,数学 [--start 2026-09-01] [--types 语文=单元卷,练习册]");
            std::vector<std::string> subs;
            if (f.count("subjects")) {
                std::string cur;
                for (char ch : f["subjects"]) {
                    if (ch == ',') { if (!cur.empty()) subs.push_back(cur); cur.clear(); }
                    else cur += ch;
                }
                if (!cur.empty()) subs.push_back(cur);
            }
            if (subs.empty()) die("--subjects 至少要有一个科目，如 语文,数学");
            return extra::cmdInit(c, students, subs, f.count("start") ? f["start"] : "",
                                  f.count("types") ? f["types"] : "");
        }
        if (cmd == "uid") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            if (pos.size() < 2) die("用法: uid <UID> <学号> [--subject 0] [--type 1] [--date YYYY-MM-DD]");
            return extra::cmdBindUid(c, pos[0], atoi(pos[1].c_str()),
                                     f.count("subject") ? atoi(f["subject"].c_str()) : -1,
                                     f.count("type") ? atoi(f["type"].c_str()) : -1,
                                     f.count("date") ? f["date"] : "");
        }
        if (cmd == "uids") return extra::cmdUids(c);
        if (cmd == "positions") return extra::cmdPositions(c);
        if (cmd == "position-add") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            if (pos.empty()) die("用法: position-add 班长 [--salary 5]");
            return extra::cmdPositionAdd(c, pos[0], f.count("salary") ? atof(f["salary"].c_str()) : 5);
        }
        if (cmd == "position-join") {
            std::vector<std::string> pos;
            parseFlags(argc, argv, pos);
            if (pos.size() < 2) die("用法: position-join 班长 23");
            return extra::cmdPositionJoin(c, pos[0], atoi(pos[1].c_str()));
        }
        if (cmd == "pay") return extra::cmdPositionPay(c);
        if (cmd == "exam") {
            std::vector<std::string> pos;
            parseFlags(argc, argv, pos);
            return extra::cmdExam(c, pos.empty() ? "" : pos[0]);
        }
        if (cmd == "exam-add") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            if (pos.size() < 3) die("用法: exam-add 23 数学 期中 92 [--full 100] [--date 2026-11-20]");
            return extra::cmdExamAdd(c, atoi(pos[0].c_str()), pos[1], pos[2],
                                     atof(pos[3].c_str()), f.count("full") ? atof(f["full"].c_str()) : 100,
                                     f.count("date") ? f["date"] : extra::ts().substr(0, 10));
        }
        if (cmd == "report") return extra::cmdReport(c);
        if (cmd == "backup") {
            std::vector<std::string> pos;
            parseFlags(argc, argv, pos);
            return extra::cmdBackup(c, pos.empty() ? "openstu-backup.json" : pos[0]);
        }
        if (cmd == "restore") {
            std::vector<std::string> pos;
            parseFlags(argc, argv, pos);
            if (pos.empty()) die("用法: restore openstu-backup.json");
            return extra::cmdRestore(c, pos[0]);
        }
        if (cmd == "account") return extra::cmdAccount(c);
        if (cmd == "events") return extra::cmdEvents(c);
        if (cmd == "event-add") {
            std::vector<std::string> pos;
            auto f = parseFlags(argc, argv, pos);
            if (pos.empty()) die("用法: event-add \"每周一加分\" --freq weekly:1 --targets all --change +1 [--reason 理由]");
            return extra::cmdEventAdd(c, pos[0], f.count("freq") ? f["freq"] : "daily",
                                      f.count("targets") ? f["targets"] : "all",
                                       f.count("change") ? atof(f["change"].c_str()) : 1.0,
                                      f.count("reason") ? f["reason"] : "");
        }
        if (cmd == "event-del") {
            std::vector<std::string> pos;
            parseFlags(argc, argv, pos);
            if (pos.empty()) die("用法: event-del 0");
            return extra::cmdEventDel(c, atoi(pos[0].c_str()));
        }
        if (cmd == "event-run") return extra::cmdEventRun(c);
        if (cmd == "exchange") {
            std::vector<std::string> pos;
            parseFlags(argc, argv, pos);
            if (pos.size() < 3) die("用法: exchange 23 s2g 50   或   exchange 23 g2s 200");
            return extra::cmdExchange(c, atoi(pos[0].c_str()), pos[1].c_str(), atof(pos[2].c_str()));
        }
        if (cmd == "group-create") {
            std::vector<std::string> pos; parseFlags(argc, argv, pos);
            if (pos.empty()) die("用法: group-create 第一组");
            return extra::cmdGroupCreate(c, pos[0]);
        }
        if (cmd == "group-add") {
            std::vector<std::string> pos; parseFlags(argc, argv, pos);
            if (pos.size() < 2) die("用法: group-add 第一组 23");
            return extra::cmdGroupAdd(c, pos[0], atoi(pos[1].c_str()));
        }
        if (cmd == "group-remove") {
            std::vector<std::string> pos; parseFlags(argc, argv, pos);
            if (pos.size() < 2) die("用法: group-remove 第一组 23");
            return extra::cmdGroupRemove(c, pos[0], atoi(pos[1].c_str()));
        }




        usage();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "错误: " << e.what() << "\n";
        return 1;
    }
}
