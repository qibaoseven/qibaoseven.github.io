// ========================================
// OpenStu v0.46.1
// Author: github@qibaoseven, bilibili@七宝-Seven
// ========================================
// Journal 学生历程子系统 - AES-256-GCM 加密存储
// ========================================
// 设计要点
//   · 每份历程按学生分别存放在独立 key 上
//   · 只能追加（append），不提供任何删除/覆盖/清空的接口
//   · 存储 key 与班级数据同桶：journal_{学号}
//   · 存储内容用班级密码派生的密钥加密，与主数据/作业同一把密码
//   · v0.46 及更早写的是明文，读取时自动识别并兼容；
//     第一次追加时即按密文回写，老数据随之迁移
// ========================================
const { createHmac, randomBytes, createCipheriv, createDecipheriv } = require('crypto');

// 与 api.js 同款的 AES-256-GCM 加密
const ALGORITHM = 'aes-256-gcm';
const JN_MAGIC = 'JNSF';

// 落盘格式前缀：带前缀的是密文，不带的按老明文处理
const JN_STORE_PREFIX = 'JNSF1:';

// 单份历程的文本长度上限（字符），防止 Blob 被写爆
const JOURNAL_MAX_LEN = 200000;

function deriveKey(password) {
    return createHmac('sha256', password).digest();
}

function encryptBlob(buffer, password) {
    const key = deriveKey(password);
    const iv = randomBytes(12);
    const cipher = createCipheriv(ALGORITHM, key, iv);

    const payload = Buffer.concat([Buffer.from(JN_MAGIC), buffer]);
    const encrypted = Buffer.concat([cipher.update(payload), cipher.final()]);
    const authTag = cipher.getAuthTag();

    return Buffer.concat([iv, authTag, encrypted]).toString('base64');
}

function decryptBlob(encoded, password) {
    const key = deriveKey(password);
    const buffer = Buffer.from(encoded, 'base64');

    const iv = buffer.subarray(0, 12);
    const authTag = buffer.subarray(12, 28);
    const encrypted = buffer.subarray(28);

    const decipher = createDecipheriv(ALGORITHM, key, iv);
    decipher.setAuthTag(authTag);
    const decrypted = Buffer.concat([decipher.update(encrypted), decipher.final()]);

    if (decrypted.length < JN_MAGIC.length ||
        decrypted.subarray(0, JN_MAGIC.length).toString() !== JN_MAGIC) {
        throw new Error('数据格式错误');
    }

    return decrypted.subarray(JN_MAGIC.length);
}

/**
 * 校验学号：只接受非空字符串/数字，拒绝 path 注入之类的内容
 */
function normalizeStudentId(studentId) {
    if (studentId === null || studentId === undefined) return null;
    const id = String(studentId).trim();
    if (!/^[A-Za-z0-9_-]{1,32}$/.test(id)) return null;
    return id;
}

function journalKey(studentId) {
    return `journal_${studentId}`;
}

/**
 * 判断落盘内容是否为密文
 */
function isEncryptedJournal(raw) {
    return typeof raw === 'string' && raw.startsWith(JN_STORE_PREFIX);
}

/**
 * 读取单个学生的历程文本
 * 密文必须给密码；老明文直接返回，不带密码也能读（仅限未迁移的历史数据）
 * @param {Object} classStore 班级存储桶
 * @param {string} studentId 学号
 * @param {string} [password] 班级密码
 * @returns {Promise<string>} 不存在时返回空串
 */
async function getJournal(classStore, studentId, password = null) {
    const id = normalizeStudentId(studentId);
    if (!id) throw new Error('无效的学号');
    const raw = await classStore.get(journalKey(id));
    if (typeof raw !== 'string' || raw === '') return '';
    if (!isEncryptedJournal(raw)) return raw;
    if (!password) throw new Error('需要密码才能读取历程');
    try {
        return decryptBlob(raw.slice(JN_STORE_PREFIX.length), password).toString('utf8');
    } catch (e) {
        throw new Error('密码错误');
    }
}

/**
 * 读取指定学生的历程
 * @param {Array<string>} studentIds 学号列表，为空则返回空对象
 * @param {string} [password] 班级密码
 * @returns {Promise<Object>} { 学号: 文本 }
 */
async function getJournals(classStore, studentIds, password = null) {
    const result = {};
    for (const raw of studentIds || []) {
        const id = normalizeStudentId(raw);
        if (!id) continue;
        result[id] = await getJournal(classStore, id, password);
    }
    return result;
}

