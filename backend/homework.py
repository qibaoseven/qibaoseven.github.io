# ========================================
# OpenStu v0.46
# Author: github@qibaoseven, bilibili@七宝-Seven
# ========================================
# Homework 子系统 - 基于位压缩存储
# ========================================
# 1:1 移植自 netlify/functions/homework.js，逻辑不做改动。
#
# 二进制布局（加密前的明文，已用 Node v22 实测校准）：
#
#   偏移  长度  内容
#   ----  ----  ------------------------------------------
#   0     4     'HWSF' 魔数
#   4     2     students   uint16 小端（不含 0 号机器人哨兵）
#   6     4     daysSince1970 uint32 小端（起始日期距 1970-01-01 的天数）
#   10    1     subjects   uint8
#   11    ...   位打包的作业数据
#
# 位打包是 MSB 优先：字节 0b10000000 -> [1,0,0,0,0,0,0,0]
# 位流顺序：先按天、再按学生、最后按学科，最后补齐到 8 的倍数。
#
# 加密与 api.js 同款 AES-256-GCM，输出布局 iv(12) ‖ authTag(16) ‖ ciphertext。
#
# 学生维度包含 0 号机器人哨兵，真实学生从索引 1 开始。
# ========================================
import base64
import datetime
import hashlib
import hmac
import json
import secrets

from cryptography.hazmat.primitives.ciphers.aead import AESGCM

ALGORITHM = 'aes-256-gcm'
HW_MAGIC = 'HWSF'

# 头部长度：HWSF(4) + students(2) + days(4) + subjects(1)
HEADER_SIZE = 4 + 2 + 4 + 1

MS_PER_DAY = 24 * 60 * 60 * 1000


# ========================================
# 加密 / 解密（与 journal.js 同款，独立实现避免耦合）
# ========================================

def derive_key(password):
    """等价于 JS createHmac('sha256', password).digest()"""
    return hmac.new(str(password).encode('utf-8'), digestmod=hashlib.sha256).digest()


def encrypt_blob(buffer, password):
    """
    加密二进制数据，格式 iv(12) ‖ authTag(16) ‖ ciphertext，base64 编码。
    明文前置 HWSF 魔数用于完整性校验。
    """
    key = derive_key(password)
    iv = secrets.token_bytes(12)
    payload = HW_MAGIC.encode('ascii') + bytes(buffer)
    ct_and_tag = AESGCM(key).encrypt(iv, payload, None)
    ciphertext = ct_and_tag[:-16]
    auth_tag = ct_and_tag[-16:]
    return base64.b64encode(iv + auth_tag + ciphertext).decode('ascii')


def decrypt_blob(encoded, password):
    """解密，返回去掉 HWSF 魔数之后的原始 bytes。"""
    key = derive_key(password)
    buffer = base64.b64decode(encoded)

    iv = buffer[0:12]
    auth_tag = buffer[12:28]
    ciphertext = buffer[28:]

    plain = AESGCM(key).decrypt(iv, ciphertext + auth_tag, None)

    if len(plain) < 4 or plain[0:4].decode('ascii', 'replace') != HW_MAGIC:
        raise Exception('数据格式错误')

    return plain[4:]


# ========================================
# 位数组 <-> 字节数组（MSB 优先，与 JS 完全一致）
# ========================================

def to_bitarray(data):
    """字节数组 -> 位数组，每字节从高位到低位"""
    bits = []
    for byte in bytes(data):
        for i in range(7, -1, -1):
            bits.append((byte >> i) & 1)
    return bits


def from_bitarray(bits):
    """位数组 -> 字节数组，不足 8 位的部分右侧补零"""
    result = bytearray()
    for i in range(0, len(bits), 8):
        byte = 0
        for j in range(8):
            if i + j < len(bits):
                byte = (byte << 1) | (bits[i + j] & 1)
        result.append(byte)
    return bytes(result)


# ========================================
# 日期工具
# ========================================
# JS 的 new Date(y, m, d) / setDate() 都是「本地时区」语义。
# 这里统一用 date 对象做日历运算，只取 Y/M/D，不受时区影响。

def _today_start():
    """今天的零点（对应 JS 的 new Date() + setHours(0,0,0,0)）"""
    today = datetime.datetime.now()
    return datetime.datetime(today.year, today.month, today.day)


def _epoch_1970():
    """对应 JS 的 new Date(1970, 0, 1)"""
    return datetime.datetime(1970, 1, 1)


def _add_days(dt, days):
    """日历加减天数（对应 JS setDate(getDate() + days)）"""
    return dt + datetime.timedelta(days=days)


