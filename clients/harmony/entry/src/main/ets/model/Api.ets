/**
 * OpenStu 鸿蒙端接口层（ArkTS）
 * 只用系统 @kit.NetworkKit 的 http 模块 + 纯 TS 实现的 SHA-256，无第三方依赖。
 */

import { http } from '@kit.NetworkKit';
import { BusinessError } from '@kit.BasicServicesKit';

export interface ClassInfo {
  id: string;
  name: string;
}

export interface RosterResp {
  class_id: string;
  count: number;
  students: Record<string, string>;
}

/**
 * 一项作业 = 科目 + 种类。[科目, 种类]，种类为 null 表示这一科没配种类、整科算一项。
 * 作业一直是按「项」布置和存储的，科目只是项的第一维。
 */
export type HwItem = (number | null)[];

/** 选项值形如 "3:0"，没种类时是 "3:"，和网页端一致 */
export function hwItemKey(item: HwItem): string {
  const t = item.length > 1 ? item[1] : null;
  return `${item[0]}:` + (t === null || t === undefined ? '' : `${t}`);
}

export function parseHwItemKey(value: string): HwItem | null {
  const parts = value.split(':');
  const subject = Number.parseInt(parts[0], 10);
  if (Number.isNaN(subject)) return null;
  const raw = parts.length > 1 ? parts[1] : '';
  if (raw.length === 0) return [subject, null];
  const type = Number.parseInt(raw, 10);
  if (Number.isNaN(type)) return null;
  return [subject, type];
}

export function hwItemSubject(item: HwItem): number { return item[0] as number; }

export function hwItemType(item: HwItem): number {
  const t = item.length > 1 ? item[1] : null;
  return t === null || t === undefined ? -1 : t as number;
}

/** 项的显示名：「科目 · 种类」，没种类就只显示科目 */
export function hwItemLabel(item: HwItem, names: Record<string, string>,
                            types: Record<string, string[]>): string {
  const s = hwItemSubject(item);
  const t = hwItemType(item);
  const sn = names[`${s}`] ?? `科目${s}`;
  if (t < 0) return sn;
  const list = types[`${s}`] ?? [];
  return `${sn} · ${list[t] ?? `种类${t}`}`;
}

/** 把 meta 里的科目和种类摊平成一项一项，供布置时多选 */
export function flattenHwItems(names: Record<string, string>,
                               types: Record<string, string[]>): HwItem[] {
  const out: HwItem[] = [];
  const keys = Object.keys(names).map((k) => Number.parseInt(k, 10))
    .filter((n) => !Number.isNaN(n)).sort((a, b) => a - b);
  for (const s of keys) {
    const list = types[`${s}`] ?? [];
    if (list.length === 0) out.push([s, null]);
    else for (let i = 0; i < list.length; i++) out.push([s, i]);
  }
  return out;
}

/** 后端 items 兼容 number / [s,t] / {s,t} 三种写法 */
export function normHwItems(raw: Object[] | undefined): HwItem[] {
  if (!raw) return [];
  const out: HwItem[] = [];
  for (const x of raw) {
    if (typeof x === 'number') { out.push([x as number, null]); continue; }
    if (Array.isArray(x)) {
      const arr = x as Object[];
      const s = arr[0] as number;
      if (typeof s !== 'number' || s < 0) continue;
      const t = arr.length > 1 ? arr[1] : null;
      out.push([s, typeof t === 'number' && t >= 0 ? t as number : null]);
      continue;
    }
    const o = x as Record<string, Object>;
    const s = (o['s'] ?? o['subject']) as number;
    if (typeof s !== 'number' || s < 0) continue;
    const t = (o['t'] ?? o['type']) as number;
    out.push([s, typeof t === 'number' && t >= 0 ? t as number : null]);
  }
  return out;
}

export interface RequiredResp {
  class_id: string;
  date: string;
  required: number[];
  /** 项级清单：真正按项布置的结果 */
  items?: Object[];
  subjectNames: Record<string, string>;
  types?: Record<string, string[]>;
  studentCount: number;
  submitted: number;
  total: number;
  /** 项级统计（submitted/total 是「人×科」格子数，给固件进度条用） */
  itemsTotal?: number;
  itemsSubmitted?: number;
}

/** 当天每人每项的已交矩阵 */
export interface ItemMarksResp {
  class_id: string;
  date: string;
  items: Object[];
  subjectNames: Record<string, string>;
  types: Record<string, string[]>;
  studentCount: number;
  marks: Record<string, boolean[]>;
}

/** 有种类配置时按项显示，否则退回科目 */
export function requiredItems(r: RequiredResp): HwItem[] {
  const items = normHwItems(r.items);
  if (items.length > 0) return items;
  return r.required.map((s): HwItem => [s, null]);
}

export interface HomeworkResp {
  data: number[][][];
  dateFrom: string;
  dateTo: string;
  totalDays: number;
}

export interface SubmitResp {
  student_id: number;
  target_date: string;
  subject_id: number;
  changed: boolean;
}

/** 一次请求的结果 */
export class ApiResult {
  code: number = 0;
  body: string = '';
  ok(): boolean {
    return this.code >= 200 && this.code < 300;
  }
}

export class Student {
  id: number;
  name: string;
  constructor(id: number, name: string) {
    this.id = id;
    this.name = name;
  }
}

// ============ SHA-256（接口鉴权头 X-Password-Hash 用） ============
class Sha256 {
  private static K: number[] = [
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
  ];

  private static rotr(x: number, n: number): number {
    return ((x >>> n) | (x << (32 - n))) >>> 0;
  }

  static hex(input: string): string {
    // UTF-8
    const bytes: number[] = [];
    for (let i = 0; i < input.length; i++) {
      const c = input.charCodeAt(i);
      if (c < 0x80) {
        bytes.push(c);
      } else if (c < 0x800) {
        bytes.push(0xc0 | (c >> 6), 0x80 | (c & 0x3f));
      } else {
        bytes.push(0xe0 | (c >> 12), 0x80 | ((c >> 6) & 0x3f), 0x80 | (c & 0x3f));
      }
    }

    const bitLen = bytes.length * 8;
    bytes.push(0x80);
    while (bytes.length % 64 !== 56) bytes.push(0);

    const hi = Math.floor(bitLen / 0x100000000);
    const lo = bitLen >>> 0;
    bytes.push((hi >>> 24) & 0xff, (hi >>> 16) & 0xff, (hi >>> 8) & 0xff, hi & 0xff);
    bytes.push((lo >>> 24) & 0xff, (lo >>> 16) & 0xff, (lo >>> 8) & 0xff, lo & 0xff);

    let h0 = 0x6a09e667, h1 = 0xbb67ae85, h2 = 0x3c6ef372, h3 = 0xa54ff53a;
    let h4 = 0x510e527f, h5 = 0x9b05688c, h6 = 0x1f83d9ab, h7 = 0x5be0cd19;

    for (let off = 0; off < bytes.length; off += 64) {
      const w: number[] = new Array<number>(64).fill(0);
      for (let i = 0; i < 16; i++) {
        const j = off + i * 4;
        w[i] = ((bytes[j] << 24) | (bytes[j + 1] << 16) | (bytes[j + 2] << 8) | bytes[j + 3]) >>> 0;
      }
      for (let i = 16; i < 64; i++) {
        const s0 = (Sha256.rotr(w[i - 15], 7) ^ Sha256.rotr(w[i - 15], 18) ^ (w[i - 15] >>> 3)) >>> 0;
        const s1 = (Sha256.rotr(w[i - 2], 17) ^ Sha256.rotr(w[i - 2], 19) ^ (w[i - 2] >>> 10)) >>> 0;
        w[i] = (w[i - 16] + s0 + w[i - 7] + s1) >>> 0;
      }
      let a = h0, b = h1, c = h2, d = h3, e = h4, f = h5, g = h6, h = h7;
      for (let i = 0; i < 64; i++) {
        const S1 = (Sha256.rotr(e, 6) ^ Sha256.rotr(e, 11) ^ Sha256.rotr(e, 25)) >>> 0;
        const ch = ((e & f) ^ ((~e) & g)) >>> 0;
        const t1 = (h + S1 + ch + Sha256.K[i] + w[i]) >>> 0;
        const S0 = (Sha256.rotr(a, 2) ^ Sha256.rotr(a, 13) ^ Sha256.rotr(a, 22)) >>> 0;
        const maj = ((a & b) ^ (a & c) ^ (b & c)) >>> 0;
        const t2 = (S0 + maj) >>> 0;
        h = g; g = f; f = e; e = (d + t1) >>> 0;
        d = c; c = b; b = a; a = (t1 + t2) >>> 0;
      }
      h0 = (h0 + a) >>> 0; h1 = (h1 + b) >>> 0; h2 = (h2 + c) >>> 0; h3 = (h3 + d) >>> 0;
      h4 = (h4 + e) >>> 0; h5 = (h5 + f) >>> 0; h6 = (h6 + g) >>> 0; h7 = (h7 + h) >>> 0;
    }

    let out = '';
    for (const v of [h0, h1, h2, h3, h4, h5, h6, h7]) {
      out += v.toString(16).padStart(8, '0');
    }
    return out;
  }
}

