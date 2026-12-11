// ========================================
// OpenStu v0.46.1
// Author: github@qibaoseven, bilibili@七宝-Seven
// ========================================
// Homework 子系统 - 基于位压缩存储
// ========================================
const { createHmac, randomBytes, createCipheriv, createDecipheriv } = require('crypto');

// 与 api.js 同款的 AES-256-GCM 加密
const ALGORITHM = 'aes-256-gcm';
const HW_MAGIC = 'HWSF';

function deriveKey(password) {
    return createHmac('sha256', password).digest();
}

// 加密二进制数据，使用魔数(HW_MAGIC)内嵌用于完整性验证，不加 JSON 前缀
function encryptBlob(buffer, password) {
    const key = deriveKey(password);
    const iv = randomBytes(12);
    const cipher = createCipheriv(ALGORITHM, key, iv);

    const payload = Buffer.concat([Buffer.from(HW_MAGIC), buffer]);
    const encrypted = Buffer.concat([cipher.update(payload), cipher.final()]);
    const authTag = cipher.getAuthTag();

    const result = Buffer.concat([iv, authTag, encrypted]);
    return result.toString('base64');
}

// 解密二进制数据，返回原始 buffer；校验魔数与 GCM 认证
function decryptBlob(encoded, password) {
    const key = deriveKey(password);
    const buffer = Buffer.from(encoded, 'base64');

    const iv = buffer.subarray(0, 12);
    const authTag = buffer.subarray(12, 28);
    const encrypted = buffer.subarray(28);

    const decipher = createDecipheriv(ALGORITHM, key, iv);
    decipher.setAuthTag(authTag);
    const decrypted = Buffer.concat([decipher.update(encrypted), decipher.final()]);

    // 校验魔数，确保解密成功且数据格式正确
    if (decrypted.length < HW_MAGIC.length || decrypted.subarray(0, HW_MAGIC.length).toString() !== HW_MAGIC) {
        throw new Error('数据格式错误');
    }

    return decrypted.subarray(HW_MAGIC.length);
}

/**
 * 将字节数组转换为位数组(从高位到低位)
 */
function toBitarray(bytes) {
    const bits = [];
    for (const byte of bytes) {
        for (let i = 7; i >= 0; i--) {
            bits.push((byte >> i) & 1);
        }
    }
    return bits;
}

/**
 * 将位数组转换回字节数组
 */
function fromBitarray(bits) {
    const result = [];
    for (let i = 0; i < bits.length; i += 8) {
        let byte = 0;
        for (let j = 0; j < 8; j++) {
            if (i + j < bits.length) {
                byte = (byte << 1) | bits[i + j];
            }
        }
        result.push(byte);
    }
    return Buffer.from(result);
}

/**
 * 加载班级作业数据
 * @param {Object} classStore 存储桶实例
 * @param {string} password 班级密码（解密必需）
 */
/**
 * 加载班级作业数据（必须是加密格式）。
 * 数据不存在时返回 null；数据存在但密码错误 / 格式非法时抛出错误。
 * @param {Object} classStore 存储桶实例
 * @param {string} password 班级密码（解密必需）
 */
async function loadHomeworkData(classStore, password) {
    if (!password) {
        throw new Error('读取作业数据需要密码');
    }
    const raw = await classStore.get('homework_data');
    if (!raw) return null;

    // 解密（解密失败或魔数校验不通过会抛错，向上传播以拒绝错误密码）
    const buffer = decryptBlob(raw, password);
    let offset = 0;
    
    // 读取头部
    const magic = buffer.subarray(offset, offset + 4).toString();
    offset += 4;
    if (magic !== 'HWSF') {
        throw new Error('无效的数据格式');
    }
    
    const students = buffer.readUInt16LE(offset);
    offset += 2;
    
    const daysSince1970 = buffer.readUInt32LE(offset);
    offset += 4;
    const dateFrom = new Date(1970, 0, 1);
    dateFrom.setDate(dateFrom.getDate() + daysSince1970);
    
    const subjects = buffer.readUInt8(offset);
    offset += 1;
    
    // 读取数据部分
    const dataBytes = buffer.subarray(offset);
    const bitList = toBitarray(dataBytes);
    
    // 实际学生数量 = 读取的学生数 + 1(0号机器人)
    const actualStudents = students + 1;
    
    // 计算总天数
    const today = new Date();
    today.setHours(0, 0, 0, 0);
    const totalDays = Math.floor((today - dateFrom) / (24 * 60 * 60 * 1000)) + 1;
    
    // 每个学生每天的作业数据占 subjects 个 bit
    const bitsPerDay = subjects * actualStudents;
    
    // 三维列表:[天数][学生ID][科目]
    const homeworkData = [];
    
    for (let dayOffset = 0; dayOffset < totalDays; dayOffset++) {
        const startBit = dayOffset * bitsPerDay;
        const endBit = startBit + bitsPerDay;
        
        if (endBit > bitList.length) break;
        
        const dayStudents = [];
        for (let studentIdx = 0; studentIdx < actualStudents; studentIdx++) {
            const studentStart = startBit + studentIdx * subjects;
            const studentHomework = bitList.slice(studentStart, studentStart + subjects);
            dayStudents.push(studentHomework);
        }
        homeworkData.push(dayStudents);
    }
    
    return homeworkData;
}

