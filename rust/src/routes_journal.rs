// 学生历程
// v0.47：存储改 AES-256-GCM（JNSF1: 前缀），四个端点统一 x-password 鉴权
use serde_json::{json, Map, Value};

use crate::app::*;
use crate::core::{iso_date, now_stamp, today_local, utf8_len};
use crate::http::{Request, Response};
use crate::store::Store;

fn sid_from_path(path: &str) -> Option<String> {
    let rest = path.split("/journal/").nth(1)?;
    let sid: String = rest
        .chars()
        .take_while(|c| c.is_ascii_alphanumeric() || *c == '_' || *c == '-')
        .collect();
    if valid_student_id(&sid) {
        Some(sid)
    } else {
        None
    }
}

/// 班级密码校验：通过返回密码，否则返回该直接返回的错误响应。
/// 与其它端点同一套口径（stored hash 为空的历史班级视为通过，靠解密兜底）。
fn check_password(req: &Request, store: &Store) -> Result<String, Response> {
    let password = req.header("x-password").unwrap_or("");
    let password_hash = req.header("x-password-hash").unwrap_or("");

    if password.is_empty() {
        return Err(Response::error("缺少密码参数", 400, None));
    }
    if password_hash.is_empty() {
        return Err(Response::error("缺少密码哈希参数", 400, None));
    }
    if !hash_matches(store, password_hash) {
        return Err(Response::error("密码错误", 401, None));
    }
    Ok(password.to_string())
}

/// 把读历程的错误码翻成响应
fn journal_or_error(store: &Store, sid: &str, password: &str) -> Result<String, Response> {
    match read_journal(store, sid, password) {
        JournalRead::Ok(text) => Ok(text),
        JournalRead::NeedPassword => Err(Response::error("需要密码才能读取历程", 401, None)),
        JournalRead::BadPassword => Err(Response::error("密码错误", 401, None)),
    }
}

/// GET /api/class/{id}/journal-status?ids=1,2,3
/// 探测存储形态，网页端据此判断是否需要把旧版明文迁移成密文
pub fn route_journal_status(req: &Request, st: &AppState) -> Response {
    let class_id = match get_class_id(&req.path) {
        Some(c) => c,
        None => return Response::error("缺少班级 ID", 400, None),
    };
    let ids = split_ids(&req.param("ids").unwrap_or_default());
    if ids.len() > 500 {
        return Response::error("一次最多检查 500 名学生", 400, None);
    }
    let store = st.class_store(&class_id);
    if let Err(r) = check_password(req, &store) {
        return r;
    }
    let stat = inspect_journals(&store, &ids);
    Response::json(
        &json!({
            "legacy": stat.legacy,
            "encrypted": stat.encrypted,
            "empty": stat.empty,
            "total": stat.total,
        }),
        200,
    )
}

/// POST /api/class/{id}/journal-migrate  body: {"ids":[...]}
/// 把旧版明文历程原地改写成密文 —— 旧明文不保留，幂等
pub fn route_journal_migrate(req: &Request, st: &AppState) -> Response {
    let class_id = match get_class_id(&req.path) {
        Some(c) => c,
        None => return Response::error("缺少班级 ID", 400, None),
    };
    let body: Value = match serde_json::from_str(if req.body.trim().is_empty() { "{}" } else { &req.body }) {
        Ok(v) => v,
        Err(_) => return Response::error("请求体不是合法 JSON", 400, None),
    };
    let mut ids: Vec<String> = Vec::new();
    if let Some(arr) = body.get("ids").and_then(|v| v.as_array()) {
        for it in arr {
            match it {
                Value::String(s) => ids.push(s.clone()),
                Value::Number(n) if n.is_i64() || n.is_u64() => ids.push(n.to_string()),
                _ => {}
            }
        }
    }
    if ids.len() > 500 {
        return Response::error("一次最多迁移 500 名学生", 400, None);
    }
    let store = st.class_store(&class_id);
    let password = match check_password(req, &store) {
        Ok(p) => p,
        Err(r) => return r,
    };
    let result = migrate_journals(&store, &ids, &password);
    Response::json(
        &json!({
            "migrated": result.migrated,
            "skipped": result.skipped,
            "empty": result.empty,
            "failed": result.failed,
        }),
        200,
    )
}

pub fn route_journal_one(req: &Request, st: &AppState) -> Response {
    let class_id = match get_class_id(&req.path) {
        Some(c) => c,
        None => return Response::error("缺少班级 ID", 400, None),
    };
    let sid = match sid_from_path(&req.path) {
        Some(s) => s,
        None => return Response::error("无效的学号", 400, None),
    };
    let store = st.class_store(&class_id);
    let password = match check_password(req, &store) {
        Ok(p) => p,
        Err(r) => return r,
    };
    let text = match journal_or_error(&store, &sid, &password) {
        Ok(t) => t,
        Err(r) => return r,
    };
    Response::json(
        &json!({
            "student_id": sid,
            "journal": text,
            "length": utf8_len(&text),
        }),
        200,
    )
}

fn split_ids(raw: &str) -> Vec<String> {
    raw.split(',')
        .map(|s| s.trim().to_string())
        .filter(|s| !s.is_empty())
        .collect()
}

