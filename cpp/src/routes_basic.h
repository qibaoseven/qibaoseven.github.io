// ========================================
// OpenStu v0.46 (C++) · 路由分发与各接口实现
// 路径匹配顺序严格照搬 Python 版（includes 顺序匹配）
// ========================================
#pragma once
#include <set>
#include <string>
#include <regex>
#include "src/core.h"
#include "src/uuids.h"

namespace osc {

inline std::string getClassId(const std::string& path) {
  std::smatch m;
  std::regex re("class_\\d+");
  if (std::regex_search(path, m, re)) return m.str(0);
  return std::string();
}

inline LocalStore classStore(const AppState& st, const std::string& classId) {
  return LocalStore(st.dataRoot, "class-" + classId);
}

inline LocalStore mainStore(const AppState& st) {
  return LocalStore(st.dataRoot, "studentos-main");
}

// ---------- 班级索引 ----------
inline json loadClasses(const AppState& st) {
  auto raw = mainStore(st).get("classes");
  if (!raw || raw->empty()) return json::array();
  try {
    json j = json::parse(*raw);
    return j.is_array() ? j : json::array();
  } catch (...) { return json::array(); }
}

inline json loadTokens(const AppState& st) {
  auto raw = mainStore(st).get("tokens");
  if (!raw || raw->empty()) return json{ {"tokens", json::array()}, {"used", json::array()} };
  try {
    json j = json::parse(*raw);
    if (!j.is_object()) return json{ {"tokens", json::array()}, {"used", json::array()} };
    if (!j.contains("tokens")) j["tokens"] = json::array();
    if (!j.contains("used")) j["used"] = json::array();
    return j;
  } catch (...) { return json{ {"tokens", json::array()}, {"used", json::array()} }; }
}

inline bool verifyToken(const AppState& st, const std::string& token) {
  json tokens = loadTokens(st);
  json list = tokens["tokens"];
  for (size_t i = 0; i < list.size(); ++i) {
    if (list[i].is_string() && list[i].get<std::string>() == token) {
      list.erase(list.begin() + (long)i);
      tokens["tokens"] = list;
      tokens["used"].push_back(token);
      mainStore(st).set("tokens", tokens.dump(-1, ' ', false));
      return true;
    }
  }
  for (auto& u : tokens["used"]) if (u.is_string() && u.get<std::string>() == token) return false;
  return true;   // 未登记的 token 也放行（与 Python 一致）
}

// ---------- 学生抽取 ----------
inline json extractStudents(const json& data, bool includeTeachers) {
  json out = json::object();
  if (!data.is_object()) return out;
  json scores = data.value("scores", json::object());
  if (!scores.is_object()) return out;
  for (auto it = scores.begin(); it != scores.end(); ++it) {
    std::string sid = it.key();
    if (sid == "0") continue;
    std::string name;
    const json& row = it.value();
    if (row.is_array() && !row.empty() && row[0].is_string()) name = row[0].get<std::string>();
    else if (row.is_object() && row.contains("name") && row["name"].is_string())
      name = row["name"].get<std::string>();
    if (name.empty()) continue;
    out[sid] = name;
  }
  if (!includeTeachers) {
    json users = data.value("users", json::object());
    if (users.is_object()) {
      for (auto it = users.begin(); it != users.end(); ++it) {
        const json& u = it.value();
        if (!u.is_object()) continue;
        if (u.value("role", "user") == "user") continue;
        if (!u.contains("student_id") || u["student_id"].is_null()) continue;
        std::string sid = u["student_id"].is_string() ? u["student_id"].get<std::string>()
                                                      : std::to_string(u["student_id"].get<long long>());
        out.erase(sid);
      }
    }
  }
  return out;
}

// ---------- 历程 ----------
inline bool validStudentId(const std::string& sid) {
  if (sid.empty() || sid.size() > 32) return false;
  for (char c : sid)
    if (!(isalnum((unsigned char)c) || c == '_' || c == '-')) return false;
  return true;
}

inline std::string journalKey(const std::string& sid) { return "journal_" + sid; }

// 落盘格式前缀：带前缀的是密文，不带的按老明文处理
inline const std::string JN_STORE_PREFIX = "JNSF1:";

// 读历程：0=成功 1=需要密码 2=密码错误
inline int readJournal(LocalStore& store, const std::string& sid,
                       const std::string& password, std::string& out) {
  out.clear();
  auto raw = store.get(journalKey(sid));
  if (!raw || raw->empty()) return 0;
  const std::string& v = *raw;
  if (v.rfind(JN_STORE_PREFIX, 0) != 0) {   // 老明文，直接返回
    out = v;
    return 0;
  }
  if (password.empty()) return 1;
  std::vector<uint8_t> key = deriveKey(password);
  std::vector<uint8_t> plain;
  AesGcm gcm;
  if (!gcm.decrypt(key, v.substr(JN_STORE_PREFIX.size()), plain)) return 2;
  if (plain.size() < 4 || memcmp(plain.data(), "JNSF", 4) != 0) return 2;
  out.assign(plain.begin() + 4, plain.end());
  return 0;
}

// 写历程：一律加密，返回落盘内容
inline std::string writeJournal(LocalStore& store, const std::string& sid,
                                const std::string& plain, const std::string& password) {
  std::vector<uint8_t> key = deriveKey(password);
  std::vector<uint8_t> payload;
  payload.push_back('J');
  payload.push_back('N');
  payload.push_back('S');
  payload.push_back('F');
  payload.insert(payload.end(), plain.begin(), plain.end());
  std::vector<uint8_t> iv;
  randomBytes(12, iv);
  std::string stored = JN_STORE_PREFIX + AesGcm().encrypt(key, iv, payload);
  store.set(journalKey(sid), stored);
  return stored;
}

// 统计历程存储形态（网页端据此判断要不要迁移）
inline json inspectJournals(LocalStore& store, const std::vector<std::string>& ids) {
  int legacy = 0, encrypted = 0, empty = 0, total = 0;
  for (const auto& sid : ids) {
    if (!validStudentId(sid)) continue;
    total++;
    auto v = store.get(journalKey(sid));
    if (!v || v->empty()) empty++;
    else if (v->rfind(JN_STORE_PREFIX, 0) == 0) encrypted++;
    else legacy++;
  }
  json out;
  out["legacy"] = legacy;
  out["encrypted"] = encrypted;
  out["empty"] = empty;
  out["total"] = total;
  return out;
}

// 把明文历程原地改写成密文（旧明文不保留），幂等
inline json migrateJournals(LocalStore& store, const std::vector<std::string>& ids,
                            const std::string& password) {
  int migrated = 0, skipped = 0, empty = 0;
  json failed = json::array();
  for (const auto& sid : ids) {
    if (!validStudentId(sid)) continue;
    auto v = store.get(journalKey(sid));
    if (!v || v->empty()) { empty++; continue; }
    if (v->rfind(JN_STORE_PREFIX, 0) == 0) { skipped++; continue; }
    try {
      writeJournal(store, sid, *v, password);
      migrated++;
    } catch (...) {
      failed.push_back(sid);
    }
  }
  json out;
  out["migrated"] = migrated;
  out["skipped"] = skipped;
  out["empty"] = empty;
  out["failed"] = failed;
  return out;
}

const size_t JOURNAL_MAX_LEN = 200000;

Response handleApi(const Request& req, const AppState& st, bool& matched);

// ========================================
// 各路由
// ========================================
inline Response routeClassesList(const Request&, const AppState& st) {
  json arr = loadClasses(st);
  json out = json::array();
  for (auto& c : arr) {
    json o;
    o["id"] = c.value("id", "");
    o["name"] = c.value("name", "");
    o["created_at"] = c.value("created_at", "");
    out.push_back(o);
  }
  return jsonResponse(out);
}

inline Response routeClassCreate(const Request& req, const AppState& st) {
  json p;
  try { p = json::parse(req.body.empty() ? "{}" : req.body); }
  catch (...) { return jsonError("请求体不是合法 JSON", 400); }

  std::string className = p.value("class_name", "");
  std::string classPassword = p.value("class_password", "");
  std::string token = p.value("token", "");
  std::string jsonData = p.value("json_data", "");
  if (className.empty() || classPassword.empty() || token.empty() || jsonData.empty())
    return jsonError("缺少必要字段", 400);

  if (!verifyToken(st, token)) return jsonError("Token无效或已使用", 401);

  auto now = std::chrono::system_clock::now();
  long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                     now.time_since_epoch()).count();
  std::string classId = "class_" + std::to_string(ms);