/**
 * 保存班级作业数据
 * @param {Object} classStore 存储桶实例
 * @param {Array} homeworkData 三维作业数据
 * @param {string} password 班级密码（用于加密）
 */
async function saveHomeworkData(classStore, homeworkData, password = null) {
    try {
        if (!homeworkData || homeworkData.length === 0) {
            throw new Error('没有数据可保存');
        }
        if (!password) {
            throw new Error('保存作业数据需要密码');
        }
        
        // 从三维列表获取参数
        const totalDays = homeworkData.length;
        const actualStudents = homeworkData[0].length;
        const students = actualStudents - 1; // 减去0号机器人
        const subjects = homeworkData[0][0].length;
        
        // 计算起始日期(从今天往前推 totalDays - 1 天)
        const today = new Date();
        today.setHours(0, 0, 0, 0);
        const dateFrom = new Date(today);
        dateFrom.setDate(dateFrom.getDate() - (totalDays - 1));
        const daysSince1970 = Math.floor((dateFrom - new Date(1970, 0, 1)) / (24 * 60 * 60 * 1000));
        
        // 将三维列表转换为位列表
        const bitList = [];
        for (let day = 0; day < totalDays; day++) {
            for (let student = 0; student < actualStudents; student++) {
                bitList.push(...homeworkData[day][student]);
            }
        }
        
        // 补齐到8的倍数
        while (bitList.length % 8 !== 0) {
            bitList.push(0);
        }
        
        // 转换为字节
        const dataBytes = fromBitarray(bitList);
        
        // 构建完整数据
        const headerSize = 4 + 2 + 4 + 1; // HWSF + students + date + subjects
        const totalSize = headerSize + dataBytes.length;
        const buffer = Buffer.alloc(totalSize);
        let offset = 0;
        
        // 写入头部
        buffer.write('HWSF', offset, 4);
        offset += 4;
        buffer.writeUInt16LE(students, offset);
        offset += 2;
        buffer.writeUInt32LE(daysSince1970, offset);
        offset += 4;
        buffer.writeUInt8(subjects, offset);
        offset += 1;
        
        // 写入数据
        dataBytes.copy(buffer, offset);
        
        // 加密后保存到存储桶(base64编码)
        const encrypted = encryptBlob(buffer, password);
        await classStore.set('homework_data', encrypted);
        
        return true;
    } catch (error) {
        console.error('保存作业数据失败:', error);
        return false;
    }
}

/**
 * 获取当前数据的日期范围
 */
function getDateRange(homeworkData) {
    if (!homeworkData || homeworkData.length === 0) {
        return { dateFrom: null, dateTo: null, totalDays: 0 };
    }
    
    const today = new Date();
    today.setHours(0, 0, 0, 0);
    const totalDays = homeworkData.length;
    const dateFrom = new Date(today);
    dateFrom.setDate(dateFrom.getDate() - (totalDays - 1));
    
    return { dateFrom, dateTo: today, totalDays };
}

/**
 * 初始化班级作业系统
 */