// ============ 接口客户端 ============
export class Api {
  static server: string = 'https://os-stu.netlify.app';
  static classId: string = '';
  static password: string = '';

  static configured(): boolean {
    return Api.classId.length > 0 && Api.password.length > 0;
  }

  static today(): string {
    const d = new Date();
    const mm = (d.getMonth() + 1).toString().padStart(2, '0');
    const dd = d.getDate().toString().padStart(2, '0');
    return `${d.getFullYear()}-${mm}-${dd}`;
  }

  /** 两个 YYYY-MM-DD 之间差几天 */
  static dayIndex(from: string, to: string): number {
    if (from.length === 0 || to.length === 0) return -1;
    const a = new Date(from + 'T00:00:00');
    const b = new Date(to + 'T00:00:00');
    return Math.round((b.getTime() - a.getTime()) / 86400000);
  }

  static async request(path: string, method: http.RequestMethod,
                                body: string = '', auth: boolean = true): Promise<ApiResult> {
    const result = new ApiResult();
    const client = http.createHttp();
    const header: Record<string, string> = {
      'Content-Type': 'application/json',
      'Accept': 'application/json'
    };
    if (auth && Api.classId.length > 0) {
      header['X-Password'] = Api.password;
      header['X-Password-Hash'] = Sha256.hex(Api.password);
    }
    try {
      let trimmed = Api.server.trim();
      while (trimmed.endsWith('/')) trimmed = trimmed.slice(0, trimmed.length - 1);
      const resp = await client.request(trimmed + path, {
        method: method,
        header: header,
        connectTimeout: 10000,
        readTimeout: 20000,
        expectDataType: http.HttpDataType.STRING,
        extraData: body.length > 0 ? body : undefined
      });
      result.code = resp.responseCode as number;
      result.body = resp.result as string;
    } catch (e) {
      const err = e as BusinessError;
      result.code = -1;
      result.body = err.message !== undefined ? err.message : '网络错误';
    } finally {
      client.destroy();
    }
    return result;
  }

  private static errorOf(r: ApiResult): string {
    let prefix = `HTTP ${r.code}`;
    try {
      const o: Record<string, Object> = JSON.parse(r.body) as Record<string, Object>;
      const error = o['error'];
      const code = o['code'];
      if (error !== undefined) prefix += ` · ${error}`;
      if (code !== undefined) prefix += ` (${code})`;
    } catch (e) {
      // 不是 JSON 就只报状态码
    }
    return prefix;
  }

  static async classes(): Promise<ClassInfo[]> {
    const r = await Api.request('/api/classes', http.RequestMethod.GET, '', false);
    if (!r.ok()) throw new Error(Api.errorOf(r));
    const arr: ClassInfo[] = JSON.parse(r.body) as ClassInfo[];
    return arr;
  }

  static async roster(): Promise<RosterResp> {
    const r = await Api.request(`/api/class/${Api.classId}/students`, http.RequestMethod.GET);
    if (!r.ok()) throw new Error(Api.errorOf(r));
    return JSON.parse(r.body) as RosterResp;
  }

  static async required(date: string = ''): Promise<RequiredResp> {
    const d = date.length > 0 ? date : Api.today();
    const r = await Api.request(`/api/class/${Api.classId}/homework/required?date=${d}`, http.RequestMethod.GET);
    if (!r.ok()) throw new Error(Api.errorOf(r));
    return JSON.parse(r.body) as RequiredResp;
  }

  static async allHomework(): Promise<HomeworkResp> {
    const r = await Api.request(`/api/class/${Api.classId}/homework`, http.RequestMethod.GET);
    if (!r.ok()) throw new Error(Api.errorOf(r));
    return JSON.parse(r.body) as HomeworkResp;
  }

  /**
   * 当天「每人每项」的已交状态。项级界面靠它精确置灰，
   * 只看科目位会把没交的种类也当成已交。
   */
  static async itemMarks(date: string = ''): Promise<ItemMarksResp> {
    const d = date.length > 0 ? date : Api.today();
    const r = await Api.request(`/api/class/${Api.classId}/homework/items?date=${d}`, http.RequestMethod.GET);
    if (!r.ok()) throw new Error(Api.errorOf(r));
    return JSON.parse(r.body) as ItemMarksResp;
  }

  /**
   * 布置作业：按项（科目·种类）登记当天应交清单。
   * 后端 /day 是整日覆盖写库，所以必须先把当天所有人的真实数据取回来，
   * 只把选中科目的提交位清 0，别人的记录原样保留。
   */
  static async arrange(date: string, items: HwItem[], studentCount: number,
                       subjectCount: number): Promise<string> {
    if (items.length === 0) throw new Error('请至少选择一项作业');
    const stuCount = Math.max(1, studentCount);
    const subjCount = Math.max(1, subjectCount);
    const subjectKeys = new Set<number>(items.map((it) => hwItemSubject(it)));

    // 先拉当天真实数据；拉不到就退化成全 0，至少不污染别人
    let dayRows: number[][] | null = null;
    try {
      const full = await Api.allHomework();
      if (full.dateFrom && full.data) {
        const idx = Api.dayIndex(full.dateFrom, date);
        if (idx >= 0 && idx < full.data.length) dayRows = full.data[idx];
      }
    } catch (e) {
      dayRows = null;
    }

    const dayData: number[][] = [];
    for (let i = 0; i <= stuCount; i++) {   // 0..stuCount，含 0 号哨兵行
      const src = dayRows && i < dayRows.length ? dayRows[i] : null;
      const row: number[] = [];
      for (let s = 0; s < subjCount; s++) {
        let v = src && s < src.length ? src[s] : 0;
        if (subjectKeys.has(s)) v = 0;      // 布置 = 记为未提交
        row.push(v);
      }
      dayData.push(row);
    }

    const payload: Record<string, Object> = {
      'target_date': date,
      'day_data': dayData,
      'required_items': items
    };
    const r = await Api.request(`/api/class/${Api.classId}/homework/day`,
      http.RequestMethod.POST, JSON.stringify(payload));
    if (!r.ok()) throw new Error(Api.errorOf(r));
    return r.body;
  }

  /**
   * 刷卡登记：一张卡就绑死了一格「学号 × 科目 × 种类」，
   * 只发 uid，服务端按卡自己查出该记哪一项，不用带科目和日期。
   */
  static async submitSwipe(uid: string): Promise<SubmitResp> {
    const payload: Record<string, Object> = { 'uid': uid };
    const r = await Api.request(`/api/class/${Api.classId}/homework/update`,
      http.RequestMethod.POST, JSON.stringify(payload));
    if (!r.ok()) throw new Error(Api.errorOf(r));
    return JSON.parse(r.body) as SubmitResp;
  }

  static async submit(studentId: number, subjectId: number, date: string,
                      typeId: number = -1): Promise<SubmitResp> {
    const payload: Record<string, Object> = {
      'student_id': studentId,
      'target_date': date,
      'subject_id': subjectId
    };
    if (typeId >= 0) payload['type_id'] = typeId;
    const r = await Api.request(`/api/class/${Api.classId}/homework/update`,
      http.RequestMethod.POST, JSON.stringify(payload));
    if (!r.ok()) throw new Error(Api.errorOf(r));
    return JSON.parse(r.body) as SubmitResp;
  }

}