  json data;
  try { data = json::parse(jsonData); }
  catch (...) { return jsonError("json_data 不是合法 JSON", 400); }

  LocalStore store = classStore(st, classId);
  store.set("data", encryptJson(data, classPassword));
  store.set("password_hash", sha256Hex(classPassword));

  json classes = loadClasses(st);
  json rec;
  rec["id"] = classId;
  rec["name"] = className;
  time_t t = time(nullptr);
  struct tm g;
#ifdef _WIN32
  gmtime_s(&g, &t);
#else
  gmtime_r(&t, &g);
#endif
  char stamp[32];
  snprintf(stamp, sizeof(stamp), "%04d-%02d-%02dT%02d:%02d:%02d.000Z",
           g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec);
  rec["created_at"] = stamp;
  classes.push_back(rec);
  mainStore(st).set("classes", classes.dump(-1, ' ', false));

  json out;
  out["id"] = classId;
  out["name"] = className;
  out["message"] = "创建成功";
  return jsonResponse(out, 201);
}

inline Response routeClassGet(const Request& req, const AppState& st, bool studentsOnly) {
  std::string classId = getClassId(req.path);
  std::string password = req.header("x-password");
  std::string passwordHash = req.header("x-password-hash");

  if (password.empty()) return jsonError("缺少密码参数", 400);
  if (passwordHash.empty()) return jsonError("缺少密码哈希参数", 400);

  LocalStore store = classStore(st, classId);
  auto enc = store.get("data");
  auto storedHash = store.get("password_hash");
  if (!enc || enc->empty()) return jsonError("班级不存在", 404);
  if (storedHash && !storedHash->empty() && *storedHash != passwordHash)
    return jsonError("密码错误", 401);

  json data;
  if (!decryptJson(*enc, password, data)) return jsonError("密码错误", 401);

  if (studentsOnly) {
    bool teachers = false;
    std::string t = lower(req.param("teachers"));
    if (t == "1" || t == "true" || t == "yes") teachers = true;
    json students = extractStudents(data, teachers);
    json out;
    out["class_id"] = classId;
    out["count"] = students.size();
    out["students"] = students;
    return jsonResponse(out);
  }

  json out;
  out["data"] = data;
  return jsonResponse(out);
}