async function initHomeworkSystem(classStore, config, password = null) {
    const { studentCount, subjectCount, subjectNames, startDate = null } = config;
    if (!password) {
        throw new Error('初始化作业系统需要密码');
    }
    
    // 参数验证
    if (studentCount === undefined || studentCount < 1) {
        throw new Error('学生数量必须大于0');
    }
    if (subjectCount === undefined || subjectCount < 1) {
        throw new Error('学科数量必须大于0');
    }
    if (!subjectNames || typeof subjectNames !== 'object') {
        throw new Error('请提供学科名称映射');
    }
    
    // 验证学科名称是否完整
    const nameKeys = Object.keys(subjectNames).map(Number).sort();
    const expectedKeys = Array.from({ length: subjectCount }, (_, i) => i);
    if (JSON.stringify(nameKeys) !== JSON.stringify(expectedKeys)) {
        throw new Error(`学科名称映射不完整,需要包含 0 到 ${subjectCount - 1} 的所有学科`);
    }
    
    // 检查是否有空名称
    for (let i = 0; i < subjectCount; i++) {
        if (!subjectNames[i] || subjectNames[i].trim() === '') {
            throw new Error(`学科 ${i} 的名称不能为空`);
        }
    }
    
    // 检查是否已存在数据
    const existing = await classStore.get('homework_meta');
    if (existing) {
        throw new Error('该班级已初始化作业系统,如需重新初始化请先删除数据');
    }
    
    // 计算起始日期
    const today = new Date();
    today.setHours(0, 0, 0, 0);
    const start = startDate ? new Date(startDate) : today;
    start.setHours(0, 0, 0, 0);
    
    // 实际学生数 = 学生数量 + 1(0号机器人)
    const actualStudents = studentCount + 1;
    
    // 创建第一天数据(全0)
    const firstDay = Array(actualStudents).fill(null).map(() => Array(subjectCount).fill(0));
    const homeworkData = [firstDay];
    
    // 保存作业数据
    const saveResult = await saveHomeworkData(classStore, homeworkData, password);
    if (!saveResult) {
        throw new Error('保存作业数据失败');
    }
    
    // 作业种类（可选）：{ "0": ["练习与测试", "试卷"] }；空数组视为没配
    const types = {};
    const rawTypes = (config && config.types) || {};
    if (rawTypes && typeof rawTypes === 'object') {
        Object.keys(rawTypes).forEach(key => {
            const idx = Number(key);
            if (!Number.isInteger(idx) || idx < 0 || idx >= subjectCount) return;
            const value = rawTypes[key];
            if (!Array.isArray(value)) return;
            const names = [];
            value.forEach(item => {
                const text = String(item == null ? '' : item).trim();
                if (text && !names.includes(text)) names.push(text);
            });
            if (names.length) types[String(idx)] = names;
        });
    }

    // 保存元数据(学科名称等)
    const meta = {
        studentCount,
        subjectCount,
        subjectNames,
        types,
        initializedAt: new Date().toISOString(),
        startDate: start.toISOString().split('T')[0]
    };
    await classStore.set('homework_meta', JSON.stringify(meta));
    await classStore.set('homework_types', '{}');

    return {
        success: true,
        message: '作业系统初始化成功',
        meta: {
            studentCount,
            subjectCount,
            subjectNames,
            types,
            actualStudents,
            startDate: start.toISOString().split('T')[0]
        }
    };
}

/**
 * 获取作业系统元数据
 */
async function getHomeworkMeta(classStore) {
    const metaRaw = await classStore.get('homework_meta');
    if (!metaRaw) return null;
    return JSON.parse(metaRaw);
}

/**
 * 检查作业系统是否已初始化
 */
async function isHomeworkInitialized(classStore) {
    const meta = await getHomeworkMeta(classStore);
    return meta !== null;
}

/**
 * 更新某个学生在某天某学科的作业提交情况
 */
