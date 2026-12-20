// ========================================
// OpenStu v0.46.1
// Author: github@qibaoseven, bilibili@七宝-Seven
// ========================================
// UUID 子系统 - 二进制三维表
//
// 校园卡(MIFARE Classic / CUID)每张卡出厂都有 4 或 7 字节的唯一 UID，
// 普通工具刷不干净，正好拿来当"物理身份"。现在一张卡 = 一个学生 +
// 一个学科 + 一项作业，所以存成三维表：
//
//   UUFS | ver(u8) | students(u16 LE) | nSubj(u8) | counts[nSubj](u8) | cells
//   cells = students × sum(counts) × 7 字节，学号优先
//   偏移 = (sid * total + prefix[subject] + type) * 7
//   全 0 = 该格没绑卡
//
// 存储：班级桶 uuids3 键，base64 字符串（和 homework_data 一样是二进制）。
// 兼容：旧的 uuids 键 { 学号: [7 字节] } 原样保留、只读，反查时一起查。
// ========================================

const UUID_KEY = 'uuids';           // 旧格式，只读兼容
const UUID3_KEY = 'uuids3';         // 新格式，二进制
const UID_LENGTH = 7;
const UUFS_MAGIC = 'UUFS';

// 版本槽：紧跟在 magic 之后，占 4 字节（第 5~8 字节）
//   0xFFFFFFFF = V0, 0xFFFFFFFE = V1, 0xFFFFFFFD = V2 ... 依次递减
// 读不到 FF 系列的版本字（或干脆没有 UUFS 头）→ 视为老 JSON，走迁移。
const VER_BASE = 0xFFFFFFFF;
const VER_HI = 0xFFFF;             // 高 16 位必须是 FF：版本空间 0xFFFF0000~0xFFFFFFFF，共 65536 个
const UUFS_VERSION = Number(process.env.UUFS_VERSION || 0);   // 当前程序认的版本

function encodeVersion(v) { return (VER_BASE - v) >>> 0; }
function decodeVersion(code) { return (VER_BASE - code) >>> 0; }

/**
 * 学号规范化：接受数字或数字字符串，返回正整数；非法返回 null。
 */
function normalizeUuidStudentId(value) {
    if (value === undefined || value === null || value === '') return null;
    const n = Number(value);
    if (!Number.isInteger(n) || n < 0) return null;
    return n;
}

/**
 * 把 API 传来的各种写法统一成 7 字节数组(Buffer)。
 * 支持：
 *   - 纯数组 [0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE]
 *   - 十六进制字符串 '12:34:56:78:9A:BC:DE' / '123456789ABCDE' / '0x12 0x34 ...'
 *   - base64 字符串（解码后恰好 ≤7 字节）
 *   - { hex: '...' } / { bytes: [...] }
 * @returns {Buffer|null} 非法返回 null
 */
