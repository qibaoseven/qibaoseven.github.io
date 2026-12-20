# ========================================
# OpenStu v0.46
# Author: github@qibaoseven, bilibili@七宝-Seven
# ========================================
# Journal 学生历程子系统 - AES-256-GCM 加密存储
# ========================================
# 设计要点
#   · 每份历程按学生分别存放在独立 key 上
#   · 只能追加（append），不提供任何删除/覆盖/清空的接口
#   · 存储 key 与班级数据同桶：journal_{学号}
#   · 存储内容用班级密码派生的密钥加密，与主数据/作业同一把密码
#   · v0.46 及更早写的是明文，读取时自动识别并兼容；
#     第一次追加时即按密文回写，老数据随之迁移
# ========================================
#
# Python port of netlify/functions/journal.js (behavior-preserving).
# 依赖：cryptography（AESGCM）
# 接口与 JS 保持一致：classStore 由外部注入（具 get/set 两个 await 方法）。
import base64
import hashlib
import hmac
import re
import secrets
from datetime import datetime, timezone
from zoneinfo import ZoneInfo

from cryptography.hazmat.primitives.ciphers.aead import AESGCM

# 与 api.js 同款的 AES-256-GCM 加密
ALGORITHM = 'aes-256-gcm'
JN_MAGIC = 'JNSF'

# 落盘格式前缀：带前缀的是密文，不带的按老明文处理
JN_STORE_PREFIX = 'JNSF1:'

# 单份历程的文本长度上限（字符），防止 Blob 被写爆
JOURNAL_MAX_LEN = 200000

_STUDENT_ID_RE = re.compile(r'^[A-Za-z0-9_-]{1,32}$')

# JS: new Date().toLocaleString('zh-CN', { timeZone: 'Asia/Shanghai', hour12: false })
# Node 的 ICU zh-CN 简式输出形如 "2026/10/12 21:51:19"（月/日不补零，24 小时制）。
# 注意：iSH 上的 Node 因 ICU 精简可能给出 "10/12/2026, 21:51:19"；
# 下面的实现是「尽最大努力」对齐 Node 完整 ICU 的 zh-CN 输出：
#   年/月/日 月日不补零 + 空格 + 时:分:秒 全部补零 + 24 小时制。
_ZONE_SHANGHAI = ZoneInfo('Asia/Shanghai')


def _now_stamp(time_zone=_ZONE_SHANGHAI):
    """时间戳字符串，等价于 JS toLocaleString('zh-CN', {timeZone:'Asia/Shanghai', hour12:false})。"""
    now = datetime.now(timezone.utc).astimezone(time_zone)
    # %-m / %-d 为 glibc/musl 的「不补零」写法；若平台不支持则退回手动拼接。
    try:
        return now.strftime('%Y/%-m/%-d %H:%M:%S')
    except ValueError:
        return '%d/%d/%d %02d:%02d:%02d' % (
            now.year, now.month, now.day,
            now.hour, now.minute, now.second,
        )


def derive_key(password):
    """createHmac('sha256', password).digest() —— password 是 HMAC 的 key。"""
    if isinstance(password, (bytes, bytearray)):
        key = bytes(password)
    else:
        key = str(password).encode('utf-8')
    return hmac.new(key, digestmod=hashlib.sha256).digest()


def encrypt_blob(buffer, password):
    """等价于 JS encryptBlob：输出 iv(12) || authTag(16) || ciphertext 的 base64。

    注意：Python AESGCM.encrypt() 返回的是 ciphertext||tag，
    而 JS 的布局是 iv||tag||ciphertext，因此必须显式拆分重组。
    """
    key = derive_key(password)
    iv = secrets.token_bytes(12)
    payload = JN_MAGIC.encode('ascii') + bytes(buffer)
    ciphertext_with_tag = AESGCM(key).encrypt(iv, payload, None)
    ciphertext = ciphertext_with_tag[:-16]
    auth_tag = ciphertext_with_tag[-16:]
    return base64.b64encode(iv + auth_tag + ciphertext).decode('ascii')


def decrypt_blob(encoded, password):
    """等价于 JS decryptBlob：返回去掉 JNSF 魔数之后的明文 bytes。"""
    key = derive_key(password)
    buffer = base64.b64decode(encoded)

    iv = buffer[0:12]
    auth_tag = buffer[12:28]
    encrypted = buffer[28:]

    # AESGCM.decrypt 期望 ciphertext||tag，且会做恒定时间的认证校验；
    # 校验失败（含 authTag 长度异常）与 JS cipher.final() 抛错语义一致。
    decrypted = AESGCM(key).decrypt(iv, encrypted + auth_tag, None)

    if len(decrypted) < len(JN_MAGIC) or decrypted[:len(JN_MAGIC)].decode('latin-1') != JN_MAGIC:
        raise Exception('数据格式错误')

    return decrypted[len(JN_MAGIC):]


def normalize_student_id(student_id):
    """
    校验学号：只接受非空字符串/数字，拒绝 path 注入之类的内容
    """
    if student_id is None:
        return None
    sid = str(student_id).strip()
    if not _STUDENT_ID_RE.match(sid):
        return None
    return sid


def journal_key(student_id):
    return 'journal_%s' % student_id


def is_encrypted_journal(raw):
    """判断落盘内容是否为密文。"""
    return isinstance(raw, str) and raw.startswith(JN_STORE_PREFIX)


