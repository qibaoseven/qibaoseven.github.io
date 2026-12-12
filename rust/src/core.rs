// ========================================
// OpenStu v0.46 (Rust) · 业务基础
//   · 日期、时间戳（本地时区）
//   · 作业位打包（HWSF，与 Python 逐字节一致）
//   · 当天应交清单 required
//   · UID 归一化（7 字节）
// ========================================
use chrono::{Datelike, NaiveDate, Timelike};

pub use crate::localtime::{local_fields, today_local};
use serde_json::{json, Map, Value};

use crate::crypto::{decrypt_plain, encrypt_plain};
use crate::store::Store;

pub const HW_MAGIC: &[u8; 4] = b"HWSF";
pub const HW_HEADER: usize = 11; // HWSF(4)+students(2)+days(4)+subjects(1)

pub type Date = NaiveDate;
/// [天][学生][学科]，学生维包含 0 号机器人哨兵
pub type HwData = Vec<Vec<Vec<u8>>>;

// ---------- 日期（today_local 由 crate::localtime 提供，直接问系统） ----------

pub fn iso_date(d: &Date) -> String {
    d.format("%Y-%m-%d").to_string()
}

pub fn parse_date(text: &str) -> Option<Date> {
    let t = text.trim();
    if t.len() < 10 {
        return None;
    }
    let sep = if t.as_bytes().get(4) == Some(&b'-') { '-' } else { '/' };
    let fmt = if sep == '-' { "%Y-%m-%d" } else { "%Y/%m/%d" };
    NaiveDate::parse_from_str(&t[0..10], fmt).ok()
}

/// 本地时间戳：2026/11/25 21:48:09（月/日不补零，与 Python 的 strftime 一致）
pub fn now_stamp() -> String {
    let (y, m, d, h, mi, s) = local_fields();
    format!("{}/{}/{} {:02}:{:02}:{:02}", y, m, d, h, mi, s)
}

/// ISO 时间戳（UTC，毫秒固定 .000Z），用于 classes 的 created_at
pub fn utc_stamp() -> String {
    let now = chrono::Utc::now();
    format!(
        "{:04}-{:02}-{:02}T{:02}:{:02}:{:02}.000Z",
        now.year(),
        now.month(),
        now.day(),
        now.hour(),
        now.minute(),
        now.second()
    )
}

pub fn ms_timestamp() -> i64 {
    chrono::Utc::now().timestamp_millis()
}

// ---------- 作业数据 ----------
pub fn hw_save(store: &Store, data: &HwData, password: &str) -> bool {
    if data.is_empty() || data[0].is_empty() {
        return false;
    }
    let total_days = data.len();
    let actual_students = data[0].len();
    let students = actual_students - 1;
    let subjects = data[0][0].len();

    let date_from = today_local() - chrono::Duration::days((total_days - 1) as i64);
    let days_since_1970 = date_from.num_days_from_ce() as i64
        - NaiveDate::from_ymd_opt(1970, 1, 1).unwrap().num_days_from_ce() as i64;

    let mut bits: Vec<u8> = Vec::with_capacity(total_days * actual_students * subjects + 8);
    for day in data {
        for student in day {
            for subject in student {
                bits.push(if *subject != 0 { 1 } else { 0 });
            }
        }
    }
    while bits.len() % 8 != 0 {
        bits.push(0);
    }
    let mut bytes = Vec::with_capacity(bits.len() / 8);
    for chunk in bits.chunks(8) {
        let mut v: u8 = 0;
        for b in chunk {
            v = (v << 1) | (*b & 1);
        }
        bytes.push(v);
    }

    // buffer 自身带一个 HWSF 魔数；encrypt_plain 外面再套一个（Python 的双层魔数）
    let mut buffer: Vec<u8> = Vec::new();
    buffer.extend_from_slice(HW_MAGIC);
    buffer.push((students & 0xFF) as u8);
    buffer.push(((students >> 8) & 0xFF) as u8);
    for i in 0..4 {
        buffer.push(((days_since_1970 >> (8 * i)) & 0xFF) as u8);
    }
    buffer.push((subjects & 0xFF) as u8);
    buffer.extend_from_slice(&bytes);

    let mut plain: Vec<u8> = Vec::new();
    plain.extend_from_slice(HW_MAGIC); // 外层
    plain.extend_from_slice(&buffer);

    let enc = encrypt_plain(&plain, password);
    store.set("homework_data", &enc)
}

