// ========================================
// OpenStu v0.46 (C++) · API 与业务逻辑
// 与 python/v0.46 的 backend/*.py 行为对齐
// ========================================
#pragma once
#include <string>
#include <vector>
#include <map>
#include <optional>
#include <cmath>
#include <chrono>
#include <ctime>
#include <random>
#include <algorithm>

#include "third_party/json.hpp"
#include "src/crypto.h"
#include "src/store.h"
#include "src/http.h"
#include "src/template_text.h"

namespace osc {

using nlohmann::json;

// ========================================
// 通用工具
// ========================================
struct AppState {
  std::string dataRoot;
};

inline std::string randomBytes(size_t n, std::vector<uint8_t>& out) {
  out.resize(n);
  std::random_device rd;
  for (size_t i = 0; i < n; ++i) out[i] = (uint8_t)(rd() & 0xFF);
  return std::string();
}

inline Response jsonResponse(const json& payload, int status = 200) {
  Response r;
  r.status = status;
  r.contentType = "application/json; charset=utf-8";
  r.body = payload.dump(-1, ' ', false, json::error_handler_t::replace);
  return r;
}

inline Response jsonError(const std::string& msg, int status = 400,
                          const std::string& code = "") {
  json j;
  j["error"] = msg;
  if (!code.empty()) j["code"] = code;
  return jsonResponse(j, status);
}

inline Response textResponse(const std::string& body, int status = 200,
                             const std::string& type = "text/markdown; charset=utf-8") {
  Response r;
  r.status = status;
  r.contentType = type;
  r.body = body;
  return r;
}

// ========================================
// 日期（只用年月日，无时区歧义）
// ========================================
struct Date {
  int y = 1970, m = 1, d = 1;
  bool operator==(const Date& o) const { return y == o.y && m == o.m && d == o.d; }
};

inline long daysFromCivil(int y, int m, int d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return (long)era * 146097L + (long)doe - 719468L;
}

inline Date civilFromDays(long z) {
  z += 719468;
  const long era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = (unsigned)(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const long y = (long)yoe + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  const unsigned d = doy - (153 * mp + 2) / 5 + 1;
  const unsigned m = mp + (mp < 10 ? 3 : -9);
  return Date{(int)(y + (m <= 2)), (int)m, (int)d};
}

inline Date todayLocal() {
  time_t now = time(nullptr);
  struct tm lt;
#ifdef _WIN32
  localtime_s(&lt, &now);
#else
  localtime_r(&now, &lt);
#endif
  return Date{lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday};
}

inline Date addDays(const Date& d, int n) { return civilFromDays(daysFromCivil(d.y, d.m, d.d) + n); }
inline int daysBetween(const Date& a, const Date& b) {
  return (int)(daysFromCivil(a.y, a.m, a.d) - daysFromCivil(b.y, b.m, b.d));
}

inline std::string isoDate(const Date& d) {
  char b[16];
  snprintf(b, sizeof(b), "%04d-%02d-%02d", d.y, d.m, d.d);
  return b;
}

inline bool parseDate(const std::string& text, Date& out) {
  if (text.size() < 10) return false;
  int y, m, d;
  if (sscanf(text.c_str(), "%4d-%2d-%2d", &y, &m, &d) == 3 ||
      sscanf(text.c_str(), "%4d/%2d/%2d", &y, &m, &d) == 3) {
    if (m < 1 || m > 12 || d < 1 || d > 31) return false;
    out = Date{y, m, d};
    return true;
  }
  return false;
}

// 上海时间戳，形如 2026/11/25 07:05:03（月日不补零）
inline std::string nowStamp() {
  time_t now = time(nullptr) + 8 * 3600;
  struct tm g;
#ifdef _WIN32
  gmtime_s(&g, &now);
#else
  gmtime_r(&now, &g);
#endif
  char b[32];
  snprintf(b, sizeof(b), "%d/%d/%d %02d:%02d:%02d",
           g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec);
  return b;
}

// ========================================
// 加密：与 Python 的 JSON: 前缀 + AES-256-GCM 完全一致
// ========================================
inline std::string encryptJson(const json& data, const std::string& password) {
  std::vector<uint8_t> key = deriveKey(password);
  std::string plain = "JSON:" + data.dump(-1, ' ', false, json::error_handler_t::replace);
  std::vector<uint8_t> pt(plain.begin(), plain.end());
  std::vector<uint8_t> iv;
  randomBytes(12, iv);
  return AesGcm().encrypt(key, iv, pt);
}

inline bool decryptJson(const std::string& b64, const std::string& password, json& out) {
  std::vector<uint8_t> key = deriveKey(password);
  std::vector<uint8_t> plain;
  AesGcm gcm;
  if (!gcm.decrypt(key, b64, plain)) return false;
  std::string text(plain.begin(), plain.end());
  if (text.rfind("JSON:", 0) != 0) return false;
  try {
    out = json::parse(text.substr(5));
  } catch (...) {
    return false;
  }
  return true;
}

// ========================================
// 作业数据：位打包二进制（与 Python 魔数/布局一致）
// ========================================
inline constexpr const char* HW_MAGIC = "HWSF";
const int HW_HEADER = 11;

using HwData = std::vector<std::vector<std::vector<int>>>;   // [天][学生][学科]

inline bool hwSave(LocalStore& store, const HwData& data, const std::string& password) {
  if (data.empty()) return false;
  int totalDays = (int)data.size();
  int actualStudents = (int)data[0].size();
  int students = actualStudents - 1;
  int subjects = data[0][0].empty() ? 0 : (int)data[0][0].size();

  Date today = todayLocal();
  Date dateFrom = addDays(today, -(totalDays - 1));
  long daysSince1970 = daysFromCivil(dateFrom.y, dateFrom.m, dateFrom.d);

  std::vector<uint8_t> bits;
  bits.reserve((size_t)totalDays * actualStudents * subjects + 8);
  for (int day = 0; day < totalDays; ++day)
    for (int st = 0; st < actualStudents; ++st)
      for (int sj = 0; sj < subjects; ++sj)
        bits.push_back((uint8_t)(data[day][st][sj] ? 1 : 0));
  while (bits.size() % 8) bits.push_back(0);

  std::vector<uint8_t> bytes;
  for (size_t i = 0; i < bits.size(); i += 8) {
    uint8_t v = 0;
    for (int j = 0; j < 8; ++j) v = (uint8_t)((v << 1) | bits[i + j]);
    bytes.push_back(v);
  }

  std::string plain;
  // 与 Python 一致：外层 encrypt_blob 补一个 HWSF 魔数，buffer 自身再带一个
  plain.append(HW_MAGIC, 4);
  plain.append(HW_MAGIC, 4);
  plain.push_back((char)(students & 0xFF));
  plain.push_back((char)((students >> 8) & 0xFF));
  for (int i = 0; i < 4; ++i) plain.push_back((char)((daysSince1970 >> (8 * i)) & 0xFF));
  plain.push_back((char)(subjects & 0xFF));
  plain.append((const char*)bytes.data(), bytes.size());

  std::vector<uint8_t> key = deriveKey(password);
  std::vector<uint8_t> pt(plain.begin(), plain.end());
  std::vector<uint8_t> iv;
  randomBytes(12, iv);
  std::string b64 = AesGcm().encrypt(key, iv, pt);
  return store.set("homework_data", b64);
}

inline bool hwLoad(LocalStore& store, const std::string& password, HwData& out) {
  auto raw = store.get("homework_data");
  if (!raw || raw->empty()) return false;

  std::vector<uint8_t> key = deriveKey(password);
  std::vector<uint8_t> plain;
  AesGcm gcm;
  if (!gcm.decrypt(key, *raw, plain)) throw std::runtime_error("密码错误");
  // 密文明文 = HWSF(外层) + buffer，buffer 自身以 HWSF 开头
  if (plain.size() < 4 || memcmp(plain.data(), HW_MAGIC, 4) != 0)
    throw std::runtime_error("数据格式错误");
  std::vector<uint8_t> buf(plain.begin() + 4, plain.end());
  if (buf.size() < HW_HEADER || memcmp(buf.data(), HW_MAGIC, 4) != 0)
    throw std::runtime_error("数据格式错误");
  plain.swap(buf);

  int students = plain[4] | (plain[5] << 8);
  long daysSince1970 = 0;
  for (int i = 0; i < 4; ++i) daysSince1970 |= ((long)(uint8_t)plain[6 + i]) << (8 * i);
  int subjects = plain[10];
  int actualStudents = students + 1;

  std::vector<uint8_t> dataBytes(plain.begin() + HW_HEADER, plain.end());
  std::vector<uint8_t> bits;
  bits.reserve(dataBytes.size() * 8);
  for (uint8_t b : dataBytes)
    for (int i = 7; i >= 0; --i) bits.push_back((uint8_t)((b >> i) & 1));

  Date dateFrom = civilFromDays(daysSince1970);
  Date today = todayLocal();
  int totalDays = daysBetween(today, dateFrom) + 1;
  int bitsPerDay = subjects * actualStudents;

  out.clear();
  for (int day = 0; day < totalDays; ++day) {
    size_t start = (size_t)day * bitsPerDay;
    size_t end = start + bitsPerDay;
    if (end > bits.size()) break;
    std::vector<std::vector<int>> dayStudents;
    for (int st = 0; st < actualStudents; ++st) {
      size_t s0 = start + (size_t)st * subjects;
      std::vector<int> row(bits.begin() + s0, bits.begin() + s0 + subjects);
      dayStudents.push_back(row);
    }
    out.push_back(dayStudents);
  }
  return true;
}

inline json hwDateRange(const HwData& data) {
  json r;
  if (data.empty()) {
    r["dateFrom"] = nullptr;
    r["dateTo"] = nullptr;
    r["totalDays"] = 0;
    return r;
  }
  int totalDays = (int)data.size();
  Date today = todayLocal();
  Date from = addDays(today, -(totalDays - 1));
  r["dateFrom"] = isoDate(from);
  r["dateTo"] = isoDate(today);
  r["totalDays"] = totalDays;
  return r;
}

// 应交作业项：明文小 JSON，key = homework_required
// 「项」统一成 (科目, 种类)；种类为 -1 表示整科（兼容旧的纯科目号）
struct ReqItem {
  int subject = 0;
  int type = -1;
  bool operator==(const ReqItem& o) const { return subject == o.subject && type == o.type; }
};

inline std::map<std::string, json> requiredMap(LocalStore& store) {
  std::map<std::string, json> out;
  auto raw = store.get("homework_required");
  if (!raw || raw->empty()) return out;
  try {
    json j = json::parse(*raw);
    if (!j.is_object()) return out;
    for (auto it = j.begin(); it != j.end(); ++it)
      if (it.value().is_array()) out[it.key()] = it.value();
  } catch (...) {}
  return out;
}

inline std::string trimStr(const std::string& s);

inline bool normReqInt(const json& v, int& out) {
  if (v.is_number_integer()) { out = v.get<int>(); return true; }
  if (v.is_string()) {
    try { out = std::stoi(trimStr(v.get<std::string>())); return true; } catch (...) { return false; }
  }
  return false;
}

inline bool normReqItem(const json& entry, ReqItem& out) {
  if (entry.is_array()) {
    if (entry.empty()) return false;
    int s = 0;
    if (!normReqInt(entry[0], s) || s < 0) return false;
    int t = -1;
    if (entry.size() > 1 && !entry[1].is_null()) {
      if (entry[1].is_string() && trimStr(entry[1].get<std::string>()).empty()) {
        out.subject = s; out.type = -1; return true;
      }
      int raw = 0;
      if (!normReqInt(entry[1], raw) || raw < 0) return false;
      t = raw;
    }
    out.subject = s; out.type = t; return true;
  }
  if (entry.is_object()) {
    const json* sv = nullptr;
    if (entry.contains("s")) sv = &entry["s"];
    else if (entry.contains("subject")) sv = &entry["subject"];
    else if (entry.contains("subject_id")) sv = &entry["subject_id"];
    if (!sv) return false;
    int s = 0;
    if (!normReqInt(*sv, s) || s < 0) return false;
    const json* tv = nullptr;
    if (entry.contains("t")) tv = &entry["t"];
    else if (entry.contains("type")) tv = &entry["type"];
    else if (entry.contains("type_id")) tv = &entry["type_id"];
    int t = -1;
    if (tv && !tv->is_null()) {
      if (tv->is_string() && trimStr(tv->get<std::string>()).empty()) {
        out.subject = s; out.type = -1; return true;
      }
      int raw = 0;
      if (!normReqInt(*tv, raw) || raw < 0) return false;
      t = raw;
    }
    out.subject = s; out.type = t; return true;
  }
  int s = 0;
  if (!normReqInt(entry, s) || s < 0) return false;
  out.subject = s; out.type = -1; return true;
}

inline std::vector<ReqItem> normReqList(const json& items) {
  std::vector<ReqItem> out;
  if (!items.is_array()) return out;
  for (const auto& entry : items) {
    ReqItem it;
    if (!normReqItem(entry, it)) continue;
    if (std::find(out.begin(), out.end(), it) == out.end()) out.push_back(it);
  }
  return out;
}

inline json reqItemsToJson(const std::vector<ReqItem>& items) {
  json arr = json::array();
  for (const auto& it : items) {
    json pair = json::array();
    pair.push_back(it.subject);
    if (it.type < 0) pair.push_back(nullptr);
    else pair.push_back(it.type);
    arr.push_back(pair);
  }
  return arr;
}

inline std::vector<int> reqSubjectsOf(const std::vector<ReqItem>& items) {
  std::vector<int> out;
  for (const auto& it : items)
    if (std::find(out.begin(), out.end(), it.subject) == out.end()) out.push_back(it.subject);
  std::sort(out.begin(), out.end());
  return out;
}

inline std::vector<ReqItem> requiredForDate(LocalStore& store, const std::string& date) {
  auto map = requiredMap(store);
  auto it = map.find(date);
  if (it == map.end()) return {};
  return normReqList(it->second);
}

inline std::vector<ReqItem> setRequiredForDate(LocalStore& store, const std::string& date,
                                               const json& items) {
  auto map = requiredMap(store);
  std::vector<ReqItem> list = normReqList(items);
  if (!list.empty()) map[date] = reqItemsToJson(list);
  else map.erase(date);
  json j = json::object();
  for (auto& kv : map) j[kv.first] = kv.second;
  store.set("homework_required", j.dump(-1, ' ', false));
  return list;
}

inline int countSubmitted(const HwData& data, const Date& date, const std::vector<int>& required) {
  if (data.empty() || required.empty()) return 0;
  int totalDays = (int)data.size();
  Date from = addDays(todayLocal(), -(totalDays - 1));
  int idx = daysBetween(date, from);
  if (idx < 0 || idx >= totalDays) return 0;
  int count = 0;
  const auto& day = data[idx];
  for (size_t sid = 1; sid < day.size(); ++sid) {
    const auto& row = day[sid];
    for (int subject : required)
      if (subject >= 0 && subject < (int)row.size() && row[subject] == 1) ++count;
  }
  return count;
}

// ========================================
// 作业种类（第四维）：分科定宽位图，与 JS / Python / Rust 逐字节一致
// widths[s] = ceil(该科种类数 / 8)；prefix[s] = sum(widths[0..s-1])；stride = sum(widths)
// 偏移 = sid * stride + prefix[subject]；格内第 i 种 = bit (i & 7)，落在 byte (i >> 3)
// 存储（键 homework_types，明文 JSON）：
//   { "__v": 2, "__w": [...], "__n": [...], "__s": 52, "days": { dkey: base64 } }
// 兼容旧格式 { dkey: { sid: { subject: [typeIdx] } } }，读取时自动转换。
// ========================================
inline std::string trimStr(const std::string& s) {
  size_t b = s.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) return "";
  size_t e = s.find_last_not_of(" \t\r\n");
  return s.substr(b, e - b + 1);
}

inline std::vector<std::string> typesOf(const json& meta, int subject) {
  std::vector<std::string> out;
  if (!meta.is_object() || !meta.contains("types")) return out;
  const json& t = meta["types"];
  if (!t.is_object()) return out;
  std::string key = std::to_string(subject);
  if (!t.contains(key)) return out;
  const json& arr = t[key];
  if (!arr.is_array()) return out;
  for (const auto& x : arr) {
    if (!x.is_string()) continue;
    std::string v = trimStr(x.get<std::string>());
    if (!v.empty() && std::find(out.begin(), out.end(), v) == out.end()) out.push_back(v);
  }
  return out;
}

struct TypeStore {
  std::vector<int> widths;
  std::vector<int> counts;
  std::vector<int> prefix;
  int stride = 0;
  int students = 0;
  std::map<std::string, std::vector<uint8_t>> days;
};

inline void typeWidthsFromMeta(const json& meta, int subjectCount, std::vector<int>& widths,
                               std::vector<int>& counts) {
  widths.clear(); counts.clear();
  for (int s = 0; s < subjectCount; ++s) {
    int c = (int)typesOf(meta, s).size();
    counts.push_back(c);
    widths.push_back(c == 0 ? 0 : (c + 7) / 8);
  }
}

inline TypeStore emptyTypeStore(const std::vector<int>& widths, const std::vector<int>& counts,
                                int students) {
  TypeStore ts;
  ts.widths = widths;
  ts.counts = counts;
  ts.prefix.assign(widths.size(), 0);
  for (size_t i = 1; i < widths.size(); ++i) ts.prefix[i] = ts.prefix[i - 1] + widths[i - 1];
  ts.stride = 0;
  for (int w : widths) ts.stride += w;
  ts.students = students > 0 ? students : 0;
  return ts;
}

inline void repackTypeStore(TypeStore& src, TypeStore& dst) {
  if (src.stride == 0) return;
  if (src.widths == dst.widths && src.students == dst.students) { dst.days = src.days; return; }
  int rows = std::min(src.students, dst.students);
  for (auto& kv : src.days) {
    std::vector<uint8_t> out((size_t)dst.students * (size_t)dst.stride, 0);
    for (int sid = 0; sid < rows; ++sid) {
      for (int sub = 0; sub < std::min((int)src.widths.size(), (int)dst.widths.size()); ++sub) {
        int w = std::min(src.widths[sub], dst.widths[sub]);
        if (w == 0) continue;
        long from = (long)sid * src.stride + src.prefix[sub];
        long to = (long)sid * dst.stride + dst.prefix[sub];
        if (from + w > (long)kv.second.size()) continue;
        std::copy(kv.second.begin() + from, kv.second.begin() + from + w, out.begin() + to);
      }
    }
    dst.days[kv.first] = out;
  }
}

inline std::vector<int> typeSetFor(const TypeStore& ts, const std::string& dkey, int sid, int subject);
inline void typeMark(TypeStore& ts, const std::string& dkey, int sid, int subject,
                     const std::vector<int>& idxs);

inline TypeStore loadTypeSets(LocalStore& store, const json* meta, int students) {
  auto raw = store.get("homework_types");
  json parsed;
  bool hasParsed = false;
  if (raw && !raw->empty()) {
    try {
      parsed = json::parse(*raw);
      hasParsed = parsed.is_object();
    } catch (...) {}
  }

  std::vector<int> widths, counts;
  if (meta) {
    int n = meta->contains("subjectCount") && (*meta)["subjectCount"].is_number()
                ? (*meta)["subjectCount"].get<int>() : 0;
    typeWidthsFromMeta(*meta, n < 0 ? 0 : n, widths, counts);
  } else if (hasParsed && parsed.contains("__w") && parsed["__w"].is_array()) {
    for (const auto& x : parsed["__w"]) if (x.is_number_integer()) widths.push_back(x.get<int>());
    if (parsed.contains("__n") && parsed["__n"].is_array()) {
      for (const auto& x : parsed["__n"]) if (x.is_number_integer()) counts.push_back(x.get<int>());
    } else {
      for (int w : widths) counts.push_back(w * 8);
    }
  }

  int rows = students > 0 ? students
                          : (hasParsed && parsed.contains("__s") && parsed["__s"].is_number()
                                 ? parsed["__s"].get<int>() : 0);
  TypeStore out = emptyTypeStore(widths, counts, rows);
  if (!hasParsed) return out;

  // 新格式
  if (parsed.contains("__v") && parsed["__v"].is_number_integer() && parsed["__v"].get<int>() == 2) {
    std::vector<int> oldW, oldC;
    if (parsed.contains("__w") && parsed["__w"].is_array())
      for (const auto& x : parsed["__w"]) if (x.is_number_integer()) oldW.push_back(x.get<int>());
    if (parsed.contains("__n") && parsed["__n"].is_array()) {
      for (const auto& x : parsed["__n"]) if (x.is_number_integer()) oldC.push_back(x.get<int>());
    } else {
      for (int w : oldW) oldC.push_back(w * 8);
    }
    int oldRows = parsed.contains("__s") && parsed["__s"].is_number() ? parsed["__s"].get<int>() : rows;
    TypeStore old = emptyTypeStore(oldW, oldC, oldRows);
    if (parsed.contains("days") && parsed["days"].is_object()) {
      for (auto it = parsed["days"].begin(); it != parsed["days"].end(); ++it) {
        if (!it.value().is_string()) continue;
        std::vector<uint8_t> bytes;
        if (base64Decode(it.value().get<std::string>(), bytes)) old.days[it.key()] = bytes;
      }
    }
    repackTypeStore(old, out);
    return out;
  }

  // 旧格式：{ dkey: { sid: { subject: [typeIdx] } } }
  for (auto it = parsed.begin(); it != parsed.end(); ++it) {
    if (it.key().size() != 10 || !it.value().is_object()) continue;
    for (auto dit = it.value().begin(); dit != it.value().end(); ++dit) {
      bool digits = !dit.key().empty();
      for (char c : dit.key()) if (!isdigit((unsigned char)c)) { digits = false; break; }
      if (!digits || !dit.value().is_object()) continue;
      int sid = atoi(dit.key().c_str());
      if (sid < 0) continue;
      for (auto sit = dit.value().begin(); sit != dit.value().end(); ++sit) {
        bool sd = !sit.key().empty();
        for (char c : sit.key()) if (!isdigit((unsigned char)c)) { sd = false; break; }
        if (!sd || !sit.value().is_array()) continue;
        int sub = atoi(sit.key().c_str());
        std::vector<int> idxs;
        for (const auto& x : sit.value()) if (x.is_number_integer()) idxs.push_back(x.get<int>());
        typeMark(out, it.key(), sid, sub, idxs);
      }
    }
  }
  return out;
}

inline void saveTypeSets(LocalStore& store, const TypeStore& ts) {
  json days = json::object();
  for (auto& kv : ts.days) days[kv.first] = base64Encode(kv.second);
  json v = json::object();
  v["__v"] = 2;
  v["__w"] = ts.widths;
  v["__n"] = ts.counts;
  v["__s"] = ts.students;
  v["days"] = days;
  store.set("homework_types", v.dump(-1, ' ', false));
}

// 取某天某生某科已交种类下标
inline std::vector<int> typeSetFor(const TypeStore& ts, const std::string& dkey, int sid, int subject) {
  std::vector<int> out;
  if (ts.stride == 0) return out;
  auto it = ts.days.find(dkey);
  if (it == ts.days.end()) return out;
  int w = subject < (int)ts.widths.size() ? ts.widths[subject] : 0;
  if (w == 0 || sid < 0) return out;
  long base = (long)sid * ts.stride + ts.prefix[subject];
  if (base + w > (long)it->second.size()) return out;
  int limitW = w * 8;
  int limit = std::min(subject < (int)ts.counts.size() ? ts.counts[subject] : limitW, limitW);
  for (int i = 0; i < limit; ++i)
    if ((it->second[base + (i >> 3)] >> (i & 7)) & 1) out.push_back(i);
  return out;
}

// 把种类下标写进位图（合并）
inline void typeMark(TypeStore& ts, const std::string& dkey, int sid, int subject,
                     const std::vector<int>& idxs) {
  if (ts.stride == 0 || sid < 0 || sid >= ts.students) return;
  int w = subject < (int)ts.widths.size() ? ts.widths[subject] : 0;
  if (w == 0) return;
  size_t need = (size_t)ts.students * (size_t)ts.stride;
  auto& buf = ts.days[dkey];
  if (buf.size() != need) {
    std::vector<uint8_t> next(need, 0);
    size_t n = std::min(buf.size(), need);
    std::copy(buf.begin(), buf.begin() + n, next.begin());
    buf = next;
  }
  long base = (long)sid * ts.stride + ts.prefix[subject];
  int limitW = w * 8;
  int limit = std::min(subject < (int)ts.counts.size() ? ts.counts[subject] : limitW, limitW);
  for (int i : idxs) {
    if (i < 0 || i >= limit) continue;
    buf[base + (i >> 3)] |= (uint8_t)(1 << (i & 7));
  }
}

// 布置作业时把选中作业项的已交位清掉（种类位单独存，不清会留下旧提交）
inline int resetTypeBitsForDate(LocalStore& store, const json* meta, const std::string& date,
                                const std::vector<ReqItem>& items, int students) {
  if (items.empty()) return 0;
  TypeStore ts = loadTypeSets(store, meta, students);
  if (ts.stride == 0) return 0;
  auto it = ts.days.find(date);
  if (it == ts.days.end()) return 0;
  auto& buf = it->second;
  for (const auto& item : items) {
    int subject = item.subject;
    int w = subject < (int)ts.widths.size() ? ts.widths[subject] : 0;
    if (w == 0) continue;
    int limit = std::min(subject < (int)ts.counts.size() ? ts.counts[subject] : w * 8, w * 8);
    for (int sid = 1; sid < ts.students; ++sid) {
      long base = (long)sid * ts.stride + ts.prefix[subject];
      if (item.type < 0) {
        for (int t = 0; t < limit; ++t) buf[base + (t >> 3)] &= (uint8_t)~(1 << (t & 7));
      } else if (item.type < limit) {
        buf[base + (item.type >> 3)] &= (uint8_t)~(1 << (item.type & 7));
      }
    }
  }
  saveTypeSets(store, ts);
  return (int)items.size();
}

// 某天应交条数 = 学生数 × Σ(每项计数；整科 = 该科种类数，未配种类算 1)
inline int requiredTotal(const json& meta, int studentCount, const std::vector<ReqItem>& required) {
  int perStudent = 0;
  for (const auto& item : required) {
    if (item.type >= 0) { ++perStudent; continue; }
    int n = (int)typesOf(meta, item.subject).size();
    perStudent += (n == 0 ? 1 : n);
  }
  return studentCount * perStudent;
}

// 已交条数（种类级；没配种类按学科 bit 算 1）
// 某学生某一项作业（科目·种类）在指定日期是否已交。项级 UI 靠它精确置灰。
inline bool itemSubmitted(const HwData& data, const json& meta, const TypeStore& typeSets,
                          const Date& date, int sid, int subject, int typeId) {
  if (data.empty()) return false;
  int totalDays = (int)data.size();
  Date from = addDays(todayLocal(), -(totalDays - 1));
  int idx = daysBetween(date, from);
  if (idx < 0 || idx >= totalDays) return false;
  std::string dkey = isoDate(date);
  const auto& day = data[idx];
  const std::vector<int> empty;
  const std::vector<int>& row = (sid >= 0 && sid < (int)day.size()) ? day[sid] : empty;
  auto types = typesOf(meta, subject);
  if (types.empty())
    return subject >= 0 && subject < (int)row.size() && row[subject] == 1;
  auto done = typeSetFor(typeSets, dkey, sid, subject);
  // typeId < 0 = 这一科没细分种类，整科交齐才算这一项交了
  if (typeId < 0) {
    for (size_t i = 0; i < types.size(); ++i)
      if (std::find(done.begin(), done.end(), (int)i) == done.end()) return false;
    return true;
  }
  return std::find(done.begin(), done.end(), typeId) != done.end();
}

// 当天「每人每项」的已交矩阵：{ 学号: [与 items 一一对应的 bool] }
inline json itemMarksForDate(const HwData& data, const json& meta, const TypeStore& typeSets,
                             const Date& date, const std::vector<ReqItem>& items) {
  json marks = json::object();
  if (data.empty() || items.empty()) return marks;
  int totalDays = (int)data.size();
  Date from = addDays(todayLocal(), -(totalDays - 1));
  int idx = daysBetween(date, from);
  if (idx < 0 || idx >= totalDays) return marks;
  const auto& day = data[idx];
  for (size_t sid = 1; sid < day.size(); ++sid) {
    json row = json::array();
    for (const auto& it : items)
      row.push_back(itemSubmitted(data, meta, typeSets, date, (int)sid, it.subject, it.type));
    marks[std::to_string(sid)] = row;
  }
  return marks;
}

inline int countSubmittedTyped(const HwData& data, const json& meta, const TypeStore& typeSets,
                               const Date& date, const std::vector<ReqItem>& required) {
  if (data.empty() || required.empty()) return 0;
  int totalDays = (int)data.size();
  Date from = addDays(todayLocal(), -(totalDays - 1));
  int idx = daysBetween(date, from);
  if (idx < 0 || idx >= totalDays) return 0;
  std::string dateKey = isoDate(date);
  const auto& day = data[idx];
  int count = 0;
  for (size_t sid = 1; sid < day.size(); ++sid) {
    for (const auto& item : required) {
      auto types = typesOf(meta, item.subject);
      if (types.empty()) {
        if (item.subject >= 0 && item.subject < (int)day[sid].size() && day[sid][item.subject] == 1)
          ++count;
      } else {
        auto done = typeSetFor(typeSets, dateKey, (int)sid, item.subject);
        if (item.type < 0) {
          for (int i : done) if (i < (int)types.size()) ++count;
        } else if (std::find(done.begin(), done.end(), item.type) != done.end()) {
          ++count;
        }
      }
    }
  }
  return count;
}

// 北京时间的今天（UTC+8）：服务器可能是 UTC，直接用本地时间会差 8 小时
inline std::string bjTodayKey() {
  time_t now = time(nullptr);
  now += 8 * 3600;
  struct tm g;
#if defined(_WIN32)
  gmtime_s(&g, &now);
#else
  gmtime_r(&now, &g);
#endif
  char buf[16];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02d", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday);
  return buf;
}

struct SwipeResult {
  bool changed = false;
  bool noRequired = false;
  bool notRequired = false;
  std::string date;
  std::vector<ReqItem> items;
};

// 刷卡：卡本身绑死了「学号 + 科目 + 种类」，直接拿这一格去登记。
// typeId < 0 表示这张卡只绑到科目，整科记 1。
inline bool submitSwipe(LocalStore& store, const std::string& password, int sid, int subjectId,
                        int typeId, SwipeResult& out, std::string& err) {
  HwData data;
  bool exists = false;
  try { exists = hwLoad(store, password, data); }
  catch (...) { err = "密码错误"; return false; }
  if (!exists || data.empty() || data[0].empty() || data[0][0].empty()) {
    err = "作业系统尚未初始化";
    return false;
  }

  int day = (int)data.size() - 1;  // 最后一行 = 今天
  int students = (int)data[day].size();
  int subjects = (int)data[day][0].size();
  if (sid <= 0 || sid >= students) { err = "无效的学生ID: " + std::to_string(sid); return false; }

  out.date = bjTodayKey();
  json meta = json::object();
  auto metaRaw = store.get("homework_meta");
  if (metaRaw && !metaRaw->empty()) { try { meta = json::parse(*metaRaw); } catch (...) {} }
  out.items = requiredForDate(store, out.date);
  if (out.items.empty()) { out.noRequired = true; return true; }

  if (subjectId < 0 || subjectId >= subjects) { err = "这张卡绑的科目超出范围"; return false; }

  bool hit = false;
  for (const auto& it : out.items) {
    if (it.subject != subjectId) continue;
    if (typeId < 0 || it.type < 0 || it.type == typeId) { hit = true; break; }
  }
  if (!hit) { out.notRequired = true; return true; }

  TypeStore typeSets = loadTypeSets(store, &meta, students);
  auto subjectTypes = typesOf(meta, subjectId);
  out.changed = false;

  if (typeId < 0 || subjectTypes.empty()) {
    out.changed = data[day][sid][subjectId] != 1;
    data[day][sid][subjectId] = 1;
  } else {
    auto before = typeSetFor(typeSets, out.date, sid, subjectId);
    out.changed = std::find(before.begin(), before.end(), typeId) == before.end();
    if (out.changed) {
      typeMark(typeSets, out.date, sid, subjectId, {typeId});
      auto after = typeSetFor(typeSets, out.date, sid, subjectId);
      bool allDone = true;
      for (int i = 0; i < (int)subjectTypes.size(); ++i)
        if (std::find(after.begin(), after.end(), i) == after.end()) { allDone = false; break; }
      data[day][sid][subjectId] = allDone ? 1 : 0;
    }
  }

  if (!hwSave(store, data, password)) { err = "保存失败"; return false; }
  if (typeSets.stride > 0) saveTypeSets(store, typeSets);
  return true;
}

// 登记一次提交：/homework/update 与 /uuids/add 共用
inline bool hwSubmit(LocalStore& store, const std::string& password, int sid, int subjectId,
                     int typeId, const std::string& dateStr, bool& changed,
                     std::vector<int>& typesDone, std::string& err) {
  HwData data;
  bool exists = false;
  try { exists = hwLoad(store, password, data); }
  catch (...) { err = "密码错误"; return false; }
  if (!exists) data = {{{0}, {0}}};
  if (data.empty() || data[0].empty() || data[0][0].empty()) { err = "作业数据异常"; return false; }

  int totalDays = (int)data.size();
  int actualStudents = (int)data[0].size();
  int subjects = (int)data[0][0].size();
  Date from = addDays(todayLocal(), -(totalDays - 1));

  Date target;
  if (!parseDate(dateStr, target)) { err = "无效的日期"; return false; }
  int dayIndex = daysBetween(target, from);
  if (dayIndex < 0) {
    for (int i = 0; i < -dayIndex; ++i)
      data.insert(data.begin(), std::vector<std::vector<int>>(actualStudents, std::vector<int>(subjects, 0)));
    dayIndex = 0;
  } else if (dayIndex >= totalDays) {
    for (int i = 0; i < dayIndex - totalDays + 1; ++i)
      data.push_back(std::vector<std::vector<int>>(actualStudents, std::vector<int>(subjects, 0)));
  }

  actualStudents = (int)data[0].size();
  subjects = (int)data[0][0].size();
  if (sid <= 0 || sid >= actualStudents) { err = "无效的学生ID: " + std::to_string(sid); return false; }
  if (subjectId < 0 || subjectId >= subjects) { err = "无效的学科ID: " + std::to_string(subjectId); return false; }

  json meta = json::object();
  auto metaRaw = store.get("homework_meta");
  if (metaRaw && !metaRaw->empty()) { try { meta = json::parse(*metaRaw); } catch (...) {} }

  auto subjectTypes = typesOf(meta, subjectId);
  TypeStore typeSets = loadTypeSets(store, &meta, actualStudents);

  bool wasSet = data[dayIndex][sid][subjectId] == 1;
  changed = !wasSet;
  typesDone.clear();

  if (subjectTypes.empty()) {
    data[dayIndex][sid][subjectId] = 1;
  } else {
    std::vector<int> picked;
    if (typeId < 0) {
      for (int i = 0; i < (int)subjectTypes.size(); ++i) picked.push_back(i);
    } else {
      if (typeId >= (int)subjectTypes.size()) { err = "作业种类超出范围"; return false; }
      picked.push_back(typeId);
    }
    auto before = typeSetFor(typeSets, dateStr, sid, subjectId);
    typeMark(typeSets, dateStr, sid, subjectId, picked);
    auto after = typeSetFor(typeSets, dateStr, sid, subjectId);
    changed = after.size() > before.size() || !wasSet;
    bool allDone = true;
    for (int i = 0; i < (int)subjectTypes.size(); ++i)
      if (std::find(after.begin(), after.end(), i) == after.end()) { allDone = false; break; }
    data[dayIndex][sid][subjectId] = allDone ? 1 : 0;
    typesDone = after;
  }

  if (!hwSave(store, data, password)) { err = "保存失败"; return false; }
  if (typeSets.stride > 0) saveTypeSets(store, typeSets);
  return true;
}

// ========================================
// UID 归一化（7 字节，左补零）
// ========================================
// UTF-8 字符数（对齐 Python 的 len(str)，不是字节数）
inline long long utf8Length(const std::string& s) {
  long long n = 0;
  for (unsigned char c : s) if ((c & 0xC0) != 0x80) ++n;
  return n;
}

inline bool parseUid(const json& value, std::vector<int>& out7) {
  std::vector<uint8_t> raw;
  auto finish = [&](bool ok) -> bool {
    if (!ok || raw.empty() || raw.size() > 7) return false;
    out7.assign(raw.begin(), raw.end());
    out7.insert(out7.begin(), 7 - (int)out7.size(), 0);
    return true;
  };

  if (value.is_array()) {
    raw.clear();
    for (auto& x : value) {
      if (!x.is_number()) return false;
      int b = x.get<int>();
      if (b < 0 || b > 255) return false;
      raw.push_back((uint8_t)b);
    }
    return finish(true);
  }

  if (value.is_string()) {
    std::string s = value.get<std::string>();
    // 去掉首尾空白
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return false;
    size_t e = s.find_last_not_of(" \t\r\n");
    s = s.substr(b, e - b + 1);

    // 把 '0x' 前缀清掉（只认行首或空白后的 0x）
    std::string compact;
    for (size_t i = 0; i < s.size(); ++i) {
      if ((s[i] == '0') && i + 1 < s.size() && (s[i+1] == 'x' || s[i+1] == 'X') &&
          (i == 0 || isspace((unsigned char)s[i-1]))) {
        ++i;  // 跳过 x
        continue;
      }
      char c = s[i];
      if (c == ' ' || c == '\t' || c == ':' || c == ',' || c == '_' || c == '-') continue;
      compact.push_back(c);
    }
    bool isHex = !compact.empty();
    for (char c : compact) if (!isxdigit((unsigned char)c)) { isHex = false; break; }

    if (isHex && compact.size() <= 14) {
      if (compact.size() % 2) compact = "0" + compact;
      raw.clear();
      for (size_t i = 0; i + 1 < compact.size(); i += 2)
        raw.push_back((uint8_t)strtol(compact.substr(i, 2).c_str(), nullptr, 16));
      return finish(true);
    }

    // 退而求其次当 base64
    std::vector<uint8_t> decoded;
    if (!base64Decode(s, decoded)) return false;
    raw = decoded;
    return finish(true);
  }

  if (value.is_object()) {
    const std::string* hexp = nullptr;
    std::string hexBuf;
    if (value.contains("hex") && value["hex"].is_string()) {
      hexBuf = value["hex"].get<std::string>();
      hexp = &hexBuf;
    }
    if (hexp) {
      std::vector<int> tmp;
      if (!parseUid(json(*hexp), tmp)) return false;
      out7 = tmp;
      return true;
    }
    if (value.contains("bytes")) {
      std::vector<int> tmp;
      if (!parseUid(value["bytes"], tmp)) return false;
      out7 = tmp;
      return true;
    }
    // {0:18, 1:52, ...} 形式：键必须是 0..n-1 连续
    std::vector<std::pair<int,int>> kv;
    for (auto it = value.begin(); it != value.end(); ++it) {
      const std::string& k = it.key();
      bool digits = !k.empty();
      for (char c : k) if (!isdigit((unsigned char)c)) { digits = false; break; }
      if (!digits) return false;
      kv.push_back({atoi(k.c_str()), 0});
      (void)it;
    }
    if (kv.empty()) return false;
    std::sort(kv.begin(), kv.end());
    json arr = json::array();
    for (size_t i = 0; i < kv.size(); ++i) {
      if (kv[i].first != (int)i) return false;
      arr.push_back(value[std::to_string(kv[i].first)]);
    }
    return parseUid(arr, out7);
  }

  return false;
}

}  // namespace osc