function parseUid(value) {
    let buf = null;

    if (Buffer.isBuffer(value)) {
        if (value.length === 0 || value.length > UID_LENGTH) return null;
        buf = Buffer.from(value);
        if (buf.length < UID_LENGTH) {
            buf = Buffer.concat([Buffer.alloc(UID_LENGTH - buf.length), buf]);
        }
        return buf;
    }

    if (value && typeof value === 'object' && !Array.isArray(value) && !Buffer.isBuffer(value)) {
        if (value.hex !== undefined) return parseUid(value.hex);
        if (value.bytes !== undefined) return parseUid(value.bytes);
        // 非数组对象形式 {0:18,1:52,...} 也接受
        const idx = Object.keys(value).map(Number).sort((a, b) => a - b);
        if (idx.length && idx.every((k, i) => k === i)) {
            return parseUid(idx.map(k => value[k]));
        }
        return null;
    }

    if (Array.isArray(value)) {
        if (value.length === 0 || value.length > UID_LENGTH) return null;
        for (const b of value) {
            const n = Number(b);
            if (!Number.isInteger(n) || n < 0 || n > 255) return null;
        }
        buf = Buffer.from(value.map(Number));
    } else if (typeof value === 'string') {
        const s = value.trim();
        if (!s) return null;
        // 十六进制写法：'12:34:56:78:9A:BC:DE' / '123456789ABCDE' / '0x12 0x34 ...'
        const compact = s.replace(/(^|\s)0x/gi, ' ').replace(/[\s:,_\-]/g, '');
        if (/^[0-9a-fA-F]+$/.test(compact) && compact.length <= UID_LENGTH * 2) {
            const hex = compact.length % 2 ? '0' + compact : compact;
            buf = Buffer.from(hex, 'hex');
        } else {
            // 退而求其次当 base64
            try {
                const b = Buffer.from(s, 'base64');
                if (b.length > 0 && b.length <= UID_LENGTH) buf = b;
            } catch (e) {
                buf = null;
            }
        }
    }

    if (!buf || buf.length === 0 || buf.length > UID_LENGTH) return null;

    // 左补 0x00 到 7 字节，保证定长
    if (buf.length < UID_LENGTH) {
        buf = Buffer.concat([Buffer.alloc(UID_LENGTH - buf.length), buf]);
    }
    return buf;
}

// 7 字节 → 'AA:BB:CC:DD'（4 字节卡自动去掉前导 00）
function uidToHex(bytes) {
    const buf = Buffer.from(bytes);
    const parts = [];
    let started = false;
    for (let i = 0; i < buf.length; i++) {
        if (!started && buf[i] === 0 && i < buf.length - 1) continue;
        started = true;
        parts.push(buf[i].toString(16).toUpperCase().padStart(2, '0'));
    }
    return parts.join(':');
}

function compactHex(bytes) {
    return Buffer.from(bytes).toString('hex').toUpperCase();
}

// ---------- 布局 ----------
function countsFromMeta(meta) {
    const n = Math.max(Number(meta && meta.subjectCount) || 0, 0);
    const types = (meta && meta.types) || {};
    const counts = [];
    for (let i = 0; i < n; i++) {
        const arr = types[String(i)];
        counts.push(Array.isArray(arr) ? arr.length : 0);
    }
    return counts;
}

function layoutOf(counts) {
    const prefix = [0];
    for (let i = 1; i < counts.length; i++) prefix[i] = prefix[i - 1] + counts[i - 1];
    const total = counts.reduce((a, b) => a + b, 0);
    return { prefix, total };
}

function emptyStore(counts = [], students = 0) {
    const { prefix, total } = layoutOf(counts);
    const rows = Math.max(Number(students) || 0, 0);
    return {
        version: UUFS_VERSION,
        counts,
        prefix,
        total,
        students: rows,
        buf: Buffer.alloc(rows * total * UID_LENGTH),
        legacy: new Map()
    };
}

function cellOffset(store, sid, subject, type) {
    if (!store.total) return -1;
    if (sid < 0 || sid >= store.students) return -1;
    if (subject < 0 || subject >= store.counts.length) return -1;
    if (type < 0 || type >= store.counts[subject]) return -1;
    return (sid * store.total + store.prefix[subject] + type) * UID_LENGTH;
}

function uidAt(store, sid, subject, type) {
    const off = cellOffset(store, sid, subject, type);
    if (off < 0 || off + UID_LENGTH > store.buf.length) return null;
    const slice = store.buf.subarray(off, off + UID_LENGTH);
    for (const b of slice) if (b !== 0) return Buffer.from(slice);
    return null;
}

/**
 * 建 UID → 格子 的反查索引。刷卡是热路径，不能每次都扫 900 多个格子。
 */