def _days_since_1970(dt):
    """对应 Math.floor((dateFrom - new Date(1970,0,1)) / 86400000)"""
    delta = _add_days(dt, 0) - _epoch_1970()
    return int(delta.total_seconds() // MS_PER_DAY * 1000) // MS_PER_DAY


def _parse_date(value):
    """
    对应 JS 的 new Date(value) —— 主要接受 'YYYY-MM-DD'。
    纯日期串按本地零点处理。
    """
    if isinstance(value, datetime.datetime):
        return value
    if isinstance(value, datetime.date):
        return datetime.datetime(value.year, value.month, value.day)
    text = str(value).strip()
    # 取前 10 位的 YYYY-MM-DD
    for fmt in ('%Y-%m-%d', '%Y/%m/%d'):
        try:
            return datetime.datetime.strptime(text[:10], fmt)
        except ValueError:
            continue
    raise ValueError(f'无法解析日期: {value!r}')


def _iso_date(dt):
    """对应 JS 的 toISOString().split('T')[0]（按本地日期输出）"""
    return f'{dt.year:04d}-{dt.month:02d}-{dt.day:02d}'


# ========================================
# 头部读写（小端）
# ========================================

def _write_uint16_le(buffer, offset, value):
    buffer[offset] = value & 0xFF
    buffer[offset + 1] = (value >> 8) & 0xFF


def _write_uint32_le(buffer, offset, value):
    buffer[offset] = value & 0xFF
    buffer[offset + 1] = (value >> 8) & 0xFF
    buffer[offset + 2] = (value >> 16) & 0xFF
    buffer[offset + 3] = (value >> 24) & 0xFF


def _read_uint8(buffer, offset):
    return buffer[offset]


def _read_uint16_le(buffer, offset):
    return buffer[offset] | (buffer[offset + 1] << 8)


def _read_uint32_le(buffer, offset):
    return (buffer[offset] | (buffer[offset + 1] << 8)
            | (buffer[offset + 2] << 16) | (buffer[offset + 3] << 24))


# ========================================
# 读取 / 保存作业数据
# ========================================

async def load_homework_data(class_store, password):
    """
    加载班级作业数据（必须是加密格式）。
    数据不存在返回 None；数据存在但密码错误/格式非法时抛错。
    返回三维列表 [天数][学生索引][学科]
    """
    if not password:
        raise Exception('读取作业数据需要密码')

    raw = await class_store.get('homework_data')
    if not raw:
        return None

    # 解密（密码错或魔数不符会抛错，向上传播以拒绝错误密码）
    buffer = decrypt_blob(raw, password)

    offset = 0
    magic = buffer[offset:offset + 4].decode('ascii', 'replace')
    offset += 4
    if magic != HW_MAGIC:
        raise Exception('无效的数据格式')

    students = _read_uint16_le(buffer, offset)
    offset += 2

    days_since_1970 = _read_uint32_le(buffer, offset)
    offset += 4
    date_from = _add_days(_epoch_1970(), days_since_1970)

    subjects = _read_uint8(buffer, offset)
    offset += 1

    # 数据部分
    data_bytes = buffer[offset:]
    bit_list = to_bitarray(data_bytes)

    # 实际学生数 = 读取的学生数 + 1（0 号机器人）
    actual_students = students + 1

    # 总天数
    today = _today_start()
    total_days = int((today - date_from).days) + 1

    bits_per_day = subjects * actual_students

    homework_data = []
    for day_offset in range(total_days):
        start_bit = day_offset * bits_per_day
        end_bit = start_bit + bits_per_day
        if end_bit > len(bit_list):
            break

        day_students = []
        for student_idx in range(actual_students):
            student_start = start_bit + student_idx * subjects
            day_students.append(bit_list[student_start:student_start + subjects])
        homework_data.append(day_students)

    return homework_data


async def save_homework_data(class_store, homework_data, password=None):
    """
    保存班级作业数据。出错时返回 False（与 JS 的 try/catch 行为一致）。
    """
    try:
        if not homework_data or len(homework_data) == 0:
            raise Exception('没有数据可保存')
        if not password:
            raise Exception('保存作业数据需要密码')

        total_days = len(homework_data)
        actual_students = len(homework_data[0])
        students = actual_students - 1          # 减去 0 号机器人
        subjects = len(homework_data[0][0])

        # 起始日期 = 今天往前推 total_days - 1 天
        today = _today_start()
        date_from = _add_days(today, -(total_days - 1))
        days_since_1970 = (date_from - _epoch_1970()).days

        # 三维列表 -> 位列表
        bit_list = []
        for day in range(total_days):
            for student in range(actual_students):
                bit_list.extend(homework_data[day][student])

        # 补齐到 8 的倍数
        while len(bit_list) % 8 != 0:
            bit_list.append(0)

        data_bytes = from_bitarray(bit_list)

        # 构建完整缓冲：header(11) + 位数据
        total_size = HEADER_SIZE + len(data_bytes)
        buffer = bytearray(total_size)

        # 写头部（偏移与 JS 逐字一致）
        buffer[0:4] = HW_MAGIC.encode('ascii')
        _write_uint16_le(buffer, 4, students)
        _write_uint32_le(buffer, 6, days_since_1970)
        buffer[10] = subjects & 0xFF

        # 写数据：JS 里 offset 此时已累加到 11
        buffer[HEADER_SIZE:] = data_bytes

        encrypted = encrypt_blob(bytes(buffer), password)
        await class_store.set('homework_data', encrypted)

        return True
    except Exception as error:
        print('保存作业数据失败:', error)
        return False


# ========================================
# 日期范围
# ========================================

def get_date_range(homework_data):
    if not homework_data or len(homework_data) == 0:
        return {'dateFrom': None, 'dateTo': None, 'totalDays': 0}

    today = _today_start()
    total_days = len(homework_data)
    date_from = _add_days(today, -(total_days - 1))

    return {'dateFrom': date_from, 'dateTo': today, 'totalDays': total_days}


# ========================================
# 初始化
# ========================================

async def init_homework_system(class_store, config, password=None):
    student_count = config.get('studentCount')
    subject_count = config.get('subjectCount')
    subject_names = config.get('subjectNames')
    start_date = config.get('startDate')

    if not password:
        raise Exception('初始化作业系统需要密码')

    if student_count is None or student_count < 1:
        raise Exception('学生数量必须大于0')
    if subject_count is None or subject_count < 1:
        raise Exception('学科数量必须大于0')
    if not isinstance(subject_names, dict):
        raise Exception('请提供学科名称映射')

    # 学科名称必须覆盖 0..subject_count-1
    name_keys = sorted(int(k) for k in subject_names.keys())
    expected_keys = list(range(subject_count))
    if name_keys != expected_keys:
        raise Exception(f'学科名称映射不完整,需要包含 0 到 {subject_count - 1} 的所有学科')

    for i in range(subject_count):
        value = subject_names.get(i, subject_names.get(str(i)))
        if value is None or str(value).strip() == '':
            raise Exception(f'学科 {i} 的名称不能为空')

    existing = await class_store.get('homework_meta')
    if existing:
        raise Exception('该班级已初始化作业系统,如需重新初始化请先删除数据')

    today = _today_start()
    start = _parse_date(start_date) if start_date else today

    actual_students = student_count + 1     # + 0 号机器人

    first_day = [[0] * subject_count for _ in range(actual_students)]
    homework_data = [first_day]

    save_result = await save_homework_data(class_store, homework_data, password)
    if not save_result:
        raise Exception('保存作业数据失败')

    # 学科名称统一用字符串键存（与 JS 一致）
    normalized_names = {str(i): subject_names.get(i, subject_names.get(str(i)))
                        for i in range(subject_count)}

    # 作业种类（可选）：{ "0": ["练习与测试", "试卷"] }，空列表视为没配
    normalized_types = {}
    raw_types = config.get('types') or {}
    if isinstance(raw_types, dict):
        for key, value in raw_types.items():
            try:
                idx = int(key)
            except (TypeError, ValueError):
                continue
            if idx < 0 or idx >= subject_count or not isinstance(value, list):
                continue
            names = []
            for item in value:
                text = str(item).strip()
                if text and text not in names:
                    names.append(text)
            if names:
                normalized_types[str(idx)] = names

    meta = {
        'studentCount': student_count,
        'subjectCount': subject_count,
        'subjectNames': normalized_names,
        'types': normalized_types,
        'initializedAt': datetime.datetime.utcnow().isoformat(timespec='milliseconds') + 'Z',
        'startDate': _iso_date(start)
    }
    await class_store.set('homework_meta', json.dumps(meta, ensure_ascii=False))
    await class_store.set(TYPES_KEY, '{}')

    return {
        'success': True,
        'message': '作业系统初始化成功',
        'meta': {
            'studentCount': student_count,
            'subjectCount': subject_count,
            'subjectNames': normalized_names,
            'types': normalized_types,
            'actualStudents': actual_students,
            'startDate': _iso_date(start)
        }
    }


async def get_homework_meta(class_store):
    meta_raw = await class_store.get('homework_meta')
    if not meta_raw:
        return None
    return json.loads(meta_raw)


async def is_homework_initialized(class_store):
    meta = await get_homework_meta(class_store)
    return meta is not None


# ========================================
# 更新 / 追加
# ========================================

async def update_homework(class_store, student_id, target_date, subject_id, password=None):
    if not password:
        raise Exception('更新作业需要密码')

    homework_data = await load_homework_data(class_store, password)
    if not homework_data:
        homework_data = [[[0], [0]]]     # 0 号机器人 + 1 号学生

    actual_students = len(homework_data[0])
    subjects = len(homework_data[0][0])
    total_days = len(homework_data)

    today = _today_start()
    date_from = _add_days(today, -(total_days - 1))

    target = _parse_date(target_date)
    day_index = (target - date_from).days

    if day_index < 0:
        for _ in range(-day_index):
            homework_data.insert(0, [[0] * subjects for _ in range(actual_students)])
        day_index = 0
    elif day_index >= total_days:
        for _ in range(day_index - total_days + 1):
            homework_data.append([[0] * subjects for _ in range(actual_students)])
        day_index = total_days

    actual_students = len(homework_data[0])
    subjects = len(homework_data[0][0])

    if student_id <= 0 or student_id >= actual_students:
        raise Exception(f'无效的学生ID: {student_id}')
    if subject_id < 0 or subject_id >= subjects:
        raise Exception(f'无效的学科ID: {subject_id}')

    # changed 告诉刷卡设备这一条是不是真的从 0 变 1，
    # 重复刷同一张卡就不会把进度重复 +1
    was_set = homework_data[day_index][student_id][subject_id] == 1
    homework_data[day_index][student_id][subject_id] = 1

    saved = await save_homework_data(class_store, homework_data, password)
    return {'saved': bool(saved), 'changed': not was_set}


async def add_day_data(class_store, day_data, target_date=None, password=None):
    if not password:
        raise Exception('添加作业数据需要密码')
    if target_date is None:
        target_date = _today_start()

    homework_data = await load_homework_data(class_store, password)
    if not homework_data:
        homework_data = []

    if not isinstance(day_data, list) or len(day_data) == 0:
        raise Exception('无效的数据格式')

    actual_students = len(day_data)
    subjects = len(day_data[0])

    for student in day_data:
        if not isinstance(student, list) or len(student) != subjects:
            raise Exception('学生数据长度不一致')

    if len(homework_data) > 0:
        existing_students = len(homework_data[0])
        existing_subjects = len(homework_data[0][0])

        if existing_students != actual_students:
            raise Exception(f'学生数量不匹配: 现有 {existing_students}, 新数据 {actual_students}')
        if existing_subjects != subjects:
            raise Exception(f'学科数量不匹配: 现有 {existing_subjects}, 新数据 {subjects}')

        today = _today_start()
        total_days = len(homework_data)
        date_from = _add_days(today, -(total_days - 1))

        target = _parse_date(target_date)
        day_index = (target - date_from).days

        if day_index < 0:
            for _ in range(-day_index):
                homework_data.insert(0, [[0] * subjects for _ in range(actual_students)])
            day_index = 0
        elif day_index >= total_days:
            for _ in range(day_index - total_days + 1):
                homework_data.append([[0] * subjects for _ in range(actual_students)])
            day_index = total_days

        homework_data[day_index] = day_data
    else:
        homework_data.append(day_data)

    return await save_homework_data(class_store, homework_data, password)


# ========================================
# 查询
# ========================================

async def get_homework_data(class_store, password):
    data = await load_homework_data(class_store, password)
    if data is None:
        return {'exists': False, 'data': None}
    return {'exists': True, 'data': data}


async def get_student_homework(class_store, student_id, target_date, password=None):
    homework_data = await load_homework_data(class_store, password)
    if not homework_data:
        return None

    today = _today_start()
    total_days = len(homework_data)
    date_from = _add_days(today, -(total_days - 1))

    target = _parse_date(target_date)
    day_index = (target - date_from).days

    if day_index < 0 or day_index >= total_days:
        return None
    if student_id < 0 or student_id >= len(homework_data[day_index]):
        return None

    return homework_data[day_index][student_id]


# ========================================
# 每日应交科目（required subjects）
# ----------------------------------------
# 位图里 0 既可能是「没布置」也可能是「没交」，无法区分。
# 单独存一份明文小 JSON：{ "YYYY-MM-DD": [subjectId, ...] }，
# 放在班级桶的 homework_required 键上，由「布置作业」写入。
# ========================================
REQUIRED_KEY = 'homework_required'


def _required_date_key(value=None):
    if value is None:
        return _iso_date(_today_start())
    if isinstance(value, str) and len(value) >= 10:
        return _iso_date(_parse_date(value))
    return _iso_date(value if isinstance(value, datetime.datetime) else _parse_date(value))


# ========================================
# 作业种类（第四维）：分科定宽位图（与 netlify/functions/homework.js 一致）
# ----------------------------------------
# 主数据仍是 [天][学生][学科] 一 bit，老班级照旧能读。
# 种类按学科分宽：
#   widths[s] = ceil(该科种类数 / 8)
#   prefix[s] = sum(widths[0..s-1])
#   stride    = sum(widths)
#   偏移 = sid * stride + prefix[subject]
#   格内第 i 种 = bit (i & 7)，落在 byte (i >> 3)
#
# 存储（键 homework_types，明文 JSON）：
#   { "__v": 2, "__w": [...], "__n": [...], "__s": 52, "days": { dkey: base64 } }
# 兼容旧格式 { dkey: { sid: { subject: [typeIdx] } } }，读取时自动转换。
# 学科 bit = 该科所有种类交齐才置 1。
# ========================================
import base64 as _base64

TYPES_KEY = 'homework_types'
TYPE_STORE_KEY = TYPES_KEY
TYPE_STORE_VERSION = 2


def types_of(meta, subject_id):
    """meta.types[学科] -> [种类名...]"""
    if not isinstance(meta, dict):
        return []
    raw = meta.get('types') or {}
    if not isinstance(raw, dict):
        return []
    value = raw.get(str(subject_id), raw.get(subject_id, []))
    if not isinstance(value, list):
        return []
    return [str(x) for x in value if str(x).strip()]


def type_widths_from_meta(meta, subject_count):
    widths = []
    counts = []
    n = max(int(subject_count or 0), 0)
    for s in range(n):
        c = len(types_of(meta, s))
        counts.append(c)
        widths.append(0 if c == 0 else (c + 7) // 8)
    return {'widths': widths, 'counts': counts}


def type_layout(widths):
    prefix = [0] * len(widths)
    for i in range(1, len(widths)):
        prefix[i] = prefix[i - 1] + widths[i - 1]
    return {'prefix': prefix, 'stride': sum(widths)}


class TypeStore:
    def __init__(self, widths=None, counts=None, students=0):
        self.version = TYPE_STORE_VERSION
        self.widths = list(widths or [])
        self.counts = list(counts or [])
        layout = type_layout(self.widths)
        self.prefix = layout['prefix']
        self.stride = layout['stride']
        self.students = max(int(students or 0), 0)
        self.days = {}          # dkey -> bytearray


def empty_type_store(widths=None, counts=None, students=0):
    return TypeStore(widths, counts, students)


def repack_type_store(src, dst):
    """宽度或学生数变了就把旧位图重排到新布局；完全一致则直接复用。"""
    if src is None or not src.stride:
        return dst
    if src.widths == dst.widths and src.students == dst.students:
        dst.days = src.days
        return dst
    rows = min(src.students, dst.students)
    for dkey, buf in src.days.items():
        out = bytearray(dst.students * dst.stride)
        for sid in range(rows):
            for s in range(min(len(src.widths), len(dst.widths))):
                w = min(src.widths[s] or 0, dst.widths[s] or 0)
                if not w:
                    continue
                frm = sid * src.stride + src.prefix[s]
                to = sid * dst.stride + dst.prefix[s]
                if frm + w > len(buf):
                    continue
                out[to:to + w] = buf[frm:frm + w]
        dst.days[dkey] = out
    return dst


async def load_type_sets(class_store, meta=None, students=0):
    """加载种类位图。meta 用于推算正确宽度；students 为 0 表示沿用存档头。"""
    raw = await class_store.get(TYPES_KEY)
    parsed = None
    if raw:
        try:
            parsed = json.loads(raw) if isinstance(raw, str) else raw
        except Exception:
            parsed = None

    widths = []
    counts = []
    if meta:
        w = type_widths_from_meta(meta, meta.get('subjectCount') or 0)
        widths = w['widths']
        counts = w['counts']
    elif isinstance(parsed, dict) and isinstance(parsed.get('__w'), list):
        widths = [int(n) for n in parsed['__w']]
        counts = [int(n) for n in parsed['__n']] if isinstance(parsed.get('__n'), list) else [w * 8 for w in widths]

    rows = students if students > 0 else int((parsed or {}).get('__s') or 0)
    store = empty_type_store(widths, counts, rows)
    if not isinstance(parsed, dict):
        return store

    # 新格式
    if parsed.get('__v') == TYPE_STORE_VERSION:
        old_w = [int(n) for n in (parsed.get('__w') or [])]
        old_counts = [int(n) for n in parsed['__n']] if isinstance(parsed.get('__n'), list) else [w * 8 for w in old_w]
        old_store = empty_type_store(old_w, old_counts, int(parsed.get('__s') or rows))
        for k, v in (parsed.get('days') or {}).items():
            try:
                old_store.days[k] = bytearray(_base64.b64decode(v))
            except Exception:
                continue
        return repack_type_store(old_store, store)

    # 旧格式：{ dkey: { sid: { subject: [typeIdx] } } }
    for dkey, day in parsed.items():
        if not isinstance(dkey, str) or len(dkey) != 10:
            continue
        if not isinstance(day, dict):
            continue
        for sid_key, row in day.items():
            try:
                sid = int(sid_key)
            except (TypeError, ValueError):
                continue
            if sid < 0 or not isinstance(row, dict):
                continue
            for subj_key, lst in row.items():
                try:
                    subj = int(subj_key)
                except (TypeError, ValueError):
                    continue
                if not isinstance(lst, list):
                    continue
                type_mark(store, dkey, sid, subj, [int(x) for x in lst])
    return store


async def save_type_sets(class_store, store):
    if store is None or store.days is None:
        await class_store.set(TYPES_KEY, '{}')
        return
    days = {dkey: _base64.b64encode(bytes(buf)).decode('ascii') for dkey, buf in store.days.items()}
    await class_store.set(TYPES_KEY, json.dumps({
        '__v': TYPE_STORE_VERSION,
        '__w': store.widths or [],
        '__n': store.counts or [],
        '__s': store.students or 0,
        'days': days,
    }, separators=(',', ':')))


def type_set_for(store, dkey, student_id, subject_id):
    if store is None or store.days is None or not store.stride:
        return []
    buf = store.days.get(dkey)
    if buf is None:
        return []
    w = store.widths[subject_id] if subject_id < len(store.widths) else 0
    if not w:
        return []
    sid = int(student_id)
    if sid < 0:
        return []
    base = sid * store.stride + store.prefix[subject_id]
    if base + w > len(buf):
        return []
    limit_w = w * 8
    limit = min(store.counts[subject_id] if subject_id < len(store.counts) else limit_w, limit_w)
    return [i for i in range(limit) if (buf[base + (i >> 3)] >> (i & 7)) & 1]


def type_mark(store, dkey, student_id, subject_id, idxs):
    if store is None or not store.stride:
        return
    w = store.widths[subject_id] if subject_id < len(store.widths) else 0
    if not w:
        return
    sid = int(student_id)
    if sid < 0 or sid >= store.students:
        return

    need = store.students * store.stride
    buf = store.days.get(dkey)
    if buf is None or len(buf) != need:
        nxt = bytearray(need)
        if buf is not None:
            n = min(len(buf), need)
            nxt[0:n] = buf[0:n]
        buf = nxt
        store.days[dkey] = buf

    base = sid * store.stride + store.prefix[subject_id]
    limit_w = w * 8
    limit = min(store.counts[subject_id] if subject_id < len(store.counts) else limit_w, limit_w)
    for i in idxs or []:
        try:
            t = int(i)
        except (TypeError, ValueError):
            continue
        if t < 0 or t >= limit:
            continue
        buf[base + (t >> 3)] |= (1 << (t & 7))


# ---------- 应交作业项 ----------
# 「应交作业项」统一成 [科目, 种类|null]；种类为 null 表示整科（兼容旧的纯科目号）
def norm_req_item(entry):
    if isinstance(entry, (list, tuple)):
        try:
            s = int(entry[0])
        except (TypeError, ValueError, IndexError):
            return None
        raw_t = entry[1] if len(entry) > 1 else None
        if raw_t is None or raw_t == '':
            t = None
        else:
            try:
                t = int(raw_t)
            except (TypeError, ValueError):
                return None
        if s < 0:
            return None
        if t is not None and t < 0:
            return None
        return [s, t]
    if isinstance(entry, dict):
        s_raw = entry.get('s', entry.get('subject', entry.get('subject_id')))
        raw_t = entry.get('t', entry.get('type', entry.get('type_id')))
        try:
            s = int(s_raw)
        except (TypeError, ValueError):
            return None
        if raw_t is None or raw_t == '':
            t = None
        else:
            try:
                t = int(raw_t)
            except (TypeError, ValueError):
                return None
        if s < 0:
            return None
        if t is not None and t < 0:
            return None
        return [s, t]
    try:
        s = int(entry)
    except (TypeError, ValueError):
        return None
    return [s, None] if s >= 0 else None


def norm_req_list(items):
    if not isinstance(items, list):
        return []
    out = []
    seen = set()
    for entry in items:
        item = norm_req_item(entry)
        if item is None:
            continue
        key = f"{item[0]}:{'' if item[1] is None else item[1]}"
        if key in seen:
            continue
        seen.add(key)
        out.append(item)
    return out


async def get_required_map(class_store):
    raw = await class_store.get(REQUIRED_KEY)
    if not raw:
        return {}
    try:
        parsed = json.loads(raw)
        return parsed if isinstance(parsed, dict) else {}
    except Exception:
        return {}


async def get_required_for_date(class_store, date=None):
    mapping = await get_required_map(class_store)
    return norm_req_list(mapping.get(_required_date_key(date)))


async def set_required_for_date(class_store, date, items):
    key = _required_date_key(date)
    mapping = await get_required_map(class_store)
    lst = norm_req_list(items)
    if lst:
        mapping[key] = lst
    else:
        mapping.pop(key, None)          # 空数组 = 当天没有要交的作业
    await class_store.set(REQUIRED_KEY, json.dumps(mapping, ensure_ascii=False))
    return mapping.get(key, [])


async def reset_type_bits_for_date(class_store, meta, date, items, students=0):
    """布置作业时把选中作业项的已交位清掉（种类位单独存，不清会留下旧提交）。"""
    lst = norm_req_list(items)
    if not lst:
        return 0
    store = await load_type_sets(class_store, meta or None, students or 0)
    if store is None or not store.stride:
        return 0
    buf = store.days.get(_required_date_key(date))
    if buf is None:
        return 0
    for subject, type_id in lst:
        w = store.widths[subject] if subject < len(store.widths) else 0
        if not w:
            continue
        limit = min(store.counts[subject] if subject < len(store.counts) else w * 8, w * 8)
        for sid in range(1, store.students):
            base = sid * store.stride + store.prefix[subject]
            if type_id is None:
                for t in range(limit):
                    buf[base + (t >> 3)] &= ~(1 << (t & 7))
            elif type_id < limit:
                buf[base + (type_id >> 3)] &= ~(1 << (type_id & 7))
    await save_type_sets(class_store, store)
    return len(lst)


def count_submitted_for_date(homework_data, date, required):
    """统计某天应交项里已提交的条数（学生 1..N，跳过 0 号哨兵）。"""
    required_list = required if isinstance(required, list) else []
    if not homework_data or not required_list:
        return 0

    total_days = len(homework_data)
    date_from = _add_days(_today_start(), -(total_days - 1))
    day_index = (_parse_date(date) - date_from).days
    if day_index < 0 or day_index >= total_days:
        return 0

    day = homework_data[day_index] or []
    count = 0
    for sid in range(1, len(day)):
        row = day[sid] or []
        for subject in required_list:
            if subject < len(row) and row[subject] == 1:
                count += 1
    return count


def required_total(meta, student_count, required):
    """该天应交条数 = 学生数 × Σ(每项计数；整科 = 该科种类数，未配种类算 1)"""
    per_student = 0
    for subject, type_id in norm_req_list(required):
        if type_id is not None:
            per_student += 1
            continue
        n = len(types_of(meta, subject))
        per_student += n if n else 1
    return (student_count or 0) * per_student


def item_submitted(homework_data, meta, type_sets, date, sid, subject, type_id):
    """某学生某一项作业（科目·种类）在指定日期是否已交。项级 UI 靠它精确置灰。"""
    if not homework_data:
        return False
    total_days = len(homework_data)
    date_from = _add_days(_today_start(), -(total_days - 1))
    day_index = (_parse_date(date) - date_from).days
    if day_index < 0 or day_index >= total_days:
        return False

    dkey = _iso_date(_parse_date(date))
    day = homework_data[day_index] or []
    row = day[sid] if sid < len(day) else []
    row = row or []
    types = types_of(meta, subject)
    if not types:
        return subject < len(row) and row[subject] == 1
    done = type_set_for(type_sets, dkey, sid, subject)
    # type_id 为 None = 这一科没细分种类，整科交齐才算这一项交了
    if type_id is None or type_id < 0:
        return all(i in done for i in range(len(types)))
    return type_id in done


def item_marks_for_date(homework_data, meta, type_sets, date, items):
    """当天「每人每项」的已交矩阵：{ 学号: [与 items 一一对应的 bool] }"""
    marks = {}
    if not homework_data or not items:
        return marks
    total_days = len(homework_data)
    date_from = _add_days(_today_start(), -(total_days - 1))
    day_index = (_parse_date(date) - date_from).days
    if day_index < 0 or day_index >= total_days:
        return marks

    day = homework_data[day_index] or []
    for sid in range(1, len(day)):
        marks[str(sid)] = [
            item_submitted(homework_data, meta, type_sets, date, sid, s, t)
            for s, t in items
        ]
    return marks


def count_submitted_typed(homework_data, meta, type_sets, date, required):
    """已交条数：种类级；没配种类按学科 bit 算 1。"""
    if not homework_data or not required:
        return 0

    total_days = len(homework_data)
    date_from = _add_days(_today_start(), -(total_days - 1))
    day_index = (_parse_date(date) - date_from).days
    if day_index < 0 or day_index >= total_days:
        return 0

    date_key = _iso_date(_parse_date(date))
    day = homework_data[day_index] or []
    count = 0
    for sid in range(1, len(day)):
        row = day[sid] or []
        for subject, type_id in required:
            types = types_of(meta, subject)
            if not types:
                if subject < len(row) and row[subject] == 1:
                    count += 1
            elif type_id is None:
                count += len([i for i in type_set_for(type_sets, date_key, sid, subject) if i < len(types)])
            elif type_id in type_set_for(type_sets, date_key, sid, subject):
                count += 1
    return count


# ========================================
# 刷卡：卡本身绑死了「学号 + 科目 + 种类」，直接拿这一格去登记
# ========================================
BJ_OFFSET = datetime.timedelta(hours=8)


def bj_today_key():
    """北京时间的今天。服务器可能是 UTC，直接用 now 会差 8 小时。"""
    d = datetime.datetime.now(datetime.timezone.utc) + BJ_OFFSET
    return f'{d.year:04d}-{d.month:02d}-{d.day:02d}'


async def submit_swipe(class_store, student_id, subject_id, type_id, password=None):
    if not password:
        raise Exception('更新作业需要密码')
    homework_data = await load_homework_data(class_store, password)
    if not homework_data:
        raise Exception('作业系统尚未初始化')

    day = len(homework_data) - 1                      # 最后一行 = 今天
    students = len(homework_data[day])
    subjects = len(homework_data[day][0])
    if student_id <= 0 or student_id >= students:
        raise Exception(f'无效的学生ID: {student_id}')

    date = bj_today_key()
    meta = await get_homework_meta(class_store) or {}
    items = await get_required_for_date(class_store, date)
    if not items:
        return {'saved': True, 'changed': False, 'noRequired': True, 'date': date, 'items': []}

    # 卡绑定的就是这一格：学号 + 科目 + 种类（type_id < 0 表示这张卡只绑到科目）
    s = int(subject_id)
    t = -1 if type_id is None else int(type_id)
    if s < 0 or s >= subjects:
        raise Exception('这张卡绑的科目超出范围')

    hit = any(it[0] == s and (it[1] is None or it[1] == t) for it in items) if t >= 0 \
        else any(it[0] == s for it in items)
    if not hit:
        return {'saved': True, 'changed': False, 'notRequired': True, 'date': date, 'items': items,
                'item': {'subject': s, 'type': t}}

    type_sets = await load_type_sets(class_store, meta, students)
    row = homework_data[day][student_id]
    subject_types = types_of(meta, s)
    changed = False

    if t < 0 or not subject_types:
        changed = row[s] != 1
        row[s] = 1
    else:
        before = type_set_for(type_sets, date, student_id, s)
        changed = t not in before
        if changed:
            type_mark(type_sets, date, student_id, s, [t])
            after = type_set_for(type_sets, date, student_id, s)
            row[s] = 1 if all(i in after for i in range(len(subject_types))) else 0

    saved = await save_homework_data(class_store, homework_data, password)
    if type_sets.stride > 0:
        await save_type_sets(class_store, type_sets)
    return {'saved': bool(saved), 'changed': changed, 'date': date, 'items': items,
            'item': {'subject': s, 'type': None if t < 0 else t}}


async def submit_homework(class_store, student_id, target_date, subject_id, password=None, type_id=None):
    """
    登记一次提交（/homework/update 与 /uuids/add 共用）。
    返回 {'saved', 'changed', 'typesDone'}。
    """
    if not password:
        raise Exception('更新作业需要密码')

    homework_data = await load_homework_data(class_store, password)
    if not homework_data:
        homework_data = [[[0], [0]]]

    actual_students = len(homework_data[0])
    subjects = len(homework_data[0][0])
    total_days = len(homework_data)

    today = _today_start()
    date_from = _add_days(today, -(total_days - 1))

    target = _parse_date(target_date)
    day_index = (target - date_from).days

    if day_index < 0:
        for _ in range(-day_index):
            homework_data.insert(0, [[0] * subjects for _ in range(actual_students)])
        day_index = 0
    elif day_index >= total_days:
        for _ in range(day_index - total_days + 1):
            homework_data.append([[0] * subjects for _ in range(actual_students)])
        day_index = total_days

    actual_students = len(homework_data[0])
    subjects = len(homework_data[0][0])

    if student_id <= 0 or student_id >= actual_students:
        raise Exception(f'无效的学生ID: {student_id}')
    if subject_id < 0 or subject_id >= subjects:
        raise Exception(f'无效的学科ID: {subject_id}')

    meta = await get_homework_meta(class_store) or {}
    subject_types = types_of(meta, subject_id)
    type_sets = await load_type_sets(class_store, meta, actual_students)

    was_set = homework_data[day_index][student_id][subject_id] == 1
    changed = not was_set
    date_key = _iso_date(target)
    types_done = []

    if not subject_types:
        # 没配种类：旧行为，学科直接置 1
        homework_data[day_index][student_id][subject_id] = 1
        types_done = []
    else:
        before = type_set_for(type_sets, date_key, student_id, subject_id)
        if type_id is None:
            picked = list(range(len(subject_types)))
        else:
            if type_id < 0 or type_id >= len(subject_types):
                raise Exception('作业种类超出范围')
            picked = [type_id]
        type_mark(type_sets, date_key, student_id, subject_id, picked)
        after = type_set_for(type_sets, date_key, student_id, subject_id)
        changed = len(after) > len(before) or not was_set
        all_done = all(i in after for i in range(len(subject_types)))
        homework_data[day_index][student_id][subject_id] = 1 if all_done else 0
        types_done = after

    saved = await save_homework_data(class_store, homework_data, password)
    if type_sets.stride > 0:
        await save_type_sets(class_store, type_sets)
    return {'saved': bool(saved), 'changed': changed, 'typesDone': types_done}
