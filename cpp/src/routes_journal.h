// 历程子系统路由（对应 python/v0.46 backend/journal.py + api.py 的 journal 段）
// v0.47：存储改 AES-256-GCM（JNSF1: 前缀），四个端点统一 x-password 鉴权
#pragma once
#include "src/core.h"

namespace osc {

// 班级密码校验：通过返回 nullopt，否则返回该直接返回的错误响应。
// 与 routeClassGet 等端点的口径一致（storedHash 存在时才比对，历史班级靠解密兜底）。
inline std::optional<Response> requireClassPassword(const Request& req, const AppState& st,
                                                    const std::string& classId,
                                                    std::string& password) {
  password = req.header("x-password");
  std::string passwordHash = req.header("x-password-hash");

  if (password.empty()) return jsonError("缺少密码参数", 400);
  if (passwordHash.empty()) return jsonError("缺少密码哈希参数", 400);

  LocalStore store = classStore(st, classId);
  auto storedHash = store.get("password_hash");
  if (storedHash && !storedHash->empty() && *storedHash != passwordHash)
    return jsonError("密码错误", 401);

  return std::nullopt;
}

// 逗号分隔的 id 列表
inline std::vector<std::string> splitComma(const std::string& s) {
  std::vector<std::string> out;
  size_t pos = 0;
  while (pos <= s.size()) {
    size_t comma = s.find(',', pos);
    std::string piece = s.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
    while (!piece.empty() && isspace((unsigned char)piece.front())) piece.erase(0, 1);
    while (!piece.empty() && isspace((unsigned char)piece.back())) piece.pop_back();
    if (!piece.empty()) out.push_back(piece);
    if (comma == std::string::npos) break;
    pos = comma + 1;
  }
  return out;
}

// GET /api/class/{id}/journal-status?ids=1,2,3
// 探测存储形态，网页端据此判断是否需要把旧版明文迁移成密文
inline Response routeJournalStatus(const Request& req, const AppState& st) {
  std::string classId = getClassId(req.path);
  if (classId.empty()) return jsonError("缺少班级 ID", 400);

  std::vector<std::string> ids = splitComma(req.param("ids"));
  if (ids.size() > 500) return jsonError("一次最多检查 500 名学生", 400);

  std::string password;
  if (auto err = requireClassPassword(req, st, classId, password)) return *err;

  LocalStore store = classStore(st, classId);
  return jsonResponse(inspectJournals(store, ids));
}

// POST /api/class/{id}/journal-migrate  body: {"ids":[...]}
// 把旧版明文历程原地改写成密文 —— 旧明文不保留，幂等
inline Response routeJournalMigrate(const Request& req, const AppState& st) {
  std::string classId = getClassId(req.path);
  if (classId.empty()) return jsonError("缺少班级 ID", 400);

  json body;
  try { body = json::parse(req.body.empty() ? "{}" : req.body); }
  catch (...) { return jsonError("请求体不是合法 JSON", 400); }

  std::vector<std::string> ids;
  if (body.is_object() && body.contains("ids") && body["ids"].is_array()) {
    for (const auto& it : body["ids"]) {
      if (it.is_string()) ids.push_back(it.get<std::string>());
      else if (it.is_number_integer()) ids.push_back(std::to_string(it.get<long long>()));
    }
  }
  if (ids.size() > 500) return jsonError("一次最多迁移 500 名学生", 400);

  std::string password;
  if (auto err = requireClassPassword(req, st, classId, password)) return *err;

  LocalStore store = classStore(st, classId);
  return jsonResponse(migrateJournals(store, ids, password));
}

// 读历程并把错误码翻成响应；成功时 text 为明文
inline Response routeJournalOne(const Request& req, const AppState& st) {
  std::string classId = getClassId(req.path);
  if (classId.empty()) return jsonError("缺少班级 ID", 400);

  std::smatch m;
  std::regex re("/journal/([A-Za-z0-9_-]+)");
  std::string sid;
  if (std::regex_search(req.path, m, re)) sid = m.str(1);
  if (!validStudentId(sid)) return jsonError("无效的学号", 400);

  std::string password;
  if (auto err = requireClassPassword(req, st, classId, password)) return *err;

  LocalStore store = classStore(st, classId);
  std::string text;
  int rc = readJournal(store, sid, password, text);
  if (rc == 1) return jsonError("需要密码才能读取历程", 401);
  if (rc == 2) return jsonError("密码错误", 401);

  json out;
  out["student_id"] = sid;
  out["journal"] = text;
  out["length"] = utf8Length(text);
  return jsonResponse(out);
}

inline Response routeJournalsBatch(const Request& req, const AppState& st) {
  std::string classId = getClassId(req.path);
  if (classId.empty()) return jsonError("缺少班级 ID", 400);

  std::string idsParam = req.param("ids");
  std::vector<std::string> ids;
  {
    size_t pos = 0;
    while (pos <= idsParam.size()) {
      size_t comma = idsParam.find(',', pos);
      std::string piece = idsParam.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
      // trim
      while (!piece.empty() && isspace((unsigned char)piece.front())) piece.erase(0, 1);
      while (!piece.empty() && isspace((unsigned char)piece.back())) piece.pop_back();
      if (!piece.empty()) ids.push_back(piece);
      if (comma == std::string::npos) break;
      pos = comma + 1;
    }
  }
  if (ids.size() > 200) return jsonError("一次最多查询 200 名学生", 400);

  std::string password;
  if (auto err = requireClassPassword(req, st, classId, password)) return *err;

  LocalStore store = classStore(st, classId);
  json journals = json::object();
  for (auto& raw : ids) {
    if (!validStudentId(raw)) continue;
    std::string text;
    int rc = readJournal(store, raw, password, text);
    if (rc == 1) return jsonError("需要密码才能读取历程", 401);
    if (rc == 2) return jsonError("密码错误", 401);
    json item;
    item["journal"] = text;
    item["length"] = utf8Length(text);
    journals[raw] = item;
  }
  json out;
  out["journals"] = journals;
  return jsonResponse(out);
}

inline Response routeJournalAppend(const Request& req, const AppState& st) {
  std::string classId = getClassId(req.path);
  if (classId.empty()) return jsonError("缺少班级 ID", 400);

  json body;
  try { body = json::parse(req.body.empty() ? "{}" : req.body); }
  catch (...) { return jsonError("请求体不是合法 JSON", 400); }
  if (!body.is_object()) return jsonError("请求体不是合法 JSON", 400);

  // student_id 允许字符串或整数，与 JS/Python 的 String() 归一化一致
  std::string sid;
  if (body.contains("student_id")) {
    if (body["student_id"].is_string()) {
      sid = body["student_id"].get<std::string>();
    } else if (body["student_id"].is_number_integer()) {
      sid = std::to_string(body["student_id"].get<long long>());
    }
  }
  if (!validStudentId(sid)) return jsonError("缺少或非法的 student_id", 400);

  std::string content = body.contains("content") && body["content"].is_string()
                            ? body["content"].get<std::string>() : std::string();
  if (content.empty()) return jsonError("content 不能为空", 400);
  {
    size_t b = content.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return jsonError("content 不能为空", 400);
  }

  std::string opName = body.value("operator_name", "");
  std::string op = body.value("operator", "");
  std::string opRole = body.value("operator_role", "");

  std::string password;
  if (auto err = requireClassPassword(req, st, classId, password)) return *err;

  LocalStore store = classStore(st, classId);
  std::string old;
  int rc = readJournal(store, sid, password, old);
  if (rc == 1) return jsonError("需要密码才能读取历程", 401);
  if (rc == 2) return jsonError("密码错误", 401);

  if (utf8Length(old) + utf8Length(content) > JOURNAL_MAX_LEN)
    return jsonError("历程内容超出上限（" + std::to_string(JOURNAL_MAX_LEN) + " 字符）", 400);

  std::string stamp = nowStamp();
  std::string who = !opName.empty() ? opName : (!op.empty() ? op : "未知");
  std::string tag = (opRole == "user") ? "" : ("〔" + who + "〕");
  std::string block = "[" + stamp + "]" + tag + " " + content + "\n";

  std::string next = old + block;
  writeJournal(store, sid, next, password);

  json out;
  out["message"] = "已追加";
  out["student_id"] = sid;
  out["appended"] = block;
  out["journal"] = next;
  out["length"] = utf8Length(next);
  return jsonResponse(out);
}

inline Response routeJournalExport(const Request& req, const AppState& st) {
  std::string classId = getClassId(req.path);
  if (classId.empty()) return jsonError("缺少班级 ID", 400);

  std::string idsParam = req.param("ids");
  std::string namesParam = req.param("names");

  std::vector<std::string> ids, names;
  auto split = [](const std::string& s, std::vector<std::string>& out) {
    size_t pos = 0;
    while (pos <= s.size()) {
      size_t comma = s.find(',', pos);
      std::string piece = s.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
      while (!piece.empty() && isspace((unsigned char)piece.front())) piece.erase(0, 1);
      while (!piece.empty() && isspace((unsigned char)piece.back())) piece.pop_back();
      if (!piece.empty()) out.push_back(piece);
      if (comma == std::string::npos) break;
      pos = comma + 1;
    }
  };
  split(idsParam, ids);
  split(namesParam, names);

  std::string password;
  if (auto err = requireClassPassword(req, st, classId, password)) return *err;

  LocalStore store = classStore(st, classId);
  std::string stamp = nowStamp();

  std::string full;
  full += "========================================\n";
  full += "学生历程导出\n";
  full += "导出时间：" + stamp + "\n";
  full += "学生人数：" + std::to_string(ids.size()) + "\n";
  full += "========================================\n\n";

  for (size_t i = 0; i < ids.size(); ++i) {
    std::string sid = ids[i];
    if (!validStudentId(sid)) continue;
    std::string name = i < names.size() ? names[i] : "";
    std::string text;
    int rc = readJournal(store, sid, password, text);
    if (rc == 1) return jsonError("需要密码才能读取历程", 401);
    if (rc == 2) return jsonError("密码错误", 401);
    full += "---------- " + (name.empty() ? std::string("未知") : name) + "（学号 " + sid + "） ----------\n";
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) full += "（暂无历程记录）\n";
    else {
      std::string trimmed = text;
      if (!trimmed.empty() && trimmed.back() == '\n') trimmed.pop_back();
      full += trimmed + "\n";
    }
    full += "\n";
  }

  Response r = textResponse(full, 200, "text/plain; charset=utf-8");
  char name[64];
  snprintf(name, sizeof(name), "journals_%04d-%02d-%02d.txt",
           todayLocal().y, todayLocal().m, todayLocal().d);
  r.headers["Content-Disposition"] = std::string("attachment; filename=\"") + name + "\"";
  return r;
}

}  // namespace osc