function buildIndex(store) {
    const idx = new Map();
    let count = 0;

    if (store.total) {
        for (let sid = 0; sid < store.students; sid++) {
            for (let s = 0; s < store.counts.length; s++) {
                for (let t = 0; t < store.counts[s]; t++) {
                    const off = (sid * store.total + store.prefix[s] + t) * UID_LENGTH;
                    if (off + UID_LENGTH > store.buf.length) continue;
                    const slice = store.buf.subarray(off, off + UID_LENGTH);
                    let used = false;
                    for (const b of slice) if (b !== 0) { used = true; break; }
                    if (!used) continue;
                    idx.set(compactHex(slice), { sid, subject: s, type: t, legacy: false });
                    count++;
                }
            }
        }
    }

    store.legacy.forEach((arr, sid) => {
        const h = compactHex(arr);
        if (!idx.has(h)) {
            idx.set(h, { sid: Number(sid), subject: -1, type: -1, legacy: true });
            count++;
        }
    });

    store.index = idx;
    store.count = count;
    return store;
}

/**
 * 按 UID 反查格子，先查新表再查旧表。
 * @returns {{sid:number, subject:number, type:number, legacy:boolean}|null}
 */
function findUid(store, uid) {
    if (!store) return null;
    const bytes = parseUid(uid);
    if (!bytes) return null;
    const target = compactHex(bytes);

    // 建过索引就是 O(1)，刷卡路径不再扫全表
    if (store.index) return store.index.get(target) || null;

    if (store.total) {
        for (let sid = 0; sid < store.students; sid++) {
            for (let s = 0; s < store.counts.length; s++) {
                for (let t = 0; t < store.counts[s]; t++) {
                    const off = (sid * store.total + store.prefix[s] + t) * UID_LENGTH;
                    const slice = store.buf.subarray(off, off + UID_LENGTH);
                    let used = false;
                    for (const b of slice) if (b !== 0) { used = true; break; }
                    if (!used) continue;
                    if (compactHex(slice) === target) return { sid, subject: s, type: t, legacy: false };
                }
            }
        }
    }

    for (const [sid, arr] of store.legacy) {
        if (compactHex(arr) === target) return { sid: Number(sid), subject: -1, type: -1, legacy: true };
    }
    return null;
}

/**
 * 写入一个格子；同一张卡不能同时出现在两个格子。
 */
function putUid(store, sid, subject, type, uid) {
    const off = cellOffset(store, sid, subject, type);
    if (off < 0) throw new Error('学号 / 学科 / 种类超出范围');

    const bytes = parseUid(uid);
    if (!bytes) throw new Error('缺少或非法的 uid（1~7 字节）');

    const hit = findUid(store, bytes);
    if (hit && !(hit.sid === sid && hit.subject === subject && hit.type === type)) {
        const where = hit.legacy
            ? `学号 ${hit.sid}（旧表）`
            : `学号 ${hit.sid} 学科 ${hit.subject} 种类 ${hit.type}`;
        throw new Error(`该 UID 已绑定 ${where}`);
    }

    const prev = uidAt(store, sid, subject, type);
    const added = !prev;
    bytes.copy(store.buf, off);

    if (store.index) {
        if (prev) store.index.delete(compactHex(prev));
        store.index.set(compactHex(bytes), { sid, subject, type, legacy: false });
        store.count = (store.count || 0) + (added ? 1 : 0);
    }
    return { added, hex: uidToHex(bytes) };
}

// 宽度或学生数变化时把位流搬到新布局
function repackStore(src, dst) {
    if (!src || !src.total) return dst;
    for (let sid = 0; sid < Math.min(src.students, dst.students); sid++) {
        for (let s = 0; s < Math.min(src.counts.length, dst.counts.length); s++) {
            const n = Math.min(src.counts[s], dst.counts[s]);
            for (let t = 0; t < n; t++) {
                const from = (sid * src.total + src.prefix[s] + t) * UID_LENGTH;
                const to = (sid * dst.total + dst.prefix[s] + t) * UID_LENGTH;
                if (from + UID_LENGTH > src.buf.length) continue;
                src.buf.copy(dst.buf, to, from, from + UID_LENGTH);
            }
        }
    }
    return dst;
}