async def get_journal(class_store, student_id, password=None):
    """
    读取单个学生的历程文本
    密文必须给密码；老明文直接返回，不带密码也能读（仅限未迁移的历史数据）
    :returns: 不存在时返回空串
    """
    sid = normalize_student_id(student_id)
    if not sid:
        raise Exception('无效的学号')
    raw = await class_store.get(journal_key(sid))
    if not isinstance(raw, str) or raw == '':
        return ''
    if not is_encrypted_journal(raw):
        return raw
    if not password:
        raise Exception('需要密码才能读取历程')
    try:
        return decrypt_blob(raw[len(JN_STORE_PREFIX):], password).decode('utf-8')
    except Exception:
        raise Exception('密码错误')


async def get_journals(class_store, student_ids, password=None):
    """
    读取指定学生的历程
    :param student_ids: 学号列表，为空则返回空对象
    :returns: { 学号: 文本 }
    """
    result = {}
    for raw in (student_ids or []):
        sid = normalize_student_id(raw)
        if not sid:
            continue
        result[sid] = await get_journal(class_store, sid, password)
    return result


async def append_journal(class_store, student_id, content, meta=None, password=None):
    """
    追加一段文字到某学生的历程末尾。
    只能追加，永远不覆盖已有内容。写入一律加密。
    :param class_store: 班级存储桶
    :param student_id: 学号
    :param content: 追加内容
    :param meta: 记录人信息 { operator, operator_role, operator_name }
    :param password: 班级密码，写入必需
    :returns: { journal, appended, length, lastUpdated }
    """
    if meta is None:
        meta = {}

    sid = normalize_student_id(student_id)
    if not sid:
        raise Exception('无效的学号')
    if not password:
        raise Exception('需要密码才能写入历程')

    text = content if isinstance(content, str) else ''
    if text.strip() == '':
        raise Exception('追加内容不能为空')

    old = await get_journal(class_store, sid, password)
    if len(old) + len(text) > JOURNAL_MAX_LEN:
        raise Exception('历程内容超出上限（%d 字符）' % JOURNAL_MAX_LEN)

    # 时间戳 + 记录人 + 内容，拼在末尾
    stamp = _now_stamp()
    who = meta.get('operator_name') or meta.get('operator') or '未知'
    tag = '' if meta.get('operator_role') == 'user' else '〔%s〕' % who
    block = '[%s]%s %s\n' % (stamp, tag, text)

    next_text = old + block
    encrypted = JN_STORE_PREFIX + encrypt_blob(next_text.encode('utf-8'), password)
    await class_store.set(journal_key(sid), encrypted)

    return {
        'journal': next_text,
        'appended': block,
        'length': len(next_text),
        'lastUpdated': stamp,
    }


async def export_journals(class_store, students, password=None):
    """
    班级历程快照（可整体导出为一个文本）
    """
    lines = []
    stamp = _now_stamp()
    lines.append('========================================')
    lines.append('学生历程导出')
    lines.append('导出时间：%s' % stamp)
    lines.append('学生人数：%d' % len(students))
    lines.append('========================================')
    lines.append('')

    for stu in students:
        sid = normalize_student_id(stu.get('id'))
        if not sid:
            continue
        text = await get_journal(class_store, sid, password)
        lines.append('---------- %s（学号 %s） ----------' % (stu.get('name') or '未知', sid))
        # JS: text.trim() === '' ? '（暂无历程记录）' : text.replace(/\n$/, '')
        lines.append('（暂无历程记录）' if text.strip() == '' else re.sub(r'\n$', '', text))
        lines.append('')

    full = '\n'.join(lines)
    return {'text': full, 'encrypted': None, 'length': len(full)}


async def inspect_journals(class_store, student_ids):
    """统计历程的存储形态（网页端据此判断是否需要迁移）。

    :returns: {'legacy': n, 'encrypted': n, 'empty': n, 'total': n}
    """
    stat = {'legacy': 0, 'encrypted': 0, 'empty': 0, 'total': 0}
    for raw in (student_ids or []):
        sid = normalize_student_id(raw)
        if not sid:
            continue
        stat['total'] += 1
        stored = await class_store.get(journal_key(sid))
        if not isinstance(stored, str) or stored == '':
            stat['empty'] += 1
        elif is_encrypted_journal(stored):
            stat['encrypted'] += 1
        else:
            stat['legacy'] += 1
    return stat


async def migrate_journals(class_store, student_ids, password):
    """把仍是明文的历程批量转成密文（原地覆盖，旧明文不保留）。幂等。

    :returns: {'migrated': n, 'skipped': n, 'empty': n, 'failed': [学号]}
    """
    if not password:
        raise Exception('需要密码才能迁移历程')

    result = {'migrated': 0, 'skipped': 0, 'empty': 0, 'failed': []}
    for raw in (student_ids or []):
        sid = normalize_student_id(raw)
        if not sid:
            continue
        stored = await class_store.get(journal_key(sid))
        if not isinstance(stored, str) or stored == '':
            result['empty'] += 1
            continue
        if is_encrypted_journal(stored):
            result['skipped'] += 1
            continue
        try:
            enc = JN_STORE_PREFIX + encrypt_blob(stored.encode('utf-8'), password)
            await class_store.set(journal_key(sid), enc)
            result['migrated'] += 1
        except Exception:
            result['failed'].append(sid)
    return result


def decrypt_journal_snapshot(encoded, password):
    """
    解密历程快照（备用）
    """
    return decrypt_blob(encoded, password).decode('utf-8')


__all__ = [
    'get_journal',
    'get_journals',
    'append_journal',
    'export_journals',
    'inspect_journals',
    'migrate_journals',
    'decrypt_journal_snapshot',
    'normalize_student_id',
    'JOURNAL_MAX_LEN',
]