async function updateHomework(classStore, studentId, targetDate, subjectId, password = null, typeId = null) {
    if (!password) {
        throw new Error('更新作业需要密码');
    }
    // 加载现有数据
    let homeworkData = await loadHomeworkData(classStore, password);
    if (!homeworkData) {
        // 如果数据不存在,创建新的数据结构:默认从今天开始,1个学生,1个学科
        homeworkData = [[[0], [0]]]; // 0号机器人 + 1号学生
    }
    
    // 获取当前数据参数
    let actualStudents = homeworkData[0].length;
    let subjects = homeworkData[0][0].length;
    let totalDays = homeworkData.length;
    
    // 计算当前数据的起始日期
    const today = new Date();
    today.setHours(0, 0, 0, 0);
    const dateFrom = new Date(today);
    dateFrom.setDate(dateFrom.getDate() - (totalDays - 1));
    
    // 计算目标日期的索引
    const targetDateObj = new Date(targetDate);
    targetDateObj.setHours(0, 0, 0, 0);
    let dayIndex = Math.floor((targetDateObj - dateFrom) / (24 * 60 * 60 * 1000));
    
    // 如果目标日期在数据范围之外,需要扩展
    if (dayIndex < 0) {
        // 目标日期在起始日期之前,在前面插入天数
        const daysToAdd = -dayIndex;
        for (let i = 0; i < daysToAdd; i++) {
            const newDay = Array(actualStudents).fill(null).map(() => Array(subjects).fill(0));
            homeworkData.unshift(newDay);
        }
        dayIndex = 0;
    } else if (dayIndex >= totalDays) {
        // 目标日期在最后一天之后,需要在后面追加天数
        const daysToAdd = dayIndex - totalDays + 1;
        for (let i = 0; i < daysToAdd; i++) {
            const newDay = Array(actualStudents).fill(null).map(() => Array(subjects).fill(0));
            homeworkData.push(newDay);
        }
        dayIndex = totalDays;
    }
    
    // 更新实际学生数和学科数(可能已变化)
    actualStudents = homeworkData[0].length;
    subjects = homeworkData[0][0].length;
    
    // 检查学生ID是否有效(应该大于0,小于实际学生数)
    if (studentId <= 0 || studentId >= actualStudents) {
        throw new Error(`无效的学生ID: ${studentId}`);
    }
    
    // 检查学科ID是否有效
    if (subjectId < 0 || subjectId >= subjects) {
        throw new Error(`无效的学科ID: ${subjectId}`);
    }
    
    // 更新数据
    // changed 用来告诉刷卡设备「这条是不是真的从 0 变 1」，
    // 重复刷同一张卡就不会把进度重复 +1。
    const wasSet = homeworkData[dayIndex][studentId][subjectId] === 1;
    const meta = (await getHomeworkMeta(classStore)) || {};
    const subjectTypes = typesOf(meta, subjectId);
    const typeSets = await loadTypeSets(classStore, meta, actualStudents);
    const dkey = dateKey(targetDateObj);
    let changed = !wasSet;
    let typesDone = [];

    if (subjectTypes.length === 0) {
        homeworkData[dayIndex][studentId][subjectId] = 1;
    } else {
        const before = typeSetFor(typeSets, dkey, studentId, subjectId);
        const picked = (typeId === null || typeId === undefined)
            ? subjectTypes.map((_, i) => i)
            : [Number(typeId)];
        if (picked.some(i => !Number.isInteger(i) || i < 0 || i >= subjectTypes.length)) {
            throw new Error('作业种类超出范围');
        }
        typeMark(typeSets, dkey, studentId, subjectId, picked);
        const after = typeSetFor(typeSets, dkey, studentId, subjectId);
        changed = after.length > before.length || !wasSet;
        const allDone = subjectTypes.every((_, i) => after.includes(i));
        homeworkData[dayIndex][studentId][subjectId] = allDone ? 1 : 0;
        typesDone = after;
    }

    // 保存数据
    const saved = await saveHomeworkData(classStore, homeworkData, password);
    if (typeSets.stride > 0) await saveTypeSets(classStore, typeSets);   // 没有种类时不动已有位图
    return { saved: !!saved, changed, typesDone };
}

/**
 * 添加一整天的数据
 */