inline Response routeClassPost(const Request& req, const AppState& st) {
  std::string classId = getClassId(req.path);
  std::string password = req.header("x-password");
  std::string passwordHash = req.header("x-password-hash");

  if (password.empty()) return jsonError("缺少密码参数", 400);
  if (passwordHash.empty()) return jsonError("缺少密码哈希参数", 400);

  json body;
  try { body = json::parse(req.body.empty() ? "{}" : req.body); }
  catch (...) { return jsonError("请求体不是合法 JSON", 400); }
  if (!body.contains("data")) return jsonError("缺少 data 字段", 400);

  LocalStore store = classStore(st, classId);
  auto storedHash = store.get("password_hash");
  if (storedHash && !storedHash->empty() && *storedHash != passwordHash)
    return jsonError("密码错误", 401);

  store.set("data", encryptJson(body["data"], password));
  if (!storedHash || storedHash->empty()) store.set("password_hash", passwordHash);

  json out;
  out["message"] = "保存成功";
  return jsonResponse(out);
}

// ---------- UID 字典 ----------

inline std::string compactDump(const json& j) { return j.dump(-1, ' ', false); }

inline Response routeUuidsGet(const Request& req, const AppState& st) {
  std::string classId = getClassId(req.path);
  std::string password = req.header("x-password");
  std::string passwordHash = req.header("x-password-hash");
  if (password.empty() || passwordHash.empty()) return jsonError("需要密码验证", 401);

  LocalStore store = classStore(st, classId);
  auto storedHash = store.get("password_hash");
  if (storedHash && !storedHash->empty() && *storedHash != passwordHash)
    return jsonError("密码错误", 401);

  json meta = json::object();
  auto metaRaw = store.get("homework_meta");
  if (metaRaw && !metaRaw->empty()) { try { meta = json::parse(*metaRaw); } catch (...) {} }
  UuidStore us;
  std::string uerr;
  if (!loadUuids(store, &meta, 0, us, uerr)) return jsonError(uerr, 400);

  json out;
  out["class_id"] = classId;
  out["count"] = countUids(us);
  out["uuids"] = uuidToFlat(us);      // 兼容老客户端：{ 学号: "AA:BB" }
  out["uuids3"] = uuidToObject(us);   // 新三维：{ 学号: { 学科: { 种类: "AA:BB" } } }
  return jsonResponse(out);
}