/// Ok(None) = 没有数据；Err(()) = 密码错或格式非法
pub fn hw_load(store: &Store, password: &str) -> Result<Option<HwData>, ()> {
    let raw = match store.get("homework_data") {
        Some(r) if !r.is_empty() => r,
        _ => return Ok(None),
    };
    let plain = decrypt_plain(&raw, password).ok_or(())?;
    // 剥掉外层魔数
    if plain.len() < 4 || &plain[0..4] != HW_MAGIC {
        return Err(());
    }
    let buf = &plain[4..];
    if buf.len() < HW_HEADER || &buf[0..4] != HW_MAGIC {
        return Err(());
    }
    let students = buf[4] as usize | ((buf[5] as usize) << 8);
    let mut days_since_1970: i64 = 0;
    for i in 0..4 {
        days_since_1970 |= (buf[6 + i] as i64) << (8 * i);
    }
    let subjects = buf[10] as usize;
    let actual_students = students + 1;

    let epoch = NaiveDate::from_ymd_opt(1970, 1, 1).unwrap();
    let date_from = epoch + chrono::Duration::days(days_since_1970);
    let today = today_local();
    let total_days = ((today - date_from).num_days() + 1).max(0) as usize;
    let bits_per_day = subjects * actual_students;
    if bits_per_day == 0 {
        return Ok(Some(Vec::new()));
    }

    let data_bytes = &buf[HW_HEADER..];
    let mut out: HwData = Vec::new();
    for day in 0..total_days {
        let start_bit = day * bits_per_day;
        let end_bit = start_bit + bits_per_day;
        if end_bit > data_bytes.len() * 8 {
            break;
        }
        let mut day_students: Vec<Vec<u8>> = Vec::with_capacity(actual_students);
        for student in 0..actual_students {
            let s0 = start_bit + student * subjects;
            let mut row = Vec::with_capacity(subjects);
            for k in 0..subjects {
                let bit = s0 + k;
                let byte = data_bytes[bit / 8];
                row.push((byte >> (7 - (bit % 8))) & 1);
            }
            day_students.push(row);
        }
        out.push(day_students);
    }
    Ok(Some(out))
}

pub fn hw_date_range(data: &HwData) -> Value {
    if data.is_empty() {
        return json!({"dateFrom": null, "dateTo": null, "totalDays": 0});
    }
    let total_days = data.len() as i64;
    let today = today_local();
    let from = today - chrono::Duration::days(total_days - 1);
    json!({
        "dateFrom": iso_date(&from),
        "dateTo": iso_date(&today),
        "totalDays": total_days,
    })
}

/// 从 dateFrom 起算的日期轴
pub fn date_from_of(data: &HwData) -> Date {
    today_local() - chrono::Duration::days(data.len() as i64 - 1)
}

// ---------- 当天应交清单 ----------
pub fn required_map(store: &Store) -> Map<String, Value> {
    let mut out = Map::new();
    let raw = match store.get("homework_required") {
        Some(r) if !r.is_empty() => r,
        _ => return out,
    };
    if let Ok(Value::Object(map)) = serde_json::from_str::<Value>(&raw) {
        for (k, v) in map {
            if v.is_array() {
                out.insert(k, v);
            }
        }
    }
    out
}

/// 「应交作业项」统一成 (科目, 种类)；种类为 None 表示整科（兼容旧的纯科目号）
pub type ReqItem = (usize, Option<usize>);

pub fn norm_req_item(entry: &Value) -> Option<ReqItem> {
    if let Value::Array(arr) = entry {
        if arr.is_empty() {
            return None;
        }
        let s = arr[0].as_i64().or_else(|| arr[0].as_str()?.trim().parse::<i64>().ok())?;
        if s < 0 {
            return None;
        }
        let t = if arr.len() > 1 && !arr[1].is_null() {
            let raw = if let Value::String(st) = &arr[1] {
                if st.trim().is_empty() {
                    return Some((s as usize, None));
                }
                st.trim().parse::<i64>().ok()?
            } else {
                arr[1].as_i64()?
            };
            if raw < 0 {
                return None;
            }
            Some(raw as usize)
        } else {
            None
        };
        return Some((s as usize, t));
    }
    if let Value::Object(map) = entry {
        let s_val = map.get("s").or_else(|| map.get("subject")).or_else(|| map.get("subject_id"))?;
        let s = s_val.as_i64().or_else(|| s_val.as_str()?.trim().parse::<i64>().ok())?;
        if s < 0 {
            return None;
        }
        let t_val = map.get("t").or_else(|| map.get("type")).or_else(|| map.get("type_id"));
        let t = match t_val {
            None | Some(Value::Null) => None,
            Some(Value::String(st)) if st.trim().is_empty() => None,
            Some(v) => {
                let n = v.as_i64().or_else(|| v.as_str()?.trim().parse::<i64>().ok())?;
                if n < 0 {
                    return None;
                }
                Some(n as usize)
            }
        };
        return Some((s as usize, t));
    }
    let s = entry.as_i64().or_else(|| entry.as_str()?.trim().parse::<i64>().ok())?;
    if s < 0 {
        return None;
    }
    Some((s as usize, None))
}