async function addDayData(classStore, dayData, targetDate = null, password = null) {
    if (!password) {
        throw new Error('添加作业数据需要密码');
    }
    if (targetDate === null) {
        targetDate = new Date();
    }
    
    // 加载现有数据
    let homeworkData = await loadHomeworkData(classStore, password);
    if (!homeworkData) {
        homeworkData = [];
    }
    
    // 检查数据格式
    if (!Array.isArray(dayData) || dayData.length === 0) {
        throw new Error('无效的数据格式');
    }
    
    const actualStudents = dayData.length;
    const subjects = dayData[0].length;
    
    // 检查所有学生数据长度是否一致
    for (const student of dayData) {
        if (!Array.isArray(student) || student.length !== subjects) {
            throw new Error('学生数据长度不一致');
        }
    }
    
    // 如果已有数据,需要保持学生数量和学科数量一致
    if (homeworkData.length > 0) {
        const existingStudents = homeworkData[0].length;
        const existingSubjects = homeworkData[0][0].length;
        
        if (existingStudents !== actualStudents) {
            throw new Error(`学生数量不匹配: 现有 ${existingStudents}, 新数据 ${actualStudents}`);
        }
        if (existingSubjects !== subjects) {
            throw new Error(`学科数量不匹配: 现有 ${existingSubjects}, 新数据 ${subjects}`);
        }
        
        // 计算当前数据的起始日期
        const today = new Date();
        today.setHours(0, 0, 0, 0);
        const totalDays = homeworkData.length;
        const dateFrom = new Date(today);
        dateFrom.setDate(dateFrom.getDate() - (totalDays - 1));
        
        // 计算目标日期的索引
        const targetDateObj = new Date(targetDate);
        targetDateObj.setHours(0, 0, 0, 0);
        let dayIndex = Math.floor((targetDateObj - dateFrom) / (24 * 60 * 60 * 1000));
        
        // 如果目标日期在数据范围之外,需要扩展
        if (dayIndex < 0) {
            const daysToAdd = -dayIndex;
            for (let i = 0; i < daysToAdd; i++) {
                const newDay = Array(actualStudents).fill(null).map(() => Array(subjects).fill(0));
                homeworkData.unshift(newDay);
            }
            dayIndex = 0;
        } else if (dayIndex >= totalDays) {
            const daysToAdd = dayIndex - totalDays + 1;
            for (let i = 0; i < daysToAdd; i++) {
                const newDay = Array(actualStudents).fill(null).map(() => Array(subjects).fill(0));
                homeworkData.push(newDay);
            }
            dayIndex = totalDays;
        }
        
        // 替换对应日期的数据
        homeworkData[dayIndex] = dayData;
    } else {
        // 如果没有现有数据,直接添加
        homeworkData.push(dayData);
    }
    
    // 保存数据
    return await saveHomeworkData(classStore, homeworkData, password);
}

/**
 * 获取作业数据(用于查询)
 * @param {Object} classStore 存储桶实例
 * @param {string} password 班级密码（用于解密）
 */
async function getHomeworkData(classStore, password = null) {
    const data = await loadHomeworkData(classStore, password);
    if (!data) {
        return { exists: false, data: null };
    }
    return { exists: true, data };
}

/**
 * 获取指定学生在某天的作业状态
 */
async function getStudentHomework(classStore, studentId, targetDate, password = null) {
    const homeworkData = await loadHomeworkData(classStore, password);
    if (!homeworkData) {
        return null;
    }
    
    // 计算日期索引
    const today = new Date();
    today.setHours(0, 0, 0, 0);
    const totalDays = homeworkData.length;
    const dateFrom = new Date(today);
    dateFrom.setDate(dateFrom.getDate() - (totalDays - 1));
    
    const targetDateObj = new Date(targetDate);
    targetDateObj.setHours(0, 0, 0, 0);
    const dayIndex = Math.floor((targetDateObj - dateFrom) / (24 * 60 * 60 * 1000));
    
    if (dayIndex < 0 || dayIndex >= totalDays) {
        return null;
    }
    
    if (studentId < 0 || studentId >= homeworkData[dayIndex].length) {
        return null;
    }
    
    return homeworkData[dayIndex][studentId];
}

// ============================================
// 每日应交科目（required subjects）
// --------------------------------------------
// 原数据模型里 1 bit 只有 0/1，"没布置" 和 "没交" 都是 0，没法区分。
// 这里单独存一份明文小 JSON：{ "YYYY-MM-DD": [subjectId, ...] }，
// 放在班级桶的 homework_required 键上，由「布置作业」写入。
// ============================================
const REQUIRED_KEY = 'homework_required';

// 'YYYY-MM-DD' 直接返回；Date 取其本地日期；避免 new Date('2026-11-24') 被当成 UTC
function parseLocalDate(value) {
    if (typeof value === 'string' && /^\d{4}-\d{2}-\d{2}$/.test(value)) {
        const parts = value.split('-').map(Number);
        return new Date(parts[0], parts[1] - 1, parts[2]);
    }
    const d = new Date(value);
    d.setHours(0, 0, 0, 0);
    return d;
}

