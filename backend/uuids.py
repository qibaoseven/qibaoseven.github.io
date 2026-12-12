# ========================================
# OpenStu v0.46.1
# Author: github@qibaoseven, bilibili@七宝-Seven
# ========================================
# UUID 子系统 - 二进制三维表（与 netlify/functions/uuids.js 逐字节一致）
#
# 校园卡(MIFARE Classic / CUID)每张卡出厂都有一个 4 或 7 字节的唯一 UID，
# 普通工具刷不干净，正好拿来当"物理身份"。现在一张卡 = 一个学生 +
# 一个学科 + 一项作业，所以存成三维表：
#
#   UUFS | ver(u32 BE) | students(u16 LE) | nSubj(u8) | counts[nSubj](u8) | cells
#   cells = students × sum(counts) × 7 字节，学号优先
#   偏移 = (sid * total + prefix[subject] + type) * 7
#   全 0 = 该格没绑卡
#
# 存储：班级桶 uuids3 键，base64 字符串（和 homework_data 一样是二进制）。
# 兼容：旧的 uuids 键 { 学号: [7 字节] } 原样保留、只读，反查时一起查。
# ========================================

import base64
import binascii
import json
import os
import re
import struct

UUID_KEY = 'uuids'            # 旧格式，只读兼容
UUID3_KEY = 'uuids3'          # 新格式，二进制
UID_LENGTH = 7
UUFS_MAGIC = b'UUFS'

# 版本槽：紧跟在 magic 之后，占 4 字节（第 5~8 字节）
#   0xFFFFFFFF = V0, 0xFFFFFFFE = V1, 0xFFFFFFFD = V2 ... 依次递减
# 读不到 FF 系列的版本字（或干脆没有 UUFS 头）→ 视为老 JSON，走迁移。
VER_BASE = 0xFFFFFFFF
VER_HI = 0xFFFF               # 高 16 位必须是 FF
UUFS_VERSION = int(os.environ.get('UUFS_VERSION', '0'))

_INT_RE = re.compile(r'^\d+$')
_HEX_RE = re.compile(r'^[0-9a-fA-F]+$')


def encode_version(v):
    return (VER_BASE - v) & 0xFFFFFFFF


def decode_version(code):
    return (VER_BASE - code) & 0xFFFFFFFF


def normalize_uuid_student_id(value):
    """学号规范化：接受数字或数字字符串，返回非负整数；非法返回 None。"""
    if value is None or value == '' or isinstance(value, bool):
        return None
    try:
        n = int(value)
    except (TypeError, ValueError):
        return None
    # '3.5' / 'abc' 这类不该过：int('3') 会截断
    if isinstance(value, str) and not _INT_RE.match(value.strip()):
        return None
    if isinstance(value, float) and value != int(value):
        return None
    if n < 0:
        return None
    return n


def parse_uid(value):
    """
    把 API 传来的各种写法统一成 7 字节 bytes。
    支持：
      - 纯数组 [0x12, 0x34, ...]
      - 十六进制串 '12:34:..' / '123456789ABCDE' / '0x12 0x34 ...'
      - base64 串（解码后 ≤7 字节）
      - {'hex': ...} / {'bytes': [...]} / 非数组 dict {0:18,1:52,...}
    返回定长 7 字节 bytes；非法返回 None。
    """
    if isinstance(value, (bytes, bytearray)):
        buf = bytes(value)
        if not buf or len(buf) > UID_LENGTH:
            return None
        return bytes(UID_LENGTH - len(buf)) + buf if len(buf) < UID_LENGTH else buf

    if isinstance(value, dict):
        if value.get('hex') is not None:
            return parse_uid(value['hex'])
        if value.get('bytes') is not None:
            return parse_uid(value['bytes'])
        keys = list(value.keys())
        try:
            idx = sorted(int(k) for k in keys)
        except (TypeError, ValueError):
            return None
        if idx and idx == list(range(len(idx))):
            return parse_uid([value[str(i)] if str(i) in value else value[i] for i in idx])
        return None

    buf = None
    if isinstance(value, (list, tuple)):
        if not value or len(value) > UID_LENGTH:
            return None
        out = bytearray()
        for b in value:
            if isinstance(b, bool):
                return None
            try:
                n = int(b)
            except (TypeError, ValueError):
                return None
            if n < 0 or n > 255:
                return None
            out.append(n)
        buf = bytes(out)
    elif isinstance(value, str):
        s = value.strip()
        if not s:
            return None
        compact = re.sub(r'(^|\s)0x', ' ', s, flags=re.IGNORECASE)
        compact = re.sub(r'[\s:,_\-]', '', compact)
        if _HEX_RE.match(compact) and len(compact) <= UID_LENGTH * 2:
            if len(compact) % 2:
                compact = '0' + compact
            try:
                buf = bytes.fromhex(compact)
            except ValueError:
                return None
        else:
            try:
                b = base64.b64decode(s, validate=True)
            except (binascii.Error, ValueError):
                b = b''
            if b and len(b) <= UID_LENGTH:
                buf = b
    else:
        return None

    if not buf or len(buf) > UID_LENGTH:
        return None
    if len(buf) < UID_LENGTH:
        buf = bytes(UID_LENGTH - len(buf)) + buf
    return buf


