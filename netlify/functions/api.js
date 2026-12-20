// ========================================
// OpenStu v0.46.1
// Author: github@qibaoseven, bilibili@七宝-Seven
// ========================================
const { createHmac, createHash, randomBytes, createCipheriv, createDecipheriv } = require('crypto');
const { initBlobs, getStoreForClass, getClassesList, saveClassesList, getTokens, saveTokens } = require('./blobs');
const {
    initHomeworkSystem,
    getHomeworkMeta,
    isHomeworkInitialized,
    updateHomework,
    submitSwipe,
    bjTodayKey,
    addDayData,
    getHomeworkData,
    getStudentHomework,
    dateKey,
    getRequiredForDate,
    setRequiredForDate,
    resetTypeBitsForDate,
    normReqList,
    countSubmittedForDate,
    countSubmittedTyped,
    requiredTotal,
    loadTypeSets,
    itemMarksForDate
} = require('./homework');
const {
    getJournal,
    getJournals,
    appendJournal,
    exportJournals,
    inspectJournals,
    migrateJournals,
    normalizeStudentId
} = require('./journal');
const {
    saveUuids,
    addUuid,
    parseUid,
    loadUuids,
    toObject,
    toFlat,
    countUids,
    findUid
} = require('./uuids');

const JSON_PREFIX = 'JSON:';
const ALGORITHM = 'aes-256-gcm';

function deriveKey(password) {
    return createHmac('sha256', password).digest();
}

function hashPassword(password) {
    return createHash('sha256').update(password).digest('hex');
}

function encryptData(data, password) {
    const key = deriveKey(password);
    const iv = randomBytes(12);
    const cipher = createCipheriv(ALGORITHM, key, iv);
    
    const plaintext = JSON_PREFIX + JSON.stringify(data);
    const encrypted = Buffer.concat([cipher.update(plaintext, 'utf8'), cipher.final()]);
    const authTag = cipher.getAuthTag();
    
    const result = Buffer.concat([iv, authTag, encrypted]);
    return result.toString('base64');
}

function decryptData(encoded, password) {
    const key = deriveKey(password);
    const buffer = Buffer.from(encoded, 'base64');
    
    const iv = buffer.subarray(0, 12);
    const authTag = buffer.subarray(12, 28);
    const encrypted = buffer.subarray(28);
    
    const decipher = createDecipheriv(ALGORITHM, key, iv);
    decipher.setAuthTag(authTag);
    
    const decrypted = Buffer.concat([decipher.update(encrypted), decipher.final()]);
    const plaintext = decrypted.toString('utf8');
    
    if (!plaintext.startsWith(JSON_PREFIX)) {
        throw new Error('数据格式错误');
    }
    
    return JSON.parse(plaintext.substring(JSON_PREFIX.length));
}

async function verifyToken(token) {
    const tokens = await getTokens();
    const index = tokens.tokens.indexOf(token);
    
    if (index !== -1) {
        tokens.tokens.splice(index, 1);
        tokens.used.push(token);
        await saveTokens(tokens);
        return true;
    }
    
    return !tokens.used.includes(token);
}

/**
 * 班级密码校验：x-password 用于解密，x-password-hash 用于比对。
 * 与主数据 / 作业端点同一套口径。
 * 历史班级没有 password_hash 时，只能靠调用方解密失败来兜底。
 * @returns {Promise<{ok:boolean, password?:string, status?:number, error?:string}>}
 */
async function requireClassPassword(classStore, headers) {
    // Netlify 一般会把 header 键小写化，但不同运行时不一定，两种都认
    const password = headers['x-password'] || headers['X-Password'];
    const passwordHash = headers['x-password-hash'] || headers['X-Password-Hash'];

    if (!password) {
        return { ok: false, status: 400, error: '缺少密码参数' };
    }
    if (!passwordHash) {
        return { ok: false, status: 400, error: '缺少密码哈希参数' };
    }

    const storedHash = await classStore.get('password_hash');
    if (storedHash && passwordHash !== storedHash) {
        return { ok: false, status: 401, error: '密码错误' };
    }

    return { ok: true, password };
}

/**
 * 从整班数据里抽出「学号 -> 姓名」字典。
 * 数据兼容两种 scores 形态：
 *   { "1": ["方梦圆", 100], ... }          数组式
 *   { "1": { name: "方梦圆", score: 100 } } 对象式
 * 0 号机器人会被跳过（它不是学生）。
 * @param {Object} data 解密后的整班数据
 * @param {Object} [opts]
 * @param {boolean} [opts.includeTeachers=false] 是否把 admin/root 的学号也算进来
 * @returns {Object} { 学号: 姓名 }
 */
function extractStudents(data, opts = {}) {
    const students = {};
    const scores = (data && data.scores) || {};
    
    Object.keys(scores).forEach(id => {
        if (String(id) === '0') return;            // 0 号机器人
        const row = scores[id];
        let name = '';
        if (Array.isArray(row)) {
            name = row[0];
        } else if (row && typeof row === 'object') {
            name = row.name;
        }
        if (name === undefined || name === null || String(name).trim() === '') return;
        students[String(id)] = String(name);
    });
    
    if (!opts.includeTeachers) {
        // 兜底剔除管理员 / Root 的学号（如 999 / 9999），它们不是学生
        const users = (data && data.users) || {};
        Object.values(users).forEach(u => {
            if (!u || u.role === 'user') return;
            if (u.student_id === undefined || u.student_id === null) return;
            delete students[String(u.student_id)];
        });
    }
    
    return students;
}