pub fn route_journals_batch(req: &Request, st: &AppState) -> Response {
    let class_id = match get_class_id(&req.path) {
        Some(c) => c,
        None => return Response::error("缺少班级 ID", 400, None),
    };
    let ids = split_ids(&req.param("ids").unwrap_or_default());
    if ids.len() > 200 {
        return Response::error("一次最多查询 200 名学生", 400, None);
    }
    let store = st.class_store(&class_id);
    let password = match check_password(req, &store) {
        Ok(p) => p,
        Err(r) => return r,
    };
    let mut journals = Map::new();
    for raw in ids {
        if !valid_student_id(&raw) {
            continue;
        }
        let text = match journal_or_error(&store, &raw, &password) {
            Ok(t) => t,
            Err(r) => return r,
        };
        journals.insert(
            raw.clone(),
            json!({"journal": text, "length": utf8_len(&text)}),
        );
    }
    Response::json(&json!({"journals": Value::Object(journals)}), 200)
}

pub fn route_journal_append(req: &Request, st: &AppState) -> Response {
    let class_id = match get_class_id(&req.path) {
        Some(c) => c,
        None => return Response::error("缺少班级 ID", 400, None),
    };
    let body: Value = match serde_json::from_str(if req.body.trim().is_empty() { "{}" } else { &req.body }) {
        Ok(v) => v,
        Err(_) => return Response::error("请求体不是合法 JSON", 400, None),
    };
    if !body.is_object() {
        return Response::error("请求体不是合法 JSON", 400, None);
    }

    // student_id 允许字符串或整数，与 JS/Python 的 String() 归一化一致
    let sid = match body.get("student_id") {
        Some(Value::String(s)) => s.clone(),
        Some(Value::Number(n)) if n.is_i64() || n.is_u64() => n.to_string(),
        _ => String::new(),
    };
    if !valid_student_id(&sid) {
        return Response::error("缺少或非法的 student_id", 400, None);
    }
    let content = body.get("content").and_then(|v| v.as_str()).unwrap_or("");
    if content.trim().is_empty() {
        return Response::error("content 不能为空", 400, None);
    }

    let op_name = body.get("operator_name").and_then(|v| v.as_str()).unwrap_or("");
    let op = body.get("operator").and_then(|v| v.as_str()).unwrap_or("");
    let op_role = body.get("operator_role").and_then(|v| v.as_str()).unwrap_or("");

    let store = st.class_store(&class_id);
    let password = match check_password(req, &store) {
        Ok(p) => p,
        Err(r) => return r,
    };
    let old = match journal_or_error(&store, &sid, &password) {
        Ok(t) => t,
        Err(r) => return r,
    };
    if utf8_len(&old) + utf8_len(content) > JOURNAL_MAX_LEN {
        return Response::error(
            &format!("历程内容超出上限（{} 字符）", JOURNAL_MAX_LEN),
            400,
            None,
        );
    }

    let who = if !op_name.is_empty() {
        op_name.to_string()
    } else if !op.is_empty() {
        op.to_string()
    } else {
        "未知".to_string()
    };
    let tag = if op_role == "user" {
        String::new()
    } else {
        format!("〔{}〕", who)
    };
    let block = format!("[{}]{} {}\n", now_stamp(), tag, content);
    let next = format!("{}{}", old, block);
    write_journal(&store, &sid, &next, &password);

    Response::json(
        &json!({
            "message": "已追加",
            "student_id": sid,
            "appended": block,
            "journal": next,
            "length": utf8_len(&next),
        }),
        200,
    )
}

pub fn route_journal_export(req: &Request, st: &AppState) -> Response {
    let class_id = match get_class_id(&req.path) {
        Some(c) => c,
        None => return Response::error("缺少班级 ID", 400, None),
    };
    let ids = split_ids(&req.param("ids").unwrap_or_default());
    let names = split_ids(&req.param("names").unwrap_or_default());

    let store = st.class_store(&class_id);
    let password = match check_password(req, &store) {
        Ok(p) => p,
        Err(r) => return r,
    };

    let mut out = String::new();
    out.push_str("========================================\n");
    out.push_str("学生历程导出\n");
    out.push_str(&format!("导出时间：{}\n", now_stamp()));
    out.push_str(&format!("学生人数：{}\n", ids.len()));
    out.push_str("========================================\n\n");

    for (i, sid) in ids.iter().enumerate() {
        if !valid_student_id(sid) {
            continue;
        }
        let name = names.get(i).cloned().unwrap_or_default();
        let text = match journal_or_error(&store, sid, &password) {
            Ok(t) => t,
            Err(r) => return r,
        };
        let display = if name.is_empty() { "未知".to_string() } else { name };
        out.push_str(&format!(
            "---------- {}（学号 {}） ----------\n",
            display, sid
        ));
        if text.trim().is_empty() {
            out.push_str("（暂无历程记录）\n");
        } else {
            out.push_str(text.trim_end_matches('\n'));
            out.push('\n');
        }
        out.push('\n');
    }

    let today = today_local();
    let filename = format!(
        "journals_{:04}-{:02}-{:02}.txt",
        chrono::Datelike::year(&today),
        chrono::Datelike::month(&today),
        chrono::Datelike::day(&today)
    );
    let _ = iso_date(&today);
    Response::text(out.into_bytes(), 200, "text/plain; charset=utf-8").with_header(
        "Content-Disposition",
        &format!("attachment; filename=\"{}\"", filename),
    )
}