// ============ 班级数据（分数/金币/日志/分组） ============
export interface ScoreRow {
  sid: string;
  name: string;
  score: number;
  gold: number;
}

export class ClassApi {
  /** 整包班级数据（原样 JSON 字符串，改完再回传） */
  static async load(): Promise<string> {
    const r = await Api.request(`/api/class/${Api.classId}`, http.RequestMethod.GET);
    if (!r.ok()) throw new Error('读取班级数据失败');
    const o = JSON.parse(r.body) as Record<string, Object>;
    const data = o['data'] as Object;
    return JSON.stringify(data);
  }

  static async save(json: string): Promise<void> {
    const payload: Record<string, Object> = { 'data': JSON.parse(json) as Object };
    const r = await Api.request(`/api/class/${Api.classId}`, http.RequestMethod.POST,
      JSON.stringify(payload));
    if (!r.ok()) throw new Error('保存失败 HTTP ' + r.code);
  }

  static async meta(): Promise<string> {
    const r = await Api.request(`/api/class/${Api.classId}/homework/meta`, http.RequestMethod.GET);
    if (!r.ok()) throw new Error('读取作业元信息失败');
    return r.body;
  }

  static rowsOf(json: string): ScoreRow[] {
    const out: ScoreRow[] = [];
    try {
      const d = JSON.parse(json) as Record<string, Object>;
      const scores = d['scores'] as Record<string, Object>;
      const golds = d['gold'] as Record<string, Object>;
      if (scores === undefined) return out;
      const keys = Object.keys(scores);
      for (const sid of keys) {
        if (sid === '0') continue;
        const row = scores[sid];
        let name = '学号' + sid;
        let score = 0;
        if (Array.isArray(row)) {
          const arr = row as Object[];
          if (arr.length > 1) {
            name = arr[0] as string;
            score = arr[1] as number;
          }
        } else {
          const o = row as Record<string, Object>;
          if (o['name'] !== undefined) name = o['name'] as string;
          if (o['score'] !== undefined) score = o['score'] as number;
        }
        let gold = 0;
        if (golds !== undefined && golds[sid] !== undefined) {
          const g = golds[sid] as Record<string, Object>;
          if (g['amount'] !== undefined) gold = g['amount'] as number;
        }
        out.push({ sid: sid, name: name, score: score, gold: gold });
      }
    } catch (e) {
      // 数据不合法时返回空表
    }
    return out;
  }

  /** 加减分 / 加减金币，同时写一条操作日志，然后整包回写 */
  static async adjust(sid: string, scoreDelta: number, goldDelta: number, reason: string): Promise<string> {
    const json = await ClassApi.load();
    const d = JSON.parse(json) as Record<string, Object>;

    const scores = d['scores'] as Record<string, Object>;
    if (scores === undefined || scores[sid] === undefined) return '没有学号 ' + sid;
    const row = scores[sid];
    let name = '学号' + sid;
    let newScore = 0;
    let oldScore = 0;
    if (Array.isArray(row)) {
      const arr = row as Object[];
      name = arr[0] as string;
      oldScore = arr[1] as number;
      newScore = oldScore + scoreDelta;
      arr[1] = newScore;
    } else {
      const o = row as Record<string, Object>;
      if (o['name'] !== undefined) name = o['name'] as string;
      if (o['score'] !== undefined) oldScore = o['score'] as number;
      newScore = oldScore + scoreDelta;
      o['score'] = newScore;
    }

    let golds = d['gold'] as Record<string, Object>;
    if (golds === undefined) {
      golds = {};
      d['gold'] = golds;
    }
    let entry = golds[sid] as Record<string, Object>;
    if (entry === undefined) {
      entry = { 'amount': 0 };
      golds[sid] = entry;
    }
    const oldGold = entry['amount'] !== undefined ? entry['amount'] as number : 0;
    let newGold = oldGold;
    if (goldDelta !== 0) {
      newGold = Math.max(0, oldGold + goldDelta);
      entry['amount'] = newGold;
    }

    ClassApi.pushLog(d, scoreDelta !== 0 ? '分数调整' : '金币调整', sid, name,
      scoreDelta !== 0 ? scoreDelta : goldDelta,
      scoreDelta !== 0 ? newScore : newGold, reason);

    await ClassApi.save(JSON.stringify(d));
    return scoreDelta !== 0
      ? `✓ ${name} 分数 ${oldScore} → ${newScore}`
      : `✓ ${name} 金币 ${oldGold} → ${newGold}`;
  }

  private static pushLog(d: Record<string, Object>, action: string, sid: string, name: string,
                        change: number, current: number, reason: string): void {
    const now = new Date();
    const ts = `${now.getFullYear()}/${(now.getMonth() + 1).toString().padStart(2, '0')}/` +
      `${now.getDate().toString().padStart(2, '0')} ${now.getHours().toString().padStart(2, '0')}:` +
      `${now.getMinutes().toString().padStart(2, '0')}:${now.getSeconds().toString().padStart(2, '0')}`;
    let logs = d['logs'] as Object[];
    if (logs === undefined) logs = [];
    const entry: Record<string, Object> = {
      'timestamp': ts, 'action': action, 'student_id': sid, 'student_name': name,
      'score_change': change, 'current_score': current, 'reason': reason,
      'page': 'harmony', 'user_role': 'teacher'
    };
    logs.unshift(entry);
    d['logs'] = logs.length > 2000 ? logs.slice(0, 2000) : logs;
  }

  /** 抽奖：周五 12:00 后开放，单抽 160 / 十连 1600，rewards 的 probability 当权重 */
  static async gacha(sid: string, times: number): Promise<string> {
    const now = new Date();
    if (now.getDay() !== 5 || now.getHours() < 12) return '抽奖只在周五 12:00 之后开放';
    const cost = times >= 10 ? 1600 : 160;

    const json = await ClassApi.load();
    const d = JSON.parse(json) as Record<string, Object>;
    const scores = d['scores'] as Record<string, Object>;
    if (scores === undefined || scores[sid] === undefined) return '没有学号 ' + sid;

    let golds = d['gold'] as Record<string, Object>;
    if (golds === undefined) {
      golds = {};
      d['gold'] = golds;
    }
    let entry = golds[sid] as Record<string, Object>;
    if (entry === undefined) {
      entry = { 'amount': 0 };
      golds[sid] = entry;
    }
    const have = entry['amount'] !== undefined ? entry['amount'] as number : 0;
    if (have < cost) return `金币不够：现有 ${have}，需要 ${cost}`;

    // 奖励池
    const names: string[] = [];
    const weights: number[] = [];
    const gains: number[] = [];
    const rewards = d['rewards'] as Record<string, Object>;
    if (rewards !== undefined) {
      const rarities = Object.keys(rewards);
      for (const rarity of rarities) {
        if (rarity === 'hidden_rewards') continue;
        const arr = rewards[rarity] as Object[];
        if (!Array.isArray(arr)) continue;
        for (const item of arr) {
          const o = item as Record<string, Object>;
          names.push((o['name'] !== undefined ? o['name'] as string : '奖励') + `[${rarity}]`);
          weights.push(o['probability'] !== undefined ? o['probability'] as number : 1);
          gains.push(o['score'] !== undefined ? o['score'] as number : 0);
        }
      }
      const hidden = rewards['hidden_rewards'] as Object[];
      if (Array.isArray(hidden)) {
        for (const item of hidden) {
          const o = item as Record<string, Object>;
          names.push((o['name'] !== undefined ? o['name'] as string : '奖励') + '[SP]');
          weights.push(o['probability'] !== undefined ? o['probability'] as number : 1);
          gains.push(o['score'] !== undefined ? o['score'] as number : 0);
        }
      }
    }
    const total = weights.reduce((a, b) => a + b, 0);

    const row = scores[sid];
    let name = '学号' + sid;
    let score = 0;
    let scoreArr: Object[] | null = null;
    if (Array.isArray(row)) {
      scoreArr = row as Object[];
      name = scoreArr[0] as string;
      score = scoreArr[1] as number;
    } else {
      const o = row as Record<string, Object>;
      if (o['name'] !== undefined) name = o['name'] as string;
      if (o['score'] !== undefined) score = o['score'] as number;
    }

    const lines: string[] = [];
    const count = times >= 10 ? 10 : 1;
    for (let i = 0; i < count; i++) {
      let idx = 0;
      let pick = Math.floor(Math.random() * Math.max(total, 1));
      if (total > 0) {
        for (let k = 0; k < weights.length; k++) {
          pick -= weights[k];
          if (pick < 0) {
            idx = k;
            break;
          }
        }
      }
      const gain = total > 0 ? gains[idx] : 0;
      score += gain;
      lines.push(total > 0 ? `${names[idx]}${gain !== 0 ? ' +' + gain + ' 学分' : ''}` : '谢谢参与');
    }

    if (scoreArr !== null) {
      scoreArr[1] = score;
    } else {
      (row as Record<string, Object>)['score'] = score;
    }
    entry['amount'] = have - cost;
    ClassApi.pushLog(d, times >= 10 ? '十连抽消耗' : '抽奖消耗', sid, name, -cost, have - cost, `${times} 次`);
    await ClassApi.save(JSON.stringify(d));
    return lines.join('\n') + `\n金币 ${have} → ${have - cost}·学分 ${score}`;
  }