pub fn norm_req_list(items: &Value) -> Vec<ReqItem> {
    let arr = match items.as_array() {
        Some(a) => a,
        None => return Vec::new(),
    };
    let mut out: Vec<ReqItem> = Vec::new();
    for entry in arr {
        if let Some(item) = norm_req_item(entry) {
            if !out.contains(&item) {
                out.push(item);
            }
        }
    }
    out
}

pub fn required_for_date(store: &Store, date: &str) -> Vec<ReqItem> {
    let map = required_map(store);
    map.get(date).map(norm_req_list).unwrap_or_default()
}

pub fn req_items_to_value(items: &[ReqItem]) -> Value {
    Value::Array(
        items
            .iter()
            .map(|(s, t)| match t {
                Some(t) => json!([s, t]),
                None => json!([s, Value::Null]),
            })
            .collect(),
    )
}

pub fn set_required_for_date(store: &Store, date: &str, items: &Value) -> Vec<ReqItem> {
    let mut map = required_map(store);
    let list = norm_req_list(items);
    if list.is_empty() {
        map.remove(date);
    } else {
        map.insert(date.to_string(), req_items_to_value(&list));
    }
    store.set(
        "homework_required",
        &serde_json::to_string(&Value::Object(map)).unwrap_or_default(),
    );
    list
}

pub fn count_submitted(data: &HwData, date: &Date, required: &[usize]) -> usize {
    if data.is_empty() || required.is_empty() {
        return 0;
    }
    let from = date_from_of(data);
    let idx = (*date - from).num_days();
    if idx < 0 || idx as usize >= data.len() {
        return 0;
    }
    let day = &data[idx as usize];
    let mut count = 0;
    for row in day.iter().skip(1) {
        for s in required {
            if *s < row.len() && row[*s] == 1 {
                count += 1;
            }
        }
    }
    count
}

// ---------- 作业种类（第四维）：分科定宽位图，与 JS / Python 逐字节一致 ----------
// widths[s] = ceil(该科种类数 / 8)；prefix[s] = sum(widths[0..s-1])；stride = sum(widths)
// 偏移 = sid * stride + prefix[subject]；格内第 i 种 = bit (i & 7)，落在 byte (i >> 3)
// 存储（键 homework_types，明文 JSON）：
//   { "__v": 2, "__w": [...], "__n": [...], "__s": 52, "days": { dkey: base64 } }
// 兼容旧格式 { dkey: { sid: { subject: [typeIdx] } } }，读取时自动转换。

pub fn types_of(meta: &Value, subject: usize) -> Vec<String> {
    meta.get("types")
        .and_then(|t| t.get(subject.to_string()))
        .and_then(|v| v.as_array())
        .map(|a| {
            a.iter()
                .filter_map(|x| x.as_str())
                .filter(|s| !s.trim().is_empty())
                .map(|s| s.to_string())
                .collect()
        })
        .unwrap_or_default()
}

pub fn type_widths_from_meta(meta: &Value, subject_count: usize) -> (Vec<usize>, Vec<usize>) {
    let mut widths = Vec::with_capacity(subject_count);
    let mut counts = Vec::with_capacity(subject_count);
    for s in 0..subject_count {
        let c = types_of(meta, s).len();
        counts.push(c);
        widths.push(if c == 0 { 0 } else { (c + 7) / 8 });
    }
    (widths, counts)
}

pub struct TypeStore {
    pub widths: Vec<usize>,
    pub counts: Vec<usize>,
    pub prefix: Vec<usize>,
    pub stride: usize,
    pub students: usize,
    pub days: std::collections::BTreeMap<String, Vec<u8>>,
}