def uid_to_hex(value):
    """7 字节 → 'AA:BB:CC:DD'（4 字节卡自动去掉前导 00）"""
    buf = parse_uid(value) if not isinstance(value, (bytes, bytearray)) else bytes(value)
    if buf is None:
        return None
    parts = []
    started = False
    for i, b in enumerate(buf):
        if not started and b == 0 and i < len(buf) - 1:
            continue
        started = True
        parts.append(f'{b:02X}')
    return ':'.join(parts)


def compact_hex(value):
    return bytes(value).hex().upper()


# ---------- 布局 ----------
def counts_from_meta(meta):
    n = int((meta or {}).get('subjectCount') or 0)
    n = max(n, 0)
    types = (meta or {}).get('types') or {}
    counts = []
    for i in range(n):
        arr = types.get(str(i), types.get(i, []))
        counts.append(len(arr) if isinstance(arr, list) else 0)
    return counts


def layout_of(counts):
    prefix = [0] * len(counts)
    for i in range(1, len(counts)):
        prefix[i] = prefix[i - 1] + counts[i - 1]
    total = sum(counts)
    return prefix, total


class UuidStore:
    __slots__ = ('version', 'counts', 'prefix', 'total', 'students', 'buf', 'legacy', 'index', 'count')

    def __init__(self, counts=None, students=0):
        self.counts = list(counts or [])
        self.prefix, self.total = layout_of(self.counts)
        self.students = max(int(students or 0), 0)
        self.version = UUFS_VERSION
        self.buf = bytearray(self.students * self.total * UID_LENGTH)
        self.legacy = {}          # sid -> [7 字节]
        self.index = None
        self.count = None


def empty_store(counts=None, students=0):
    return UuidStore(counts, students)


def cell_offset(store, sid, subject, type_idx):
    if not store.total:
        return -1
    if sid < 0 or sid >= store.students:
        return -1
    if subject < 0 or subject >= len(store.counts):
        return -1
    if type_idx < 0 or type_idx >= store.counts[subject]:
        return -1
    return (sid * store.total + store.prefix[subject] + type_idx) * UID_LENGTH


def uid_at(store, sid, subject, type_idx):
    off = cell_offset(store, sid, subject, type_idx)
    if off < 0 or off + UID_LENGTH > len(store.buf):
        return None
    seg = bytes(store.buf[off:off + UID_LENGTH])
    return seg if any(seg) else None


def build_index(store):
    """建 UID → 格子 的反查索引。刷卡是热路径，不能每次都扫 900 多个格子。"""
    idx = {}
    count = 0
    if store.total:
        for sid in range(store.students):
            for s in range(len(store.counts)):
                for t in range(store.counts[s]):
                    off = (sid * store.total + store.prefix[s] + t) * UID_LENGTH
                    if off + UID_LENGTH > len(store.buf):
                        continue
                    seg = bytes(store.buf[off:off + UID_LENGTH])
                    if not any(seg):
                        continue
                    idx[compact_hex(seg)] = {'sid': sid, 'subject': s, 'type': t, 'legacy': False}
                    count += 1
    for sid, arr in store.legacy.items():
        h = compact_hex(arr)
        if h not in idx:
            idx[h] = {'sid': int(sid), 'subject': -1, 'type': -1, 'legacy': True}
            count += 1
    store.index = idx
    store.count = count
    return store