  static async initHomework(count: number, subjects: string[], types: Record<string, Object> = {}): Promise<string> {
    const names: Record<string, Object> = {};
    subjects.forEach((s, i) => { names[i.toString()] = s; });
    const payload: Record<string, Object> = {
      'student_count': count, 'subject_count': subjects.length, 'subject_names': names
    };
    if (Object.keys(types).length > 0) payload['types'] = types;
    const r = await Api.request(`/api/class/${Api.classId}/homework/init`,
      http.RequestMethod.POST, JSON.stringify(payload));
    if (!r.ok()) throw new Error('初始化失败 HTTP ' + r.code);
    return `✓ 初始化 ${count} 人 × ${subjects.length} 科`;
  }

  // ---------- 惩罚管理 ----------

  static async drawPunishment(sid: string): Promise<string> {
    const json = await ClassApi.load();
    const d = JSON.parse(json) as Record<string, Object>;
    const scores = d['scores'] as Record<string, Object>;
    if (scores === undefined || scores[sid] === undefined) return '没有学号 ' + sid;
    const row = scores[sid];
    let name = '学号' + sid;
    let score = 0;
    if (Array.isArray(row)) {
      const arr = row as Object[];
      name = arr[0] as string;
      score = arr[1] as number;
    } else {
      const o = row as Record<string, Object>;
      if (o['name'] !== undefined) name = o['name'] as string;
      if (o['score'] !== undefined) score = o['score'] as number;
    }
    if (score >= 100) return `分数需低于 100 才能抽（当前 ${score}）`;

    const pool: Record<string, Object>[] = [];
    const puns = d['punishments'] as Record<string, Object>;
    if (puns !== undefined) {
      const root = puns['punishments'] as Record<string, Object>;
      if (root !== undefined) {
        Object.keys(root).forEach((rarity: string) => {
          const list = root[rarity] as Object[];
          if (Array.isArray(list)) {
            list.forEach((v: Object) => {
              const p = v as Record<string, Object>;
              const w = p['probability'] !== undefined ? p['probability'] as number : 1;
              for (let i = 0; i < Math.max(1, w); i++) {
                const copy = JSON.parse(JSON.stringify(p)) as Record<string, Object>;
                copy['rarity'] = rarity;
                pool.push(copy);
              }
            });
          }
        });
      }
    }
    if (pool.length === 0) return '暂无可用惩罚';
    const pun = pool[Math.floor(Math.random() * pool.length)];
    const rarity = pun['rarity'] as string;
    const timeArr = pun['time'] as Object[];
    const limit = Array.isArray(timeArr) && timeArr.length > 0 ? timeArr[0] as string : '';
    const duration = Array.isArray(timeArr) && timeArr.length > 1 ? timeArr[1] as string : '';
    const deadline = new Date();
    if (limit.endsWith('d')) {
      const days = parseInt(limit.substring(0, limit.length - 1));
      if (!isNaN(days)) deadline.setDate(deadline.getDate() + days);
    } else {
      deadline.setHours(deadline.getHours() + 1);
    }
    const scoreArr = pun['score'] as Object[];
    const s0 = Array.isArray(scoreArr) && scoreArr.length > 0 ? scoreArr[0] as number : 0;
    const s1 = Array.isArray(scoreArr) && scoreArr.length > 1 ? scoreArr[1] as number : 0;
    const succ = s0 * 10;
    const fail = s1 * 10;
    const nu: Record<string, Object> = {
      'id': Date.now().toString(),
      'name': pun['name'] !== undefined ? pun['name'] as string : '',
      'description': pun['description'] !== undefined ? pun['description'] as string : '',
      'rarity': rarity,
      'time_limit': limit,
      'task_duration': duration,
      'success_gold': succ,
      'fail_gold': fail,
      'deadline': deadline.toISOString(),
      'draw_time': new Date().toISOString(),
      'status': 'active'
    };
    let up = d['userPunishments'] as Record<string, Object>;
    if (up === undefined) {
      up = { 'active': {}, 'completed': {} };
      d['userPunishments'] = up;
    }
    let active = up['active'] as Record<string, Object>;
    if (active === undefined) { active = {}; up['active'] = active; }
    let list = active[sid] as Object[];
    if (!Array.isArray(list)) { list = []; active[sid] = list; }
    list.push(nu);
    active[sid] = list;
    up['active'] = active;
    d['userPunishments'] = up;
    ClassApi.pushLog(d, '抽取惩罚', sid, name, 0, score, '抽到: ' + (pun['name'] as string));
    await ClassApi.save(JSON.stringify(d));
    return `🎯 抽到【${rarity}】${pun['name']}  成功 +${succ} / 失败 ${fail} 金币`;
  }

  static async completePunishment(sid: string, punId: string, witnessSid: string, success: boolean): Promise<string> {
    if (sid.length === 0 || punId.length === 0 || witnessSid.length === 0) return '学号 / 惩罚 ID / 见证人都要填';
    const json = await ClassApi.load();
    const d = JSON.parse(json) as Record<string, Object>;
    const up = d['userPunishments'] as Record<string, Object>;
    if (up === undefined) return '没有惩罚数据';
    const active = up['active'] as Record<string, Object>;
    if (active === undefined) return '没有进行中的惩罚';
    const list = active[sid] as Object[];
    if (!Array.isArray(list)) return '没有进行中的惩罚';
    let idx = -1;
    for (let i = 0; i < list.length; i++) {
      const p = list[i] as Record<string, Object>;
      if (p['id'] !== undefined && p['id'] as string === punId) { idx = i; break; }
    }
    if (idx < 0) return '找不到这条惩罚';
    const pun = list[idx] as Record<string, Object>;
    const finalGold = success
      ? (pun['success_gold'] !== undefined ? pun['success_gold'] as number : 0)
      : (pun['fail_gold'] !== undefined ? pun['fail_gold'] as number : 0);

    let golds = d['gold'] as Record<string, Object>;
    if (golds === undefined) { golds = {}; d['gold'] = golds; }
    let entry = golds[sid] as Record<string, Object>;
    if (entry === undefined) { entry = { 'amount': 0 }; golds[sid] = entry; }
    const goldBefore = entry['amount'] !== undefined ? entry['amount'] as number : 0;
    entry['amount'] = goldBefore + finalGold;
    entry['last_updated'] = ClassApi.nowText();
    golds[sid] = entry;
    d['gold'] = golds;

    const scores = d['scores'] as Record<string, Object>;
    let witnessName = '未知';
    let name = '学号' + sid;
    let curScore = 0;
    if (scores !== undefined) {
      if (scores[witnessSid] !== undefined) {
        const w = scores[witnessSid];
        if (Array.isArray(w)) witnessName = (w as Object[])[0] as string;
        else {
          const wo = w as Record<string, Object>;
          if (wo['name'] !== undefined) witnessName = wo['name'] as string;
        }
      }
      if (scores[sid] !== undefined) {
        const r = scores[sid];
        if (Array.isArray(r)) { name = (r as Object[])[0] as string; curScore = (r as Object[])[1] as number; }
        else {
          const ro = r as Record<string, Object>;
          if (ro['name'] !== undefined) name = ro['name'] as string;
          if (ro['score'] !== undefined) curScore = ro['score'] as number;
        }
      }
    }
    pun['status'] = 'completed';
    pun['completion_time'] = new Date().toISOString();
    pun['result'] = success ? '成功完成' : '未能完成';
    pun['final_gold'] = finalGold;
    pun['witness'] = witnessName;
    pun['witness_id'] = witnessSid;

    let completed = up['completed'] as Record<string, Object>;
    if (completed === undefined) { completed = {}; up['completed'] = completed; }
    let done = completed[sid] as Object[];
    if (!Array.isArray(done)) { done = []; completed[sid] = done; }
    done.push(JSON.parse(JSON.stringify(pun)) as Object);
    completed[sid] = done;
    up['completed'] = completed;

    list.splice(idx, 1);
    active[sid] = list;
    up['active'] = active;
    d['userPunishments'] = up;
    ClassApi.pushLog(d, '完成惩罚', sid, name, finalGold, curScore,
      `惩罚: ${pun['name']}, 结果: ${success ? 'success' : 'fail'}, 金币: ${finalGold}`);
    await ClassApi.save(JSON.stringify(d));
    return `✓ 惩罚完成，获得 ${finalGold} 金币`;
  }