/**
 * 解析二进制体。
 * 布局：UUFS | ver(4) | students(2) | nSubj(1) | counts[nSubj] | cells | nLegacy(2) | legacy[]
 */
function parseBinary(buf) {
    let off = 8;                                   // magic(4) + ver(4)
    const students = buf.readUInt16LE(off); off += 2;
    const nSubj = buf.readUInt8(off); off += 1;
    const counts = [];
    for (let i = 0; i < nSubj; i++) counts.push(buf.readUInt8(off++));
    const total = counts.reduce((a, b) => a + b, 0);

    const cellBytes = students * total * UID_LENGTH;
    const cells = buf.subarray(off, Math.min(off + cellBytes, buf.length));
    off += cellBytes;

    const legacy = new Map();
    if (off + 2 <= buf.length) {
        const n = buf.readUInt16LE(off); off += 2;
        for (let i = 0; i < n && off + UID_LENGTH + 2 <= buf.length; i++) {
            const sid = buf.readUInt16LE(off); off += 2;
            legacy.set(sid, Array.from(buf.subarray(off, off + UID_LENGTH))); off += UID_LENGTH;
        }
    }

    return { students, counts, total, cells, legacy };
}

function dbTooNew(fileVer) {
    const err = new Error(`数据库太新了：文件是 V${fileVer}，本程序只认到 V${UUFS_VERSION}，请先升级程序`);
    err.code = 'DB_TOO_NEW';
    return err;
}

/**
 * 加载 UID 表。
 * @param {Object} classStore 存储桶
 * @param {Object|null} meta 作业元数据（取学科/种类数）
 * @param {number} students 学生行数（含 0 号哨兵），0 表示沿用存档
 */
async function loadUuids(classStore, meta = null, students = 0) {
    const raw = await classStore.get(UUID3_KEY);

    let layout = null;
    if (raw) {
        let saved = null;
        try {
            saved = Buffer.from(String(raw), 'base64');
        } catch (e) {
            saved = null;
        }

        if (saved && saved.length >= 9 && saved.subarray(0, 4).toString() === UUFS_MAGIC) {
            const code = saved.readUInt32BE(4);
            // 只有 FF 系列才是我们的版本字；不是就当没版本，走 JSON 迁移
            if ((code >>> 16) === VER_HI) {
                const fileVer = decodeVersion(code);
                if (fileVer > UUFS_VERSION) throw dbTooNew(fileVer);
                layout = parseBinary(saved);
                layout.version = fileVer;
            }
        }
    }

    const counts = meta ? countsFromMeta(meta) : (layout ? layout.counts : []);
    const rows = students > 0 ? students : (layout ? layout.students : 0);
    const store = emptyStore(counts, rows);

    if (layout) {
        const old = emptyStore(layout.counts, layout.students);
        old.buf = Buffer.from(layout.cells);
        repackStore(old, store);
        layout.legacy.forEach((arr, sid) => store.legacy.set(sid, arr));
    }

    // 旧 JSON 键 { 学号: [7 字节] }：没进二进制的补进来
    let jsonCount = 0;
    const legacyRaw = await classStore.get(UUID_KEY);
    if (legacyRaw) {
        try {
            const parsed = typeof legacyRaw === 'string' ? JSON.parse(legacyRaw) : legacyRaw;
            if (parsed && typeof parsed === 'object' && !Array.isArray(parsed)) {
                Object.keys(parsed).forEach(key => {
                    const sid = normalizeUuidStudentId(key);
                    const bytes = parseUid(parsed[key]);
                    if (sid !== null && bytes) {
                        jsonCount++;
                        if (!store.legacy.has(sid)) store.legacy.set(sid, Array.from(bytes));
                    }
                });
            }
        } catch (e) { /* 坏数据忽略 */ }
    }

    buildIndex(store);

    // 没有二进制文件、但有 JSON 数据 → 迁移写入；旧版本二进制 → 就地升级
    const needUpgrade = !!layout && layout.version < UUFS_VERSION;
    if ((!layout && jsonCount > 0) || needUpgrade) {
        await saveUuidsStore(classStore, store);
    }

    return store;
}