pub fn empty_type_store(widths: &[usize], counts: &[usize], students: usize) -> TypeStore {
    let mut prefix = vec![0usize; widths.len()];
    for i in 1..widths.len() {
        prefix[i] = prefix[i - 1] + widths[i - 1];
    }
    let stride: usize = widths.iter().sum();
    TypeStore {
        widths: widths.to_vec(),
        counts: counts.to_vec(),
        prefix,
        stride,
        students,
        days: std::collections::BTreeMap::new(),
    }
}

pub fn repack_type_store(src: TypeStore, dst: &mut TypeStore) {
    if src.stride == 0 {
        return;
    }
    if src.widths == dst.widths && src.students == dst.students {
        dst.days = src.days;
        return;
    }
    let rows = src.students.min(dst.students);
    for (dkey, buf) in src.days {
        let mut out = vec![0u8; dst.students * dst.stride];
        for sid in 0..rows {
            for s in 0..src.widths.len().min(dst.widths.len()) {
                let w = (src.widths[s]).min(dst.widths[s]);
                if w == 0 {
                    continue;
                }
                let from = sid * src.stride + src.prefix[s];
                let to = sid * dst.stride + dst.prefix[s];
                if from + w > buf.len() {
                    continue;
                }
                out[to..to + w].copy_from_slice(&buf[from..from + w]);
            }
        }
        dst.days.insert(dkey, out);
    }
}

pub fn load_type_sets(store: &Store, meta: Option<&Value>, students: usize) -> TypeStore {
    let raw = store.get("homework_types").unwrap_or_default();
    let parsed: Option<Value> = if raw.trim().is_empty() {
        None
    } else {
        serde_json::from_str(&raw).ok()
    };

    let (widths, counts) = if let Some(m) = meta {
        type_widths_from_meta(m, m.get("subjectCount").and_then(|v| v.as_u64()).unwrap_or(0) as usize)
    } else if let Some(p) = &parsed {
        let w: Vec<usize> = p
            .get("__w")
            .and_then(|v| v.as_array())
            .map(|a| a.iter().filter_map(|x| x.as_u64()).map(|n| n as usize).collect())
            .unwrap_or_default();
        let c: Vec<usize> = p
            .get("__n")
            .and_then(|v| v.as_array())
            .map(|a| a.iter().filter_map(|x| x.as_u64()).map(|n| n as usize).collect())
            .unwrap_or_else(|| w.iter().map(|x| x * 8).collect());
        (w, c)
    } else {
        (Vec::new(), Vec::new())
    };

    let rows = if students > 0 {
        students
    } else {
        parsed
            .as_ref()
            .and_then(|p| p.get("__s"))
            .and_then(|v| v.as_u64())
            .unwrap_or(0) as usize
    };
    let mut out = empty_type_store(&widths, &counts, rows);
    let parsed = match parsed {
        Some(Value::Object(_)) => parsed.unwrap(),
        _ => return out,
    };

    // 新格式
    if parsed.get("__v").and_then(|v| v.as_u64()) == Some(2) {
        let old_w: Vec<usize> = parsed
            .get("__w")
            .and_then(|v| v.as_array())
            .map(|a| a.iter().filter_map(|x| x.as_u64()).map(|n| n as usize).collect())
            .unwrap_or_default();
        let old_c: Vec<usize> = parsed
            .get("__n")
            .and_then(|v| v.as_array())
            .map(|a| a.iter().filter_map(|x| x.as_u64()).map(|n| n as usize).collect())
            .unwrap_or_else(|| old_w.iter().map(|x| x * 8).collect());
        let old_rows = parsed.get("__s").and_then(|v| v.as_u64()).unwrap_or(rows as u64) as usize;
        let mut old = empty_type_store(&old_w, &old_c, old_rows);
        if let Some(days) = parsed.get("days").and_then(|v| v.as_object()) {
            use base64::engine::general_purpose::STANDARD as B64;
            use base64::Engine;
            for (k, v) in days {
                if let Some(sv) = v.as_str() {
                    if let Ok(bytes) = B64.decode(sv) {
                        old.days.insert(k.clone(), bytes);
                    }
                }
            }
        }
        repack_type_store(old, &mut out);
        return out;
    }

    // 旧格式：{ dkey: { sid: { subject: [typeIdx] } } }
    if let Some(obj) = parsed.as_object() {
        for (dkey, day) in obj {
            if dkey.len() != 10 {
                continue;
            }
            let day = match day.as_object() {
                Some(d) => d,
                None => continue,
            };
            for (sid_key, row) in day {
                let sid: usize = match sid_key.trim().parse() {
                    Ok(n) => n,
                    Err(_) => continue,
                };
                let row = match row.as_object() {
                    Some(r) => r,
                    None => continue,
                };
                for (subj_key, list) in row {
                    let subj: usize = match subj_key.trim().parse() {
                        Ok(n) => n,
                        Err(_) => continue,
                    };
                    if let Some(arr) = list.as_array() {
                        let idxs: Vec<usize> = arr
                            .iter()
                            .filter_map(|x| x.as_u64())
                            .map(|n| n as usize)
                            .collect();
                        type_mark(&mut out, dkey, sid, subj, &idxs);
                    }
                }
            }
        }
    }
    out
}

