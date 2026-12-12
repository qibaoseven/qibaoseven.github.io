// ========================================
// OpenStu v0.46.1 (Rust) · UUID 子系统：二进制三维表
// 与 netlify/functions/uuids.js 逐字节一致：
//   UUFS | ver(u32 BE) | students(u16 LE) | nSubj(u8) | counts[nSubj](u8) | cells
//   cells = students × sum(counts) × 7 字节，学号优先
//   偏移 = (sid * total + prefix[subject] + type) * 7
//   全 0 = 该格没绑卡
// 存储：班级桶 uuids3 键（base64）；旧的 uuids 键 { 学号: [7字节] } 只读兼容。
// ========================================
use std::collections::BTreeMap;

use base64::engine::general_purpose::STANDARD as B64;
use base64::Engine;
use serde_json::{json, Map, Value};

use crate::core::parse_uid;
use crate::store::Store;

pub const UUID_KEY: &str = "uuids";
pub const UUID3_KEY: &str = "uuids3";
pub const UID_LENGTH: usize = 7;
pub const UUFS_MAGIC: &[u8; 4] = b"UUFS";
pub const VER_BASE: u32 = 0xFFFF_FFFF;
pub const VER_HI: u32 = 0xFFFF;
pub const UUFS_VERSION: u32 = 0;

pub fn encode_version(v: u32) -> u32 {
    VER_BASE.wrapping_sub(v)
}

pub fn decode_version(code: u32) -> u32 {
    VER_BASE.wrapping_sub(code)
}

pub fn uid_to_hex(bytes: &[u8]) -> String {
    let mut parts: Vec<String> = Vec::new();
    let mut started = false;
    for (i, b) in bytes.iter().enumerate() {
        if !started && *b == 0 && i < bytes.len() - 1 {
            continue;
        }
        started = true;
        parts.push(format!("{:02X}", b));
    }
    parts.join(":")
}

pub fn compact_hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{:02X}", b)).collect()
}

#[derive(Clone)]
pub struct UuidHit {
    pub sid: usize,
    pub subject: i64,
    pub r#type: i64,
    pub legacy: bool,
}

pub struct UuidStore {
    pub version: u32,
    pub counts: Vec<usize>,
    pub prefix: Vec<usize>,
    pub total: usize,
    pub students: usize,
    pub buf: Vec<u8>,
    pub legacy: BTreeMap<usize, Vec<u8>>,
    pub index: BTreeMap<String, UuidHit>,
}

pub fn counts_from_meta(meta: &Value) -> Vec<usize> {
    let n = meta
        .get("subjectCount")
        .and_then(|v| v.as_u64())
        .unwrap_or(0) as usize;
    let types = meta.get("types");
    let mut counts = Vec::with_capacity(n);
    for i in 0..n {
        let len = types
            .and_then(|t| t.get(i.to_string()))
            .and_then(|v| v.as_array())
            .map(|a| a.len())
            .unwrap_or(0);
        counts.push(len);
    }
    counts
}

pub fn layout_of(counts: &[usize]) -> (Vec<usize>, usize) {
    let mut prefix = vec![0usize; counts.len()];
    for i in 1..counts.len() {
        prefix[i] = prefix[i - 1] + counts[i - 1];
    }
    (prefix, counts.iter().sum())
}

pub fn empty_store(counts: &[usize], students: usize) -> UuidStore {
    let (prefix, total) = layout_of(counts);
    UuidStore {
        version: UUFS_VERSION,
        counts: counts.to_vec(),
        prefix,
        total,
        students,
        buf: vec![0u8; students * total * UID_LENGTH],
        legacy: BTreeMap::new(),
        index: BTreeMap::new(),
    }
}

pub fn cell_offset(store: &UuidStore, sid: usize, subject: usize, type_idx: usize) -> isize {
    if store.total == 0 || sid >= store.students {
        return -1;
    }
    if subject >= store.counts.len() || type_idx >= store.counts[subject] {
        return -1;
    }
    ((sid * store.total + store.prefix[subject] + type_idx) * UID_LENGTH) as isize
}