function dateKey(value = new Date()) {
    const d = parseLocalDate(value);
    return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`;
}

async function getRequiredMap(classStore) {
    const raw = await classStore.get(REQUIRED_KEY);
    if (!raw) return {};
    try {
        const parsed = JSON.parse(raw);
        return parsed && typeof parsed === 'object' ? parsed : {};
    } catch (e) {
        return {};
    }
}

async function getRequiredForDate(classStore, date) {
    const map = await getRequiredMap(classStore);
    const list = map[dateKey(date)];
    return Array.isArray(list)
        ? list.map(Number).filter(n => Number.isInteger(n) && n >= 0)
        : [];
}

async function setRequiredForDate(classStore, date, subjects) {
    const key = dateKey(date);
    const map = await getRequiredMap(classStore);
    const list = Array.isArray(subjects)
        ? subjects.map(Number).filter(n => Number.isInteger(n) && n >= 0)
        : [];

    if (list.length) {
        map[key] = Array.from(new Set(list)).sort((a, b) => a - b);
    } else {
        delete map[key];                  // 传空数组 = 当天没有要交的科目
    }
    await classStore.set(REQUIRED_KEY, JSON.stringify(map));
    return map[key] || [];
}

// 统计某天「应交科目」中已提交的条数（学生 1..N，跳过 0 号哨兵）
function countSubmittedForDate(homeworkData, date, required) {
    const requiredList = Array.isArray(required) ? required : [];
    if (!homeworkData || !requiredList.length) return 0;

    const { dateFrom, totalDays } = getDateRange(homeworkData);
    if (!dateFrom || !totalDays) return 0;

    const dayIndex = Math.floor((parseLocalDate(date) - dateFrom) / (24 * 60 * 60 * 1000));
    if (dayIndex < 0 || dayIndex >= totalDays) return 0;

    const day = homeworkData[dayIndex] || [];
    let count = 0;
    for (let sid = 1; sid < day.length; ++sid) {
        const row = day[sid] || [];
        for (const subject of requiredList) {
            if (row[subject] === 1) ++count;
        }
    }
    return count;
}

// ========================================
// 作业种类（第四维）：分科定宽位图
// ----------------------------------------
// 主数据仍是 [天][学生][学科] 一 bit，老班级照旧能读。
// 种类从「JSON 数组」改成「每天一块位图 Buffer」，按学科分宽：
//   widths[s] = ceil(该科种类数 / 8)      // 6 种 = 1 字节，9 种 = 2 字节
//   prefix[s] = sum(widths[0..s-1])
//   stride    = sum(widths)               // 每个学生一条，占 stride 字节
//   偏移 = sid * stride + prefix[subject]
//   格内第 i 种 = bit (i & 7)，落在 byte (i >> 3)
//
// 存储形态（键 homework_types，明文 JSON）：
//   { "__v": 2, "__w": [1,2,0,0], "__n": [6,9,0,0], "__s": 52,
//     "days": { "2026-11-27": "<base64 位图>" } }
// 兼容旧格式 { "2026-11-27": { "23": { "0": [0,2] } } }，读取时自动转换。
// 学科 bit = 该科所有种类交齐才置 1。
// ========================================
const TYPE_STORE_KEY = 'homework_types';
const TYPE_STORE_VERSION = 2;

function typesOf(meta, subjectId) {
    if (!meta || typeof meta !== 'object') return [];
    const raw = meta.types || {};
    if (!raw || typeof raw !== 'object') return [];
    const value = raw[String(subjectId)];
    if (!Array.isArray(value)) return [];
    return value.map(v => String(v)).filter(v => v.trim() !== '');
}

// 按 meta 推算每科宽度与真实种类数；没有种类的科宽 0，整段不吃空间
function typeWidthsFromMeta(meta, subjectCount) {
    const widths = [];
    const counts = [];
    const n = Math.max(Number(subjectCount) || 0, 0);
    for (let s = 0; s < n; s++) {
        const c = typesOf(meta, s).length;
        counts.push(c);
        widths.push(c === 0 ? 0 : Math.ceil(c / 8));
    }
    return { widths, counts };
}

function typeLayout(widths) {
    const prefix = [0];
    for (let i = 1; i < widths.length; i++) prefix[i] = prefix[i - 1] + widths[i - 1];
    const stride = widths.reduce((a, b) => a + b, 0);
    return { prefix, stride };
}

function emptyTypeStore(widths = [], counts = [], students = 0) {
    const { prefix, stride } = typeLayout(widths);
    return {
        version: TYPE_STORE_VERSION,
        widths, counts, prefix, stride,
        students: Math.max(Number(students) || 0, 0),
        days: new Map()
    };
}

// 宽度或学生数变了就把旧位图重排到新布局；完全一致则直接复用
function repackTypeStore(src, dst) {
    if (!src || !src.stride) return dst;
    const sameW = src.widths.length === dst.widths.length
        && src.widths.every((w, i) => w === dst.widths[i]);
    if (sameW && src.students === dst.students) {
        dst.days = src.days;
        return dst;
    }
    const rows = Math.min(src.students, dst.students);
    src.days.forEach((buf, dkey) => {
        const out = Buffer.alloc(dst.students * dst.stride);
        for (let sid = 0; sid < rows; sid++) {
            const subj = Math.min(src.widths.length, dst.widths.length);
            for (let s = 0; s < subj; s++) {
                const w = Math.min(src.widths[s] || 0, dst.widths[s] || 0);
                if (!w) continue;
                const from = sid * src.stride + src.prefix[s];
                const to = sid * dst.stride + dst.prefix[s];
                if (from + w > buf.length) continue;
                buf.copy(out, to, from, from + w);
            }
        }
        dst.days.set(dkey, out);
    });
    return dst;
}

/**
 * 加载种类位图。
 * @param {Object} classStore 存储桶
 * @param {Object|null} meta 作业元数据（有它才能算出正确宽度）
 * @param {number} students 学生行数（含 0 号哨兵），0 表示沿用存档里的
 */
async function loadTypeSets(classStore, meta = null, students = 0) {
    const raw = await classStore.get(TYPE_STORE_KEY);
    let parsed = null;
    if (raw) {
        try { parsed = typeof raw === 'string' ? JSON.parse(raw) : raw; } catch (e) { parsed = null; }
    }

    // 目标布局：优先按 meta 推算，缺 meta 时沿用存档头
    let widths = [];
    let counts = [];
    if (meta) {
        const w = typeWidthsFromMeta(meta, meta.subjectCount || 0);
        widths = w.widths;
        counts = w.counts;
    } else if (parsed && Array.isArray(parsed.__w)) {
        widths = parsed.__w.map(Number).filter(n => Number.isInteger(n) && n >= 0);
        counts = Array.isArray(parsed.__n)
            ? parsed.__n.map(Number)
            : widths.map(w => w * 8);
    }

    const rows = students > 0 ? students : (Number(parsed && parsed.__s) || 0);
    const store = emptyTypeStore(widths, counts, rows);
    if (!parsed) return store;

    // 新格式
    if (parsed.__v === TYPE_STORE_VERSION) {
        const oldW = Array.isArray(parsed.__w) ? parsed.__w.map(Number) : [];
        const oldCounts = Array.isArray(parsed.__n) ? parsed.__n.map(Number) : oldW.map(w => w * 8);
        const oldStore = emptyTypeStore(oldW, oldCounts, Number(parsed.__s) || rows);
        Object.keys(parsed.days || {}).forEach(k => {
            try { oldStore.days.set(k, Buffer.from(parsed.days[k], 'base64')); } catch (e) { /* 坏块跳过 */ }
        });
        return repackTypeStore(oldStore, store);
    }

    // 旧格式：{ dkey: { sid: { subject: [typeIdx] } } }，读进来直接按新布局写位
    Object.keys(parsed).forEach(dkey => {
        if (!/^\d{4}-\d{2}-\d{2}$/.test(dkey)) return;
        const day = parsed[dkey];
        if (!day || typeof day !== 'object') return;
        Object.keys(day).forEach(sidKey => {
            const sid = Number(sidKey);
            if (!Number.isInteger(sid) || sid < 0) return;
            const row = day[sidKey];
            if (!row || typeof row !== 'object') return;
            Object.keys(row).forEach(subjKey => {
                const subj = Number(subjKey);
                const list = row[subjKey];
                if (!Number.isInteger(subj) || !Array.isArray(list)) return;
                typeMark(store, dkey, sid, subj, list.map(Number));
            });
        });
    });
    return store;
}

async function saveTypeSets(classStore, store) {
    if (!store || !store.days) {
        await classStore.set(TYPE_STORE_KEY, '{}');
        return;
    }
    const days = {};
    store.days.forEach((buf, dkey) => {
        days[dkey] = Buffer.from(buf).toString('base64');
    });
    await classStore.set(TYPE_STORE_KEY, JSON.stringify({
        __v: TYPE_STORE_VERSION,
        __w: store.widths || [],
        __n: store.counts || [],
        __s: store.students || 0,
        days
    }));
}

function typeSetFor(store, dkey, studentId, subjectId) {
    if (!store || !store.days || !store.stride) return [];
    const buf = store.days.get(dkey);
    if (!buf) return [];
    const w = (store.widths && store.widths[subjectId]) || 0;
    if (!w) return [];
    const sid = Number(studentId);
    if (!Number.isInteger(sid) || sid < 0) return [];
    const base = sid * store.stride + store.prefix[subjectId];
    if (base + w > buf.length) return [];

    const limitW = w * 8;
    const limit = Math.min((store.counts && store.counts[subjectId]) || limitW, limitW);
    const out = [];
    for (let i = 0; i < limit; i++) {
        if ((buf[base + (i >> 3)] >> (i & 7)) & 1) out.push(i);
    }
    return out;
}

function typeMark(store, dkey, studentId, subjectId, idxs) {
    if (!store || !store.stride) return;
    const w = (store.widths && store.widths[subjectId]) || 0;
    if (!w) return;
    const sid = Number(studentId);
    if (!Number.isInteger(sid) || sid < 0 || sid >= store.students) return;

    const need = store.students * store.stride;
    let buf = store.days.get(dkey);
    if (!buf || buf.length !== need) {
        const next = Buffer.alloc(need);
        if (buf) buf.copy(next, 0, 0, Math.min(buf.length, need));
        buf = next;
        store.days.set(dkey, buf);
    }

    const base = sid * store.stride + store.prefix[subjectId];
    const limitW = w * 8;
    const limit = Math.min((store.counts && store.counts[subjectId]) || limitW, limitW);
    (idxs || []).forEach(i => {
        const t = Number(i);
        if (!Number.isInteger(t) || t < 0 || t >= limit) return;
        buf[base + (t >> 3)] |= (1 << (t & 7));
    });
}

function requiredTotal(meta, studentCount, required) {
    let perStudent = 0;
    (required || []).forEach(subject => {
        const n = typesOf(meta, subject).length;
        perStudent += n === 0 ? 1 : n;
    });
    return (studentCount || 0) * perStudent;
}

function countSubmittedTyped(homeworkData, meta, typeSets, date, required) {
    if (!homeworkData || !required || !required.length) return 0;
    const today = new Date();
    today.setHours(0, 0, 0, 0);
    const totalDays = homeworkData.length;
    const dateFrom = new Date(today);
    dateFrom.setDate(dateFrom.getDate() - (totalDays - 1));

    const target = new Date(date);
    target.setHours(0, 0, 0, 0);
    const dayIndex = Math.floor((target - dateFrom) / (24 * 60 * 60 * 1000));
    if (dayIndex < 0 || dayIndex >= totalDays) return 0;

    const dkey = dateKey(target);
    const day = homeworkData[dayIndex] || [];
    let count = 0;
    for (let sid = 1; sid < day.length; sid++) {
        const row = day[sid] || [];
        required.forEach(subject => {
            const types = typesOf(meta, subject);
            if (types.length === 0) {
                if (subject < row.length && row[subject] === 1) count++;
            } else {
                count += typeSetFor(typeSets, dkey, sid, subject).filter(i => i < types.length).length;
            }
        });
    }
    return count;
}

module.exports = {
    toBitarray,
    fromBitarray,
    loadHomeworkData,
    saveHomeworkData,
    getDateRange,
    initHomeworkSystem,
    getHomeworkMeta,
    isHomeworkInitialized,
    updateHomework,
    addDayData,
    getHomeworkData,
    getStudentHomework,
    REQUIRED_KEY,
    dateKey,
    getRequiredForDate,
    setRequiredForDate,
    countSubmittedForDate,
    typesOf,
    loadTypeSets,
    saveTypeSets,
    typeSetFor,
    typeMark,
    requiredTotal,
    countSubmittedTyped
};
