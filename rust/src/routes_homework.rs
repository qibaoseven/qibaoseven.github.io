// 作业子系统（与 python/v0.46 行为对齐）
use serde_json::{json, Map, Value};

use crate::app::*;
use crate::core::*;
use crate::http::{Request, Response};

fn class_id_of(req: &Request) -> Result<String, Response> {
    get_class_id(&req.path).ok_or_else(|| Response::error("class not right", 401, Some("CLASS_NOT_RIGHT")))
}

fn require_class_data(store: &crate::store::Store) -> Result<(), Response> {
    match store.get("data") {
        Some(d) if !d.is_empty() => Ok(()),
        _ => Err(Response::error("class not right", 401, Some("CLASS_NOT_RIGHT"))),
    }
}

fn load_meta(store: &crate::store::Store) -> Value {
    match store.get("homework_meta") {
        Some(raw) if !raw.is_empty() => serde_json::from_str(&raw).unwrap_or_else(|_| json!({})),
        _ => json!({}),
    }
}

pub fn route_homework_init(req: &Request, st: &AppState) -> Response {
    let class_id = match class_id_of(req) {
        Ok(c) => c,
        Err(r) => return r,
    };
    let body: Value = match serde_json::from_str(if req.body.trim().is_empty() { "{}" } else { &req.body }) {
        Ok(v) => v,
        Err(_) => return Response::error("请求体不是合法 JSON", 400, None),
    };

    let student_count = match body.get("student_count").and_then(|v| v.as_i64()) {
        Some(n) => n,
        None => return Response::error("学生数量必须大于0", 400, None),
    };
    let subject_count = match body.get("subject_count").and_then(|v| v.as_i64()) {
        Some(n) => n,
        None => return Response::error("学科数量必须大于0", 400, None),
    };
    let names = match body.get("subject_names") {
        Some(Value::Object(m)) => m.clone(),
        _ => {
            return Response::error(
                "请提供学科名称映射,格式: { \"0\": \"语文\", \"1\": \"数学\" }",
                400,
                None,
            )
        }
    };

    let creds = match Credentials::from(req) {
        Some(c) => c,
        None => return Response::error("需要密码验证", 401, None),
    };
    let store = st.class_store(&class_id);
    if !hash_matches(&store, &creds.hash) {
        return Response::error("密码错误", 401, None);
    }

    if student_count < 1 {
        return Response::error("学生数量必须大于0", 400, None);
    }
    if subject_count < 1 {
        return Response::error("学科数量必须大于0", 400, None);
    }

    let mut normalized = Map::new();
    for i in 0..subject_count {
        let key = i.to_string();
        let v = match names.get(&key) {
            Some(v) => v,
            None => {
                return Response::error(
                    &format!("学科名称映射不完整,需要包含 0 到 {} 的所有学科", subject_count - 1),
                    400,
                    None,
                )
            }
        };
        let text = v.as_str().unwrap_or("");
        if text.is_empty() {
            return Response::error(&format!("学科 {} 的名称不能为空", i), 400, None);
        }
        normalized.insert(key, json!(text));
    }

    let existing = store.get("homework_meta").unwrap_or_default();
    if !existing.is_empty() {
        return Response::error("该班级已初始化作业系统,如需重新初始化请先删除数据", 400, None);
    }

    // 作业种类（可选）：{ "0": ["练习与测试", "试卷"] }
    let mut types_map = Map::new();
    if let Some(Value::Object(m)) = body.get("types") {
        for (k, v) in m {
            let subj: i64 = match k.trim().parse() {
                Ok(n) => n,
                Err(_) => continue,
            };
            if subj < 0 || subj >= subject_count {
                continue;
            }
            if let Value::Array(items) = v {
                let mut names: Vec<Value> = Vec::new();
                for it in items {
                    if let Some(s) = it.as_str() {
                        let t = s.trim();
                        if !t.is_empty() && !names.iter().any(|x| x.as_str() == Some(t)) {
                            names.push(json!(t));
                        }
                    }
                }
                if !names.is_empty() {
                    types_map.insert(subj.to_string(), Value::Array(names));
                }
            }
        }
    }

    let start = match body.get("start_date").and_then(|v| v.as_str()) {
        Some(s) => parse_date(s).unwrap_or_else(today_local),
        None => today_local(),
    };

    let actual_students = (student_count + 1) as usize;
    let subjects = subject_count as usize;
    let data: HwData = vec![vec![vec![0u8; subjects]; actual_students]];
    if !hw_save(&store, &data, &creds.password) {
        return Response::error("保存作业数据失败", 400, None);
    }

    let meta = json!({
        "studentCount": student_count,
        "subjectCount": subject_count,
        "subjectNames": Value::Object(normalized.clone()),
        "types": Value::Object(types_map.clone()),
        "initializedAt": utc_stamp(),
        "startDate": iso_date(&start),
    });
    store.set("homework_meta", &serde_json::to_string(&meta).unwrap_or_default());
    store.delete("homework_types");

    Response::json(
        &json!({
            "success": true,
            "message": "作业系统初始化成功",
            "meta": {
                "studentCount": student_count,
                "subjectCount": subject_count,
                "subjectNames": Value::Object(normalized),
                "types": Value::Object(types_map),
                "actualStudents": actual_students,
                "startDate": iso_date(&start),
            },
        }),
        200,
    )
}