  // ---------- 金币兑换 ----------

  static async exchange(sid: string, amount: number, scoreToGold: boolean): Promise<string> {
    if (sid.length === 0) return '先填学号';
    if (amount <= 0) return '请输入有效数量';
    const json = await ClassApi.load();
    const d = JSON.parse(json) as Record<string, Object>;
    const scores = d['scores'] as Record<string, Object>;
    if (scores === undefined || scores[sid] === undefined) return '没有学号 ' + sid;
    const row = scores[sid];
    let name = '学号' + sid;
    let curScore = 0;
    if (Array.isArray(row)) {
      const arr = row as Object[];
      name = arr[0] as string;
      curScore = arr[1] as number;
    } else {
      const o = row as Record<string, Object>;
      if (o['name'] !== undefined) name = o['name'] as string;
      if (o['score'] !== undefined) curScore = o['score'] as number;
    }
    let golds = d['gold'] as Record<string, Object>;
    if (golds === undefined) { golds = {}; d['gold'] = golds; }
    let entry = golds[sid] as Record<string, Object>;
    if (entry === undefined) { entry = { 'amount': 0 }; golds[sid] = entry; }
    const curGold = entry['amount'] !== undefined ? entry['amount'] as number : 0;
    let rate = d['exchangeRate'] as Record<string, Object>;
    if (rate === undefined) { rate = {}; d['exchangeRate'] = rate; }
    let s2g = rate['score_to_gold'] !== undefined ? rate['score_to_gold'] as number : 0.1;
    let g2s = rate['gold_to_score'] !== undefined ? rate['gold_to_score'] as number : 1;
    if (s2g <= 0) s2g = 0.1;
    if (g2s <= 0) g2s = 1;

    let gainText = '';
    if (scoreToGold) {
      if (amount > curScore) return `学分不足（当前 ${curScore}）`;
      const gold = amount * s2g;
      if (Array.isArray(row)) (row as Object[])[1] = curScore - amount;
      else (row as Record<string, Object>)['score'] = curScore - amount;
      entry['amount'] = curGold + gold;
      entry['last_updated'] = ClassApi.nowText();
      golds[sid] = entry;
      d['gold'] = golds;
      ClassApi.pushLog(d, '分数调整', sid, name, -amount, curScore - amount, `兑换金币 ${gold.toFixed(2)}`);
      gainText = `获得 ${gold.toFixed(2)} 金币`;
    } else {
      if (amount > curGold) return `金币不足（当前 ${curGold}）`;
      const score = amount * g2s;
      entry['amount'] = curGold - amount;
      entry['last_updated'] = ClassApi.nowText();
      golds[sid] = entry;
      d['gold'] = golds;
      if (Array.isArray(row)) (row as Object[])[1] = curScore + score;
      else (row as Record<string, Object>)['score'] = curScore + score;
      ClassApi.pushLog(d, '分数调整', sid, name, score, curScore + score, `用 ${amount} 金币兑换`);
      gainText = `获得 ${score.toFixed(2)} 学分`;
    }
    s2g = s2g * (0.95 + Math.random() * 0.1);
    g2s = g2s * (0.95 + Math.random() * 0.1);
    rate['score_to_gold'] = s2g;
    rate['gold_to_score'] = g2s;
    rate['last_updated'] = ClassApi.nowText();
    d['exchangeRate'] = rate;
    await ClassApi.save(JSON.stringify(d));
    return `✓ 兑换成功，${gainText}（新汇率 1 学分 = ${s2g.toFixed(2)} 金币）`;
  }

  // ---------- 账号 ----------

  static async changeDisplayName(username: string, newName: string): Promise<string> {
    if (username.length === 0) return '先填用户名';
    if (newName.trim().length === 0) return '显示名称不能为空';
    const json = await ClassApi.load();
    const d = JSON.parse(json) as Record<string, Object>;
    const users = d['users'] as Record<string, Object>;
    if (users === undefined || users[username] === undefined) return '找不到用户 ' + username;
    const u = users[username] as Record<string, Object>;
    u['display_name'] = newName.trim();
    users[username] = u;
    d['users'] = users;
    await ClassApi.save(JSON.stringify(d));
    return `✓ 显示名称已改为「${newName}」`;
  }

  static async changePassword(username: string, oldPass: string, newPass: string, confirm: string): Promise<string> {
    if (username.length === 0) return '先填用户名';
    if (newPass !== confirm) return '两次输入的新密码不一致';
    if (newPass.length < 4) return '新密码长度不能少于 4 位';
    const json = await ClassApi.load();
    const d = JSON.parse(json) as Record<string, Object>;
    const users = d['users'] as Record<string, Object>;
    if (users === undefined || users[username] === undefined) return '找不到用户 ' + username;
    const u = users[username] as Record<string, Object>;
    const stored = u['password'] !== undefined ? u['password'] as string : '';
    const hash = Sha256.hex(oldPass);
    const ok = stored.startsWith('hashed:') ? stored.substring(7) === hash : stored === oldPass;
    if (!ok) return '当前密码错误';
    u['password'] = 'hashed:' + Sha256.hex(newPass);
    users[username] = u;
    d['users'] = users;
    await ClassApi.save(JSON.stringify(d));
    return '✓ 密码已修改（sha256 存储）';
  }

  // ---------- 备份导入 ----------

  static async importBackup(text: string): Promise<string> {
    if (text.trim().length === 0) return '先粘贴备份 JSON';
    let incoming: Record<string, Object>;
    try {
      const raw = JSON.parse(text) as Record<string, Object>;
      incoming = raw;
      if (raw['scores'] === undefined && raw['data'] !== undefined) {
        incoming = raw['data'] as Record<string, Object>;
      }
    } catch (e) {
      return 'JSON 格式不对';
    }
    const json = await ClassApi.load();
    const d = JSON.parse(json) as Record<string, Object>;
    let n = 0;
    Object.keys(incoming).forEach((k: string) => {
      if (k === 'METADATA') return;
      const v = incoming[k];
      if (k === 'logs' && Array.isArray(v)) {
        const arr = v as Object[];
        const old = d['logs'] as Object[];
        const all: Object[] = [];
        arr.forEach((x: Object) => all.push(x));
        if (Array.isArray(old)) old.forEach((x: Object) => all.push(x));
        all.sort((a: Object, b: Object) => {
          const ta = (a as Record<string, Object>)['timestamp'] !== undefined ? (a as Record<string, Object>)['timestamp'] as string : '';
          const tb = (b as Record<string, Object>)['timestamp'] !== undefined ? (b as Record<string, Object>)['timestamp'] as string : '';
          return tb > ta ? 1 : (tb < ta ? -1 : 0);
        });
        d['logs'] = all.slice(0, 2000);
      } else if (v !== undefined && typeof v === 'object' && !Array.isArray(v) && d[k] !== undefined && typeof d[k] === 'object' && !Array.isArray(d[k])) {
        const target = d[k] as Record<string, Object>;
        const src = v as Record<string, Object>;
        Object.keys(src).forEach((k2: string) => { target[k2] = src[k2]; });
        d[k] = target;
      } else {
        d[k] = v;
      }
      n++;
    });
    await ClassApi.save(JSON.stringify(d));
    return `✓ 已导入 ${n} 个数据键（日志合并后最多 2000 条）`;
  }

