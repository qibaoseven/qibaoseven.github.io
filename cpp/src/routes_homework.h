// 作业子系统路由（对应 python/v0.46 backend/api.py 的 homework 段）
#pragma once
#include "src/core.h"
#include "src/uuids.h"

namespace osc {

inline Response routeHomeworkInit(const Request& req, const AppState& st) {
  std::string classId = getClassId(req.path);
  json body;
  try { body = json::parse(req.body.empty() ? "{}" : req.body); }
  catch (...) { return jsonError("请求体不是合法 JSON", 400); }

  if (!body.contains("student_count") || !body["student_count"].is_number())
    return jsonError("学生数量必须大于0", 400);
  if (!body.contains("subject_count") || !body["subject_count"].is_number())
    return jsonError("学科数量必须大于0", 400);
  if (!body.contains("subject_names") || !body["subject_names"].is_object())
    return jsonError("请提供学科名称映射,格式: { \"0\": \"语文\", \"1\": \"数学\" }", 400);

  std::string password = req.header("x-password");
  std::string passwordHash = req.header("x-password-hash");
  if (password.empty() || passwordHash.empty()) return jsonError("需要密码验证", 401);

  LocalStore store = classStore(st, classId);
  auto storedHash = store.get("password_hash");
  if (storedHash && !storedHash->empty() && *storedHash != passwordHash)
    return jsonError("密码错误", 401);

  int studentCount = body["student_count"].get<int>();
  int subjectCount = body["subject_count"].get<int>();
  if (studentCount < 1) return jsonError("学生数量必须大于0", 400);
  if (subjectCount < 1) return jsonError("学科数量必须大于0", 400);

  json names = body["subject_names"];
  json normalized = json::object();
  for (int i = 0; i < subjectCount; ++i) {
    json v;
    std::string key = std::to_string(i);
    if (names.contains(key)) v = names[key];
    if (v.is_null()) return jsonError("学科名称映射不完整,需要包含 0 到 " +
                                      std::to_string(subjectCount - 1) + " 的所有学科", 400);
    std::string text = v.is_string() ? v.get<std::string>() : "";
    if (text.empty()) return jsonError("学科 " + std::to_string(i) + " 的名称不能为空", 400);
    normalized[std::to_string(i)] = text;
  }

  auto existing = store.get("homework_meta");
  if (existing && !existing->empty())
    return jsonError("该班级已初始化作业系统,如需重新初始化请先删除数据", 400);

  // 作业种类（可选）：{ "0": ["练习与测试", "试卷"] }
  json typesMap = json::object();
  if (body.contains("types") && body["types"].is_object()) {
    for (auto it = body["types"].begin(); it != body["types"].end(); ++it) {
      int idx = -1;
      try { idx = std::stoi(it.key()); } catch (...) { continue; }
      if (idx < 0 || idx >= subjectCount) continue;
      const json& arr = it.value();
      if (!arr.is_array()) continue;
      json names = json::array();
      for (const auto& x : arr) {
        if (!x.is_string()) continue;
        std::string t = trimStr(x.get<std::string>());
        if (t.empty()) continue;
        bool dup = false;
        for (const auto& y : names) if (y.is_string() && y.get<std::string>() == t) dup = true;
        if (!dup) names.push_back(t);
      }
      if (!names.empty()) typesMap[std::to_string(idx)] = names;
    }
  }

  Date start = todayLocal();
  if (body.contains("start_date") && body["start_date"].is_string()) {
    Date parsed;
    if (parseDate(body["start_date"].get<std::string>(), parsed)) start = parsed;
  }

  int actualStudents = studentCount + 1;
  HwData data(1, std::vector<std::vector<int>>(actualStudents,
              std::vector<int>(subjectCount, 0)));
  if (!hwSave(store, data, password)) return jsonError("保存作业数据失败", 400);

  json meta;
  meta["studentCount"] = studentCount;
  meta["subjectCount"] = subjectCount;
  meta["subjectNames"] = normalized;
  meta["types"] = typesMap;
  time_t t = time(nullptr);
  struct tm g;
#ifdef _WIN32
  gmtime_s(&g, &t);
#else
  gmtime_r(&t, &g);
#endif
  char stamp[40];
  snprintf(stamp, sizeof(stamp), "%04d-%02d-%02dT%02d:%02d:%02d.000Z",
           g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec);
  meta["initializedAt"] = stamp;
  meta["startDate"] = isoDate(start);
  store.set("homework_meta", meta.dump(-1, ' ', false));
  store.set("homework_types", "{}");

  json out, outMeta;
  out["success"] = true;
  out["message"] = "作业系统初始化成功";
  outMeta["studentCount"] = studentCount;
  outMeta["subjectCount"] = subjectCount;
  outMeta["subjectNames"] = normalized;
  outMeta["types"] = typesMap;
  outMeta["actualStudents"] = actualStudents;
  outMeta["startDate"] = isoDate(start);
  out["meta"] = outMeta;
  return jsonResponse(out);
}

inline Response routeHomeworkMeta(const Request& req, const AppState& st) {
  LocalStore store = classStore(st, getClassId(req.path));
  auto raw = store.get("homework_meta");
  if (!raw || raw->empty()) return jsonError("作业系统未初始化", 404);
  try { return jsonResponse(json::parse(*raw)); }
  catch (...) { return jsonError("作业系统未初始化", 404); }
}

inline Response routeHomeworkStatus(const Request& req, const AppState& st) {
  LocalStore store = classStore(st, getClassId(req.path));
  auto raw = store.get("homework_meta");
  bool init = raw && !raw->empty();
  json out;
  out["initialized"] = init;
  out["message"] = init ? "作业系统已初始化" : "作业系统未初始化";
  return jsonResponse(out);
}

// GET /api/class/{id}/homework/items?date=YYYY-MM-DD
// 当天「每人每项」的已交矩阵。项级 UI 靠它精确置灰，不能只看科目位。
inline Response routeHomeworkItems(const Request& req, const AppState& st) {
  std::string classId = getClassId(req.path);
  if (classId.empty()) return jsonError("class not right", 401, "CLASS_NOT_RIGHT");

  std::string dateParam = req.param("date");
  std::string date = dateParam.empty() ? isoDate(todayLocal()) : dateParam;
  Date parsed;
  if (!parseDate(date, parsed)) return jsonError("无效的日期，应为 YYYY-MM-DD", 400);
  date = isoDate(parsed);

  std::string password = req.header("x-password");
  std::string passwordHash = req.header("x-password-hash");
  if (password.empty() || passwordHash.empty()) return jsonError("需要密码验证", 401);

  LocalStore store = classStore(st, classId);
  auto classData = store.get("data");
  if (!classData || classData->empty())
    return jsonError("class not right", 401, "CLASS_NOT_RIGHT");
  auto storedHash = store.get("password_hash");
  if (storedHash && !storedHash->empty() && *storedHash != passwordHash)
    return jsonError("密码错误", 401, "BAD_PASSWORD");

  json meta = json::object();
  auto metaRaw = store.get("homework_meta");
  if (metaRaw && !metaRaw->empty()) { try { meta = json::parse(*metaRaw); } catch (...) {} }

  std::vector<ReqItem> items = requiredForDate(store, date);
  json marks = json::object();
  if (!items.empty()) {
    HwData data;
    if (hwLoad(store, password, data)) {
      int students = data.empty() ? 0 : (int)data[0].size();
      TypeStore typeSets = loadTypeSets(store, &meta, students);
      marks = itemMarksForDate(data, meta, typeSets, parsed, items);
    }
  }

  json out;
  out["class_id"] = classId;
  out["date"] = date;
  out["items"] = reqItemsToJson(items);
  out["subjectNames"] = meta.value("subjectNames", json::object());
  out["types"] = meta.value("types", json::object());
  out["studentCount"] = meta.value("studentCount", 0);
  out["marks"] = marks;
  return jsonResponse(out);
}

inline Response routeHomeworkRequired(const Request& req, const AppState& st) {
  std::string classId = getClassId(req.path);
  if (classId.empty()) return jsonError("class not right", 401, "CLASS_NOT_RIGHT");

  std::string dateParam = req.param("date");
  std::string date = dateParam.empty() ? isoDate(todayLocal()) : dateParam;
  Date parsed;
  if (!parseDate(date, parsed)) return jsonError("无效的日期，应为 YYYY-MM-DD", 400);
  date = isoDate(parsed);

  std::string password = req.header("x-password");
  std::string passwordHash = req.header("x-password-hash");
  if (password.empty() || passwordHash.empty()) return jsonError("需要密码验证", 401);

  LocalStore store = classStore(st, classId);
  auto classData = store.get("data");
  if (!classData || classData->empty())
    return jsonError("class not right", 401, "CLASS_NOT_RIGHT");

  auto storedHash = store.get("password_hash");
  if (storedHash && !storedHash->empty() && *storedHash != passwordHash)
    return jsonError("密码错误", 401, "BAD_PASSWORD");

  json meta = json::object();
  auto metaRaw = store.get("homework_meta");
  if (metaRaw && !metaRaw->empty()) { try { meta = json::parse(*metaRaw); } catch (...) {} }

  std::vector<ReqItem> items = requiredForDate(store, date);
  // 设备只认科目号：把项级清单压成科目并集返回
  std::vector<int> required = reqSubjectsOf(items);
  int studentCount = meta.value("studentCount", 0);

  int submitted = 0;
  int itemsSubmitted = 0;
  if (!items.empty()) {
    HwData data;
    try {
      if (hwLoad(store, password, data)) {
        int students = data.empty() ? 0 : (int)data[0].size();
        TypeStore typeSets = loadTypeSets(store, &meta, students);
        itemsSubmitted = countSubmittedTyped(data, meta, typeSets, parsed, items);
        // 设备那边一格 = "某学生的某科"，按格子数报
        if (!data.empty()) {
          const auto& lastDay = data.back();
          for (const auto& row : lastDay)
            for (int sub : required)
              if (sub < (int)row.size() && row[sub] == 1) ++submitted;
        }
      }
    } catch (...) { submitted = 0; }
  }

  json out;
  out["class_id"] = classId;
  out["date"] = date;
  out["required"] = required;
  out["items"] = reqItemsToJson(items);
  out["subjectNames"] = meta.value("subjectNames", json::object());
  out["types"] = meta.value("types", json::object());
  out["studentCount"] = studentCount;
  out["submitted"] = submitted;
  out["total"] = (int)required.size() * studentCount;
  out["itemsTotal"] = requiredTotal(meta, studentCount, items);
  out["itemsSubmitted"] = itemsSubmitted;
  return jsonResponse(out);
}

inline Response routeHomeworkGet(const Request& req, const AppState& st) {
  std::string password = req.header("x-password");
  std::string passwordHash = req.header("x-password-hash");
  if (password.empty() || passwordHash.empty()) return jsonError("需要密码验证", 401);

  LocalStore store = classStore(st, getClassId(req.path));
  auto storedHash = store.get("password_hash");
  if (storedHash && !storedHash->empty() && *storedHash != passwordHash)
    return jsonError("密码错误", 401);

  HwData data;
  bool exists = false;
  try { exists = hwLoad(store, password, data); }
  catch (...) { return jsonError("密码错误", 401); }
  if (!exists) return jsonError("作业数据不存在", 404);

  json out = hwDateRange(data);
  out["data"] = data;
  return jsonResponse(out);
}

inline Response routeHomeworkRaw(const Request& req, const AppState& st) {
  LocalStore store = classStore(st, getClassId(req.path));
  auto raw = store.get("homework_data");
  if (!raw || raw->empty()) return jsonError("作业数据不存在", 404);

  std::vector<uint8_t> buf;
  base64Decode(*raw, buf);

  json meta = json::object();
  auto metaRaw = store.get("homework_meta");
  if (metaRaw && !metaRaw->empty()) { try { meta = json::parse(*metaRaw); } catch (...) {} }

  json out;
  out["data"] = *raw;
  out["meta"] = meta.empty() ? json(nullptr) : meta;
  out["encoding"] = "base64";
  out["size"] = (long long)buf.size();
  return jsonResponse(out);
}

inline Response routeHomeworkDelete(const Request& req, const AppState& st) {
  std::string password = req.header("x-password");
  std::string passwordHash = req.header("x-password-hash");
  if (password.empty() || passwordHash.empty()) return jsonError("需要密码验证", 401);

  LocalStore store = classStore(st, getClassId(req.path));
  auto storedHash = store.get("password_hash");
  if (storedHash && !storedHash->empty() && *storedHash != passwordHash)
    return jsonError("密码错误", 401);

  store.del("homework_data");
  store.del("homework_meta");
  json out;
  out["message"] = "作业数据已删除";
  return jsonResponse(out);
}

inline Response routeHomeworkStudent(const Request& req, const AppState& st) {
  std::smatch m;
  std::regex re("/student/(\\d+)");
  if (!std::regex_search(req.path, m, re)) return jsonError("无效的学生ID", 400);
  int studentId = atoi(m.str(1).c_str());
  if (studentId <= 0) return jsonError("无效的学生ID", 400);

  std::string password = req.header("x-password");
  std::string passwordHash = req.header("x-password-hash");
  if (password.empty() || passwordHash.empty()) return jsonError("需要密码验证", 401);

  LocalStore store = classStore(st, getClassId(req.path));
  auto storedHash = store.get("password_hash");
  if (storedHash && !storedHash->empty() && *storedHash != passwordHash)
    return jsonError("密码错误", 401);

  std::string targetDate = req.param("date");
  HwData data;
  bool exists = false;
  try { exists = hwLoad(store, password, data); }
  catch (...) { return jsonError("密码错误", 401); }
  if (!exists) return jsonError("作业数据不存在", 404);

  if (!targetDate.empty()) {
    Date parsed;
    if (!parseDate(targetDate, parsed)) return jsonError("无效的日期", 400);
    int totalDays = (int)data.size();
    Date from = addDays(todayLocal(), -(totalDays - 1));
    int idx = daysBetween(parsed, from);
    if (idx < 0 || idx >= totalDays || studentId >= (int)data[idx].size())
      return jsonError("未找到数据", 404);
    json out;
    out["date"] = targetDate;
    out["studentId"] = studentId;
    out["homework"] = data[idx][studentId];
    return jsonResponse(out);
  }

  int totalDays = (int)data.size();
  Date from = addDays(todayLocal(), -(totalDays - 1));
  json arr = json::array();
  for (int day = 0; day < totalDays; ++day) {
    if (studentId >= (int)data[day].size()) continue;
    json item;
    item["date"] = isoDate(addDays(from, day));
    item["homework"] = data[day][studentId];
    arr.push_back(item);
  }
  json out;
  out["studentId"] = studentId;
  out["data"] = arr;
  return jsonResponse(out);
}

inline Response routeHomeworkUpdate(const Request& req, const AppState& st) {
  std::string classId = getClassId(req.path);
  json body;
  try { body = json::parse(req.body.empty() ? "{}" : req.body); }
  catch (...) { return jsonError("请求体不是合法 JSON", 400); }
  if (!body.is_object()) return jsonError("请求体不是合法 JSON", 400);

  json sidRaw = body.contains("student_id") ? body["student_id"] : json();
  json uidRaw = body.contains("uid") ? body["uid"]
                : (body.contains("uuid") ? body["uuid"]
                : (body.contains("card_uid") ? body["card_uid"] : json()));
  std::string targetDate = body.value("target_date", "");
  json subjectRaw = body.contains("subject_id") ? body["subject_id"] : json();

  bool isSwipe = sidRaw.is_null();
  if (isSwipe && uidRaw.is_null())
    return jsonError("缺少学生标识: 需要 student_id 或 uid", 400);
  // 设备刷卡：日期一律取北京时间今天；网页按学号提交才需要 target_date
  if (!isSwipe && (targetDate.empty() || subjectRaw.is_null()))
    return jsonError("缺少必要参数: target_date, subject_id", 400);

  std::string password = req.header("x-password");
  std::string passwordHash = req.header("x-password-hash");
  if (password.empty() || passwordHash.empty()) return jsonError("需要密码验证", 401);

  LocalStore store = classStore(st, classId);
  auto classData = store.get("data");
  if (!classData || classData->empty())
    return jsonError("class not right", 401, "CLASS_NOT_RIGHT");

  auto storedHash = store.get("password_hash");
  if (storedHash && !storedHash->empty() && *storedHash != passwordHash)
    return jsonError("密码错误", 401, "BAD_PASSWORD");

  int resolvedId = -1;
  UuidHit cardHit;
  bool hasCard = false;
  if (sidRaw.is_null()) {
    std::vector<int> uid7;
    if (!parseUid(uidRaw, uid7)) return jsonError("缺少或非法的 uid（1~7 字节）", 400);

    json meta0 = json::object();
    auto metaRaw0 = store.get("homework_meta");
    if (metaRaw0 && !metaRaw0->empty()) { try { meta0 = json::parse(*metaRaw0); } catch (...) {} }
    UuidStore us;
    std::string uerr;
    if (!loadUuids(store, &meta0, 0, us, uerr)) return jsonError(uerr, 400);
    if (!findUid(us, uidRaw, cardHit))
      return jsonError("该 UID 尚未绑定学号", 404, "UID_NOT_BOUND");
    hasCard = true;
    resolvedId = cardHit.sid;
  } else {
    if (sidRaw.is_string()) {
      std::string s = sidRaw.get<std::string>();
      for (char c : s) if (!isdigit((unsigned char)c)) return jsonError("无效的学生ID", 400);
      resolvedId = atoi(s.c_str());
    } else if (sidRaw.is_number_integer()) {
      resolvedId = sidRaw.get<int>();
    } else {
      return jsonError("无效的学生ID", 400);
    }
    if (resolvedId <= 0) return jsonError("无效的学生ID", 400);
  }

  // 刷卡路径：卡本身绑死了「学号 + 科目 + 种类」，直接拿这一格去登记
  if (isSwipe) {
    // 老卡只绑了学号（subject = -1），退回用请求里的科目、按整科记
    int cardSubject = cardHit.subject >= 0 ? cardHit.subject
                      : (subjectRaw.is_number_integer() ? subjectRaw.get<int>() : -1);
    if (cardSubject < 0)
      return jsonError("这张卡只绑了学号，没绑科目，请重新绑卡", 400);

    SwipeResult swipe;
    std::string serr;
    if (!submitSwipe(store, password, resolvedId, cardSubject, cardHit.type, swipe, serr))
      return jsonError(serr, 400);

    if (swipe.noRequired) {
      json out;
      out["error"] = "今天没有布置作业";
      out["code"] = "NO_HOMEWORK_TODAY";
      out["target_date"] = swipe.date;
      out["required"] = json::array();
      out["items"] = json::array();
      return jsonResponse(out, 409);
    }
    if (swipe.notRequired) {
      json out;
      out["error"] = "这一项今天不用交";
      out["code"] = "ITEM_NOT_REQUIRED";
      out["target_date"] = swipe.date;
      out["subject_id"] = cardSubject;
      out["type_id"] = cardHit.type >= 0 ? json(cardHit.type) : json(nullptr);
      out["required"] = reqSubjectsOf(swipe.items);
      out["items"] = reqItemsToJson(swipe.items);
      return jsonResponse(out, 409);
    }

    json out;
    out["message"] = swipe.changed ? "更新成功" : "这一项之前就交过了";
    out["student_id"] = resolvedId;
    out["target_date"] = swipe.date;
    out["subject_id"] = cardSubject;
    out["type_id"] = cardHit.type >= 0 ? json(cardHit.type) : json(nullptr);
    out["changed"] = swipe.changed;
    return jsonResponse(out);
  }

  int subjectId;
  if (subjectRaw.is_number_integer()) subjectId = subjectRaw.get<int>();
  else if (subjectRaw.is_string()) {
    try { subjectId = std::stoi(subjectRaw.get<std::string>()); } catch (...) {
      return jsonError("无效的学科ID", 400);
    }
  } else return jsonError("无效的学科ID", 400);

  // 提交前先查「这一项作业要不要交」，不交就不写库（409）
  std::vector<ReqItem> reqItems = requiredForDate(store, targetDate);
  int rawTypeForCheck = -1;
  if (body.contains("type_id") && body["type_id"].is_number_integer())
    rawTypeForCheck = body["type_id"].get<int>();
  else if (body.contains("homework_type") && body["homework_type"].is_number_integer())
    rawTypeForCheck = body["homework_type"].get<int>();
  bool allowed = false;
  for (const auto& it : reqItems) {
    if (it.subject != subjectId) continue;
    if (rawTypeForCheck < 0 || it.type < 0 || it.type == rawTypeForCheck) { allowed = true; break; }
  }
  if (reqItems.empty() || !allowed) {
    json out;
    out["error"] = "not needed to send";
    out["code"] = "SUBJECT_NOT_REQUIRED";
    out["target_date"] = targetDate;
    out["subject_id"] = subjectId;
    out["required"] = reqSubjectsOf(reqItems);
    out["items"] = reqItemsToJson(reqItems);
    return jsonResponse(out, 409);
  }

  HwData data;
  bool exists = false;
  try { exists = hwLoad(store, password, data); }
  catch (...) { return jsonError("密码错误", 401); }
  if (!exists) data = {{{0}, {0}}};   // 0 号机器人 + 1 号学生

  int totalDays = (int)data.size();
  int actualStudents = (int)data[0].size();
  int subjects = (int)data[0][0].size();
  Date from = addDays(todayLocal(), -(totalDays - 1));

  Date target;
  if (!parseDate(targetDate, target)) return jsonError("无效的日期", 400);
  int dayIndex = daysBetween(target, from);
  if (dayIndex < 0) {
    for (int i = 0; i < -dayIndex; ++i)
      data.insert(data.begin(), std::vector<std::vector<int>>(actualStudents,
                                        std::vector<int>(subjects, 0)));
    dayIndex = 0;
  } else if (dayIndex >= totalDays) {
    for (int i = 0; i < dayIndex - totalDays + 1; ++i)
      data.push_back(std::vector<std::vector<int>>(actualStudents, std::vector<int>(subjects, 0)));
  }

  actualStudents = (int)data[0].size();
  subjects = (int)data[0][0].size();
  if (resolvedId <= 0 || resolvedId >= actualStudents)
    return jsonError("无效的学生ID: " + std::to_string(resolvedId), 400);
  if (subjectId < 0 || subjectId >= subjects)
    return jsonError("无效的学科ID: " + std::to_string(subjectId), 400);

  // 作业种类（第四维）：给了 type_id 只记这一种，不给按旧语义"整科已交"
  int typeId = -1;
  if (body.contains("type_id") && !body["type_id"].is_null()) typeId = body["type_id"].is_number_integer() ? body["type_id"].get<int>() : -1;
  else if (body.contains("homework_type") && body["homework_type"].is_number_integer()) typeId = body["homework_type"].get<int>();
  if (typeId < -1) return jsonError("无效的作业种类", 400);

  bool changed = false;
  std::vector<int> typesDone;
  std::string err;
  if (!hwSubmit(store, password, resolvedId, subjectId, typeId, targetDate, changed, typesDone, err))
    return jsonError(err, 400);

  json out;
  out["message"] = "更新成功";
  out["student_id"] = resolvedId;
  out["target_date"] = targetDate;
  out["subject_id"] = subjectId;
  out["type_id"] = typeId < 0 ? json(nullptr) : json(typeId);
  out["typesDone"] = typesDone;
  out["changed"] = changed;
  return jsonResponse(out);
}

inline Response routeHomeworkDay(const Request& req, const AppState& st) {
  json body;
  try { body = json::parse(req.body.empty() ? "{}" : req.body); }
  catch (...) { return jsonError("请求体不是合法 JSON", 400); }

  if (!body.contains("day_data") || !body["day_data"].is_array() || body["day_data"].empty())
    return jsonError("缺少必要参数: day_data", 400);
  std::string targetDate = body.value("target_date", "");
  if (targetDate.empty()) targetDate = isoDate(todayLocal());

  std::string password = req.header("x-password");
  std::string passwordHash = req.header("x-password-hash");
  if (password.empty() || passwordHash.empty()) return jsonError("需要密码验证", 401);

  LocalStore store = classStore(st, getClassId(req.path));
  auto storedHash = store.get("password_hash");
  if (storedHash && !storedHash->empty() && *storedHash != passwordHash)
    return jsonError("密码错误", 401);

  std::vector<std::vector<int>> day;   // 一天的数据：学生 × 学科
  int subjects = -1;
  for (auto& row : body["day_data"]) {
    if (!row.is_array()) return jsonError("学生数据长度不一致", 400);
    if (subjects < 0) subjects = (int)row.size();
    if ((int)row.size() != subjects) return jsonError("学生数据长度不一致", 400);
    std::vector<int> r;
    for (auto& x : row) r.push_back(x.is_number() ? x.get<int>() : 0);
    day.push_back(r);
  }

  HwData data;
  bool exists = false;
  try { exists = hwLoad(store, password, data); }
  catch (...) { return jsonError("密码错误", 401); }

  if (exists && !data.empty()) {
    int existingStudents = (int)data[0].size();
    int existingSubjects = (int)data[0][0].size();
    if (existingStudents != (int)day.size())
      return jsonError("学生数量不匹配: 现有 " + std::to_string(existingStudents) +
                       ", 新数据 " + std::to_string(day.size()), 400);
    if (existingSubjects != subjects)
      return jsonError("学科数量不匹配: 现有 " + std::to_string(existingSubjects) +
                       ", 新数据 " + std::to_string(subjects), 400);

    int totalDays = (int)data.size();
    Date from = addDays(todayLocal(), -(totalDays - 1));
    Date target;
    if (!parseDate(targetDate, target)) return jsonError("无效的日期", 400);
    int dayIndex = daysBetween(target, from);
    if (dayIndex < 0) {
      for (int i = 0; i < -dayIndex; ++i)
        data.insert(data.begin(), std::vector<std::vector<int>>((int)day.size(),
                                          std::vector<int>(subjects, 0)));
      dayIndex = 0;
    } else if (dayIndex >= totalDays) {
      for (int i = 0; i < dayIndex - totalDays + 1; ++i)
        data.push_back(std::vector<std::vector<int>>((int)day.size(), std::vector<int>(subjects, 0)));
    }
    data[dayIndex] = day;
  } else {
    data.push_back(day);
  }

  if (!hwSave(store, data, password)) return jsonError("保存失败", 500);

  // required_items 优先，其次旧的 required_subjects（纯科目号）
  std::vector<ReqItem> items;
  const json* rawItems = nullptr;
  if (body.contains("required_items")) rawItems = &body["required_items"];
  else if (body.contains("required_subjects")) rawItems = &body["required_subjects"];
  if (rawItems) {
    items = setRequiredForDate(store, targetDate, *rawItems);
    // 布置 = 这些项记为未交，种类位也要清，否则上一轮的提交会残留
    json meta = json::object();
    auto metaRaw = store.get("homework_meta");
    if (metaRaw && !metaRaw->empty()) { try { meta = json::parse(*metaRaw); } catch (...) {} }
    int students = meta.value("studentCount", 0);
    resetTypeBitsForDate(store, &meta, targetDate, items, students);
  } else {
    items = requiredForDate(store, targetDate);
  }

  json out;
  out["message"] = "添加成功";
  out["target_date"] = targetDate;
  out["required"] = reqSubjectsOf(items);
  out["items"] = reqItemsToJson(items);
  return jsonResponse(out);
}

}  // namespace osc