pub fn route_homework_meta(req: &Request, st: &AppState) -> Response {
    let class_id = match get_class_id(&req.path) {
        Some(c) => c,
        None => return Response::error("作业系统未初始化", 404, None),
    };
    let store = st.class_store(&class_id);
    match store.get("homework_meta") {
        Some(raw) if !raw.is_empty() => match serde_json::from_str::<Value>(&raw) {
            Ok(v) => Response::json(&v, 200),
            Err(_) => Response::error("作业系统未初始化", 404, None),
        },
        _ => Response::error("作业系统未初始化", 404, None),
    }
}

pub fn route_homework_status(req: &Request, st: &AppState) -> Response {
    let class_id = match get_class_id(&req.path) {
        Some(c) => c,
        None => return Response::error("class not right", 401, Some("CLASS_NOT_RIGHT")),
    };
    let store = st.class_store(&class_id);
    let init = store
        .get("homework_meta")
        .map(|s| !s.is_empty())
        .unwrap_or(false);
    Response::json(
        &json!({
            "initialized": init,
            "message": if init { "作业系统已初始化" } else { "作业系统未初始化" },
        }),
        200,
    )
}

pub fn route_homework_required(req: &Request, st: &AppState) -> Response {
    let class_id = match class_id_of(req) {
        Ok(c) => c,
        Err(r) => return r,
    };

    let date_text = match req.param("date") {
        Some(d) if !d.is_empty() => d,
        _ => iso_date(&today_local()),
    };
    let date = match parse_date(&date_text) {
        Some(d) => d,
        None => return Response::error("无效的日期，应为 YYYY-MM-DD", 400, None),
    };
    let date_str = iso_date(&date);

    let creds = match Credentials::from(req) {
        Some(c) => c,
        None => return Response::error("需要密码验证", 401, None),
    };
    let store = st.class_store(&class_id);
    if let Err(r) = require_class_data(&store) {
        return r;
    }
    if !hash_matches(&store, &creds.hash) {
        return Response::error("密码错误", 401, Some("BAD_PASSWORD"));
    }

    let meta = load_meta(&store);
    let items = required_for_date(&store, &date_str);
    // 设备只认科目号：把项级清单压成科目并集返回
    let mut required: Vec<usize> = items.iter().map(|(s, _)| *s).collect();
    required.sort_unstable();
    required.dedup();
    let student_count = meta.get("studentCount").and_then(|v| v.as_i64()).unwrap_or(0);
    let mut submitted = 0usize;
    let mut items_submitted = 0usize;
    if !items.is_empty() {
        if let Ok(Some(data)) = hw_load(&store, &creds.password) {
            let students = data.first().map(|d| d.len()).unwrap_or(0);
            let type_sets = load_type_sets(&store, Some(&meta), students);
            items_submitted = count_submitted_typed(&data, &meta, &type_sets, &date, &items);
            // 设备那边一格 = "某学生的某科"，按格子数报
            if let Some(last_day) = data.last() {
                for row in last_day {
                    for s in &required {
                        if *s < row.len() && row[*s] == 1 {
                            submitted += 1;
                        }
                    }
                }
            }
        }
    }

    Response::json(
        &json!({
            "class_id": class_id,
            "date": date_str,
            "required": required.iter().map(|n| json!(*n)).collect::<Vec<Value>>(),
            "items": req_items_to_value(&items),
            "subjectNames": meta.get("subjectNames").cloned().unwrap_or_else(|| json!({})),
            "types": meta.get("types").cloned().unwrap_or_else(|| json!({})),
            "studentCount": student_count,
            "submitted": submitted,
            "total": required.len() * student_count as usize,
            "itemsTotal": required_total(&meta, student_count as usize, &items),
            "itemsSubmitted": items_submitted,
        }),
        200,
    )
}