  /** 惩罚列表（指定学号） */
  static punLines(json: string, sid: string): string[] {
    const out: string[] = [];
    try {
      const d = JSON.parse(json) as Record<string, Object>;
      const up = d['userPunishments'] as Record<string, Object>;
      if (up === undefined) return out;
      const active = up['active'] as Record<string, Object>;
      if (active !== undefined && active[sid] !== undefined) {
        const list = active[sid] as Object[];
        if (Array.isArray(list)) {
          list.forEach((v: Object) => {
            const p = v as Record<string, Object>;
            out.push(`📋 [${p['id']}] ${p['name']} [${p['rarity']}] 截止 ${p['deadline']} 成功 +${p['success_gold']} / 失败 ${p['fail_gold']}`);
          });
        }
      }
      const completed = up['completed'] as Record<string, Object>;
      if (completed !== undefined && completed[sid] !== undefined) {
        const done = completed[sid] as Object[];
        if (Array.isArray(done)) {
          done.forEach((v: Object) => {
            const p = v as Record<string, Object>;
            out.push(`🏁 ${p['name']} ${p['result']} ${p['final_gold']} 金币 见证 ${p['witness']}`);
          });
        }
      }
    } catch (e) {
      out.push('惩罚数据解析失败');
    }
    return out;
  }

  /** 惩罚池文本 */
  static punishmentPoolLines(json: string): string[] {
    const out: string[] = [];
    try {
      const d = JSON.parse(json) as Record<string, Object>;
      const puns = d['punishments'] as Record<string, Object>;
      if (puns === undefined) return out;
      const root = puns['punishments'] as Record<string, Object>;
      if (root === undefined) return out;
      Object.keys(root).forEach((rarity: string) => {
        const list = root[rarity] as Object[];
        if (Array.isArray(list)) {
          list.forEach((v: Object) => {
            const p = v as Record<string, Object>;
            out.push(`[${rarity}] ${p['name']}（概率 ${p['probability']}%）${p['description']}`);
          });
        }
      });
    } catch (e) {
      out.push('惩罚池解析失败');
    }
    return out;
  }

  /** 排名：个人 / 分组 / 组内 / 分数分布 */
  static rankLines(json: string): string[] {
    const out: string[] = [];
    try {
      const rows = ClassApi.rowsOf(json).sort((a: ScoreRow, b: ScoreRow) => b.score - a.score);
      rows.slice(0, 20).forEach((r: ScoreRow, i: number) => {
        out.push(`👤 ${i + 1}. ${r.name}（${r.sid}） ${r.score}`);
      });
      const d = JSON.parse(json) as Record<string, Object>;
      const groups = d['groups'] as Record<string, Object>;
      const scores = d['scores'] as Record<string, Object>;
      if (groups !== undefined) {
        const stats: Record<string, Object>[] = [];
        Object.keys(groups).forEach((g: string) => {
          const members = groups[g] as Object[];
          if (!Array.isArray(members)) return;
          let sum = 0; let cnt = 0;
          const list: string[] = [];
          members.forEach((m: Object) => {
            const sid = m as string;
            if (sid === '0' || scores === undefined || scores[sid] === undefined) return;
            const row = scores[sid];
            let nm = sid; let sc = 0;
            if (Array.isArray(row)) { nm = (row as Object[])[0] as string; sc = (row as Object[])[1] as number; }
            else {
              const o = row as Record<string, Object>;
              if (o['name'] !== undefined) nm = o['name'] as string;
              if (o['score'] !== undefined) sc = o['score'] as number;
            }
            sum += sc; cnt++;
            list.push(`${nm} ${sc}`);
          });
          if (cnt > 0) stats.push({ 'name': g, 'avg': sum / cnt, 'count': cnt, 'members': list.join('、') });
        });
        stats.sort((a: Record<string, Object>, b: Record<string, Object>) =>
          (b['avg'] as number) - (a['avg'] as number));
        stats.forEach((s: Record<string, Object>, i: number) => {
          out.push(`👥 ${i + 1}. ${s['name']} 均分 ${(s['avg'] as number).toFixed(1)} · ${s['count']} 人 · ${s['members']}`);
        });
      }
      const values = rows.map((r: ScoreRow) => r.score);
      const ranges: number[] = [0, 60, 80, 100, 120, 140, 160, 180, 200, 100000];
      for (let i = 0; i < ranges.length - 1; i++) {
        const c = values.filter((v: number) => v >= ranges[i] && v < ranges[i + 1]).length;
        out.push(`📊 ${ranges[i]}-${ranges[i + 1] === 100000 ? '∞' : ranges[i + 1]} 分: ${c} 人`);
      }
      const avg = values.length > 0 ? values.reduce((a: number, b: number) => a + b, 0) / values.length : 0;
      out.push(`平均分 ${avg.toFixed(2)} · 共 ${values.length} 人`);
    } catch (e) {
      out.push('排名数据解析失败');
    }
    return out;
  }

  /** 金币汇率 + 抽奖记录 + 奖励池 */
  static goldLines(json: string): string[] {
    const out: string[] = [];
    try {
      const d = JSON.parse(json) as Record<string, Object>;
      const rate = d['exchangeRate'] as Record<string, Object>;
      if (rate !== undefined) {
        const s2g = rate['score_to_gold'] !== undefined ? rate['score_to_gold'] as number : 0.1;
        const g2s = rate['gold_to_score'] !== undefined ? rate['gold_to_score'] as number : 1;
        out.push(`📈 1 学分 = ${s2g.toFixed(2)} 金币 · 1 金币 = ${g2s.toFixed(2)} 学分 · 更新 ${rate['last_updated']}`);
      }
      const logs = d['logs'] as Object[];
      if (Array.isArray(logs)) {
        let n = 0;
        for (const v of logs) {
          const l = v as Record<string, Object>;
          const a = l['action'] !== undefined ? l['action'] as string : '';
          if (a !== '抽奖消耗' && a !== '十连抽消耗') continue;
          out.push(`🎰 ${l['timestamp']} ${l['student_name']} ${l['reason']}`);
          if (++n >= 20) break;
        }
      }
      const rewards = d['rewards'] as Record<string, Object>;
      if (rewards !== undefined) {
        Object.keys(rewards).forEach((rarity: string) => {
          if (rarity === 'hidden_rewards') return;
          const list = rewards[rarity] as Object[];
          if (!Array.isArray(list)) return;
          list.forEach((v: Object) => {
            const r = v as Record<string, Object>;
            out.push(`🎁 [${rarity}] ${r['name']}（${r['probability']}%）${r['description']}`);
          });
        });
        const hidden = rewards['hidden_rewards'] as Object[];
        if (Array.isArray(hidden)) {
          hidden.forEach((v: Object) => {
            const r = v as Record<string, Object>;
            out.push(`🎁 [SP] ${r['name']}（${r['probability']}%）${r['description']}`);
          });
        }
      }
    } catch (e) {
      out.push('金币数据解析失败');
    }
    return out;
  }

  private static nowText(): string {
    const d = new Date();
    const p = (n: number): string => n.toString().padStart(2, '0');
    return `${d.getFullYear().toString().substring(2)}.${p(d.getMonth() + 1)}.${p(d.getDate())} ` +
      `${p(d.getHours())}:${p(d.getMinutes())}:${p(d.getSeconds())}`;
  }

  static async journal(sid: number): Promise<string> {
    const r = await Api.request(`/api/class/${Api.classId}/journal/${sid}`, http.RequestMethod.GET);
    if (!r.ok()) throw new Error('读取历程失败');
    const o = JSON.parse(r.body) as Record<string, Object>;
    return o['journal'] !== undefined ? o['journal'] as string : '';
  }

  static async journalAdd(sid: number, text: string): Promise<void> {
    const payload: Record<string, Object> = { 'student_id': sid.toString(), 'content': text };
    const r = await Api.request(`/api/class/${Api.classId}/journal`, http.RequestMethod.POST,
      JSON.stringify(payload));
    if (!r.ok()) throw new Error('追加失败 HTTP ' + r.code);
  }