def find_uid(store, uid):
    """按 UID 反查格子，先查新表再查旧表。"""
    if store is None:
        return None
    b = parse_uid(uid)
    if b is None:
        return None
    target = compact_hex(b)

    if store.index is not None:
        return store.index.get(target)

    if store.total:
        for sid in range(store.students):
            for s in range(len(store.counts)):
                for t in range(store.counts[s]):
                    off = (sid * store.total + store.prefix[s] + t) * UID_LENGTH
                    seg = bytes(store.buf[off:off + UID_LENGTH])
                    if not any(seg):
                        continue
                    if compact_hex(seg) == target:
                        return {'sid': sid, 'subject': s, 'type': t, 'legacy': False}

    for sid, arr in store.legacy.items():
        if compact_hex(arr) == target:
            return {'sid': int(sid), 'subject': -1, 'type': -1, 'legacy': True}
    return None


def find_student_by_uid(uuids_map, uid):
    """兼容老调用：一维 dict {学号: [7字节]} → 学号。"""
    b = parse_uid(uid)
    if b is None:
        return None
    if isinstance(uuids_map, UuidStore):
        hit = find_uid(uuids_map, b)
        return hit['sid'] if hit else None
    target = compact_hex(b)
    for key, arr in (uuids_map or {}).items():
        if key == '__legacy':
            continue
        other = parse_uid(arr)
        if other and compact_hex(other) == target:
            return normalize_uuid_student_id(key)
    return None


def put_uid(store, sid, subject, type_idx, uid):
    """写入一个格子；同一张卡不能同时出现在两个格子。"""
    off = cell_offset(store, sid, subject, type_idx)
    if off < 0:
        raise ValueError('学号 / 学科 / 种类超出范围')

    b = parse_uid(uid)
    if b is None:
        raise ValueError('缺少或非法的 uid（1~7 字节）')

    hit = find_uid(store, b)
    if hit and not (hit['sid'] == sid and hit['subject'] == subject and hit['type'] == type_idx):
        where = (f"学号 {hit['sid']}（旧表）" if hit['legacy']
                 else f"学号 {hit['sid']} 学科 {hit['subject']} 种类 {hit['type']}")
        raise ValueError(f'该 UID 已绑定 {where}')

    prev = uid_at(store, sid, subject, type_idx)
    added = prev is None
    store.buf[off:off + UID_LENGTH] = b

    if store.index is not None:
        if prev:
            store.index.pop(compact_hex(prev), None)
        store.index[compact_hex(b)] = {'sid': sid, 'subject': subject, 'type': type_idx, 'legacy': False}
        store.count = (store.count or 0) + (1 if added else 0)
    return {'added': added, 'hex': uid_to_hex(b)}


def repack_store(src, dst):
    """宽度或学生数变化时把位流搬到新布局。"""
    if src is None or not src.total:
        return dst
    for sid in range(min(src.students, dst.students)):
        for s in range(min(len(src.counts), len(dst.counts))):
            n = min(src.counts[s], dst.counts[s])
            for t in range(n):
                frm = (sid * src.total + src.prefix[s] + t) * UID_LENGTH
                to = (sid * dst.total + dst.prefix[s] + t) * UID_LENGTH
                if frm + UID_LENGTH > len(src.buf):
                    continue
                dst.buf[to:to + UID_LENGTH] = src.buf[frm:frm + UID_LENGTH]
    return dst


def parse_binary(buf):
    """
    解析二进制体。
    布局：UUFS | ver(4) | students(2) | nSubj(1) | counts[nSubj] | cells | nLegacy(2) | legacy[]
    """
    off = 8                                   # magic(4) + ver(4)
    students = struct.unpack_from('<H', buf, off)[0]
    off += 2
    n_subj = buf[off]
    off += 1
    counts = []
    for _ in range(n_subj):
        counts.append(buf[off])
        off += 1
    total = sum(counts)

    cell_bytes = students * total * UID_LENGTH
    cells = bytes(buf[off:off + cell_bytes])
    off += cell_bytes

    legacy = {}
    if off + 2 <= len(buf):
        n = struct.unpack_from('<H', buf, off)[0]
        off += 2
        for _ in range(n):
            if off + UID_LENGTH + 2 > len(buf):
                break
            sid = struct.unpack_from('<H', buf, off)[0]
            off += 2
            legacy[sid] = list(buf[off:off + UID_LENGTH])
            off += UID_LENGTH
    return {'students': students, 'counts': counts, 'total': total, 'cells': cells, 'legacy': legacy}