/// GET /api/class/{id}/homework/items?date=YYYY-MM-DD
/// 当天「每人每项」的已交矩阵。项级 UI 靠它精确置灰，不能只看科目位。
pub fn route_homework_items(req: &Request, st: &AppState) -> Response {
    let class_id = match class_id_of(req) {
        Ok(c) => c,
        Err(r) => return r,
    };

    let date_text = match req.param("date") {
        Some(d) if !d.is_empty() => d,
        _ => iso_date(&today_local()),
    };
    let date = match parse_date(&date_text) {
        Some(d) => d,
        None => return Response::error("无效的日期，应为 YYYY-MM-DD", 400, None),
    };
    let date_str = iso_date(&date);

    let creds = match Credentials::from(req) {
        Some(c) => c,
        None => return Response::error("需要密码验证", 401, None),
    };
    let store = st.class_store(&class_id);
    if let Err(r) = require_class_data(&store) {
        return r;
    }
    if !hash_matches(&store, &creds.hash) {
        return Response::error("密码错误", 401, Some("BAD_PASSWORD"));
    }

    let meta = load_meta(&store);
    let items = required_for_date(&store, &date_str);
    let mut marks = json!({});
    if !items.is_empty() {
        if let Ok(Some(data)) = hw_load(&store, &creds.password) {
            let students = data.first().map(|d| d.len()).unwrap_or(0);
            let type_sets = load_type_sets(&store, Some(&meta), students);
            marks = item_marks_for_date(&data, &meta, &type_sets, &date, &items);
        }
    }

    Response::json(
        &json!({
            "class_id": class_id,
            "date": date_str,
            "items": req_items_to_value(&items),
            "subjectNames": meta.get("subjectNames").cloned().unwrap_or_else(|| json!({})),
            "types": meta.get("types").cloned().unwrap_or_else(|| json!({})),
            "studentCount": meta.get("studentCount").and_then(|v| v.as_i64()).unwrap_or(0),
            "marks": marks,
        }),
        200,
    )
}

pub fn route_homework_get(req: &Request, st: &AppState) -> Response {
    let class_id = match get_class_id(&req.path) {
        Some(c) => c,
        None => return Response::error("class not right", 401, Some("CLASS_NOT_RIGHT")),
    };
    let creds = match Credentials::from(req) {
        Some(c) => c,
        None => return Response::error("需要密码验证", 401, None),
    };
    let store = st.class_store(&class_id);
    if !hash_matches(&store, &creds.hash) {
        return Response::error("密码错误", 401, None);
    }
    let data = match hw_load(&store, &creds.password) {
        Ok(Some(d)) => d,
        Ok(None) => return Response::error("作业数据不存在", 404, None),
        Err(_) => return Response::error("密码错误", 401, None),
    };

    let mut out = hw_date_range(&data);
    out["data"] = json!(data);
    let meta = load_meta(&store);
    Response::json(&out, 200)
}