inline Response routeUuidsAdd(const Request& req, const AppState& st) {
  std::string classId = getClassId(req.path);
  json body;
  try { body = json::parse(req.body.empty() ? "{}" : req.body); }
  catch (...) { return jsonError("请求体不是合法 JSON", 400); }
  if (!body.is_object()) return jsonError("请求体不是合法 JSON", 400);

  json sidRaw = body.contains("student_id") ? body["student_id"]
                                            : (body.contains("id") ? body["id"] : json());
  json uidRaw = body.contains("uid") ? body["uid"]
                                     : (body.contains("uuid") ? body["uuid"] : json());
  if (sidRaw.is_null()) return jsonError("缺少 student_id", 400);
  if (uidRaw.is_null()) return jsonError("缺少 uid", 400);

  long long sidNum = -1;
  if (sidRaw.is_number_integer()) sidNum = sidRaw.get<long long>();
  else if (sidRaw.is_string()) {
    std::string s = sidRaw.get<std::string>();
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b != std::string::npos) {
      std::string t = s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
      bool digits = !t.empty();
      for (char c : t) if (!isdigit((unsigned char)c)) { digits = false; break; }
      if (digits) sidNum = atoll(t.c_str());
    }
  }
  if (sidNum < 0) return jsonError("缺少或非法的 student_id", 400);

  std::vector<int> uid7;
  if (!parseUid(uidRaw, uid7)) return jsonError("缺少或非法的 uid（1~7 字节）", 400);

  std::string password = req.header("x-password");
  std::string passwordHash = req.header("x-password-hash");
  if (password.empty() || passwordHash.empty()) return jsonError("需要密码验证", 401);

  LocalStore store = classStore(st, classId);
  auto storedHash = store.get("password_hash");
  if (storedHash && !storedHash->empty() && *storedHash != passwordHash)
    return jsonError("密码错误", 401);

  json meta = json::object();
  auto metaRaw = store.get("homework_meta");
  if (metaRaw && !metaRaw->empty()) { try { meta = json::parse(*metaRaw); } catch (...) {} }
  int students = meta.value("studentCount", 0) + 1;

  int subjectForBind = 0;
  if (body.contains("subject_id") && body["subject_id"].is_number_integer())
    subjectForBind = body["subject_id"].get<int>();
  int typeForBind = 0;
  if (body.contains("type_id") && body["type_id"].is_number_integer())
    typeForBind = body["type_id"].get<int>();
  else if (body.contains("homework_type") && body["homework_type"].is_number_integer())
    typeForBind = body["homework_type"].get<int>();
  if (subjectForBind < 0 || typeForBind < 0) return jsonError("无效的学科ID", 400);

  json bind;
  std::string bindErr;
  if (!addUuid(store, (int)sidNum, uidRaw, &meta, students, subjectForBind, typeForBind, bind, bindErr))
    return jsonError(bindErr, 400);
  bool added = bind.value("added", false);
  json ordered = bind.value("uuids", json::object());

  // 绑卡只管绑卡，不顺手把人记成已交。
  // 三维绑卡必须传 subject_id/type_id，若沿用「传了就登记」，
  // 老师一发卡就等于替学生交了作业，刷卡反而提示「之前就交过了」。
  // 想同时登记的调用方显式传 submit: true。
  bool alsoSubmit = (body.contains("submit") && body["submit"].is_boolean() && body["submit"].get<bool>())
                 || (body.contains("also_submit") && body["also_submit"].is_boolean() && body["also_submit"].get<bool>());
  json submission = json(nullptr);
  if (alsoSubmit && body.contains("subject_id") && !body["subject_id"].is_null()) {
    int subjectId = -1;
    if (body["subject_id"].is_number_integer()) subjectId = body["subject_id"].get<int>();
    else if (body["subject_id"].is_string()) {
      try { subjectId = std::stoi(body["subject_id"].get<std::string>()); } catch (...) {}
    }
    if (subjectId < 0) return jsonError("无效的学科ID", 400);

    std::string targetDate = isoDate(todayLocal());
    if (body.contains("target_date") && body["target_date"].is_string() &&
        !body["target_date"].get<std::string>().empty())
      targetDate = body["target_date"].get<std::string>();

    int typeId = -1;
    if (body.contains("type_id") && body["type_id"].is_number_integer())
      typeId = body["type_id"].get<int>();

    bool changed = false;
    std::vector<int> typesDone;
    std::string err;
    if (!hwSubmit(store, password, (int)sidNum, subjectId, typeId, targetDate, changed, typesDone, err))
      return jsonError(err, 400);

    submission = json::object();
    submission["submitted"] = true;
    submission["changed"] = changed;
    submission["typesDone"] = typesDone;
  }

  json out;
  out["message"] = added ? "已追加" : "已更新";
  out["class_id"] = classId;
  out["added"] = added;
  out["count"] = bind.value("count", 0);
  out["uuids"] = ordered;
  out["submission"] = submission;
  return jsonResponse(out);
}