pub fn save_type_sets(store: &Store, ts: &TypeStore) {
    use base64::engine::general_purpose::STANDARD as B64;
    use base64::Engine;
    let mut days = Map::new();
    for (dkey, buf) in &ts.days {
        days.insert(dkey.clone(), json!(B64.encode(buf)));
    }
    let value = json!({
        "__v": 2,
        "__w": ts.widths,
        "__n": ts.counts,
        "__s": ts.students,
        "days": Value::Object(days),
    });
    store.set("homework_types", &serde_json::to_string(&value).unwrap_or_else(|_| "{}".to_string()));
}

/// 取某天某生某科已交种类下标
pub fn type_set_for(ts: &TypeStore, dkey: &str, sid: usize, subject: usize) -> Vec<usize> {
    if ts.stride == 0 {
        return Vec::new();
    }
    let buf = match ts.days.get(dkey) {
        Some(b) => b,
        None => return Vec::new(),
    };
    let w = ts.widths.get(subject).copied().unwrap_or(0);
    if w == 0 {
        return Vec::new();
    }
    let base = sid * ts.stride + ts.prefix[subject];
    if base + w > buf.len() {
        return Vec::new();
    }
    let limit_w = w * 8;
    let limit = ts.counts.get(subject).copied().unwrap_or(limit_w).min(limit_w);
    let mut out = Vec::new();
    for i in 0..limit {
        if (buf[base + (i >> 3)] >> (i & 7)) & 1 == 1 {
            out.push(i);
        }
    }
    out
}

/// 把种类下标写进位图（合并）
pub fn type_mark(ts: &mut TypeStore, dkey: &str, sid: usize, subject: usize, idxs: &[usize]) {
    if ts.stride == 0 || sid >= ts.students {
        return;
    }
    let w = ts.widths.get(subject).copied().unwrap_or(0);
    if w == 0 {
        return;
    }
    let need = ts.students * ts.stride;
    let buf = ts.days.entry(dkey.to_string()).or_insert_with(|| vec![0u8; need]);
    if buf.len() != need {
        let mut next = vec![0u8; need];
        let n = buf.len().min(need);
        next[0..n].copy_from_slice(&buf[0..n]);
        *buf = next;
    }
    let base = sid * ts.stride + ts.prefix[subject];
    let limit_w = w * 8;
    let limit = ts.counts.get(subject).copied().unwrap_or(limit_w).min(limit_w);
    for i in idxs {
        if *i >= limit {
            continue;
        }
        buf[base + (i >> 3)] |= 1 << (i & 7);
    }
}

/// 布置作业时把选中作业项的已交位清掉（种类位单独存，不清会留下旧提交）
pub fn reset_type_bits_for_date(
    store: &Store,
    meta: Option<&Value>,
    date: &str,
    items: &[ReqItem],
    students: usize,
) -> usize {
    if items.is_empty() {
        return 0;
    }
    let mut ts = load_type_sets(store, meta, students);
    if ts.stride == 0 {
        return 0;
    }
    let buf = match ts.days.get_mut(date) {
        Some(b) => b,
        None => return 0,
    };
    for (subject, type_id) in items {
        let w = ts.widths.get(*subject).copied().unwrap_or(0);
        if w == 0 {
            continue;
        }
        let limit = ts.counts.get(*subject).copied().unwrap_or(w * 8).min(w * 8);
        for sid in 1..ts.students {
            let base = sid * ts.stride + ts.prefix[*subject];
            match type_id {
                None => {
                    for t in 0..limit {
                        buf[base + (t >> 3)] &= !(1 << (t & 7));
                    }
                }
                Some(t) if *t < limit => {
                    buf[base + (t >> 3)] &= !(1 << (t & 7));
                }
                _ => {}
            }
        }
    }
    save_type_sets(store, &ts);
    items.len()
}