pub fn route_homework_raw(req: &Request, st: &AppState) -> Response {
    let class_id = match get_class_id(&req.path) {
        Some(c) => c,
        None => return Response::error("class not right", 401, Some("CLASS_NOT_RIGHT")),
    };
    let store = st.class_store(&class_id);
    let raw = store.get("homework_data").unwrap_or_default();
    if raw.is_empty() {
        return Response::error("作业数据不存在", 404, None);
    }
    let meta = match store.get("homework_meta") {
        Some(m) if !m.is_empty() => serde_json::from_str::<Value>(&m).unwrap_or_else(|_| json!({})),
        _ => json!({}),
    };
    let meta_out = if meta.is_object() && meta.as_object().map(|m| m.is_empty()).unwrap_or(false) {
        Value::Null
    } else {
        meta
    };

    use base64::engine::general_purpose::STANDARD as B64;
    use base64::Engine;
    let size = B64.decode(raw.trim()).map(|v| v.len()).unwrap_or(0);

    Response::json(
        &json!({
            "data": raw,
            "meta": meta_out,
            "encoding": "base64",
            "size": size,
        }),
        200,
    )
}

pub fn route_homework_delete(req: &Request, st: &AppState) -> Response {
    let class_id = match get_class_id(&req.path) {
        Some(c) => c,
        None => return Response::error("class not right", 401, Some("CLASS_NOT_RIGHT")),
    };
    let creds = match Credentials::from(req) {
        Some(c) => c,
        None => return Response::error("需要密码验证", 401, None),
    };
    let store = st.class_store(&class_id);
    if !hash_matches(&store, &creds.hash) {
        return Response::error("密码错误", 401, None);
    }
    store.delete("homework_data");
    store.delete("homework_meta");
    Response::json(&json!({"message": "作业数据已删除"}), 200)
}

pub fn route_homework_student(req: &Request, st: &AppState) -> Response {
    // /homework/student/{sid}
    let sid: i64 = match req.path.split("/student/").nth(1) {
        Some(rest) => {
            let digits: String = rest.chars().take_while(|c| c.is_ascii_digit()).collect();
            match digits.parse() {
                Ok(n) => n,
                Err(_) => return Response::error("无效的学生ID", 400, None),
            }
        }
        None => return Response::error("无效的学生ID", 400, None),
    };
    if sid <= 0 {
        return Response::error("无效的学生ID", 400, None);
    }
    let sid = sid as usize;

    let class_id = match get_class_id(&req.path) {
        Some(c) => c,
        None => return Response::error("class not right", 401, Some("CLASS_NOT_RIGHT")),
    };
    let creds = match Credentials::from(req) {
        Some(c) => c,
        None => return Response::error("需要密码验证", 401, None),
    };
    let store = st.class_store(&class_id);
    if !hash_matches(&store, &creds.hash) {
        return Response::error("密码错误", 401, None);
    }
    let data = match hw_load(&store, &creds.password) {
        Ok(Some(d)) => d,
        Ok(None) => return Response::error("作业数据不存在", 404, None),
        Err(_) => return Response::error("密码错误", 401, None),
    };

    let total_days = data.len() as i64;
    let from = date_from_of(&data);

    if let Some(date_text) = req.param("date").filter(|d| !d.is_empty()) {
        let parsed = match parse_date(&date_text) {
            Some(d) => d,
            None => return Response::error("无效的日期", 400, None),
        };
        let idx = (parsed - from).num_days();
        if idx < 0 || idx >= total_days || sid >= data[0].len() {
            return Response::error("未找到数据", 404, None);
        }
        return Response::json(
            &json!({
                "date": date_text,
                "studentId": sid,
                "homework": data[idx as usize][sid],
            }),
            200,
        );
    }

    let mut arr = Vec::new();
    for day in 0..total_days {
        if sid >= data[day as usize].len() {
            continue;
        }
        arr.push(json!({
            "date": iso_date(&(from + chrono::Duration::days(day))),
            "homework": data[day as usize][sid],
        }));
    }
    Response::json(&json!({"studentId": sid, "data": arr}), 200)
}

