// ========================================
// OpenStu v0.46.1 (C++) · UUID 子系统：二进制三维表
// 与 netlify/functions/uuids.js 逐字节一致：
//   UUFS | ver(u32 BE) | students(u16 LE) | nSubj(u8) | counts[nSubj](u8) | cells
//   cells = students × sum(counts) × 7 字节，学号优先
//   偏移 = (sid * total + prefix[subject] + type) * 7
//   全 0 = 该格没绑卡
// 存储：班级桶 uuids3 键（base64）；旧的 uuids 键 { 学号: [7字节] } 只读兼容。
// ========================================
#pragma once
#include <string>
#include <vector>
#include <map>
#include <set>
#include <algorithm>

#include "third_party/json.hpp"
#include "src/core.h"
#include "src/crypto.h"
#include "src/store.h"

namespace osc {

inline constexpr const char* UUID_KEY = "uuids";
inline constexpr const char* UUID3_KEY = "uuids3";
inline constexpr size_t UID_LENGTH = 7;
inline constexpr uint32_t UUFS_VER_BASE = 0xFFFFFFFFu;
inline constexpr uint32_t UUFS_VER_HI = 0xFFFFu;
inline constexpr uint32_t UUFS_VERSION = 0;

inline uint32_t uufsEncodeVersion(uint32_t v) { return UUFS_VER_BASE - v; }
inline uint32_t uufsDecodeVersion(uint32_t code) { return UUFS_VER_BASE - code; }

// 7 字节 → 'AA:BB:CC:DD'（4 字节卡自动去掉前导 00）
inline std::string uidToHex(const std::vector<uint8_t>& bytes) {
  std::string out;
  bool started = false;
  for (size_t i = 0; i < bytes.size(); ++i) {
    if (!started && bytes[i] == 0 && i + 1 < bytes.size()) continue;
    started = true;
    char buf[3];
    snprintf(buf, sizeof(buf), "%02X", bytes[i]);
    if (!out.empty()) out += ':';
    out += buf;
  }
  return out;
}

inline std::string compactHex(const std::vector<uint8_t>& bytes) {
  std::string out;
  for (uint8_t b : bytes) {
    char buf[3];
    snprintf(buf, sizeof(buf), "%02X", b);
    out += buf;
  }
  return out;
}

struct UuidHit {
  int sid = -1;
  int subject = -1;
  int type = -1;
  bool legacy = false;
};

struct UuidStore {
  uint32_t version = UUFS_VERSION;
  std::vector<int> counts;
  std::vector<int> prefix;
  int total = 0;
  int students = 0;
  std::vector<uint8_t> buf;
  std::map<int, std::vector<uint8_t>> legacy;
  std::map<std::string, UuidHit> index;
};

inline std::vector<int> uuidCountsFromMeta(const json& meta) {
  std::vector<int> counts;
  int n = meta.is_object() && meta.contains("subjectCount") && meta["subjectCount"].is_number()
              ? meta["subjectCount"].get<int>() : 0;
  if (n < 0) n = 0;
  for (int i = 0; i < n; ++i) {
    int len = 0;
    if (meta.contains("types") && meta["types"].is_object()) {
      std::string key = std::to_string(i);
      if (meta["types"].contains(key) && meta["types"][key].is_array())
        len = (int)meta["types"][key].size();
    }
    counts.push_back(len);
  }
  return counts;
}

inline void uuidLayout(const std::vector<int>& counts, std::vector<int>& prefix, int& total) {
  prefix.assign(counts.size(), 0);
  for (size_t i = 1; i < counts.size(); ++i) prefix[i] = prefix[i - 1] + counts[i - 1];
  total = 0;
  for (int c : counts) total += c;
}

inline UuidStore emptyUuidStore(const std::vector<int>& counts, int students) {
  UuidStore s;
  s.counts = counts;
  uuidLayout(counts, s.prefix, s.total);
  s.students = students > 0 ? students : 0;
  s.buf.assign((size_t)s.students * (size_t)s.total * UID_LENGTH, 0);
  return s;
}

inline long uuidCellOffset(const UuidStore& s, int sid, int subject, int type) {
  if (s.total == 0 || sid < 0 || sid >= s.students) return -1;
  if (subject < 0 || subject >= (int)s.counts.size()) return -1;
  if (type < 0 || type >= s.counts[subject]) return -1;
  return (long)(sid * s.total + s.prefix[subject] + type) * (long)UID_LENGTH;
}

inline bool uuidAt(const UuidStore& s, int sid, int subject, int type, std::vector<uint8_t>& out) {
  long off = uuidCellOffset(s, sid, subject, type);
  if (off < 0 || off + (long)UID_LENGTH > (long)s.buf.size()) return false;
  bool used = false;
  out.assign(s.buf.begin() + off, s.buf.begin() + off + UID_LENGTH);
  for (uint8_t b : out) if (b != 0) { used = true; break; }
  return used;
}

inline void buildUuidIndex(UuidStore& s) {
  s.index.clear();
  if (s.total > 0) {
    for (int sid = 0; sid < s.students; ++sid) {
      for (int sub = 0; sub < (int)s.counts.size(); ++sub) {
        for (int t = 0; t < s.counts[sub]; ++t) {
          long off = (long)(sid * s.total + s.prefix[sub] + t) * (long)UID_LENGTH;
          if (off + (long)UID_LENGTH > (long)s.buf.size()) continue;
          std::vector<uint8_t> seg(s.buf.begin() + off, s.buf.begin() + off + UID_LENGTH);
          bool used = false;
          for (uint8_t b : seg) if (b != 0) { used = true; break; }
          if (!used) continue;
          UuidHit hit;
          hit.sid = sid; hit.subject = sub; hit.type = t; hit.legacy = false;
          s.index[compactHex(seg)] = hit;
        }
      }
    }
  }
  for (auto& kv : s.legacy) {
    std::string h = compactHex(kv.second);
    if (s.index.count(h)) continue;
    UuidHit hit;
    hit.sid = kv.first; hit.subject = -1; hit.type = -1; hit.legacy = true;
    s.index[h] = hit;
  }
}

// 按 UID 反查格子，先查新表再查旧表
inline bool findUid(const UuidStore& s, const json& uid, UuidHit& out) {
  std::vector<int> tmp;
  if (!parseUid(uid, tmp)) return false;
  std::vector<uint8_t> bytes(tmp.begin(), tmp.end());
  std::string target = compactHex(bytes);

  auto it = s.index.find(target);
  if (it != s.index.end()) { out = it->second; return true; }
  if (!s.index.empty() || s.total > 0 || !s.legacy.empty()) return false;

  if (s.total > 0) {
    for (int sid = 0; sid < s.students; ++sid)
      for (int sub = 0; sub < (int)s.counts.size(); ++sub)
        for (int t = 0; t < s.counts[sub]; ++t) {
          long off = (long)(sid * s.total + s.prefix[sub] + t) * (long)UID_LENGTH;
          std::vector<uint8_t> seg(s.buf.begin() + off, s.buf.begin() + off + UID_LENGTH);
          bool used = false;
          for (uint8_t b : seg) if (b != 0) { used = true; break; }
          if (!used) continue;
          if (compactHex(seg) == target) {
            out.sid = sid; out.subject = sub; out.type = t; out.legacy = false;
            return true;
          }
        }
  }
  for (auto& kv : s.legacy) {
    if (compactHex(kv.second) == target) {
      out.sid = kv.first; out.subject = -1; out.type = -1; out.legacy = true;
      return true;
    }
  }
  return false;
}

// 写入一个格子；同一张卡不能同时出现在两个格子
inline bool putUid(UuidStore& s, int sid, int subject, int type, const json& uid,
                   bool& added, std::string& hexOut, std::string& err) {
  long off = uuidCellOffset(s, sid, subject, type);
  if (off < 0) { err = "学号 / 学科 / 种类超出范围"; return false; }

  std::vector<int> tmp;
  if (!parseUid(uid, tmp)) { err = "缺少或非法的 uid（1~7 字节）"; return false; }
  std::vector<uint8_t> bytes(tmp.begin(), tmp.end());

  UuidHit hit;
  if (findUid(s, uid, hit)) {
    if (!(hit.sid == sid && hit.subject == subject && hit.type == type)) {
      err = "该 UID 已绑定 " + (hit.legacy
                ? "学号 " + std::to_string(hit.sid) + "（旧表）"
                : "学号 " + std::to_string(hit.sid) + " 学科 " + std::to_string(hit.subject) +
                      " 种类 " + std::to_string(hit.type));
      return false;
    }
  }

  std::vector<uint8_t> prev;
  added = !uuidAt(s, sid, subject, type, prev);
  std::copy(bytes.begin(), bytes.end(), s.buf.begin() + off);

  if (!prev.empty()) s.index.erase(compactHex(prev));
  UuidHit newHit;
  newHit.sid = sid; newHit.subject = subject; newHit.type = type; newHit.legacy = false;
  s.index[compactHex(bytes)] = newHit;
  hexOut = uidToHex(bytes);
  return true;
}

// 宽度或学生数变化时把位流搬到新布局
inline void repackUuidStore(const UuidStore& src, UuidStore& dst) {
  if (src.total == 0) return;
  for (int sid = 0; sid < std::min(src.students, dst.students); ++sid) {
    for (int sub = 0; sub < std::min((int)src.counts.size(), (int)dst.counts.size()); ++sub) {
      int n = std::min(src.counts[sub], dst.counts[sub]);
      for (int t = 0; t < n; ++t) {
        long from = (long)(sid * src.total + src.prefix[sub] + t) * (long)UID_LENGTH;
        long to = (long)(sid * dst.total + dst.prefix[sub] + t) * (long)UID_LENGTH;
        if (from + (long)UID_LENGTH > (long)src.buf.size()) continue;
        std::copy(src.buf.begin() + from, src.buf.begin() + from + UID_LENGTH, dst.buf.begin() + to);
      }
    }
  }
}

struct UuidLayoutBin {
  int students = 0;
  std::vector<int> counts;
  std::vector<uint8_t> cells;
  std::map<int, std::vector<uint8_t>> legacy;
  uint32_t version = UUFS_VERSION;
};

inline UuidLayoutBin parseUuidBinary(const std::vector<uint8_t>& buf) {
  UuidLayoutBin l;
  size_t off = 8;  // magic(4) + ver(4)
  if (buf.size() < off + 3) return l;
  l.students = (int)(buf[off] | (buf[off + 1] << 8));
  off += 2;
  int nSubj = buf[off++];
  for (int i = 0; i < nSubj && off < buf.size(); ++i) l.counts.push_back(buf[off++]);
  int total = 0;
  for (int c : l.counts) total += c;

  size_t cellBytes = (size_t)l.students * (size_t)total * UID_LENGTH;
  size_t end = std::min(off + cellBytes, buf.size());
  l.cells.assign(buf.begin() + off, buf.begin() + end);
  off += cellBytes;

  if (off + 2 <= buf.size()) {
    int n = (int)(buf[off] | (buf[off + 1] << 8));
    off += 2;
    for (int i = 0; i < n && off + UID_LENGTH + 2 <= buf.size(); ++i) {
      int sid = (int)(buf[off] | (buf[off + 1] << 8));
      off += 2;
      l.legacy[sid] = std::vector<uint8_t>(buf.begin() + off, buf.begin() + off + UID_LENGTH);
      off += UID_LENGTH;
    }
  }
  return l;
}

inline void saveUuidsStore(LocalStore& store, const UuidStore& s);

inline bool loadUuids(LocalStore& store, const json* meta, int students, UuidStore& out,
                      std::string& err) {
  auto raw = store.get(UUID3_KEY);
  bool hasLayout = false;
  UuidLayoutBin layout;
  if (raw && !raw->empty()) {
    std::vector<uint8_t> saved;
    if (base64Decode(*raw, saved) && saved.size() >= 9 &&
        saved[0] == 'U' && saved[1] == 'U' && saved[2] == 'F' && saved[3] == 'S') {
      uint32_t code = ((uint32_t)saved[4] << 24) | ((uint32_t)saved[5] << 16) |
                      ((uint32_t)saved[6] << 8) | (uint32_t)saved[7];
      if ((code >> 16) == UUFS_VER_HI) {
        uint32_t fileVer = uufsDecodeVersion(code);
        if (fileVer > UUFS_VERSION) {
          err = "数据库太新了：文件是 V" + std::to_string(fileVer) + "，本程序只认到 V" +
                std::to_string(UUFS_VERSION) + "，请先升级程序";
          return false;
        }
        layout = parseUuidBinary(saved);
        layout.version = fileVer;
        hasLayout = true;
      }
    }
  }

  std::vector<int> counts = meta ? uuidCountsFromMeta(*meta)
                                 : (hasLayout ? layout.counts : std::vector<int>{});
  int rows = students > 0 ? students : (hasLayout ? layout.students : 0);
  out = emptyUuidStore(counts, rows);

  if (hasLayout) {
    UuidStore old = emptyUuidStore(layout.counts, layout.students);
    old.buf = layout.cells;
    repackUuidStore(old, out);
    for (auto& kv : layout.legacy) out.legacy[kv.first] = kv.second;
  }

  // 旧 JSON 键 { 学号: [7 字节] }：没进二进制的补进来
  int jsonCount = 0;
  auto legacyRaw = store.get(UUID_KEY);
  if (legacyRaw && !legacyRaw->empty()) {
    try {
      json parsed = json::parse(*legacyRaw);
      if (parsed.is_object()) {
        for (auto it = parsed.begin(); it != parsed.end(); ++it) {
          const std::string& key = it.key();
          bool digits = !key.empty();
          for (char c : key) if (!isdigit((unsigned char)c)) { digits = false; break; }
          if (!digits) continue;
          int sid = atoi(key.c_str());
          std::vector<int> tmp;
          if (!parseUid(it.value(), tmp)) continue;
          ++jsonCount;
          if (out.legacy.count(sid)) continue;
          out.legacy[sid] = std::vector<uint8_t>(tmp.begin(), tmp.end());
        }
      }
    } catch (...) {}
  }

  buildUuidIndex(out);

  // 没有二进制文件、但有 JSON 数据 → 迁移写入；旧版本二进制 → 就地升级
  bool needUpgrade = hasLayout && layout.version < UUFS_VERSION;
  if ((!hasLayout && jsonCount > 0) || needUpgrade) saveUuidsStore(store, out);
  return true;
}

inline void saveUuidsStore(LocalStore& store, const UuidStore& s) {
  int nSubj = (int)s.counts.size();
  std::vector<uint8_t> header(8 + 2 + 1 + nSubj, 0);
  header[0] = 'U'; header[1] = 'U'; header[2] = 'F'; header[3] = 'S';
  uint32_t ver = uufsEncodeVersion(UUFS_VERSION);
  header[4] = (uint8_t)(ver >> 24); header[5] = (uint8_t)(ver >> 16);
  header[6] = (uint8_t)(ver >> 8);  header[7] = (uint8_t)ver;
  header[8] = (uint8_t)(s.students & 0xFF);
  header[9] = (uint8_t)((s.students >> 8) & 0xFF);
  header[10] = (uint8_t)(nSubj & 0xFF);
  for (int i = 0; i < nSubj; ++i) header[11 + i] = (uint8_t)(s.counts[i] & 0xFF);

  std::vector<uint8_t> tail(2 + s.legacy.size() * (2 + UID_LENGTH), 0);
  tail[0] = (uint8_t)(s.legacy.size() & 0xFF);
  tail[1] = (uint8_t)((s.legacy.size() >> 8) & 0xFF);
  size_t i = 0;
  for (auto& kv : s.legacy) {
    size_t base = 2 + i * (2 + UID_LENGTH);
    tail[base] = (uint8_t)(kv.first & 0xFF);
    tail[base + 1] = (uint8_t)((kv.first >> 8) & 0xFF);
    std::copy(kv.second.begin(), kv.second.end(), tail.begin() + base + 2);
    ++i;
  }

  std::vector<uint8_t> full;
  full.insert(full.end(), header.begin(), header.end());
  full.insert(full.end(), s.buf.begin(), s.buf.end());
  full.insert(full.end(), tail.begin(), tail.end());
  store.set(UUID3_KEY, base64Encode(full));
}

// 三层对象：{ "23": { "0": { "1": "12:34:56:78" } } }，旧表放在 "__legacy"
inline json uuidToObject(const UuidStore& s) {
  json out = json::object();
  for (int sid = 0; sid < s.students; ++sid) {
    json perStudent = json::object();
    for (int sub = 0; sub < (int)s.counts.size(); ++sub) {
      json perSubject = json::object();
      for (int t = 0; t < s.counts[sub]; ++t) {
        std::vector<uint8_t> b;
        if (uuidAt(s, sid, sub, t, b)) perSubject[std::to_string(t)] = uidToHex(b);
      }
      if (!perSubject.empty()) perStudent[std::to_string(sub)] = perSubject;
    }
    if (!perStudent.empty()) out[std::to_string(sid)] = perStudent;
  }
  if (!s.legacy.empty()) {
    json legacy = json::object();
    for (auto& kv : s.legacy) legacy[std::to_string(kv.first)] = uidToHex(kv.second);
    out["__legacy"] = legacy;
  }
  return out;
}

// 扁平视图：每个学号取第一张卡
inline json uuidToFlat(const UuidStore& s) {
  json out = json::object();
  for (int sid = 0; sid < s.students; ++sid) {
    bool done = false;
    for (int sub = 0; sub < (int)s.counts.size() && !done; ++sub)
      for (int t = 0; t < s.counts[sub] && !done; ++t) {
        std::vector<uint8_t> b;
        if (uuidAt(s, sid, sub, t, b)) { out[std::to_string(sid)] = uidToHex(b); done = true; }
      }
  }
  for (auto& kv : s.legacy) {
    std::string key = std::to_string(kv.first);
    if (!out.contains(key)) out[key] = uidToHex(kv.second);
  }
  return out;
}

inline int countUids(const UuidStore& s) {
  int n = (int)s.legacy.size();
  if (s.total > 0) {
    for (int sid = 0; sid < s.students; ++sid)
      for (int sub = 0; sub < (int)s.counts.size(); ++sub)
        for (int t = 0; t < s.counts[sub]; ++t) {
          std::vector<uint8_t> b;
          if (uuidAt(s, sid, sub, t, b)) ++n;
        }
  }
  return n;
}

// 整份覆盖旧格式（保留给 POST /uuids 用，写的是 uuids 键）
inline bool saveUuidsMap(LocalStore& store, const json& mapping, json& outUuids, int& count,
                         std::string& err) {
  if (!mapping.is_object()) { err = "uuids 必须是一个 dict（学号 -> UID）"; return false; }
  json normalized = json::object();
  std::set<std::string> conflicts;
  for (auto it = mapping.begin(); it != mapping.end(); ++it) {
    if (it.key() == "__legacy") continue;
    const std::string& key = it.key();
    bool digits = !key.empty();
    for (char c : key) if (!isdigit((unsigned char)c)) { digits = false; break; }
    if (!digits) { err = "非法学号: " + key; return false; }
    int sid = atoi(key.c_str());
    std::vector<int> tmp;
    if (!parseUid(it.value(), tmp)) {
      err = "学号 " + std::to_string(sid) + " 的 UID 非法（需要 1~7 字节）";
      return false;
    }
    json arr = json::array();
    for (int b : tmp) arr.push_back(b);
    normalized[std::to_string(sid)] = arr;
    std::vector<uint8_t> bytes(tmp.begin(), tmp.end());
    conflicts.insert(compactHex(bytes));
  }
  if (conflicts.size() != normalized.size()) {
    err = "存在重复的 UID，同一张卡不能绑定多个学号";
    return false;
  }
  store.set(UUID_KEY, normalized.dump(-1, ' ', false));
  outUuids = normalized;
  count = (int)normalized.size();
  return true;
}

// 绑一张卡：学号 + 学科 + 种类
inline bool addUuid(LocalStore& store, int studentId, const json& uid, const json* meta,
                    int students, int subject, int type, json& out, std::string& err) {
  if (studentId < 0) { err = "缺少或非法的 student_id"; return false; }
  int sid = studentId;
  // 作业系统已初始化时，学号必须落在 1..studentCount。
  // 以前这里只有 std::max(students, sid + 1) 自动扩表，绑 53 号会悄悄把表撑大，
  // 结果卡绑上了却永远刷不了（刷卡走另一条路径会报「无效的学生ID」）。
  if (meta && meta->is_object() && meta->contains("studentCount") &&
      (*meta)["studentCount"].is_number_integer()) {
    int metaCount = (*meta)["studentCount"].get<int>();
    if (metaCount > 0 && (sid < 1 || sid > metaCount)) {
      err = "学号超出范围（本班 1~" + std::to_string(metaCount) + "）";
      return false;
    }
  }
  int rows = std::max(students, sid + 1);
  UuidStore s;
  if (!loadUuids(store, meta, rows, s, err)) return false;

  // 还没配学科/种类：退化成一维旧格式
  if (s.total == 0) {
    std::vector<int> tmp;
    if (!parseUid(uid, tmp)) { err = "缺少或非法的 uid（1~7 字节）"; return false; }
    std::vector<uint8_t> bytes(tmp.begin(), tmp.end());
    UuidHit hit;
    if (findUid(s, uid, hit) && hit.sid != sid) {
      err = "该 UID 已绑定学号 " + std::to_string(hit.sid);
      return false;
    }
    json legacyMap = json::object();
    for (auto& kv : s.legacy) {
      json arr = json::array();
      for (uint8_t b : kv.second) arr.push_back((int)b);
      legacyMap[std::to_string(kv.first)] = arr;
    }
    bool added = s.legacy.count(sid) == 0;
    json arr = json::array();
    for (uint8_t b : bytes) arr.push_back((int)b);
    legacyMap[std::to_string(sid)] = arr;
    store.set(UUID_KEY, legacyMap.dump(-1, ' ', false));

    out = json::object();
    out["added"] = added;
    out["hex"] = uidToHex(bytes);
    out["count"] = (int)legacyMap.size();
    out["uuids"] = uuidToObject(s);
    return true;
  }

  bool added = false;
  std::string hex;
  if (!putUid(s, sid, subject, type, uid, added, hex, err)) return false;
  saveUuidsStore(store, s);

  out = json::object();
  out["added"] = added;
  out["hex"] = hex;
  out["count"] = countUids(s);
  out["uuids"] = uuidToObject(s);
  return true;
}

}  // namespace osc