async function saveUuidsStore(classStore, store) {
    if (!store) return;
    const nSubj = store.counts.length;
    const header = Buffer.alloc(8 + 2 + 1 + nSubj);
    let off = 0;
    header.write(UUFS_MAGIC, off, 4); off += 4;
    header.writeUInt32BE(encodeVersion(UUFS_VERSION), off); off += 4;
    header.writeUInt16LE(store.students, off); off += 2;
    header.writeUInt8(nSubj, off); off += 1;
    for (let i = 0; i < nSubj; i++) { header.writeUInt8(store.counts[i] & 0xFF, off); off += 1; }

    const legacyArr = store.legacy ? Array.from(store.legacy.entries()) : [];
    const tail = Buffer.alloc(2 + legacyArr.length * (2 + UID_LENGTH));
    tail.writeUInt16LE(legacyArr.length, 0);
    legacyArr.forEach(([sid, arr], i) => {
        const base = 2 + i * (2 + UID_LENGTH);
        tail.writeUInt16LE(Number(sid) & 0xFFFF, base);
        Buffer.from(arr).copy(tail, base + 2);
    });

    await classStore.set(UUID3_KEY, Buffer.concat([header, store.buf, tail]).toString('base64'));
}

// ---------- 对外 ----------
// 三层对象：{ "23": { "0": { "1": "12:34:56:78" } } }，旧表放在 "__legacy"
function toObject(store) {
    const out = {};
    if (!store) return out;
    for (let sid = 0; sid < store.students; sid++) {
        const perStudent = {};
        for (let s = 0; s < store.counts.length; s++) {
            const perSubject = {};
            for (let t = 0; t < store.counts[s]; t++) {
                const bytes = uidAt(store, sid, s, t);
                if (bytes) perSubject[String(t)] = uidToHex(bytes);
            }
            if (Object.keys(perSubject).length) perStudent[String(s)] = perSubject;
        }
        if (Object.keys(perStudent).length) out[String(sid)] = perStudent;
    }
    if (store.legacy && store.legacy.size) {
        const legacy = {};
        store.legacy.forEach((arr, sid) => { legacy[String(sid)] = uidToHex(Buffer.from(arr)); });
        out.__legacy = legacy;
    }
    return out;
}

// 扁平视图：每个学号取第一张卡，兼容还在读 { 学号: "AA:BB" } 的老客户端
function toFlat(store) {
    const out = {};
    if (!store) return out;
    for (let sid = 0; sid < store.students; sid++) {
        outer:
        for (let s = 0; s < store.counts.length; s++) {
            for (let t = 0; t < store.counts[s]; t++) {
                const b = uidAt(store, sid, s, t);
                if (b) { out[String(sid)] = uidToHex(b); break outer; }
            }
        }
    }
    if (store.legacy) {
        store.legacy.forEach((arr, sid) => {
            if (!out[String(sid)]) out[String(sid)] = uidToHex(Buffer.from(arr));
        });
    }
    return out;
}

function countUids(store) {
    if (!store) return 0;
    if (typeof store.count === 'number') return store.count;
    let n = store.legacy ? store.legacy.size : 0;
    if (store.total) {
        for (let sid = 0; sid < store.students; sid++) {
            for (let s = 0; s < store.counts.length; s++) {
                for (let t = 0; t < store.counts[s]; t++) {
                    if (uidAt(store, sid, s, t)) n++;
                }
            }
        }
    }
    return n;
}

/**
 * 读取整份 UID 表（三层对象）。
 */
async function getUuids(classStore, meta = null) {
    const store = await loadUuids(classStore, meta);
    return toObject(store);
}

