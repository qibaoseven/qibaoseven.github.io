// 作业按「项」= 科目 + 种类。七个客户端同一口径，这里是 CLI 侧的共用工具。
// type < 0 表示这一科没配种类，整科算一项。
#pragma once
#include <string>
#include <vector>
#include <set>
#include <algorithm>
#include "json.hpp"

namespace hw {

struct Item {
    int subject = 0;
    int type = -1;

    bool operator==(const Item& o) const { return subject == o.subject && type == o.type; }
    bool operator<(const Item& o) const {
        if (subject != o.subject) return subject < o.subject;
        return type < o.type;
    }

    // 选项键形如 "3:0"，没种类时是 "3:"，和网页端一致
    std::string key() const {
        return type < 0 ? (std::to_string(subject) + ":")
                        : (std::to_string(subject) + ":" + std::to_string(type));
    }

    std::string label(const js::Value& names, const js::Value& types) const {
        std::string sn = names[std::to_string(subject)].asStr();
        if (sn.empty()) sn = "科目" + std::to_string(subject);
        if (type < 0) return sn;
        const js::Value& list = types[std::to_string(subject)];
        std::string tn = (list.isArr() && type < (int)list.a.size())
                             ? list.a[type].asStr()
                             : ("种类" + std::to_string(type));
        return sn + " · " + tn;
    }

    js::Value toJson() const {
        js::Value v = js::Value::arr();
        v.push(js::Value::num(subject));
        if (type < 0) v.push(js::Value());   // null = 整科
        else v.push(js::Value::num(type));
        return v;
    }

    static bool fromKey(const std::string& key, Item& out) {
        const size_t pos = key.find(':');
        const std::string sPart = (pos == std::string::npos) ? key : key.substr(0, pos);
        if (sPart.empty()) return false;
        char* end = nullptr;
        const long s = strtol(sPart.c_str(), &end, 10);
        if (end == sPart.c_str() || *end != '\0' || s < 0) return false;
        if (pos == std::string::npos || pos + 1 >= key.size()) {
            out = Item{(int)s, -1};
            return true;
        }
        const std::string tPart = key.substr(pos + 1);
        const long t = strtol(tPart.c_str(), &end, 10);
        if (end == tPart.c_str() || *end != '\0' || t < 0) return false;
        out = Item{(int)s, (int)t};
        return true;
    }
};

// 后端 items 兼容 number / [s,t] / {s,t} 三种写法
inline std::vector<Item> parseItems(const js::Value& raw) {
    std::vector<Item> out;
    if (!raw.isArr()) return out;
    for (const auto& v : raw.a) {
        if (v.isNum()) { out.push_back(Item{v.asInt(), -1}); continue; }
        if (v.isArr() && !v.a.empty()) {
            const int s = v.a[0].asInt();
            if (s < 0) continue;
            const int t = (v.a.size() > 1 && v.a[1].isNum()) ? v.a[1].asInt() : -1;
            out.push_back(Item{s, t});
            continue;
        }
        if (v.isObj()) {
            const js::Value& sv = v.o.count("s") ? v["s"] : v["subject"];
            if (!sv.isNum()) continue;
            const int s = sv.asInt();
            if (s < 0) continue;
            const js::Value& tv = v.o.count("t") ? v["t"] : v["type"];
            const int t = tv.isNum() ? tv.asInt() : -1;
            out.push_back(Item{s, t});
        }
    }
    return out;
}

// 把科目和种类摊平成一项一项，供布置时挑选
inline std::vector<Item> flattenItems(const js::Value& names, const js::Value& types) {
    std::vector<Item> out;
    std::vector<int> keys;
    for (const auto& kv : names.o) keys.push_back(atoi(kv.first.c_str()));
    std::sort(keys.begin(), keys.end());
    for (int s : keys) {
        const js::Value& list = types[std::to_string(s)];
        if (!list.isArr() || list.a.empty()) out.push_back(Item{s, -1});
        else for (int i = 0; i < (int)list.a.size(); ++i) out.push_back(Item{s, i});
    }
    return out;
}

// 有种类配置时按项显示，否则退回科目
inline std::vector<Item> requiredItemsOf(const js::Value& required) {
    const std::vector<Item> items = parseItems(required["items"]);
    if (!items.empty()) return items;
    std::vector<Item> out;
    for (const auto& v : required["required"].a) out.push_back(Item{v.asInt(), -1});
    return out;
}

// 逗号分隔的项键串："0:0,1,3:2"；"all" 表示全选
inline bool parseItemList(const std::string& text, const std::vector<Item>& all,
                          std::vector<Item>& out, std::string& err) {
    if (text == "all" || text == "*") { out = all; return true; }
    std::set<Item> seen;
    size_t start = 0;
    while (start <= text.size()) {
        size_t comma = text.find(',', start);
        const std::string token = text.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        if (!token.empty()) {
            // 纯数字当成「项下标」，带冒号的当成「科目:种类」
            Item it;
            if (token.find(':') != std::string::npos) {
                if (!Item::fromKey(token, it)) { err = "非法的项: " + token; return false; }
            } else {
                char* end = nullptr;
                const long idx = strtol(token.c_str(), &end, 10);
                if (end == token.c_str() || *end != '\0' || idx < 0 || idx >= (long)all.size()) {
                    err = "非法的项下标: " + token;
                    return false;
                }
                it = all[(size_t)idx];
            }
            if (seen.insert(it).second) out.push_back(it);
        }
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    if (out.empty()) { err = "请至少选择一项作业"; return false; }
    return true;
}

}  // namespace hw