pub fn route_homework_update(req: &Request, st: &AppState) -> Response {
    let class_id = match get_class_id(&req.path) {
        Some(c) => c,
        None => return Response::error("class not right", 401, Some("CLASS_NOT_RIGHT")),
    };
    let body: Value = match serde_json::from_str(if req.body.trim().is_empty() { "{}" } else { &req.body }) {
        Ok(v) => v,
        Err(_) => return Response::error("请求体不是合法 JSON", 400, None),
    };
    if !body.is_object() {
        return Response::error("请求体不是合法 JSON", 400, None);
    }

    let sid_raw = body.get("student_id");
    let uid_raw = body
        .get("uid")
        .or_else(|| body.get("uuid"))
        .or_else(|| body.get("card_uid"));
    let target_date = body.get("target_date").and_then(|v| v.as_str()).unwrap_or("");
    let subject_raw = body.get("subject_id");

    let is_swipe = sid_raw.map(|v| v.is_null()).unwrap_or(true);
    if is_swipe && uid_raw.map(|v| v.is_null()).unwrap_or(true) {
        return Response::error("缺少学生标识: 需要 student_id 或 uid", 400, None);
    }
    // 设备刷卡：日期一律取北京时间今天；网页按学号提交才需要 target_date
    if !is_swipe && (target_date.is_empty() || subject_raw.is_none()) {
        return Response::error("缺少必要参数: target_date, subject_id", 400, None);
    }

    let creds = match Credentials::from(req) {
        Some(c) => c,
        None => return Response::error("需要密码验证", 401, None),
    };
    let store = st.class_store(&class_id);
    if let Err(r) = require_class_data(&store) {
        return r;
    }
    if !hash_matches(&store, &creds.hash) {
        return Response::error("密码错误", 401, Some("BAD_PASSWORD"));
    }

    // 学生：直接给 student_id，或用 uid 反查（三维表：学号 + 科目 + 种类）
    let mut card_hit: Option<crate::uuids::UuidHit> = None;
    let resolved: usize = if let Some(v) = sid_raw.filter(|v| !v.is_null()) {
        let n = if let Some(n) = v.as_i64() {
            n
        } else if let Some(s) = v.as_str() {
            let s = s.trim();
            if !s.chars().all(|c| c.is_ascii_digit()) || s.is_empty() {
                return Response::error("无效的学生ID", 400, None);
            }
            s.parse::<i64>().unwrap_or(-1)
        } else {
            return Response::error("无效的学生ID", 400, None);
        };
        if n <= 0 {
            return Response::error("无效的学生ID", 400, None);
        }
        n as usize
    } else {
        let uid_value = uid_raw.unwrap();
        if parse_uid(uid_value).is_none() {
            return Response::error("缺少或非法的 uid（1~7 字节）", 400, None);
        }
        let meta = load_meta(&store);
        let ustore = match crate::uuids::load_uuids(&store, Some(&meta), 0) {
            Ok(s) => s,
            Err(msg) => return Response::error(&msg, 400, None),
        };
        match crate::uuids::find_uid(&ustore, uid_value) {
            Some(hit) => {
                let sid = hit.sid;
                card_hit = Some(hit);
                sid
            }
            None => return Response::error("该 UID 尚未绑定学号", 404, Some("UID_NOT_BOUND")),
        }
    };

    // 刷卡路径：卡本身绑死了「学号 + 科目 + 种类」，直接拿这一格去登记
    if is_swipe {
        let hit = card_hit.clone().unwrap();
        // 老卡只绑了学号（subject = -1），退回用请求里的科目、按整科记
        let card_subject: i64 = if hit.subject >= 0 {
            hit.subject
        } else if let Some(v) = subject_raw.and_then(|v| v.as_i64()) {
            v
        } else {
            -1
        };
        if card_subject < 0 {
            return Response::error("这张卡只绑了学号，没绑科目，请重新绑卡", 400, None);
        }
        let swipe = match submit_swipe(&store, &creds.password, resolved, card_subject, hit.r#type) {
            Ok(r) => r,
            Err(msg) => return Response::error(&msg, 400, None),
        };
        if swipe.no_required {
            return Response::json(
                &json!({
                    "error": "今天没有布置作业",
                    "code": "NO_HOMEWORK_TODAY",
                    "target_date": swipe.date,
                    "required": [],
                    "items": [],
                }),
                409,
            );
        }
        if swipe.not_required {
            let mut required: Vec<usize> = swipe.items.iter().map(|(s, _)| *s).collect();
            required.sort_unstable();
            required.dedup();
            return Response::json(
                &json!({
                    "error": "这一项今天不用交",
                    "code": "ITEM_NOT_REQUIRED",
                    "target_date": swipe.date,
                    "subject_id": card_subject,
                    "type_id": if hit.r#type >= 0 { json!(hit.r#type) } else { Value::Null },
                    "required": required.iter().map(|n| json!(*n)).collect::<Vec<Value>>(),
                    "items": req_items_to_value(&swipe.items),
                }),
                409,
            );
        }
        return Response::json(
            &json!({
                "message": if swipe.changed { "更新成功" } else { "这一项之前就交过了" },
                "student_id": resolved,
                "target_date": swipe.date,
                "subject_id": card_subject,
                "type_id": if hit.r#type >= 0 { json!(hit.r#type) } else { Value::Null },
                "changed": swipe.changed,
            }),
            200,
        );
    }

    let subject_id: i64 = if let Some(n) = subject_raw.and_then(|v| v.as_i64()) {
        n
    } else if let Some(s) = subject_raw.and_then(|v| v.as_str()) {
        match s.trim().parse() {
            Ok(n) => n,
            Err(_) => return Response::error("无效的学科ID", 400, None),
        }
    } else {
        return Response::error("无效的学科ID", 400, None);
    };

    // 提交前先查「这一项作业要不要交」，不交就不写库（409）
    let items = required_for_date(&store, target_date);
    let raw_type_for_check = body
        .get("type_id")
        .or_else(|| body.get("homework_type"))
        .or_else(|| body.get("type"))
        .and_then(|v| v.as_i64());
    let allowed = match raw_type_for_check {
        None => items.iter().any(|(a, _)| *a as i64 == subject_id),
        Some(t) => items
            .iter()
            .any(|(a, b)| *a as i64 == subject_id && (b.is_none() || b.map(|x| x as i64) == Some(t))),
    };
    if items.is_empty() || !allowed {
        let mut required: Vec<usize> = items.iter().map(|(s, _)| *s).collect();
        required.sort_unstable();
        required.dedup();
        return Response::json(
            &json!({
                "error": "not needed to send",
                "code": "SUBJECT_NOT_REQUIRED",
                "target_date": target_date,
                "subject_id": subject_id,
                "required": required.iter().map(|n| json!(*n)).collect::<Vec<Value>>(),
                "items": req_items_to_value(&items),
            }),
            409,
        );
    }

    let type_id: Option<usize> = match body
        .get("type_id")
        .or_else(|| body.get("homework_type"))
        .or_else(|| body.get("type"))
    {
        None | Some(Value::Null) => None,
        Some(v) => {
            let n = if let Some(n) = v.as_i64() {
                n
            } else if let Some(s) = v.as_str() {
                match s.trim().parse::<i64>() {
                    Ok(n) => n,
                    Err(_) => return Response::error("无效的作业种类", 400, None),
                }
            } else {
                return Response::error("无效的作业种类", 400, None);
            };
            if n < 0 {
                return Response::error("无效的作业种类", 400, None);
            }
            Some(n as usize)
        }
    };

    let (changed, types_done) = match hw_submit(
        &store,
        &creds.password,
        resolved,
        subject_id as usize,
        type_id,
        target_date,
    ) {
        Ok(v) => v,
        Err(msg) => return Response::error(&msg, 400, None),
    };

    Response::json(
        &json!({
            "message": "更新成功",
            "student_id": resolved,
            "target_date": target_date,
            "subject_id": subject_id,
            "type_id": type_id,
            "typesDone": types_done.iter().map(|n| json!(*n)).collect::<Vec<Value>>(),
            "changed": changed,
        }),
        200,
    )
}