/// 某天应交条数 = 学生数 × Σ(每项计数；整科 = 该科种类数，未配种类算 1)
pub fn required_total(meta: &Value, student_count: usize, required: &[ReqItem]) -> usize {
    let mut per_student = 0usize;
    for (subject, type_id) in required {
        if type_id.is_some() {
            per_student += 1;
            continue;
        }
        let n = types_of(meta, *subject).len();
        per_student += if n == 0 { 1 } else { n };
    }
    student_count * per_student
}

/// 已交条数（种类级；没配种类按学科 bit 算 1）
/// 某学生某一项作业（科目·种类）在指定日期是否已交。项级 UI 靠它精确置灰。
pub fn item_submitted(
    data: &HwData,
    meta: &Value,
    type_sets: &TypeStore,
    date: &Date,
    sid: usize,
    subject: usize,
    type_id: Option<usize>,
) -> bool {
    if data.is_empty() {
        return false;
    }
    let from = date_from_of(data);
    let idx = (*date - from).num_days();
    if idx < 0 || idx as usize >= data.len() {
        return false;
    }
    let dkey = iso_date(date);
    let day = &data[idx as usize];
    let row: &[u8] = if sid < day.len() { &day[sid] } else { &[] };
    let types = types_of(meta, subject);
    if types.is_empty() {
        return subject < row.len() && row[subject] == 1;
    }
    let done = type_set_for(type_sets, &dkey, sid, subject);
    // type_id 为 None = 这一科没细分种类，整科交齐才算这一项交了
    match type_id {
        None => (0..types.len()).all(|i| done.contains(&i)),
        Some(t) => done.contains(&t),
    }
}

/// 当天「每人每项」的已交矩阵：{ 学号: [与 items 一一对应的 bool] }
pub fn item_marks_for_date(
    data: &HwData,
    meta: &Value,
    type_sets: &TypeStore,
    date: &Date,
    items: &[ReqItem],
) -> Value {
    let mut marks = serde_json::Map::new();
    if data.is_empty() || items.is_empty() {
        return Value::Object(marks);
    }
    let from = date_from_of(data);
    let idx = (*date - from).num_days();
    if idx < 0 || idx as usize >= data.len() {
        return Value::Object(marks);
    }
    let day = &data[idx as usize];
    for sid in 1..day.len() {
        let row: Vec<Value> = items
            .iter()
            .map(|(s, t)| json!(item_submitted(data, meta, type_sets, date, sid, *s, *t)))
            .collect();
        marks.insert(sid.to_string(), Value::Array(row));
    }
    Value::Object(marks)
}

pub fn count_submitted_typed(
    data: &HwData,
    meta: &Value,
    type_sets: &TypeStore,
    date: &Date,
    required: &[ReqItem],
) -> usize {
    if data.is_empty() || required.is_empty() {
        return 0;
    }
    let from = date_from_of(data);
    let idx = (*date - from).num_days();
    if idx < 0 || idx as usize >= data.len() {
        return 0;
    }
    let date_key = iso_date(date);
    let day = &data[idx as usize];
    let mut count = 0;
    for sid in 1..day.len() {
        for (subject, type_id) in required {
            let types = types_of(meta, *subject);
            if types.is_empty() {
                if *subject < day[sid].len() && day[sid][*subject] == 1 {
                    count += 1;
                }
            } else {
                let done = type_set_for(type_sets, &date_key, sid, *subject);
                match type_id {
                    None => count += done.into_iter().filter(|i| *i < types.len()).count(),
                    Some(t) => {
                        if done.contains(t) {
                            count += 1;
                        }
                    }
                }
            }
        }
    }
    count
}

/// 北京时间的今天（UTC+8）
pub fn bj_today_key() -> String {
    let now = chrono::Utc::now() + chrono::Duration::hours(8);
    format!("{:04}-{:02}-{:02}", now.year(), now.month(), now.day())
}

pub struct SwipeResult {
    pub changed: bool,
    pub no_required: bool,
    pub not_required: bool,
    pub date: String,
    pub items: Vec<ReqItem>,
}