  static logsText(json: string, limit: number): string[] {
    const out: string[] = [];
    try {
      const d = JSON.parse(json) as Record<string, Object>;
      const logs = d['logs'] as Object[];
      if (logs === undefined) return out;
      for (let i = 0; i < Math.min(logs.length, limit); i++) {
        const l = logs[i] as Record<string, Object>;
        const a = l['action'] !== undefined ? l['action'] as string : '';
        const n = l['student_name'] !== undefined ? l['student_name'] as string : '';
        const t = l['timestamp'] !== undefined ? l['timestamp'] as string : '';
        const r = l['reason'] !== undefined ? l['reason'] as string : '';
        const c = l['score_change'] !== undefined ? l['score_change'] as number : 0;
        out.push(`${t} · ${a} · ${n} ${c >= 0 ? '+' : ''}${c} · ${r}`);
      }
    } catch (e) {
      // 忽略坏数据
    }
    return out;
  }

  /** 职位 / 考试 / 汇报的纯文本视图（网页端对应页在移动端先给只读） */
  static extraLines(json: string): string[] {
    const out: string[] = [];
    try {
      const d = JSON.parse(json) as Record<string, Object>;
      const pos = d['positions'] as Record<string, Object>;
      if (pos !== undefined) {
        const list = pos['list'] as Record<string, Object>;
        if (list !== undefined) {
          Object.keys(list).forEach((name) => {
            const item = list[name] as Record<string, Object>;
            const members = item['members'] as Object[];
            const salary = item['salary'] !== undefined ? item['salary'] as number : 0;
            const who = Array.isArray(members) && members.length > 0 ? members.join('、') : '（空缺）';
            out.push(`👔 ${name}  月薪 ${salary} · ${who}`);
          });
        }
        out.push('上次发薪: ' + (pos['lastPayDate'] !== undefined ? pos['lastPayDate'] as string : '从未'));
      }
      const exams = d['examScores'] as Record<string, Object>;
      if (exams !== undefined) {
        Object.keys(exams).forEach((sid) => {
          const arr = exams[sid] as Object[];
          if (!Array.isArray(arr)) return;
          for (const e of arr) {
            const o = e as Record<string, Object>;
            const subject = o['subject'] !== undefined ? o['subject'] as string : '';
            const name = o['name'] !== undefined ? o['name'] as string : '';
            const sc = o['score'] !== undefined ? o['score'] as number : 0;
            const full = o['full'] !== undefined ? o['full'] as number : 0;
            out.push(`📝 ${sid} ${subject} ${name} ${sc}/${full}`);
          }
        });
      }
      const dr = d['dailyReport'] as Record<string, Object>;
      if (dr !== undefined) {
        Object.keys(dr).forEach((day) => {
          const o = dr[day] as Record<string, Object>;
          const done = o['allReported'] !== undefined ? o['allReported'] as boolean : false;
          out.push(`📋 ${day} 汇报: ${done ? '✅ 已全部汇报' : '⭕ 未完成'}`);
        });
      }
      out.push(`💾 整班数据 ${json.length} 字节（备份=原样导出这段 JSON）`);
    } catch (e) {
      out.push('数据解析失败');
    }
    return out;
  }

  /** 自动事件列表文本 */
  static eventLines(json: string): string[] {
    const out: string[] = [];
    try {
      const d = JSON.parse(json) as Record<string, Object>;
      const events = d['autoEvents'] as Object[];
      if (Array.isArray(events)) {
        events.forEach((v, i) => {
          const e = v as Record<string, Object>;
          const freq = e['frequency'] !== undefined ? e['frequency'] as string : 'daily';
          let when = '';
          if (freq === 'weekly') when = '周' + e['dayOfWeek'];
          if (freq === 'monthly') when = e['dayOfMonth'] + ' 日';
          const targets = e['targets'] as Object[];
          const who = Array.isArray(targets) ? targets.join(',') : '';
          const change = e['change'] !== undefined ? e['change'] as number : 0;
          out.push(`[${i}] ${e['name']}  ${freq} ${when}  ${change >= 0 ? '+' : ''}${change}  ${who}`);
        });
      }
    } catch (e) {
      out.push('事件数据解析失败');
    }
    return out;
  }

  /** 执行到期事件：daily/weekly/monthly，按 targets 解析 all/group:/学号，写日志并整包保存 */
  static async runAutoEvents(): Promise<string> {
    const json = await ClassApi.load();
    const d = JSON.parse(json) as Record<string, Object>;
    const events = d['autoEvents'] as Object[];
    if (!Array.isArray(events) || events.length === 0) return '（还没有自动事件）';

    const now = new Date();
    const key = `${now.getFullYear()}-${(now.getMonth() + 1).toString().padStart(2, '0')}-` +
      now.getDate().toString().padStart(2, '0');
    let scores = d['scores'] as Record<string, Object>;
    const groups = d['groups'] as Record<string, Object>;
    let applied = 0;

    for (const v of events) {
      const e = v as Record<string, Object>;
      const freq = e['frequency'] !== undefined ? e['frequency'] as string : 'daily';
      let due = false;
      if (freq === 'daily') due = true;
      else if (freq === 'weekly') due = now.getDay() === (e['dayOfWeek'] !== undefined ? e['dayOfWeek'] as number : 1);
      else if (freq === 'monthly') due = now.getDate() === (e['dayOfMonth'] !== undefined ? e['dayOfMonth'] as number : 1);
      if (!due) continue;
      const lastRun = (e['lastRun'] !== undefined ? e['lastRun'] : {}) as Record<string, Object>;
      const ran = lastRun[key] !== undefined && (lastRun[key] as boolean);
      if (ran) continue;

      const ids: string[] = [];
      const targets = e['targets'] as Object[];
      if (Array.isArray(targets)) {
        for (const t of targets) {
          const tg = t as string;
          if (tg === 'all') Object.keys(scores).forEach((sid) => ids.push(sid));
          else if (tg.startsWith('group:')) {
            const mem = groups[tg.substring(6)] as Object[];
            if (Array.isArray(mem)) mem.forEach((m) => ids.push(m as string));
          } else ids.push(tg);
        }
      }
      const change = e['change'] !== undefined ? e['change'] as number : 0;
      const reason = e['reason'] !== undefined ? e['reason'] as string : '自动事件';
      const seen: string[] = [];
      for (const sid of ids) {
        if (sid === '0' || seen.indexOf(sid) >= 0) continue;
        seen.push(sid);
        if (scores[sid] === undefined) continue;
        const row = scores[sid];
        let name = '学号' + sid;
        let newScore = 0;
        if (Array.isArray(row)) {
          const arr = row as Object[];
          name = arr[0] as string;
          newScore = (arr[1] as number) + change;
          arr[1] = newScore;
        } else {
          const o = row as Record<string, Object>;
          if (o['name'] !== undefined) name = o['name'] as string;
          const old = o['score'] !== undefined ? o['score'] as number : 0;
          newScore = old + change;
          o['score'] = newScore;
        }
        let logs = d['logs'] as Object[];
        if (!Array.isArray(logs)) logs = [];
        logs.unshift({
          'timestamp': `${key} ${now.getHours().toString().padStart(2, '0')}:${now.getMinutes().toString().padStart(2, '0')}:00`,
          'action': '自动事件', 'student_id': sid, 'student_name': name,
          'score_change': change, 'current_score': newScore, 'reason': reason,
          'page': 'harmony', 'user_role': 'system'
        });
        d['logs'] = logs.length > 2000 ? logs.slice(0, 2000) : logs;
        applied++;
      }
      lastRun[key] = true;
      e['lastRun'] = lastRun;
    }
    d['scores'] = scores;
    d['autoEvents'] = events;
    await ClassApi.save(JSON.stringify(d));
    return `✓ 执行完成：改动 ${applied} 人次`;
  }