def db_too_new(file_ver):
    err = ValueError(f'数据库太新了：文件是 V{file_ver}，本程序只认到 V{UUFS_VERSION}，请先升级程序')
    err.code = 'DB_TOO_NEW'
    return err


async def load_uuids(class_store, meta=None, students=0):
    """
    加载 UID 表。
    meta 取学科/种类数；students 为学生行数（含 0 号哨兵），0 表示沿用存档。
    """
    raw = await class_store.get(UUID3_KEY)

    layout = None
    if raw:
        saved = None
        try:
            saved = base64.b64decode(str(raw))
        except (binascii.Error, ValueError):
            saved = None
        if saved and len(saved) >= 9 and saved[:4] == UUFS_MAGIC:
            code = struct.unpack_from('>I', saved, 4)[0]
            if (code >> 16) == VER_HI:
                file_ver = decode_version(code)
                if file_ver > UUFS_VERSION:
                    raise db_too_new(file_ver)
                layout = parse_binary(saved)
                layout['version'] = file_ver

    counts = counts_from_meta(meta) if meta else (layout['counts'] if layout else [])
    rows = students if students > 0 else (layout['students'] if layout else 0)
    store = empty_store(counts, rows)

    if layout:
        old = empty_store(layout['counts'], layout['students'])
        old.buf = bytearray(layout['cells'])
        repack_store(old, store)
        for sid, arr in layout['legacy'].items():
            store.legacy[sid] = arr

    # 旧 JSON 键 { 学号: [7 字节] }：没进二进制的补进来
    json_count = 0
    legacy_raw = await class_store.get(UUID_KEY)
    if legacy_raw:
        try:
            parsed = json.loads(legacy_raw) if isinstance(legacy_raw, str) else legacy_raw
            if isinstance(parsed, dict) and not isinstance(parsed, list):
                for key, value in parsed.items():
                    sid = normalize_uuid_student_id(key)
                    b = parse_uid(value)
                    if sid is not None and b is not None:
                        json_count += 1
                        if sid not in store.legacy:
                            store.legacy[sid] = list(b)
        except Exception:
            pass

    build_index(store)

    # 没有二进制文件、但有 JSON 数据 → 迁移写入；旧版本二进制 → 就地升级
    need_upgrade = bool(layout) and layout['version'] < UUFS_VERSION
    if (not layout and json_count > 0) or need_upgrade:
        await save_uuids_store(class_store, store)

    return store


async def save_uuids_store(class_store, store):
    if store is None:
        return
    n_subj = len(store.counts)
    header = bytearray(8 + 2 + 1 + n_subj)
    header[0:4] = UUFS_MAGIC
    struct.pack_into('>I', header, 4, encode_version(UUFS_VERSION))
    struct.pack_into('<H', header, 8, store.students)
    header[10] = n_subj & 0xFF
    for i in range(n_subj):
        header[11 + i] = store.counts[i] & 0xFF

    legacy_arr = sorted(store.legacy.items(), key=lambda kv: int(kv[0])) if store.legacy else []
    tail = bytearray(2 + len(legacy_arr) * (2 + UID_LENGTH))
    struct.pack_into('<H', tail, 0, len(legacy_arr))
    for i, (sid, arr) in enumerate(legacy_arr):
        base = 2 + i * (2 + UID_LENGTH)
        struct.pack_into('<H', tail, base, int(sid) & 0xFFFF)
        tail[base + 2:base + 2 + UID_LENGTH] = bytes(arr)

    await class_store.set(UUID3_KEY, base64.b64encode(bytes(header) + bytes(store.buf) + bytes(tail)).decode('ascii'))


# ---------- 对外 ----------
def to_object(store):
    """三层对象：{ "23": { "0": { "1": "12:34:56:78" } } }，旧表放在 "__legacy"。"""
    out = {}
    if store is None:
        return out
    for sid in range(store.students):
        per_student = {}
        for s in range(len(store.counts)):
            per_subject = {}
            for t in range(store.counts[s]):
                b = uid_at(store, sid, s, t)
                if b:
                    per_subject[str(t)] = uid_to_hex(b)
            if per_subject:
                per_student[str(s)] = per_subject
        if per_student:
            out[str(sid)] = per_student
    if store.legacy:
        out['__legacy'] = {str(sid): uid_to_hex(bytes(arr)) for sid, arr in store.legacy.items()}
    return out