/// 刷卡：卡本身绑死了「学号 + 科目 + 种类」，直接拿这一格去登记。
/// type_id < 0 表示这张卡只绑到科目，整科记 1。
pub fn submit_swipe(
    store: &Store,
    password: &str,
    sid: usize,
    subject_id: i64,
    type_id: i64,
) -> Result<SwipeResult, String> {
    let mut data = match hw_load(store, password) {
        Ok(Some(d)) => d,
        Ok(None) => return Err("作业系统尚未初始化".to_string()),
        Err(_) => return Err("密码错误".to_string()),
    };
    if data.is_empty() || data[0].is_empty() || data[0][0].is_empty() {
        return Err("作业系统尚未初始化".to_string());
    }

    let day = data.len() - 1; // 最后一行 = 今天
    let students = data[day].len();
    let subjects = data[day][0].len();
    if sid == 0 || sid >= students {
        return Err(format!("无效的学生ID: {}", sid));
    }

    let date = bj_today_key();
    let meta = match store.get("homework_meta") {
        Some(raw) if !raw.is_empty() => serde_json::from_str::<Value>(&raw).unwrap_or_else(|_| json!({})),
        _ => json!({}),
    };
    let items = required_for_date(store, &date);
    if items.is_empty() {
        return Ok(SwipeResult {
            changed: false,
            no_required: true,
            not_required: false,
            date,
            items,
        });
    }

    if subject_id < 0 || subject_id as usize >= subjects {
        return Err("这张卡绑的科目超出范围".to_string());
    }
    let s = subject_id as usize;
    let t = type_id;

    let hit = if t >= 0 {
        items.iter().any(|(a, b)| *a == s && (b.is_none() || b == &Some(t as usize)))
    } else {
        items.iter().any(|(a, _)| *a == s)
    };
    if !hit {
        return Ok(SwipeResult {
            changed: false,
            no_required: false,
            not_required: true,
            date,
            items,
        });
    }

    let mut type_sets = load_type_sets(store, Some(&meta), students);
    let subject_types = types_of(&meta, s);
    let mut changed = false;

    if t < 0 || subject_types.is_empty() {
        changed = data[day][sid][s] != 1;
        data[day][sid][s] = 1;
    } else {
        let before = type_set_for(&type_sets, &date, sid, s);
        changed = !before.contains(&(t as usize));
        if changed {
            type_mark(&mut type_sets, &date, sid, s, &[t as usize]);
            let after = type_set_for(&type_sets, &date, sid, s);
            let all_done = (0..subject_types.len()).all(|i| after.contains(&i));
            data[day][sid][s] = if all_done { 1 } else { 0 };
        }
    }

    if !hw_save(store, &data, password) {
        return Err("保存失败".to_string());
    }
    if type_sets.stride > 0 {
        save_type_sets(store, &type_sets);
    }

    Ok(SwipeResult { changed, no_required: false, not_required: false, date, items })
}

// ---------- 登记一次提交（学科 + 可选种类） ----------
// 供 /homework/update 与 /uuids/add 共用：绑卡时顺带登记，逻辑只写一遍。
pub fn hw_submit(
    store: &Store,
    password: &str,
    sid: usize,
    subject_id: usize,
    type_id: Option<usize>,
    date_str: &str,
) -> Result<(bool, Vec<usize>), String> {
    let mut data = match hw_load(store, password) {
        Ok(Some(d)) => d,
        Ok(None) => vec![vec![vec![0u8; 1]; 2]],
        Err(_) => return Err("密码错误".to_string()),
    };
    if data.is_empty() || data[0].is_empty() || data[0][0].is_empty() {
        return Err("作业数据异常".to_string());
    }

    let target = match parse_date(date_str) {
        Some(d) => d,
        None => return Err("无效的日期".to_string()),
    };
    let from = date_from_of(&data);
    let mut day_index = (target - from).num_days();
    let actual_students = data[0].len();
    let subjects = data[0][0].len();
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

    let actual_students = data[0].len();
    let subjects = data[0][0].len();
    if sid == 0 || sid >= actual_students {
        return Err(format!("无效的学生ID: {}", sid));
    }
    if subject_id >= subjects {
        return Err(format!("无效的学科ID: {}", subject_id));
    }

    let was_set = data[day_index as usize][sid][subject_id] == 1;
    let meta = match store.get("homework_meta") {
        Some(raw) if !raw.is_empty() => serde_json::from_str::<Value>(&raw).unwrap_or_else(|_| json!({})),
        _ => json!({}),
    };
    let subject_types = types_of(&meta, subject_id);
    let mut type_sets = load_type_sets(store, Some(&meta), actual_students);
    let mut changed = !was_set;

    if subject_types.is_empty() {
        data[day_index as usize][sid][subject_id] = 1;
    } else {
        let all: Vec<usize> = (0..subject_types.len()).collect();
        let picked: Vec<usize> = match type_id {
            Some(t) => {
                if t >= subject_types.len() {
                    return Err("作业种类超出范围".to_string());
                }
                vec![t]
            }
            None => all.clone(),
        };
        let before = type_set_for(&type_sets, date_str, sid, subject_id);
        type_mark(&mut type_sets, date_str, sid, subject_id, &picked);
        let after = type_set_for(&type_sets, date_str, sid, subject_id);
        changed = after.len() > before.len() || !was_set;
        let done_all = all.iter().all(|i| after.contains(i));
        data[day_index as usize][sid][subject_id] = if done_all { 1 } else { 0 };
    }

    if !hw_save(store, &data, password) {
        return Err("保存失败".to_string());
    }
    if type_sets.stride > 0 {
        save_type_sets(store, &type_sets);
    }

    Ok((changed, type_set_for(&type_sets, date_str, sid, subject_id)))
}