pub fn uid_at(store: &UuidStore, sid: usize, subject: usize, type_idx: usize) -> Option<Vec<u8>> {
    let off = cell_offset(store, sid, subject, type_idx);
    if off < 0 {
        return None;
    }
    let off = off as usize;
    if off + UID_LENGTH > store.buf.len() {
        return None;
    }
    let seg = &store.buf[off..off + UID_LENGTH];
    if seg.iter().any(|b| *b != 0) {
        Some(seg.to_vec())
    } else {
        None
    }
}

pub fn build_index(store: &mut UuidStore) {
    let mut idx = BTreeMap::new();
    if store.total > 0 {
        for sid in 0..store.students {
            for s in 0..store.counts.len() {
                for t in 0..store.counts[s] {
                    let off = (sid * store.total + store.prefix[s] + t) * UID_LENGTH;
                    if off + UID_LENGTH > store.buf.len() {
                        continue;
                    }
                    let seg = &store.buf[off..off + UID_LENGTH];
                    if !seg.iter().any(|b| *b != 0) {
                        continue;
                    }
                    idx.insert(
                        compact_hex(seg),
                        UuidHit { sid, subject: s as i64, r#type: t as i64, legacy: false },
                    );
                }
            }
        }
    }
    for (sid, arr) in &store.legacy {
        let h = compact_hex(arr);
        idx.entry(h).or_insert(UuidHit {
            sid: *sid,
            subject: -1,
            r#type: -1,
            legacy: true,
        });
    }
    store.index = idx;
}

/// 按 UID 反查格子，先查新表再查旧表
pub fn find_uid(store: &UuidStore, uid: &Value) -> Option<UuidHit> {
    let bytes = parse_uid(uid)?;
    let target = compact_hex(&bytes);
    if !store.index.is_empty() || store.total > 0 || !store.legacy.is_empty() {
        if let Some(hit) = store.index.get(&target) {
            return Some(hit.clone());
        }
        return None;
    }
    if store.total > 0 {
        for sid in 0..store.students {
            for s in 0..store.counts.len() {
                for t in 0..store.counts[s] {
                    let off = (sid * store.total + store.prefix[s] + t) * UID_LENGTH;
                    let seg = &store.buf[off..off + UID_LENGTH];
                    if !seg.iter().any(|b| *b != 0) {
                        continue;
                    }
                    if compact_hex(seg) == target {
                        return Some(UuidHit {
                            sid,
                            subject: s as i64,
                            r#type: t as i64,
                            legacy: false,
                        });
                    }
                }
            }
        }
    }
    for (sid, arr) in &store.legacy {
        if compact_hex(arr) == target {
            return Some(UuidHit { sid: *sid, subject: -1, r#type: -1, legacy: true });
        }
    }
    None
}

/// 写入一个格子；同一张卡不能同时出现在两个格子
pub fn put_uid(
    store: &mut UuidStore,
    sid: usize,
    subject: usize,
    type_idx: usize,
    uid: &Value,
) -> Result<(bool, String), String> {
    let off = cell_offset(store, sid, subject, type_idx);
    if off < 0 {
        return Err("学号 / 学科 / 种类超出范围".to_string());
    }
    let bytes = parse_uid(uid).ok_or_else(|| "缺少或非法的 uid（1~7 字节）".to_string())?;

    if let Some(hit) = find_uid(store, uid) {
        if !(hit.sid == sid && hit.subject == subject as i64 && hit.r#type == type_idx as i64) {
            let where_ = if hit.legacy {
                format!("学号 {}（旧表）", hit.sid)
            } else {
                format!("学号 {} 学科 {} 种类 {}", hit.sid, hit.subject, hit.r#type)
            };
            return Err(format!("该 UID 已绑定 {}", where_));
        }
    }

    let prev = uid_at(store, sid, subject, type_idx);
    let added = prev.is_none();
    let off = off as usize;
    store.buf[off..off + UID_LENGTH].copy_from_slice(&bytes);

    if let Some(p) = prev {
        store.index.remove(&compact_hex(&p));
    }
    store.index.insert(
        compact_hex(&bytes),
        UuidHit { sid, subject: subject as i64, r#type: type_idx as i64, legacy: false },
    );
    Ok((added, uid_to_hex(&bytes)))
}

/// 宽度或学生数变化时把位流搬到新布局
pub fn repack_store(src: &UuidStore, dst: &mut UuidStore) {
    if src.total == 0 {
        return;
    }
    for sid in 0..src.students.min(dst.students) {
        for s in 0..src.counts.len().min(dst.counts.len()) {
            let n = src.counts[s].min(dst.counts[s]);
            for t in 0..n {
                let from = (sid * src.total + src.prefix[s] + t) * UID_LENGTH;
                let to = (sid * dst.total + dst.prefix[s] + t) * UID_LENGTH;
                if from + UID_LENGTH > src.buf.len() {
                    continue;
                }
                dst.buf[to..to + UID_LENGTH].copy_from_slice(&src.buf[from..from + UID_LENGTH]);
            }
        }
    }
}

struct Layout {
    students: usize,
    counts: Vec<usize>,
    cells: Vec<u8>,
    legacy: BTreeMap<usize, Vec<u8>>,
    version: u32,
}

fn parse_binary(buf: &[u8]) -> Layout {
    let mut off = 8usize; // magic(4) + ver(4)
    let students = u16::from_le_bytes([buf[off], buf[off + 1]]) as usize;
    off += 2;
    let n_subj = buf[off] as usize;
    off += 1;
    let mut counts = Vec::with_capacity(n_subj);
    for _ in 0..n_subj {
        counts.push(buf[off] as usize);
        off += 1;
    }
    let total: usize = counts.iter().sum();

    let cell_bytes = students * total * UID_LENGTH;
    let end = (off + cell_bytes).min(buf.len());
    let cells = buf[off..end].to_vec();
    off += cell_bytes;

    let mut legacy = BTreeMap::new();
    if off + 2 <= buf.len() {
        let n = u16::from_le_bytes([buf[off], buf[off + 1]]) as usize;
        off += 2;
        for _ in 0..n {
            if off + UID_LENGTH + 2 > buf.len() {
                break;
            }
            let sid = u16::from_le_bytes([buf[off], buf[off + 1]]) as usize;
            off += 2;
            legacy.insert(sid, buf[off..off + UID_LENGTH].to_vec());
            off += UID_LENGTH;
        }
    }
    Layout { students, counts, cells, legacy, version: UUFS_VERSION }
}

pub fn load_uuids(store: &Store, meta: Option<&Value>, students: usize) -> Result<UuidStore, String> {
    let raw = store.get(UUID3_KEY);

    let mut layout: Option<Layout> = None;
    if let Some(raw) = raw {
        if !raw.is_empty() {
            if let Ok(saved) = B64.decode(raw.as_bytes()) {
                if saved.len() >= 9 && &saved[0..4] == UUFS_MAGIC {
                    let code = u32::from_be_bytes([saved[4], saved[5], saved[6], saved[7]]);
                    if (code >> 16) == VER_HI {
                        let file_ver = decode_version(code);
                        if file_ver > UUFS_VERSION {
                            return Err(format!(
                                "数据库太新了：文件是 V{}，本程序只认到 V{}，请先升级程序",
                                file_ver, UUFS_VERSION
                            ));
                        }
                        let mut l = parse_binary(&saved);
                        l.version = file_ver;
                        layout = Some(l);
                    }
                }
            }
        }
    }

    let counts = match meta {
        Some(m) => counts_from_meta(m),
        None => layout.as_ref().map(|l| l.counts.clone()).unwrap_or_default(),
    };
    let rows = if students > 0 {
        students
    } else {
        layout.as_ref().map(|l| l.students).unwrap_or(0)
    };
    let mut out = empty_store(&counts, rows);

    if let Some(l) = &layout {
        let mut old = empty_store(&l.counts, l.students);
        old.buf = l.cells.clone();
        repack_store(&old, &mut out);
        for (sid, arr) in &l.legacy {
            out.legacy.insert(*sid, arr.clone());
        }
    }

    // 旧 JSON 键 { 学号: [7 字节] }：没进二进制的补进来
    let mut json_count = 0usize;
    if let Some(legacy_raw) = store.get(UUID_KEY) {
        if !legacy_raw.is_empty() {
            if let Ok(Value::Object(parsed)) = serde_json::from_str::<Value>(&legacy_raw) {
                for (key, value) in parsed {
                    let sid: usize = match key.trim().parse() {
                        Ok(n) => n,
                        Err(_) => continue,
                    };
                    if let Some(bytes) = parse_uid(&value) {
                        json_count += 1;
                        out.legacy.entry(sid).or_insert(bytes);
                    }
                }
            }
        }
    }

    build_index(&mut out);

    // 没有二进制文件、但有 JSON 数据 → 迁移写入；旧版本二进制 → 就地升级
    let need_upgrade = layout.as_ref().map(|l| l.version < UUFS_VERSION).unwrap_or(false);
    if (layout.is_none() && json_count > 0) || need_upgrade {
        save_uuids_store(store, &out);
    }

    Ok(out)
}

pub fn save_uuids_store(store: &Store, us: &UuidStore) {
    let n_subj = us.counts.len();
    let mut header = Vec::with_capacity(8 + 2 + 1 + n_subj);
    header.extend_from_slice(UUFS_MAGIC);
    header.extend_from_slice(&encode_version(UUFS_VERSION).to_be_bytes());
    header.extend_from_slice(&(us.students as u16).to_le_bytes());
    header.push((n_subj & 0xFF) as u8);
    for c in &us.counts {
        header.push((*c & 0xFF) as u8);
    }

    let mut tail = Vec::with_capacity(2 + us.legacy.len() * (2 + UID_LENGTH));
    tail.extend_from_slice(&(us.legacy.len() as u16).to_le_bytes());
    for (sid, arr) in &us.legacy {
        tail.extend_from_slice(&(*sid as u16).to_le_bytes());
        tail.extend_from_slice(arr);
    }

    let mut full = header;
    full.extend_from_slice(&us.buf);
    full.extend_from_slice(&tail);
    store.set(UUID3_KEY, &B64.encode(full));
}

/// 三层对象：{ "23": { "0": { "1": "12:34:56:78" } } }，旧表放在 "__legacy"
pub fn to_object(store: &UuidStore) -> Value {
    let mut out = Map::new();
    for sid in 0..store.students {
        let mut per_student = Map::new();
        for s in 0..store.counts.len() {
            let mut per_subject = Map::new();
            for t in 0..store.counts[s] {
                if let Some(b) = uid_at(store, sid, s, t) {
                    per_subject.insert(t.to_string(), json!(uid_to_hex(&b)));
                }
            }
            if !per_subject.is_empty() {
                per_student.insert(s.to_string(), Value::Object(per_subject));
            }
        }
        if !per_student.is_empty() {
            out.insert(sid.to_string(), Value::Object(per_student));
        }
    }
    if !store.legacy.is_empty() {
        let mut legacy = Map::new();
        for (sid, arr) in &store.legacy {
            legacy.insert(sid.to_string(), json!(uid_to_hex(arr)));
        }
        out.insert("__legacy".to_string(), Value::Object(legacy));
    }
    Value::Object(out)
}

/// 扁平视图：每个学号取第一张卡
pub fn to_flat(store: &UuidStore) -> Value {
    let mut out = Map::new();
    for sid in 0..store.students {
        'outer: for s in 0..store.counts.len() {
            for t in 0..store.counts[s] {
                if let Some(b) = uid_at(store, sid, s, t) {
                    out.insert(sid.to_string(), json!(uid_to_hex(&b)));
                    break 'outer;
                }
            }
        }
    }
    for (sid, arr) in &store.legacy {
        if !out.contains_key(&sid.to_string()) {
            out.insert(sid.to_string(), json!(uid_to_hex(arr)));
        }
    }
    Value::Object(out)
}

pub fn count_uids(store: &UuidStore) -> usize {
    let mut n = store.legacy.len();
    if store.total > 0 {
        for sid in 0..store.students {
            for s in 0..store.counts.len() {
                for t in 0..store.counts[s] {
                    if uid_at(store, sid, s, t).is_some() {
                        n += 1;
                    }
                }
            }
        }
    }
    n
}

/// 整份覆盖旧格式（保留给 POST /uuids 用，写的是 uuids 键）
pub fn save_uuids(store: &Store, map: &Map<String, Value>) -> Result<(Value, usize), String> {
    let mut normalized = Map::new();
    let mut conflicts: Vec<String> = Vec::new();
    for (key, value) in map {
        if key == "__legacy" {
            continue;
        }
        let sid: usize = key.trim().parse().map_err(|_| format!("非法学号: {}", key))?;
        let bytes = parse_uid(value)
            .ok_or_else(|| format!("学号 {} 的 UID 非法（需要 1~7 字节）", sid))?;
        normalized.insert(sid.to_string(), json!(bytes));
        conflicts.push(bytes.iter().map(|b| format!("{:02x}", b)).collect());
    }
    let mut dedup = conflicts.clone();
    dedup.sort();
    dedup.dedup();
    if dedup.len() != normalized.len() {
        return Err("存在重复的 UID，同一张卡不能绑定多个学号".to_string());
    }

    store.set(UUID_KEY, &serde_json::to_string(&Value::Object(normalized.clone())).unwrap_or_default());
    let count = normalized.len();
    Ok((Value::Object(normalized), count))
}

pub struct AddOptions<'a> {
    pub meta: Option<&'a Value>,
    pub students: usize,
    pub subject: usize,
    pub r#type: usize,
}

/// 绑一张卡：学号 + 学科 + 种类
pub fn add_uuid(
    store: &Store,
    student_id: i64,
    uid: &Value,
    options: AddOptions,
) -> Result<Value, String> {
    if student_id < 0 {
        return Err("缺少或非法的 student_id".to_string());
    }
    let sid = student_id as usize;
    // 作业系统已初始化时，学号必须落在 1..studentCount。
    // 以前这里只有 students.max(sid + 1) 自动扩表，绑 53 号会悄悄把表撑大，
    // 结果卡绑上了却永远刷不了（刷卡走另一条路径会报「无效的学生ID」）。
    if let Some(meta) = options.meta {
        let meta_count = meta.get("studentCount").and_then(|v| v.as_i64()).unwrap_or(0);
        if meta_count > 0 && (sid < 1 || sid as i64 > meta_count) {
            return Err(format!("学号超出范围（本班 1~{}）", meta_count));
        }
    }
    let students = options.students.max(sid + 1);
    let mut us = load_uuids(store, options.meta, students)?;

    // 还没配学科/种类：退化成一维旧格式
    if us.total == 0 {
        let bytes = parse_uid(uid).ok_or_else(|| "缺少或非法的 uid（1~7 字节）".to_string())?;
        if let Some(hit) = find_uid(&us, uid) {
            if hit.sid != sid {
                return Err(format!("该 UID 已绑定学号 {}", hit.sid));
            }
        }
        let mut legacy_map = Map::new();
        for (k, v) in &us.legacy {
            legacy_map.insert(k.to_string(), json!(v));
        }
        let added = !us.legacy.contains_key(&sid);
        legacy_map.insert(sid.to_string(), json!(bytes.clone()));
        store.set(UUID_KEY, &serde_json::to_string(&Value::Object(legacy_map.clone())).unwrap_or_default());

        return Ok(json!({
            "added": added,
            "hex": uid_to_hex(&bytes),
            "count": legacy_map.len(),
            "uuids": to_object(&us),
        }));
    }

    let (added, hex) = put_uid(&mut us, sid, options.subject, options.r#type, uid)?;
    save_uuids_store(store, &us);

    Ok(json!({
        "added": added,
        "hex": hex,
        "count": count_uids(&us),
        "uuids": to_object(&us),
    }))
}