/**
 * 追加一段文字到某学生的历程末尾。
 * 只能追加，永远不覆盖已有内容。写入一律加密。
 * @param {Object} classStore 班级存储桶
 * @param {string} studentId 学号
 * @param {string} content 追加内容
 * @param {Object} meta 记录人信息 { operator, operator_role, operator_name }
 * @param {string} [password] 班级密码，写入必需
 * @returns {Promise<Object>} { journal, appended, length }
 */
async function appendJournal(classStore, studentId, content, meta = {}, password = null) {
    const id = normalizeStudentId(studentId);
    if (!id) throw new Error('无效的学号');
    if (!password) throw new Error('需要密码才能写入历程');

    const text = typeof content === 'string' ? content : '';
    if (text.trim() === '') {
        throw new Error('追加内容不能为空');
    }

    const old = await getJournal(classStore, id, password);
    if (old.length + text.length > JOURNAL_MAX_LEN) {
        throw new Error(`历程内容超出上限（${JOURNAL_MAX_LEN} 字符）`);
    }

    // 时间戳 + 记录人 + 内容，拼在末尾
    const stamp = new Date().toLocaleString('zh-CN', { timeZone: 'Asia/Shanghai', hour12: false });
    const who = meta.operator_name || meta.operator || '未知';
    const tag = meta.operator_role === 'user' ? '' : `〔${who}〕`;
    const block = `[${stamp}]${tag} ${text}\n`;

    const next = old + block;
    const encrypted = JN_STORE_PREFIX + encryptBlob(Buffer.from(next, 'utf8'), password);
    await classStore.set(journalKey(id), encrypted);

    return {
        journal: next,
        appended: block,
        length: next.length,
        lastUpdated: stamp
    };
}

/**
 * 班级历程快照（可整体导出为一个文本）
 */
async function exportJournals(classStore, students, password = null) {
    const lines = [];
    const stamp = new Date().toLocaleString('zh-CN', { timeZone: 'Asia/Shanghai', hour12: false });
    lines.push('========================================');
    lines.push('学生历程导出');
    lines.push(`导出时间：${stamp}`);
    lines.push(`学生人数：${students.length}`);
    lines.push('========================================');
    lines.push('');

    for (const stu of students) {
        const id = normalizeStudentId(stu.id);
        if (!id) continue;
        const text = await getJournal(classStore, id, password);
        lines.push(`---------- ${stu.name || '未知'}（学号 ${id}） ----------`);
        lines.push(text.trim() === '' ? '（暂无历程记录）' : text.replace(/\n$/, ''));
        lines.push('');
    }

    const full = lines.join('\n');
    return { text: full, encrypted: null, length: full.length };
}

/**
 * 解密历程快照（备用）
 */
function decryptJournalSnapshot(encoded, password) {
    return decryptBlob(encoded, password).toString('utf8');
}

/**
 * 统计一个班级里历程的存储形态（用于网页端判断是否需要迁移）
 * @returns {Promise<{legacy:number, encrypted:number, empty:number, total:number}>}
 */
async function inspectJournals(classStore, studentIds) {
    const stat = { legacy: 0, encrypted: 0, empty: 0, total: 0 };
    for (const raw of studentIds || []) {
        const id = normalizeStudentId(raw);
        if (!id) continue;
        stat.total++;
        const stored = await classStore.get(journalKey(id));
        if (typeof stored !== 'string' || stored === '') stat.empty++;
        else if (isEncryptedJournal(stored)) stat.encrypted++;
        else stat.legacy++;
    }
    return stat;
}

/**
 * 把某个班级里仍是明文的历程批量转成密文（原地覆盖，旧明文不保留）。
 * 幂等：已是密文的跳过；空历程跳过。
 * @returns {Promise<{migrated:number, skipped:number, empty:number, failed:Array<string>}>}
 */
async function migrateJournals(classStore, studentIds, password) {
    if (!password) throw new Error('需要密码才能迁移历程');
    const result = { migrated: 0, skipped: 0, empty: 0, failed: [] };
    for (const raw of studentIds || []) {
        const id = normalizeStudentId(raw);
        if (!id) continue;
        const stored = await classStore.get(journalKey(id));
        if (typeof stored !== 'string' || stored === '') {
            result.empty++;
            continue;
        }
        if (isEncryptedJournal(stored)) {
            result.skipped++;
            continue;
        }
        try {
            const enc = JN_STORE_PREFIX + encryptBlob(Buffer.from(stored, 'utf8'), password);
            await classStore.set(journalKey(id), enc);
            result.migrated++;
        } catch (e) {
            result.failed.push(id);
        }
    }
    return result;
}

module.exports = {
    getJournal,
    getJournals,
    appendJournal,
    exportJournals,
    inspectJournals,
    migrateJournals,
    decryptJournalSnapshot,
    normalizeStudentId,
    JOURNAL_MAX_LEN
};