exports.handler = async (event) => {
    initBlobs(event);
    
    const { httpMethod, path: requestPath, headers, body } = event;
    
    const corsHeaders = {
        'Access-Control-Allow-Origin': '*',
        'Access-Control-Allow-Headers': 'Content-Type, X-Password, X-Password-Hash',
        'Access-Control-Allow-Methods': 'GET, POST, OPTIONS, DELETE'
    };
    
    if (httpMethod === 'OPTIONS') {
        return { statusCode: 204, headers: corsHeaders, body: '' };
    }
    
    const handleResponse = (statusCode, data) => ({
        statusCode,
        headers: { 'Content-Type': 'application/json', ...corsHeaders },
        body: JSON.stringify(data)
    });
    
    try {
        // GET /api/classes
        if (httpMethod === 'GET' && requestPath.includes('/api/classes')) {
            const classes = await getClassesList();
            const list = classes.map(c => ({
                id: c.id,
                name: c.name,
                created_at: c.created_at
            }));
            return handleResponse(200, list);
        }
        
        // POST /api/classes/import
        if (httpMethod === 'POST' && requestPath.includes('/api/classes/import')) {
            const { bin_id, master_key, class_name, class_password } = JSON.parse(body);
            
            if (!bin_id || !master_key || !class_name || !class_password) {
                return handleResponse(400, { error: '缺少必要字段' });
            }
            
            const jsonbinUrl = `https://api.jsonbin.io/v3/b/${bin_id}`;
            const jsonbinResp = await fetch(jsonbinUrl, {
                headers: { 'X-Master-Key': master_key }
            });
            
            if (!jsonbinResp.ok) {
                return handleResponse(401, { error: 'JsonBin验证失败' });
            }
            
            const jsonbinData = await jsonbinResp.json();
            const record = jsonbinData.record;
            
            const classId = `class_${Date.now()}`;
            const encrypted = encryptData(record, class_password);
            const passwordHash = hashPassword(class_password);
            
            const classStore = await getStoreForClass(classId);
            await classStore.set('data', encrypted);
            await classStore.set('password_hash', passwordHash);
            
            const classes = await getClassesList();
            classes.push({
                id: classId,
                name: class_name,
                created_at: new Date().toISOString()
            });
            await saveClassesList(classes);
            
            return handleResponse(201, { id: classId, name: class_name, message: '导入成功' });
        }
        
        // POST /api/classes/create
        if (httpMethod === 'POST' && requestPath.includes('/api/classes/create')) {
            const { class_name, class_password, token, json_data } = JSON.parse(body);
            
            if (!class_name || !class_password || !token || !json_data) {
                return handleResponse(400, { error: '缺少必要字段' });
            }
            
            const isValid = await verifyToken(token);
            if (!isValid) {
                return handleResponse(401, { error: 'Token无效或已使用' });
            }
            
            const classId = `class_${Date.now()}`;
            const encrypted = encryptData(JSON.parse(json_data), class_password);
            const passwordHash = hashPassword(class_password);
            
            const classStore = await getStoreForClass(classId);
            await classStore.set('data', encrypted);
            await classStore.set('password_hash', passwordHash);
            
            const classes = await getClassesList();
            classes.push({
                id: classId,
                name: class_name,
                created_at: new Date().toISOString()
            });
            await saveClassesList(classes);
            
            return handleResponse(201, { id: classId, name: class_name, message: '创建成功' });
        }
        
        // GET /api/class/{id}/students
        // 只需班级 + 密码 + 哈希，返回该班「学号 -> 姓名」字典
        if (httpMethod === 'GET' && requestPath.includes('/api/class/') && requestPath.includes('/students')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            const password = headers['x-password'];
            const passwordHash = headers['x-password-hash'];
            
            if (!classId) {
                return handleResponse(400, { error: '缺少班级 ID' });
            }
            if (!password) {
                return handleResponse(400, { error: '缺少密码参数' });
            }
            if (!passwordHash) {
                return handleResponse(400, { error: '缺少密码哈希参数' });
            }
            
            const classStore = await getStoreForClass(classId);
            const encrypted = await classStore.get('data');
            const storedHash = await classStore.get('password_hash');
            
            if (!encrypted) {
                return handleResponse(404, { error: '班级不存在' });
            }
            // storedHash 存在时必须匹配；不存在（历史班级）则由 data 解密兜底
            if (storedHash && passwordHash !== storedHash) {
                return handleResponse(401, { error: '密码错误' });
            }
            
            let data;
            try {
                data = decryptData(encrypted, password);
            } catch (e) {
                if (e.message.includes('Unsupported state') || e.message.includes('bad') || e.message === '数据格式错误') {
                    return handleResponse(401, { error: '密码错误' });
                }
                return handleResponse(500, { error: `解密失败: ${e.message}` });
            }
            
            // ?teachers=1 可把管理员/Root 的学号也带上
            const url = new URL(requestPath, 'http://localhost');
            const includeTeachers = ['1', 'true', 'yes'].includes(
                (url.searchParams.get('teachers') || '').toLowerCase()
            );
            
            const students = extractStudents(data, { includeTeachers });
            
            return handleResponse(200, {
                class_id: classId,
                count: Object.keys(students).length,
                students
            });
        }
        
        // GET /api/class/{id}
        // 读取整班数据（homework / journal / students 有独立端点，必须排除在外）
        if (httpMethod === 'GET' && requestPath.includes('/api/class/') &&
            !requestPath.includes('/homework') && !requestPath.includes('/journal') &&
            !requestPath.includes('/students') && !requestPath.includes('/uuids')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            const password = headers['x-password'];
            const passwordHash = headers['x-password-hash'];
            
            if (!password) {
                return handleResponse(400, { error: '缺少密码参数' });
            }
            if (!passwordHash) {
                return handleResponse(400, { error: '缺少密码哈希参数' });
            }
            
            const classStore = await getStoreForClass(classId);
            const encrypted = await classStore.get('data');
            const storedHash = await classStore.get('password_hash');
            
            if (!encrypted) {
                return handleResponse(404, { error: '班级不存在' });
            }
            
            // storedHash 存在时必须匹配；不存在（历史班级）则由 data 解密兜底
            if (storedHash && passwordHash !== storedHash) {
                return handleResponse(401, { error: '密码错误' });
            }
            
            try {
                const data = decryptData(encrypted, password);
                return handleResponse(200, { data });
            } catch (e) {
                if (e.message.includes('Unsupported state') || e.message.includes('bad') || e.message === '数据格式错误') {
                    return handleResponse(401, { error: '密码错误' });
                }
                return handleResponse(500, { error: `解密失败: ${e.message}` });
            }
        }
        
        // POST /api/class/{id}
        // 保存整班数据（homework / journal / students 有独立端点，必须排除在外）
        if (httpMethod === 'POST' && requestPath.includes('/api/class/') &&
            !requestPath.includes('/homework') && !requestPath.includes('/journal') &&
            !requestPath.includes('/students') && !requestPath.includes('/uuids')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            const password = headers['x-password'];
            const passwordHash = headers['x-password-hash'];
            const { data } = JSON.parse(body);
            
            if (!password) {
                return handleResponse(400, { error: '缺少密码参数' });
            }
            if (!passwordHash) {
                return handleResponse(400, { error: '缺少密码哈希参数' });
            }
            
            const classStore = await getStoreForClass(classId);
            const storedHash = await classStore.get('password_hash');
            // storedHash 存在时必须匹配；不存在（历史班级）则由 data 解密兜底
            if (storedHash && passwordHash !== storedHash) {
                return handleResponse(401, { error: '密码错误' });
            }
            
            const encrypted = encryptData(data, password);
            await classStore.set('data', encrypted);
            
            // 首次保存时补记密码哈希，让后续请求的哈希校验真正生效。
            // 只在校验已通过、且原本缺失时补写，绝不覆盖已有哈希。
            if (!storedHash) {
                await classStore.set('password_hash', passwordHash);
            }
            
            return handleResponse(200, { message: '保存成功' });
        }
        
        // GET /api/template
        if (httpMethod === 'GET' && requestPath.includes('/api/template')) {
            const template = `# 班级数据收集指令

你是一个班级管理系统的数据收集助手。用户需要创建一个新的班级,请你按照以下步骤向用户提问,收集必要信息,最终生成符合 OpenStu 系统格式的 JSON 数据。

## 完整 JSON 模板

以下是系统要求的完整 JSON 格式,请参考这个结构收集数据:

\`\`\`json
{
  "users": {},
  "scores": {},
  "groups": {},
  "rules": {},
  "logs": [],
  "rewards": {"rewards":{},"hidden_rewards":[]},
  "punishments": {"punishments":{}},
  "userPunishments": {"active":{},"completed":{}},
  "gold": {},
  "exchangeRate": {"score_to_gold":0.1,"gold_to_score":10,"last_updated":null},
  "emoji": {"emojis":"😀😃😄😁😆😅😂🤣😊😇🙂🙃😉😌😍🥰😘"},
  "dailyReport": {},
  "autoEvents": [],
  "positions": {"list":{},"defaultSalary":5,"lastPayDate":null}
}
\`\`\`

## 收集内容

1. **用户数据 (users)** — 包含 root、admin、user 角色,password 设为 null
2. **分数数据 (scores)** — 每位学生的初始学分
3. **分组数据 (groups)** — 学习小组及成员
4. **积分规则 (rules)** — 加减分规则及分值
5. **抽奖奖励 (rewards)** — SSR/SR/R/N 各稀有度的奖励
6. **惩罚任务 (punishments)** — SP/SSR/SR/R/N 各稀有度的惩罚
7. **金币数据 (gold)** — 每位学生初始金币
8. **汇率设置 (exchangeRate)** — 学分和金币兑换比率
9. **职位系统 (positions)** — 班干部职位、工资及任职人员
10. **其他设置** — emoji、autoEvents、dailyReport 等

请逐项向用户提问,收集完毕后生成完整 JSON。`;
            return {
                statusCode: 200,
                headers: {
                    'Content-Type': 'text/markdown; charset=utf-8',
                    'Content-Disposition': 'attachment; filename="班级数据收集指令.md"',
                    ...corsHeaders
                },
                body: template
            };
        }

        // ============================================
        // 作业管理接口
        // ============================================
        
        // ============================================
        // UUID 接口（作业子系统）—— 学号 -> 卡片原生 7 字节 UID
        // 只开放三个入口：读取全部 / 整份覆盖 / 追加单个
        // ============================================

        // GET /api/class/{id}/uuids
        // 读取整个 uuids 字典
        if (httpMethod === 'GET' && requestPath.includes('/api/class/') && requestPath.includes('/uuids')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';

            const password = headers['x-password'];
            const passwordHash = headers['x-password-hash'];
            if (!password || !passwordHash) {
                return handleResponse(401, { error: '需要密码验证' });
            }

            const classStore = await getStoreForClass(classId);
            const storedHash = await classStore.get('password_hash');
            // storedHash 存在时必须匹配；不存在（历史班级）则由 data 解密兜底
            if (storedHash && passwordHash !== storedHash) {
                return handleResponse(401, { error: '密码错误' });
            }

            // 用整班数据解密验证密码真伪（uuids 本身不加密）
            const encrypted = await classStore.get('data');
            if (encrypted) {
                try {
                    decryptData(encrypted, password);
                } catch (e) {
                    return handleResponse(401, { error: '密码错误' });
                }
            }

            const meta = await getHomeworkMeta(classStore);
            const store = await loadUuids(classStore, meta);
            return handleResponse(200, {
                class_id: classId,
                count: countUids(store),
                uuids: toFlat(store),        // 兼容老客户端：{ 学号: "AA:BB" }
                uuids3: toObject(store)      // 新三维：{ 学号: { 学科: { 种类: "AA:BB" } } }
            });
        }

        // POST /api/class/{id}/uuids
        // 推送整个字典，覆盖式写入（原有条目若不在 body 里会被清掉）
        if (httpMethod === 'POST' && requestPath.includes('/api/class/') && requestPath.includes('/uuids') &&
            !requestPath.includes('/uuids/add')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';

            const password = headers['x-password'];
            const passwordHash = headers['x-password-hash'];
            if (!password || !passwordHash) {
                return handleResponse(401, { error: '需要密码验证' });
            }

            let payload;
            try {
                payload = JSON.parse(body || '{}');
            } catch (e) {
                return handleResponse(400, { error: '请求体不是合法 JSON' });
            }

            // 兼容两种写法：直接给字典，或包一层 { uuids: {...} }
            const map = (payload && payload.uuids !== undefined) ? payload.uuids : payload;
            if (!map || typeof map !== 'object' || Array.isArray(map)) {
                return handleResponse(400, { error: '缺少 uuids（学号 -> UID 的 dict）' });
            }

            const classStore = await getStoreForClass(classId);
            const storedHash = await classStore.get('password_hash');
            // storedHash 存在时必须匹配；不存在（历史班级）则由 data 解密兜底
            if (storedHash && passwordHash !== storedHash) {
                return handleResponse(401, { error: '密码错误' });
            }

            const encrypted = await classStore.get('data');
            if (encrypted) {
                try {
                    decryptData(encrypted, password);
                } catch (e) {
                    return handleResponse(401, { error: '密码错误' });
                }
            }

            try {
                const result = await saveUuids(classStore, map);
                return handleResponse(200, {
                    message: '已保存',
                    class_id: classId,
                    count: result.count,
                    uuids: result.uuids
                });
            } catch (e) {
                return handleResponse(400, { error: e.message });
            }
        }

        // POST /api/class/{id}/uuids/add
        // 在原有字典上追加/更新单个学号的 UID，其他条目原样保留
        if (httpMethod === 'POST' && requestPath.includes('/api/class/') && requestPath.includes('/uuids/add')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';

            const password = headers['x-password'];
            const passwordHash = headers['x-password-hash'];
            if (!password || !passwordHash) {
                return handleResponse(401, { error: '需要密码验证' });
            }

            let payload;
            try {
                payload = JSON.parse(body || '{}');
            } catch (e) {
                return handleResponse(400, { error: '请求体不是合法 JSON' });
            }

            const studentId = payload.student_id !== undefined ? payload.student_id : payload.id;
            const uid = payload.uid !== undefined ? payload.uid : payload.uuid;
            if (studentId === undefined || studentId === null) {
                return handleResponse(400, { error: '缺少 student_id' });
            }
            if (uid === undefined || uid === null) {
                return handleResponse(400, { error: '缺少 uid' });
            }

            const classStore = await getStoreForClass(classId);
            const storedHash = await classStore.get('password_hash');
            // storedHash 存在时必须匹配；不存在（历史班级）则由 data 解密兜底
            if (storedHash && passwordHash !== storedHash) {
                return handleResponse(401, { error: '密码错误' });
            }

            const encrypted = await classStore.get('data');
            if (encrypted) {
                try {
                    decryptData(encrypted, password);
                } catch (e) {
                    return handleResponse(401, { error: '密码错误' });
                }
            }

            try {
                const meta = await getHomeworkMeta(classStore);
                const students = (Number(meta && meta.studentCount) || 0) + 1;

                let subjectId = null;
                if (payload.subject_id !== undefined && payload.subject_id !== null) {
                    subjectId = Number(payload.subject_id);
                    if (!Number.isInteger(subjectId) || subjectId < 0) {
                        return handleResponse(400, { error: '无效的学科ID' });
                    }
                }

                const rawType = payload.type_id !== undefined ? payload.type_id
                    : (payload.homework_type !== undefined ? payload.homework_type : payload.type);
                const typeId = (rawType === undefined || rawType === null || rawType === '')
                    ? null : Number(rawType);
                if (typeId !== null && (!Number.isInteger(typeId) || typeId < 0)) {
                    return handleResponse(400, { error: '无效的作业种类' });
                }

                const result = await addUuid(classStore, studentId, uid, {
                    meta,
                    students,
                    subject: subjectId === null ? 0 : subjectId,
                    type: typeId === null ? 0 : typeId
                });

                // 绑卡只管绑卡，不顺手把人记成已交。
                // 三维绑卡必须传 subject_id/type_id，若沿用「传了就登记」，
                // 老师一发卡就等于替学生交了作业，刷卡反而提示「之前就交过了」。
                // 想同时登记的调用方显式传 submit: true。
                let submission = null;
                const alsoSubmit = payload.submit === true || payload.also_submit === true;
                if (alsoSubmit && subjectId !== null) {
                    const targetDate = payload.target_date || dateKey(new Date());
                    const sidNum = Number(studentId);
                    if (!Number.isInteger(sidNum) || sidNum < 0) {
                        return handleResponse(400, { error: '缺少或非法的 student_id' });
                    }
                    const submit = await updateHomework(classStore, sidNum,
                        targetDate, subjectId, password, typeId);
                    submission = {
                        submitted: !!submit.saved,
                        changed: !!submit.changed,
                        typesDone: submit.typesDone || []
                    };
                }

                return handleResponse(200, {
                    message: result.added ? '已追加' : '已更新',
                    class_id: classId,
                    added: result.added,
                    count: result.count,
                    uuids: result.uuids,
                    submission
                });
            } catch (e) {
                return handleResponse(400, { error: e.message });
            }
        }

        // POST /api/class/{id}/homework/init
        // 初始化班级作业系统
        if (httpMethod === 'POST' && requestPath.includes('/api/class/') && requestPath.includes('/homework/init')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            
            const { student_count, subject_count, subject_names, start_date } = JSON.parse(body);
            
            if (student_count === undefined || student_count < 1) {
                return handleResponse(400, { error: '学生数量必须大于0' });
            }
            if (subject_count === undefined || subject_count < 1) {
                return handleResponse(400, { error: '学科数量必须大于0' });
            }
            if (!subject_names || typeof subject_names !== 'object') {
                return handleResponse(400, { error: '请提供学科名称映射,格式: { "0": "语文", "1": "数学" }' });
            }
            
            const password = headers['x-password'];
            const passwordHash = headers['x-password-hash'];
            if (!password || !passwordHash) {
                return handleResponse(401, { error: '需要密码验证' });
            }
            
            const classStore = await getStoreForClass(classId);
            const storedHash = await classStore.get('password_hash');
            // storedHash 存在时必须匹配；不存在（历史班级）则由 data 解密兜底
            if (storedHash && passwordHash !== storedHash) {
                return handleResponse(401, { error: '密码错误' });
            }
            
            try {
                const result = await initHomeworkSystem(classStore, {
                    studentCount: student_count,
                    subjectCount: subject_count,
                    subjectNames: subject_names,
                    types: (JSON.parse(body).types) || {},
                    startDate: start_date || null
                }, password);
                return handleResponse(200, result);
            } catch (error) {
                return handleResponse(400, { error: error.message });
            }
        }
        
        // GET /api/class/{id}/homework/meta
        // 获取作业系统元数据
        if (httpMethod === 'GET' && requestPath.includes('/api/class/') && requestPath.includes('/homework/meta')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            
            const classStore = await getStoreForClass(classId);
            const meta = await getHomeworkMeta(classStore);
            
            if (!meta) {
                return handleResponse(404, { error: '作业系统未初始化' });
            }
            
            return handleResponse(200, meta);
        }
        
        // GET /api/class/{id}/homework/status
        // 检查作业系统是否已初始化
        if (httpMethod === 'GET' && requestPath.includes('/api/class/') && requestPath.includes('/homework/status')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            
            const classStore = await getStoreForClass(classId);
            const initialized = await isHomeworkInitialized(classStore);
            
            return handleResponse(200, {
                initialized,
                message: initialized ? '作业系统已初始化' : '作业系统未初始化'
            });
        }
        
        // GET /api/class/{id}/homework/required?date=YYYY-MM-DD
        // 今天要交哪些科目的作业（刷卡设备开机自检用）
        if (httpMethod === 'GET' && requestPath.includes('/api/class/') && requestPath.includes('/homework/required')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            if (!classId) {
                return handleResponse(401, { error: 'class not right', code: 'CLASS_NOT_RIGHT' });
            }

            const url = new URL(requestPath, 'http://localhost');
            const dateParam = url.searchParams.get('date') || '';
            const date = /^\d{4}-\d{2}-\d{2}$/.test(dateParam) ? dateParam : dateKey();
            if (!/^\d{4}-\d{2}-\d{2}$/.test(date)) {
                return handleResponse(400, { error: '无效的日期，应为 YYYY-MM-DD' });
            }

            const password = headers['x-password'];
            const passwordHash = headers['x-password-hash'];
            if (!password || !passwordHash) {
                return handleResponse(401, { error: '需要密码验证' });
            }

            const classStore = await getStoreForClass(classId);
            const storedHash = await classStore.get('password_hash');
            const classData = await classStore.get('data');
            if (!classData) {
                return handleResponse(401, { error: 'class not right', code: 'CLASS_NOT_RIGHT' });
            }
            if (storedHash && passwordHash !== storedHash) {
                return handleResponse(401, { error: '密码错误', code: 'BAD_PASSWORD' });
            }

            const meta = await getHomeworkMeta(classStore);
            const items = await getRequiredForDate(classStore, date);
            // 设备只认科目号：把项级清单压成科目并集返回，total 仍按项数算
            const required = Array.from(new Set(items.map(it => it[0]))).sort((a, b) => a - b);

            let submitted = 0;
            let itemsSubmitted = 0;
            if (items.length && meta) {
                try {
                    const result = await getHomeworkData(classStore, password);
                    if (result.exists) {
                        const typeSets = await loadTypeSets(classStore, meta, result.data[0] ? result.data[0].length : 0);
                        itemsSubmitted = countSubmittedTyped(result.data, meta, typeSets, date, items);
                        // 设备那边一格 = "某学生的某科"，按格子数报，跟它自己的 total 对得上
                        const lastDay = result.data[result.data.length - 1] || [];
                        for (const row of lastDay) {
                            for (const s of required) if (row[s] === 1) submitted++;
                        }
                    }
                } catch (e) {
                    // 数据解不开就当 0，不影响设备拿到应交科目
                }
            }

            return handleResponse(200, {
                class_id: classId,
                date,
                required,
                items,
                subjectNames: meta ? meta.subjectNames : {},
                types: meta ? (meta.types || {}) : {},
                studentCount: meta ? meta.studentCount : 0,
                submitted,
                total: required.length * (meta ? meta.studentCount : 0),
                itemsTotal: requiredTotal(meta, meta ? meta.studentCount : 0, items),
                itemsSubmitted
            });
        }

        // GET /api/class/{id}/homework/items?date=YYYY-MM-DD
        // 当天「每人每项」的已交矩阵。项级 UI 靠它精确置灰，不能只看科目位。
        if (httpMethod === 'GET' && requestPath.includes('/api/class/') && requestPath.includes('/homework/items')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            if (!classId) return handleResponse(401, { error: 'class not right', code: 'CLASS_NOT_RIGHT' });

            const url = new URL(requestPath, 'http://localhost');
            const dateParam = url.searchParams.get('date') || '';
            const date = /^\d{4}-\d{2}-\d{2}$/.test(dateParam) ? dateParam : dateKey();

            const password = headers['x-password'];
            const passwordHash = headers['x-password-hash'];
            if (!password || !passwordHash) return handleResponse(401, { error: '需要密码验证' });

            const classStore = await getStoreForClass(classId);
            const storedHash = await classStore.get('password_hash');
            const classData = await classStore.get('data');
            if (!classData) return handleResponse(401, { error: 'class not right', code: 'CLASS_NOT_RIGHT' });
            if (storedHash && passwordHash !== storedHash) {
                return handleResponse(401, { error: '密码错误', code: 'BAD_PASSWORD' });
            }

            const meta = await getHomeworkMeta(classStore);
            const items = await getRequiredForDate(classStore, date);
            let marks = {};
            if (items.length && meta) {
                try {
                    const result = await getHomeworkData(classStore, password);
                    if (result.exists) {
                        const typeSets = await loadTypeSets(classStore, meta, result.data[0] ? result.data[0].length : 0);
                        marks = itemMarksForDate(result.data, meta, typeSets, date, items);
                    }
                } catch (e) {
                    // 解不开就当全未交，别挡住界面
                }
            }

            return handleResponse(200, {
                class_id: classId,
                date,
                items,
                subjectNames: meta ? meta.subjectNames : {},
                types: meta ? (meta.types || {}) : {},
                studentCount: meta ? meta.studentCount : 0,
                marks
            });
        }

        // GET /api/class/{id}/homework
        // 获取班级所有作业数据
        if (httpMethod === 'GET' && requestPath.includes('/api/class/') && requestPath.includes('/homework') && 
            !requestPath.includes('/meta') && !requestPath.includes('/status') && !requestPath.includes('/student') &&
            !requestPath.includes('/required') && !requestPath.includes('/raw') &&
            !requestPath.includes('/items')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            
            const password = headers['x-password'];
            const passwordHash = headers['x-password-hash'];
            if (!password || !passwordHash) {
                return handleResponse(401, { error: '需要密码验证' });
            }
            const classStore = await getStoreForClass(classId);
            const storedHash = await classStore.get('password_hash');
            // storedHash 存在时必须匹配；不存在（历史班级）则由 data 解密兜底
            if (storedHash && passwordHash !== storedHash) {
                return handleResponse(401, { error: '密码错误' });
            }
            
            let result;
            try {
                result = await getHomeworkData(classStore, password);
            } catch (e) {
                if (e.message.includes('Unsupported state') || e.message.includes('数据格式错误')) {
                    return handleResponse(401, { error: '密码错误' });
                }
                throw e;
            }
            
            if (!result.exists) {
                return handleResponse(404, { error: '作业数据不存在' });
            }
            
            const { dateFrom, dateTo, totalDays } = require('./homework').getDateRange(result.data);
            
            return handleResponse(200, {
                data: result.data,
                dateFrom: dateFrom ? dateFrom.toISOString().split('T')[0] : null,
                dateTo: dateTo ? dateTo.toISOString().split('T')[0] : null,
                totalDays
            });
        }
        
        // GET /api/class/{id}/homework/raw
        // 获取原始二进制数据
        if (httpMethod === 'GET' && requestPath.includes('/api/class/') && requestPath.includes('/homework/raw') &&
            !requestPath.includes('/download')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            
            const classStore = await getStoreForClass(classId);
            const raw = await classStore.get('homework_data');
            
            if (!raw) {
                return handleResponse(404, { error: '作业数据不存在' });
            }
            
            const meta = await getHomeworkMeta(classStore);
            
            return handleResponse(200, {
                data: raw,
                meta: meta || null,
                encoding: 'base64',
                size: Buffer.from(raw, 'base64').length
            });
        }
        
        // DELETE /api/class/{id}/homework
        // 删除作业数据
        if (httpMethod === 'DELETE' && requestPath.includes('/api/class/') && requestPath.includes('/homework')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            
            const password = headers['x-password'];
            const passwordHash = headers['x-password-hash'];
            if (!password || !passwordHash) {
                return handleResponse(401, { error: '需要密码验证' });
            }
            
            const classStore = await getStoreForClass(classId);
            const storedHash = await classStore.get('password_hash');
            // storedHash 存在时必须匹配；不存在（历史班级）则由 data 解密兜底
            if (storedHash && passwordHash !== storedHash) {
                return handleResponse(401, { error: '密码错误' });
            }
            
            await classStore.delete('homework_data');
            await classStore.delete('homework_meta');
            
            return handleResponse(200, { message: '作业数据已删除' });
        }
        
        // GET /api/class/{id}/homework/student/{studentId}
        // 获取指定学生的作业数据
        if (httpMethod === 'GET' && requestPath.includes('/api/class/') && requestPath.includes('/homework/student/')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            
            const studentIdMatch = requestPath.match(/\/student\/(\d+)/);
            const studentId = studentIdMatch ? parseInt(studentIdMatch[1]) : -1;
            
            if (studentId <= 0) {
                return handleResponse(400, { error: '无效的学生ID' });
            }
            
            const url = new URL(requestPath, 'http://localhost');
            const targetDate = url.searchParams.get('date');
            
            const password = headers['x-password'];
            const passwordHash = headers['x-password-hash'];
            if (!password || !passwordHash) {
                return handleResponse(401, { error: '需要密码验证' });
            }
            const classStore = await getStoreForClass(classId);
            const storedHash = await classStore.get('password_hash');
            // storedHash 存在时必须匹配；不存在（历史班级）则由 data 解密兜底
            if (storedHash && passwordHash !== storedHash) {
                return handleResponse(401, { error: '密码错误' });
            }
            
            try {
                if (targetDate) {
                    const data = await getStudentHomework(classStore, studentId, targetDate, password);
                    if (data === null) {
                        return handleResponse(404, { error: '未找到数据' });
                    }
                    return handleResponse(200, { date: targetDate, studentId, homework: data });
                } else {
                    const result = await getHomeworkData(classStore, password);
                    if (!result.exists) {
                        return handleResponse(404, { error: '作业数据不存在' });
                    }
                    
                    const studentData = [];
                    const { dateFrom, totalDays } = require('./homework').getDateRange(result.data);
                    
                    for (let day = 0; day < result.data.length; day++) {
                        if (studentId < result.data[day].length) {
                            const currentDate = new Date(dateFrom);
                            currentDate.setDate(currentDate.getDate() + day);
                            studentData.push({
                                date: currentDate.toISOString().split('T')[0],
                                homework: result.data[day][studentId]
                            });
                        }
                    }
                    
                    return handleResponse(200, { studentId, data: studentData });
                }
            } catch (e) {
                if (e.message.includes('Unsupported state') || e.message.includes('数据格式错误')) {
                    return handleResponse(401, { error: '密码错误' });
                }
                throw e;
            }
        }
        
        // POST /api/class/{id}/homework/update
        // 更新某个学生的作业提交（支持 student_id 学号，或 uid 卡片原生 UID）
        if (httpMethod === 'POST' && requestPath.includes('/api/class/') && requestPath.includes('/homework/update')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            
            let payload;
            try {
                payload = JSON.parse(body || '{}');
            } catch (e) {
                return handleResponse(400, { error: '请求体不是合法 JSON' });
            }
            
            const { student_id, target_date, subject_id } = payload;
            // uid / uuid / card_uid 三个键名都认，方便刷卡设备直接传
            const rawUid = payload.uid !== undefined ? payload.uid
                : (payload.uuid !== undefined ? payload.uuid
                : (payload.card_uid !== undefined ? payload.card_uid : undefined));
            
            if (student_id === undefined && rawUid === undefined) {
                return handleResponse(400, { error: '缺少学生标识: 需要 student_id 或 uid' });
            }
            // 设备刷卡：只认卡，科目和日期都不看，服务端按「今天」自己找这一行下一个没交的项
            const isSwipe = student_id === undefined;
            if (!isSwipe && (!target_date || subject_id === undefined)) {
                return handleResponse(400, { error: '缺少必要参数: target_date, subject_id' });
            }
            
            const password = headers['x-password'];
            const passwordHash = headers['x-password-hash'];
            if (!password || !passwordHash) {
                return handleResponse(401, { error: '需要密码验证' });
            }
            
            const classStore = await getStoreForClass(classId);
            const storedHash = await classStore.get('password_hash');
            const classData = await classStore.get('data');
            // 班级不存在：直接 401，别让设备以为是自己网络的问题
            if (!classData) {
                return handleResponse(401, { error: 'class not right', code: 'CLASS_NOT_RIGHT' });
            }
            // storedHash 存在时必须匹配；不存在（历史班级）则由 data 解密兜底
            if (storedHash && passwordHash !== storedHash) {
                return handleResponse(401, { error: '密码错误', code: 'BAD_PASSWORD' });
            }
            
            try {
                // 用 uid 认人：把 UID 反查成学号
                let resolvedId = student_id;
                let cardHit = null;
                if (student_id === undefined) {
                    const meta = await getHomeworkMeta(classStore);
                    const store = await loadUuids(classStore, meta);
                    const bytes = parseUid(rawUid);
                    if (!bytes) {
                        return handleResponse(400, { error: '缺少或非法的 uid（1~7 字节）' });
                    }
                    cardHit = findUid(store, bytes);
                    if (!cardHit) {
                        return handleResponse(404, { error: '该 UID 尚未绑定学号', code: 'UID_NOT_BOUND' });
                    }
                    resolvedId = cardHit.sid;
                } else if (!Number.isInteger(Number(student_id)) || Number(student_id) <= 0) {
                    return handleResponse(400, { error: `无效的学生ID: ${student_id}` });
                }

                // 刷卡路径：卡本身绑死了「学号 + 科目 + 种类」，直接拿这一格去登记
                if (isSwipe) {
                    // 老卡只绑了学号（subject = -1），退回用请求里的科目、按整科记
                    const cardSubject = cardHit.subject >= 0 ? cardHit.subject
                        : (subject_id !== undefined ? Number(subject_id) : -1);
                    if (cardSubject < 0) {
                        return handleResponse(400, { error: '这张卡只绑了学号，没绑科目，请重新绑卡' });
                    }
                    const swipe = await submitSwipe(classStore, Number(resolvedId), cardSubject, cardHit.type, password);
                    if (swipe.noRequired) {
                        return handleResponse(409, {
                            error: '今天没有布置作业',
                            code: 'NO_HOMEWORK_TODAY',
                            target_date: swipe.date,
                            required: [],
                            items: []
                        });
                    }
                    if (swipe.notRequired) {
                        return handleResponse(409, {
                            error: '这一项今天不用交',
                            code: 'ITEM_NOT_REQUIRED',
                            target_date: swipe.date,
                            subject_id: cardSubject,
                            type_id: cardHit.type >= 0 ? cardHit.type : null,
                            required: Array.from(new Set(swipe.items.map(it => it[0]))).sort((a, b) => a - b),
                            items: swipe.items
                        });
                    }
                    return handleResponse(200, {
                        message: swipe.changed ? '更新成功' : '这一项之前就交过了',
                        student_id: Number(resolvedId),
                        target_date: swipe.date,
                        subject_id: cardSubject,
                        type_id: cardHit.type >= 0 ? cardHit.type : null,
                        changed: !!swipe.changed
                    });
                }

                const rawType = payload.type_id !== undefined ? payload.type_id
                    : (payload.homework_type !== undefined ? payload.homework_type : payload.type);
                const typeId = (rawType === undefined || rawType === null || rawType === '')
                    ? null : Number(rawType);
                if (typeId !== null && (!Number.isInteger(typeId) || typeId < 0)) {
                    return handleResponse(400, { error: '无效的作业种类' });
                }

                // 提交前先查「今天这一项作业要不要交」，不交就不写库（409）
                // 设备刷卡只上报科目（没有种类），按「该科目当天有布置就放行」处理，记为整科
                const required = await getRequiredForDate(classStore, target_date);
                const subjectId = Number(subject_id);
                const allowed = typeId === null
                    ? required.some(it => it[0] === subjectId)
                    : required.some(it => it[0] === subjectId && (it[1] === null || it[1] === typeId));
                if (!required.length || !allowed) {
                    return handleResponse(409, {
                        error: 'not needed to send',
                        code: 'SUBJECT_NOT_REQUIRED',
                        target_date: dateKey(target_date),
                        subject_id: subjectId,
                        required: Array.from(new Set(required.map(it => it[0]))).sort((a, b) => a - b),
                        items: required
                    });
                }

                const result = await updateHomework(classStore, Number(resolvedId), target_date, subject_id, password, typeId);
                if (result && result.saved) {
                    return handleResponse(200, {
                        message: '更新成功',
                        student_id: Number(resolvedId),
                        target_date,
                        subject_id: subjectId,
                        type_id: typeId,
                        typesDone: result.typesDone || [],
                        changed: !!result.changed      // false = 之前就已经交过了
                    });
                } else {
                    return handleResponse(500, { error: '保存失败' });
                }
            } catch (error) {
                if (error.message.includes('Unsupported state') || error.message.includes('数据格式错误')) {
                    return handleResponse(401, { error: '密码错误' });
                }
                return handleResponse(400, { error: error.message });
            }
        }
        
        // POST /api/class/{id}/homework/day
        // 添加一整天的作业数据
        if (httpMethod === 'POST' && requestPath.includes('/api/class/') && requestPath.includes('/homework/day')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            
            // required_items: 可选，[[科目,种类], ...]，种类 null = 整科；也兼容旧的 required_subjects（纯科目号）
            const { day_data, target_date, required_subjects, required_items } = JSON.parse(body);
            
            if (!day_data || !Array.isArray(day_data)) {
                return handleResponse(400, { error: '缺少必要参数: day_data' });
            }
            
            const password = headers['x-password'];
            const passwordHash = headers['x-password-hash'];
            if (!password || !passwordHash) {
                return handleResponse(401, { error: '需要密码验证' });
            }
            
            const classStore = await getStoreForClass(classId);
            const storedHash = await classStore.get('password_hash');
            // storedHash 存在时必须匹配；不存在（历史班级）则由 data 解密兜底
            if (storedHash && passwordHash !== storedHash) {
                return handleResponse(401, { error: '密码错误' });
            }
            
            try {
                const result = await addDayData(classStore, day_data, target_date, password);
                let items = null;
                // 前端传的是 "YYYY-MM-DD" 字符串；原来这里直接 toISOString()，
                // 字符串没有这个方法 -> 数据其实写进去了，响应却 400，网页提示「布置失败」。
                const targetDate = target_date || new Date();
                const targetDateStr = /^\d{4}-\d{2}-\d{2}$/.test(String(targetDate))
                    ? String(targetDate)
                    : dateKey(targetDate instanceof Date ? targetDate : new Date());
                if (result) {
                    if (required_items !== undefined || required_subjects !== undefined) {
                        const raw = required_items !== undefined ? required_items : required_subjects;
                        items = await setRequiredForDate(classStore, targetDate, raw);
                        // 布置 = 这些项记为未交，种类位也要清，否则上一轮的提交会残留
                        try {
                            const meta = await getHomeworkMeta(classStore);
                            await resetTypeBitsForDate(classStore, meta, targetDate, items,
                                meta ? meta.studentCount : 0);
                        } catch (e) { /* 位图清不动不影响布置结果 */ }
                    }
                    const finalItems = items || await getRequiredForDate(classStore, targetDate);
                    return handleResponse(200, {
                        message: '添加成功',
                        target_date: targetDateStr,
                        required: Array.from(new Set(finalItems.map(it => it[0]))).sort((a, b) => a - b),
                        items: finalItems
                    });
                } else {
                    return handleResponse(500, { error: '保存失败' });
                }
            } catch (error) {
                if (error.message.includes('Unsupported state') || error.message.includes('数据格式错误')) {
                    return handleResponse(401, { error: '密码错误' });
                }
                return handleResponse(400, { error: error.message });
            }
        }
        
        // ============================================
        // 学生历程接口（AES-256-GCM 加密 · 只可追加）
        // 无删除/覆盖接口，数据只在追加时增长
        // 全部接口与主数据/作业同一套鉴权：x-password + x-password-hash
        // ============================================

        // GET /api/class/{id}/journal-status?ids=1,2,3
        // 探测存储形态，网页端据此判断是否需要把旧版明文迁移成密文
        if (httpMethod === 'GET' && requestPath.includes('/api/class/') && requestPath.includes('/journal-status')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            if (!classId) {
                return handleResponse(400, { error: '缺少班级 ID' });
            }

            const classStore = await getStoreForClass(classId);
            const auth = await requireClassPassword(classStore, headers);
            if (!auth.ok) {
                return handleResponse(auth.status, { error: auth.error });
            }

            const url = new URL(requestPath, 'http://localhost');
            const ids = (url.searchParams.get('ids') || '').split(',').map(s => s.trim()).filter(Boolean);
            if (ids.length > 500) {
                return handleResponse(400, { error: '一次最多检查 500 名学生' });
            }

            const stat = await inspectJournals(classStore, ids);
            return handleResponse(200, stat);
        }

        // POST /api/class/{id}/journal-migrate
        // 把旧版明文历程原地改写成密文 —— 旧明文不保留，幂等
        if (httpMethod === 'POST' && requestPath.includes('/api/class/') && requestPath.includes('/journal-migrate')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            if (!classId) {
                return handleResponse(400, { error: '缺少班级 ID' });
            }

            const classStore = await getStoreForClass(classId);
            const auth = await requireClassPassword(classStore, headers);
            if (!auth.ok) {
                return handleResponse(auth.status, { error: auth.error });
            }

            let payload = {};
            try { payload = JSON.parse(body || '{}'); } catch (e) { payload = {}; }
            const ids = Array.isArray(payload.ids) ? payload.ids : [];
            if (ids.length > 500) {
                return handleResponse(400, { error: '一次最多迁移 500 名学生' });
            }

            try {
                const result = await migrateJournals(classStore, ids, auth.password);
                return handleResponse(200, result);
            } catch (e) {
                return handleResponse(401, { error: e.message });
            }
        }

        // GET /api/class/{id}/journal/{studentId}
        // 读取某个学生的历程全文
        if (httpMethod === 'GET' && requestPath.includes('/api/class/') && requestPath.includes('/journal/')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            if (!classId) {
                return handleResponse(400, { error: '缺少班级 ID' });
            }

            const sidMatch = requestPath.match(/\/journal\/([A-Za-z0-9_-]+)/);
            const studentId = normalizeStudentId(sidMatch ? sidMatch[1] : null);
            if (!studentId) {
                return handleResponse(400, { error: '无效的学号' });
            }

            const classStore = await getStoreForClass(classId);
            const auth = await requireClassPassword(classStore, headers);
            if (!auth.ok) {
                return handleResponse(auth.status, { error: auth.error });
            }

            let text;
            try {
                text = await getJournal(classStore, studentId, auth.password);
            } catch (e) {
                return handleResponse(401, { error: e.message });
            }

            return handleResponse(200, {
                student_id: studentId,
                journal: text,
                length: text.length
            });
        }

        // GET /api/class/{id}/journals?ids=1,2,3
        // 批量读取多个学生的历程（管理员查看班级用）
        if (httpMethod === 'GET' && requestPath.includes('/api/class/') && requestPath.includes('/journals')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            if (!classId) {
                return handleResponse(400, { error: '缺少班级 ID' });
            }

            const url = new URL(requestPath, 'http://localhost');
            const idsParam = url.searchParams.get('ids') || '';
            const ids = idsParam.split(',').map(s => s.trim()).filter(Boolean);

            if (ids.length > 200) {
                return handleResponse(400, { error: '一次最多查询 200 名学生' });
            }

            const classStore = await getStoreForClass(classId);
            const auth = await requireClassPassword(classStore, headers);
            if (!auth.ok) {
                return handleResponse(auth.status, { error: auth.error });
            }

            let journals;
            try {
                journals = await getJournals(classStore, ids, auth.password);
            } catch (e) {
                return handleResponse(401, { error: e.message });
            }

            const result = {};
            Object.entries(journals).forEach(([sid, text]) => {
                result[sid] = { journal: text, length: text.length };
            });

            return handleResponse(200, { journals: result });
        }

        // POST /api/class/{id}/journal
        // 追加一段历程文本 —— 唯一的写入口，绝不覆盖、绝不删除
        if (httpMethod === 'POST' && requestPath.includes('/api/class/') && requestPath.includes('/journal')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            if (!classId) {
                return handleResponse(400, { error: '缺少班级 ID' });
            }

            const payload = JSON.parse(body || '{}');
            const studentId = normalizeStudentId(payload.student_id);
            if (!studentId) {
                return handleResponse(400, { error: '缺少或非法的 student_id' });
            }

            const content = payload.content;
            if (typeof content !== 'string' || content.trim() === '') {
                return handleResponse(400, { error: 'content 不能为空' });
            }

            const classStore = await getStoreForClass(classId);
            const auth = await requireClassPassword(classStore, headers);
            if (!auth.ok) {
                return handleResponse(auth.status, { error: auth.error });
            }

            try {
                const result = await appendJournal(classStore, studentId, content, {
                    operator: payload.operator || '',
                    operator_role: payload.operator_role || '',
                    operator_name: payload.operator_name || ''
                }, auth.password);

                return handleResponse(200, {
                    message: '已追加',
                    student_id: studentId,
                    appended: result.appended,
                    journal: result.journal,
                    length: result.length
                });
            } catch (e) {
                return handleResponse(401, { error: e.message });
            }
        }

        // GET /api/class/{id}/journal-export?ids=1,2,3&format=txt
        // 导出全班历程为一个纯文本文件
        if (httpMethod === 'GET' && requestPath.includes('/api/class/') && requestPath.includes('/journal-export')) {
            const classIdMatch = requestPath.match(/class_\d+/);
            const classId = classIdMatch ? classIdMatch[0] : '';
            if (!classId) {
                return handleResponse(400, { error: '缺少班级 ID' });
            }

            const url = new URL(requestPath, 'http://localhost');
            const idsParam = url.searchParams.get('ids') || '';
            const ids = idsParam.split(',').map(s => s.trim()).filter(Boolean);
            const namesParam = url.searchParams.get('names') || '';
            const names = namesParam.split(',');

            const students = ids.map((id, i) => ({ id, name: names[i] || '' }));

            const classStore = await getStoreForClass(classId);
            const auth = await requireClassPassword(classStore, headers);
            if (!auth.ok) {
                return handleResponse(auth.status, { error: auth.error });
            }

            let result;
            try {
                result = await exportJournals(classStore, students, auth.password);
            } catch (e) {
                return handleResponse(401, { error: e.message });
            }

            const stamp = new Date().toISOString().split('T')[0];
            return {
                statusCode: 200,
                headers: {
                    'Content-Type': 'text/plain; charset=utf-8',
                    'Content-Disposition': `attachment; filename="journals_${stamp}.txt"`,
                    ...corsHeaders
                },
                body: result.text || ''
            };
        }

        console.log('Error: requests invalid');
        return handleResponse(404, { error: 'Not Found', 'path': requestPath });
        
    } catch (error) {
        console.error('Error:', error);
        return handleResponse(500, { error: '服务器内部错误: ' + error.message, 'path': requestPath });
    }
};