/**
 * 整份覆盖旧格式（保留给 POST /uuids 用，写的是 uuids 键）。
 * @param {Object} map { 学号: UID }
 */
async function saveUuids(classStore, map) {
    if (!map || typeof map !== 'object' || Array.isArray(map)) {
        throw new Error('uuids 必须是一个 dict（学号 -> UID）');
    }
    const normalized = {};
    const conflicts = new Set();

    Object.keys(map).forEach(key => {
        if (key === '__legacy') return;
        const sid = normalizeUuidStudentId(key);
        if (sid === null) throw new Error(`非法学号: ${key}`);
        const bytes = parseUid(map[key]);
        if (!bytes) throw new Error(`学号 ${sid} 的 UID 非法（需要 1~7 字节）`);
        normalized[String(sid)] = Array.from(bytes);
        conflicts.add(bytes.toString('hex'));
    });

    if (conflicts.size !== Object.keys(normalized).length) {
        throw new Error('存在重复的 UID，同一张卡不能绑定多个学号');
    }

    await classStore.set(UUID_KEY, JSON.stringify(normalized));
    return { uuids: normalized, count: Object.keys(normalized).length };
}

/**
 * 绑一张卡：学号 + 学科 + 种类。
 * @param {Object} options { meta, students, subject, type }
 */
async function addUuid(classStore, studentId, uid, options = {}) {
    const sid = normalizeUuidStudentId(studentId);
    if (sid === null) throw new Error('缺少或非法的 student_id');

    const subject = options.subject === undefined || options.subject === null ? 0 : Number(options.subject);
    const type = options.type === undefined || options.type === null ? 0 : Number(options.type);
    if (!Number.isInteger(subject) || subject < 0) throw new Error('缺少或非法的 subject_id');
    if (!Number.isInteger(type) || type < 0) throw new Error('缺少或非法的 type_id');

    // 作业系统已初始化时，学号必须落在 1..studentCount。
    // 以前这里只有 Math.max(students, sid+1) 自动扩表，绑 53 号会悄悄把表撑大，
    // 结果卡绑上了却永远刷不了（刷卡走另一条路径会报「无效的学生ID」）。
    const metaCount = Number(options.meta && options.meta.studentCount) || 0;
    if (metaCount > 0 && (sid < 1 || sid > metaCount)) {
        throw new Error(`学号超出范围（本班 1~${metaCount}）`);
    }

    const students = Math.max(Number(options.students) || 0, sid + 1);
    const store = await loadUuids(classStore, options.meta || null, students);

    // 还没配学科/种类：退化成一维旧格式，保证"只绑卡"这一步任何时候都能用
    if (!store.total) {
        const bytes = parseUid(uid);
        if (!bytes) throw new Error('缺少或非法的 uid（1~7 字节）');
        const hit = findUid(store, bytes);
        if (hit && hit.sid !== sid) throw new Error(`该 UID 已绑定学号 ${hit.sid}`);

        const legacyMap = {};
        store.legacy.forEach((arr, k) => { legacyMap[String(k)] = arr; });
        legacyMap[String(sid)] = Array.from(bytes);
        await classStore.set(UUID_KEY, JSON.stringify(legacyMap));

        return {
            added: !store.legacy.has(sid),
            hex: uidToHex(bytes),
            count: Object.keys(legacyMap).length,
            uuids: toObject(store)
        };
    }

    const result = putUid(store, sid, subject, type, uid);
    await saveUuidsStore(classStore, store);

    return { added: result.added, hex: result.hex, count: countUids(store), uuids: toObject(store) };
}

module.exports = {
    UUID_KEY,
    UUID3_KEY,
    UID_LENGTH,
    parseUid,
    uidToHex,
    compactHex,
    normalizeUuidStudentId,
    loadUuids,
    saveUuidsStore,
    uidAt,
    findUid,
    putUid,
    toObject,
    toFlat,
    countUids,
    buildIndex,
    getUuids,
    saveUuids,
    addUuid
};