// ---------- UID ----------
/// UTF-8 字符数（对齐 Python 的 len(str)）
pub fn utf8_len(s: &str) -> usize {
    s.chars().count()
}

/// 各种写法 → 定长 7 字节（左补 0）
pub fn parse_uid(value: &Value) -> Option<Vec<u8>> {
    fn finish(raw: Vec<u8>) -> Option<Vec<u8>> {
        if raw.is_empty() || raw.len() > 7 {
            return None;
        }
        let pad = 7 - raw.len();
        let mut out = vec![0u8; pad];
        out.extend(raw);
        Some(out)
    }

    match value {
        Value::Array(items) => {
            let mut raw = Vec::new();
            for it in items {
                let n = it.as_i64()?;
                if !(0..=255).contains(&n) {
                    return None;
                }
                raw.push(n as u8);
            }
            finish(raw)
        }
        Value::Object(map) => {
            if let Some(hex) = map.get("hex") {
                return parse_uid(hex);
            }
            if let Some(bytes) = map.get("bytes") {
                return parse_uid(bytes);
            }
            // {0:18, 1:52, ...}
            let mut numbered: Vec<(i64, Value)> = Vec::new();
            for (k, v) in map {
                let n: i64 = k.trim().parse().ok()?;
                numbered.push((n, v.clone()));
            }
            if numbered.is_empty() {
                return None;
            }
            numbered.sort_by_key(|(n, _)| *n);
            let mut arr = Vec::new();
            for (i, (n, v)) in numbered.iter().enumerate() {
                if *n != i as i64 {
                    return None;
                }
                arr.push(v.clone());
            }
            parse_uid(&Value::Array(arr))
        }
        Value::String(s) => {
            let t = s.trim();
            if t.is_empty() {
                return None;
            }
            // 去掉 '0x' 前缀（行首或空白后的 0x）
            let mut compact = String::new();
            let chars: Vec<char> = t.chars().collect();
            let mut i = 0;
            while i < chars.len() {
                let c = chars[i];
                if c == '0' && i + 1 < chars.len() && (chars[i + 1] == 'x' || chars[i + 1] == 'X')
                    && (i == 0 || chars[i - 1].is_whitespace())
                {
                    i += 2;
                    continue;
                }
                if c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ':' || c == ',' || c == '_' || c == '-' {
                    i += 1;
                    continue;
                }
                compact.push(c);
                i += 1;
            }
            if !compact.is_empty()
                && compact.len() <= 14
                && compact.chars().all(|c| c.is_ascii_hexdigit())
            {
                let mut hex = compact.clone();
                if hex.len() % 2 == 1 {
                    hex.insert(0, '0');
                }
                let mut raw = Vec::new();
                for k in (0..hex.len()).step_by(2) {
                    raw.push(u8::from_str_radix(&hex[k..k + 2], 16).ok()?);
                }
                return finish(raw);
            }
            // 退而求其次当 base64
            use base64::engine::general_purpose::STANDARD as B64;
            use base64::Engine;
            let decoded = B64.decode(t).ok()?;
            finish(decoded)
        }
        Value::Number(n) => {
            let v = n.as_i64()?;
            if v < 0 || v > 255 {
                return None;
            }
            finish(vec![v as u8])
        }
        _ => None,
    }
}