def to_flat(store):
    """扁平视图：每个学号取第一张卡，兼容还在读 { 学号: "AA:BB" } 的老客户端。"""
    out = {}
    if store is None:
        return out
    for sid in range(store.students):
        done = False
        for s in range(len(store.counts)):
            for t in range(store.counts[s]):
                b = uid_at(store, sid, s, t)
                if b:
                    out[str(sid)] = uid_to_hex(b)
                    done = True
                    break
            if done:
                break
    if store.legacy:
        for sid, arr in store.legacy.items():
            if not out.get(str(sid)):
                out[str(sid)] = uid_to_hex(bytes(arr))
    return out


def count_uids(store):
    if store is None:
        return 0
    if isinstance(store.count, int):
        return store.count
    n = len(store.legacy) if store.legacy else 0
    if store.total:
        for sid in range(store.students):
            for s in range(len(store.counts)):
                for t in range(store.counts[s]):
                    if uid_at(store, sid, s, t):
                        n += 1
    return n


async def get_uuids(class_store, meta=None):
    """读取整份 UID 表（三层对象）。"""
    store = await load_uuids(class_store, meta)
    return to_object(store)


async def save_uuids(class_store, mapping):
    """整份覆盖旧格式（保留给 POST /uuids 用，写的是 uuids 键）。"""
    if not isinstance(mapping, dict):
        raise ValueError('uuids 必须是一个 dict（学号 -> UID）')

    normalized = {}
    conflicts = set()
    for key, value in mapping.items():
        if key == '__legacy':
            continue
        sid = normalize_uuid_student_id(key)
        if sid is None:
            raise ValueError(f'非法学号: {key}')
        b = parse_uid(value)
        if b is None:
            raise ValueError(f'学号 {sid} 的 UID 非法（需要 1~7 字节）')
        normalized[str(sid)] = list(b)
        conflicts.add(b.hex())
    if len(conflicts) != len(normalized):
        raise ValueError('存在重复的 UID，同一张卡不能绑定多个学号')

    await class_store.set(UUID_KEY, json.dumps(normalized))
    return {'uuids': normalized, 'count': len(normalized)}


async def add_uuid(class_store, student_id, uid, options=None):
    """绑一张卡：学号 + 学科 + 种类。options: { meta, students, subject, type }。"""
    options = options or {}
    sid = normalize_uuid_student_id(student_id)
    if sid is None:
        raise ValueError('缺少或非法的 student_id')

    subject = options.get('subject')
    subject = 0 if subject is None else int(subject)
    type_idx = options.get('type')
    type_idx = 0 if type_idx is None else int(type_idx)
    if subject < 0:
        raise ValueError('缺少或非法的 subject_id')
    if type_idx < 0:
        raise ValueError('缺少或非法的 type_id')

    # 作业系统已初始化时，学号必须落在 1..studentCount。
    # 以前这里只有 max(students, sid+1) 自动扩表，绑 53 号会悄悄把表撑大，
    # 结果卡绑上了却永远刷不了（刷卡走另一条路径会报「无效的学生ID」）。
    meta = options.get('meta') or {}
    meta_count = int(meta.get('studentCount') or 0) if isinstance(meta, dict) else 0
    if meta_count > 0 and (sid < 1 or sid > meta_count):
        raise ValueError(f'学号超出范围（本班 1~{meta_count}）')

    students = max(int(options.get('students') or 0), sid + 1)
    store = await load_uuids(class_store, options.get('meta'), students)

    # 还没配学科/种类：退化成一维旧格式，保证"只绑卡"这一步任何时候都能用
    if not store.total:
        b = parse_uid(uid)
        if b is None:
            raise ValueError('缺少或非法的 uid（1~7 字节）')
        hit = find_uid(store, b)
        if hit and hit['sid'] != sid:
            raise ValueError(f"该 UID 已绑定学号 {hit['sid']}")

        legacy_map = {str(k): v for k, v in store.legacy.items()}
        legacy_map[str(sid)] = list(b)
        await class_store.set(UUID_KEY, json.dumps(legacy_map))

        return {
            'added': sid not in store.legacy,
            'hex': uid_to_hex(b),
            'count': len(legacy_map),
            'uuids': to_object(store),
        }

    result = put_uid(store, sid, subject, type_idx, uid)
    await save_uuids_store(class_store, store)

    return {'added': result['added'], 'hex': result['hex'], 'count': count_uids(store), 'uuids': to_object(store)}