pub fn route_homework_day(req: &Request, st: &AppState) -> Response {
    let class_id = match get_class_id(&req.path) {
        Some(c) => c,
        None => return Response::error("class not right", 401, Some("CLASS_NOT_RIGHT")),
    };
    let body: Value = match serde_json::from_str(if req.body.trim().is_empty() { "{}" } else { &req.body }) {
        Ok(v) => v,
        Err(_) => return Response::error("请求体不是合法 JSON", 400, None),
    };
    let day_raw = match body.get("day_data") {
        Some(Value::Array(a)) if !a.is_empty() => a.clone(),
        _ => return Response::error("缺少必要参数: day_data", 400, None),
    };
    let target_date = match body.get("target_date").and_then(|v| v.as_str()) {
        Some(s) if !s.is_empty() => s.to_string(),
        _ => iso_date(&today_local()),
    };

    let creds = match Credentials::from(req) {
        Some(c) => c,
        None => return Response::error("需要密码验证", 401, None),
    };
    let store = st.class_store(&class_id);
    if !hash_matches(&store, &creds.hash) {
        return Response::error("密码错误", 401, None);
    }

    let mut day: Vec<Vec<u8>> = Vec::new();
    let mut subjects: Option<usize> = None;
    for row in day_raw.iter() {
        let items = match row {
            Value::Array(a) => a,
            _ => return Response::error("学生数据长度不一致", 400, None),
        };
        if subjects.is_none() {
            subjects = Some(items.len());
        }
        if Some(items.len()) != subjects {
            return Response::error("学生数据长度不一致", 400, None);
        }
        let mut r = Vec::new();
        for x in items {
            r.push(x.as_i64().unwrap_or(0) as u8);
        }
        day.push(r);
    }
    let subjects = subjects.unwrap_or(0);

    let mut data = match hw_load(&store, &creds.password) {
        Ok(Some(d)) => d,
        Ok(None) => Vec::new(),
        Err(_) => return Response::error("密码错误", 401, None),
    };

    if !data.is_empty() {
        let existing_students = data[0].len();
        let existing_subjects = data[0][0].len();
        if existing_students != day.len() {
            return Response::error(
                &format!("学生数量不匹配: 现有 {}, 新数据 {}", existing_students, day.len()),
                400,
                None,
            );
        }
        if existing_subjects != subjects {
            return Response::error(
                &format!("学科数量不匹配: 现有 {}, 新数据 {}", existing_subjects, subjects),
                400,
                None,
            );
        }

        let target = match parse_date(&target_date) {
            Some(d) => d,
            None => return Response::error("无效的日期", 400, None),
        };
        let from = date_from_of(&data);
        let mut day_index = (target - from).num_days();
        let actual_students = data[0].len();
        if day_index < 0 {
            for _ in 0..(-day_index) {
                data.insert(0, vec![vec![0u8; subjects]; actual_students]);
            }
            day_index = 0;
        } else if day_index as usize >= data.len() {
            let extra = day_index as usize - data.len() + 1;
            for _ in 0..extra {
                data.push(vec![vec![0u8; subjects]; actual_students]);
            }
        }
        data[day_index as usize] = day;
    } else {
        data.push(day);
    }

    if !hw_save(&store, &data, &creds.password) {
        return Response::error("保存失败", 500, None);
    }

    // required_items 优先，其次旧的 required_subjects（纯科目号）
    let raw_items = body.get("required_items").or_else(|| body.get("required_subjects"));
    let items = match raw_items {
        Some(raw) => {
            let items = set_required_for_date(&store, &target_date, raw);
            // 布置 = 这些项记为未交，种类位也要清，否则上一轮的提交会残留
            let meta = load_meta(&store);
            let students = meta.get("studentCount").and_then(|v| v.as_u64()).unwrap_or(0) as usize;
            reset_type_bits_for_date(&store, Some(&meta), &target_date, &items, students);
            items
        }
        None => required_for_date(&store, &target_date),
    };
    let mut required: Vec<usize> = items.iter().map(|(s, _)| *s).collect();
    required.sort_unstable();
    required.dedup();

    Response::json(
        &json!({
            "message": "添加成功",
            "target_date": target_date,
            "required": required.iter().map(|n| json!(*n)).collect::<Vec<Value>>(),
            "items": req_items_to_value(&items),
        }),
        200,
    )
}