  /** 分组列表文本（含人数与组均分） */
  static groupLines(json: string): string[] {
    const out: string[] = [];
    try {
      const d = JSON.parse(json) as Record<string, Object>;
      const groups = d['groups'] as Record<string, Object>;
      const scores = d['scores'] as Record<string, Object>;
      if (groups === undefined) return ['（还没有分组）'];
      Object.keys(groups).forEach((g) => {
        const mem = groups[g] as Object[];
        let sum = 0;
        const names: string[] = [];
        if (Array.isArray(mem)) {
          mem.forEach((sid) => {
            const row = scores[sid as string];
            let sc = 0;
            let nm = '学号' + (sid as string);
            if (Array.isArray(row)) { nm = (row as Object[])[0] as string; sc = (row as Object[])[1] as number; }
            else if (row !== undefined) {
              const o = row as Record<string, Object>;
              if (o['name'] !== undefined) nm = o['name'] as string;
              sc = o['score'] !== undefined ? o['score'] as number : 0;
            }
            sum += sc; names.push(nm);
          });
        }
        const n = Array.isArray(mem) ? mem.length : 0;
        out.push(`▸ ${g}（${n} 人，均分 ${n > 0 ? (sum / n).toFixed(1) : '0'}）  ${names.join('、')}`);
      });
    } catch (e) {
      out.push('分组数据解析失败');
    }
    return out;
  }

  /** 分组增删加移：op = create / delete / add / remove */
  static async groupEdit(name: string, sid: string, op: string): Promise<string> {
    const json = await ClassApi.load();
    const d = JSON.parse(json) as Record<string, Object>;
    let groups = d['groups'] as Record<string, Object>;
    if (groups === undefined) { groups = {}; }
    if (op === 'create') {
      if (groups[name] !== undefined) return `分组已存在：${name}`;
      groups[name] = [];
    } else if (op === 'delete') {
      if (groups[name] === undefined) return `没有这个分组：${name}`;
      const fresh: Record<string, Object> = {};
      Object.keys(groups).forEach((k) => { if (k !== name) fresh[k] = groups[k] as Object; });
      groups = fresh;
    } else {
      if (groups[name] === undefined) return `没有这个分组：${name}`;
      const mem = (groups[name] !== undefined ? groups[name] : []) as Object[];
      const ids: string[] = Array.isArray(mem) ? mem.map((x) => x as string) : [];
      const list: Object[] = [];
      ids.forEach((x) => { if (op === 'add' ? true : x !== sid) list.push(x); });
      if (op === 'add' && ids.indexOf(sid) < 0) list.push(sid);
      groups[name] = list;
    }
    d['groups'] = groups;
    await ClassApi.save(JSON.stringify(d));
    return `✓ 分组「${name}」已更新`;
  }

  /** 每日汇报状态文本 */
  static reportText(json: string): string[] {
    const out: string[] = [];
    try {
      const d = JSON.parse(json) as Record<string, Object>;
      const dr = d['dailyReport'] as Record<string, Object>;
      const now = new Date();
      const key = `${now.getFullYear()}-${(now.getMonth() + 1).toString().padStart(2, '0')}-${now.getDate().toString().padStart(2, '0')}`;
      const today = dr !== undefined ? dr[key] as Record<string, Object> : undefined;
      if (today === undefined) out.push('今日：还没有记录');
      else out.push(`今日：${(today['allReported'] as boolean) ? '✅ 全部已汇报' : '⏳ 进行中'}  最后 ${today['lastReportTime'] !== undefined ? today['lastReportTime'] as string : '—'}`);
      if (dr !== undefined) {
        Object.keys(dr).slice(-7).forEach((k) => {
          const o = dr[k] as Record<string, Object>;
          out.push(`  ${k}  ${(o['allReported'] as boolean) ? '全部已汇报' : '未全部汇报'}`);
        });
      }
    } catch (e) {
      out.push('汇报数据解析失败');
    }
    return out;
  }

  /** 全部已汇报 / 重置 */
  static async reportWrite(op: string): Promise<string> {
    const json = await ClassApi.load();
    const d = JSON.parse(json) as Record<string, Object>;
    let dr = d['dailyReport'] as Record<string, Object>;
    if (dr === undefined) dr = {};
    const now = new Date();
    const key = `${now.getFullYear()}-${(now.getMonth() + 1).toString().padStart(2, '0')}-${now.getDate().toString().padStart(2, '0')}`;
    if (op === 'reset') {
      const fresh: Record<string, Object> = {};
      Object.keys(dr).forEach((k) => { if (k !== key) fresh[k] = dr[k] as Object; });
      dr = fresh;
    }
    else {
      const t: Record<string, Object> = {};
      t['allReported'] = true;
      t['lastReportTime'] = `${now.getHours().toString().padStart(2, '0')}:${now.getMinutes().toString().padStart(2, '0')}:00`;
      dr[key] = t;
    }
    d['dailyReport'] = dr;
    await ClassApi.save(JSON.stringify(d));
    return op === 'reset' ? '✓ 已重置今日汇报' : '✓ 已标记全班已汇报';
  }

  /** 批量加减全班（写日志） */
  static async reportBatch(value: number, reason: string): Promise<string> {
    const json = await ClassApi.load();
    const d = JSON.parse(json) as Record<string, Object>;
    const scores = d['scores'] as Record<string, Object>;
    let logs = d['logs'] as Object[];
    if (!Array.isArray(logs)) logs = [];
    const now = new Date();
    const key = `${now.getFullYear()}-${(now.getMonth() + 1).toString().padStart(2, '0')}-${now.getDate().toString().padStart(2, '0')}`;
    let n = 0;
    Object.keys(scores).forEach((sid) => {
      if (sid === '0') return;
      const row = scores[sid];
      let name = '学号' + sid;
      let ns = 0;
      if (Array.isArray(row)) {
        const arr = row as Object[];
        name = arr[0] as string;
        ns = (arr[1] as number) + value;
        arr[1] = ns;
      } else {
        const o = row as Record<string, Object>;
        if (o['name'] !== undefined) name = o['name'] as string;
        ns = (o['score'] !== undefined ? o['score'] as number : 0) + value;
        o['score'] = ns;
      }
      logs.unshift({
        'timestamp': `${key} ${now.getHours().toString().padStart(2, '0')}:${now.getMinutes().toString().padStart(2, '0')}:00`,
        'action': '每日汇报批量加分', 'student_id': sid, 'student_name': name,
        'score_change': value, 'current_score': ns,
        'reason': reason.length > 0 ? reason : '每日汇报', 'page': 'harmony', 'user_role': 'teacher'
      });
      n++;
    });
    d['logs'] = logs.length > 2000 ? logs.slice(0, 2000) : logs;
    d['scores'] = scores;
    let dr = d['dailyReport'] as Record<string, Object>;
    if (dr === undefined) dr = {};
    const t: Record<string, Object> = {};
    t['allReported'] = true;
    t['lastReportTime'] = `${now.getHours().toString().padStart(2, '0')}:${now.getMinutes().toString().padStart(2, '0')}:00`;
    dr[key] = t;
    d['dailyReport'] = dr;
    await ClassApi.save(JSON.stringify(d));
    return `✓ 已对 ${n} 人批量 ${value > 0 ? '+' : ''}${value}`;
  }

  /** 已登记 UID 列表 */
  static async uuidsText(): Promise<string[]> {
    const out: string[] = [];
    try {
      const r = await Api.request(`/api/class/${Api.classId}/uuids`, http.RequestMethod.GET);
      if (!r.ok()) throw new Error('HTTP ' + r.code);
      const o = JSON.parse(r.body) as Record<string, Object>;
      const map = o['uuids'] as Record<string, Object>;
      if (map === undefined) return ['（还没有登记任何卡片）'];
      Object.keys(map).forEach((sid) => {
        const bytes = map[sid] as Object[];
        const parts: string[] = [];
        if (Array.isArray(bytes)) {
          bytes.forEach((b) => parts.push((b as number).toString(16).toUpperCase().padStart(2, '0')));
        }
        out.push(`${sid}  →  ${parts.join(':')}`);
      });
    } catch (e) {
      out.push('UID 读取失败：' + (e as Error).message);
    }
    return out.length > 0 ? out : ['（还没有登记任何卡片）'];
  }

  /** 绑定 UID 到学号 */
  static async bindUid(uid: string, sid: number): Promise<string> {
    const body: Record<string, Object> = {};
    body['uid'] = uid;
    body['student_id'] = sid;
    try {
      const r = await Api.request(`/api/class/${Api.classId}/uuids/add`, http.RequestMethod.POST,
        JSON.stringify(body));
      if (!r.ok()) return '绑定失败：HTTP ' + r.code;
      return `✓ 已绑定 ${uid} → ${sid}`;
    } catch (e) {
      return '绑定失败：' + (e as Error).message;
    }
  }
}