inline Response routeUuidsPost(const Request& req, const AppState& st) {
  std::string classId = getClassId(req.path);
  json body;
  try { body = json::parse(req.body.empty() ? "{}" : req.body); }
  catch (...) { return jsonError("请求体不是合法 JSON", 400); }

  json mapping = (body.is_object() && body.contains("uuids")) ? body["uuids"] : body;
  if (!mapping.is_object()) return jsonError("缺少 uuids（学号 -> UID 的 dict）", 400);

  std::string password = req.header("x-password");
  std::string passwordHash = req.header("x-password-hash");
  if (password.empty() || passwordHash.empty()) return jsonError("需要密码验证", 401);

  LocalStore store = classStore(st, classId);
  auto storedHash = store.get("password_hash");
  if (storedHash && !storedHash->empty() && *storedHash != passwordHash)
    return jsonError("密码错误", 401);

  json outUuids;
  int count = 0;
  std::string err;
  if (!saveUuidsMap(store, mapping, outUuids, count, err)) return jsonError(err, 400);

  json out;
  out["message"] = "已保存";
  out["class_id"] = classId;
  out["count"] = count;
  out["uuids"] = outUuids;
  return jsonResponse(out);
}

inline Response routeTemplate() {
  Response r = textResponse(TEMPLATE_TEXT);
  r.headers["Content-Disposition"] =
      "attachment; filename=\"template.md\"; filename*=UTF-8''" + urlEncodeUtf8("班级数据收集指令.md");
  return r;
}

}  // namespace osc
