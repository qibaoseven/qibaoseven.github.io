#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
OpenStu 命令行（Python 版，Windows / macOS / Linux 通吃）

为什么有它：C++ 版要自己编译，Windows 上还得装 MinGW/curl；这个版本只用标准库，
`py openstu.py <命令>` 直接跑，路径和数据结构与 backend/ 的 Python 服务端一致。

用法：
    py openstu.py config --server https://os-stu.netlify.app --class 51 --password xxx
    py openstu.py status
    py openstu.py scores --top 10
    py openstu.py score 23 +2 --reason 讲题
    ...
"""

import argparse
import getpass
import hashlib
import json
import os
import random
import sys
import time
import urllib.error
import urllib.request
from datetime import date, datetime, timedelta
from pathlib import Path

# ---------------- 配置 ----------------

def config_dir() -> Path:
    if os.name == "nt":
        base = os.environ.get("APPDATA") or str(Path.home())
        return Path(base) / "openstu-cli"
    return Path(os.environ.get("XDG_CONFIG_HOME") or (Path.home() / ".config")) / "openstu-cli"


CONFIG_PATH = config_dir() / "config.json"
DEFAULT_SERVER = "https://os-stu.netlify.app"


def load_config() -> dict:
    if CONFIG_PATH.exists():
        try:
            return json.loads(CONFIG_PATH.read_text(encoding="utf-8"))
        except Exception:
            pass
    return {"server": DEFAULT_SERVER, "class_id": "", "password": ""}


def save_config(cfg: dict) -> None:
    CONFIG_PATH.parent.mkdir(parents=True, exist_ok=True)
    CONFIG_PATH.write_text(json.dumps(cfg, ensure_ascii=False, indent=2), encoding="utf-8")
    try:
        os.chmod(CONFIG_PATH, 0o600)   # Windows 上无效但无害
    except Exception:
        pass


# ---------------- 接口 ----------------

class Api:
    def __init__(self, cfg: dict):
        self.server = cfg["server"].rstrip("/")
        self.class_id = cfg["class_id"]
        self.password = cfg["password"]

    def _headers(self, auth: bool) -> dict:
        h = {"Accept": "application/json", "Content-Type": "application/json"}
        if auth and self.class_id:
            h["X-Password"] = self.password
            h["X-Password-Hash"] = hashlib.sha256(self.password.encode()).hexdigest()
        return h

    def call(self, path: str, method: str = "GET", body=None, auth: bool = True):
        data = json.dumps(body).encode() if body is not None else None
        req = urllib.request.Request(self.server + path, data=data, method=method,
                                     headers=self._headers(auth))
        # 只重试幂等请求：GET 抖一下可以再来，POST 重发可能重复记一笔
        retries = 2 if method == "GET" else 0
        last = None
        for attempt in range(retries + 1):
            try:
                with urllib.request.urlopen(req, timeout=20) as resp:
                    raw = resp.read().decode("utf-8", "replace")
                    return json.loads(raw) if raw else {}
            except urllib.error.HTTPError as e:
                raw = e.read().decode("utf-8", "replace")
                msg = f"HTTP {e.code}"
                try:
                    o = json.loads(raw)
                    if o.get("error"):
                        msg += " · " + str(o["error"])
                except Exception:
                    pass
                raise SystemExit(msg)
            except urllib.error.URLError as e:
                last = e
                if attempt < retries:
                    time.sleep(0.4 * (attempt + 1))
                    continue
                raise SystemExit(f"连不上 {self.server}：{e.reason}")
            except TimeoutError:
                last = None
                if attempt < retries:
                    time.sleep(0.4 * (attempt + 1))
                    continue
                raise SystemExit(f"请求超时：{self.server}{path}")
        if last:
            raise SystemExit(f"连不上 {self.server}：{last.reason}")

    # ---- 班级数据 ----
    def data(self) -> dict:
        return self.call(f"/api/class/{self.class_id}").get("data", {})

    def save(self, data: dict) -> None:
        self.call(f"/api/class/{self.class_id}", "POST", {"data": data})

    def meta(self) -> dict:
        return self.call(f"/api/class/{self.class_id}/homework/meta")

    def classes(self) -> list:
        return self.call("/api/classes", auth=False)

    def roster(self) -> dict:
        return self.call(f"/api/class/{self.class_id}/students")

    def required(self, d: str = "") -> dict:
        return self.call(f"/api/class/{self.class_id}/homework/required?date={d or today()}")

    def all_homework(self) -> dict:
        return self.call(f"/api/class/{self.class_id}/homework")

    def item_marks(self, d: str = "") -> dict:
        """当天「每人每项」的已交矩阵，项级展示靠它精确置灰"""
        return self.call(f"/api/class/{self.class_id}/homework/items?date={d or today()}")

    def submit(self, student_id: int, subject_id: int, d: str = "", type_id=None) -> dict:
        """按项登记：一项 = 科目 + 种类，跟网页端同一口径"""
        body = {"student_id": student_id, "target_date": d or today(), "subject_id": subject_id}
        if type_id is not None and type_id >= 0:
            body["type_id"] = type_id
        return self.call(f"/api/class/{self.class_id}/homework/update", "POST", body)

    def submit_swipe(self, uid: str) -> dict:
        """刷卡登记：一张卡绑死一格「学号 × 科目 × 种类」，只发 uid"""
        return self.call(f"/api/class/{self.class_id}/homework/update", "POST", {"uid": uid})

    def arrange(self, d: str, items: list, student_count: int, subject_count: int,
                day_rows=None) -> dict:
        """布置作业：按项登记当天应交清单。
        后端 /day 是整日覆盖写库，所以必须带上当天所有人的真实数据，
        只把选中科目的提交位清 0，别人的记录原样保留。"""
        if not items:
            raise SystemExit("请至少选择一项作业")
        stu = max(1, student_count)
        subj = max(1, subject_count)
        subject_keys = {it[0] for it in items}
        day_data = []
        for i in range(stu + 1):          # 0..stu，含 0 号哨兵行
            src = day_rows[i] if day_rows and i < len(day_rows) else None
            row = []
            for sj in range(subj):
                v = src[sj] if src and sj < len(src) else 0
                if sj in subject_keys:
                    v = 0                 # 布置 = 记为未提交
                row.append(v)
            day_data.append(row)
        body = {"target_date": d, "day_data": day_data, "required_items": items}
        return self.call(f"/api/class/{self.class_id}/homework/day", "POST", body)


# ---------------- 作业按「项」= 科目 + 种类 ----------------
# type 为 None 表示这一科没配种类，整科算一项。七个客户端同一口径。

def item_key(item) -> str:
    """选项键形如 "3:0"，没种类时是 "3:"，和网页端一致"""
    s, t = item[0], (item[1] if len(item) > 1 else None)
    return f"{s}:" + ("" if t is None else str(t))


def item_label(item, names: dict, types: dict) -> str:
    s, t = item[0], (item[1] if len(item) > 1 else None)
    sn = names.get(str(s), f"科目{s}")
    if t is None:
        return sn
    arr = types.get(str(s), [])
    tn = arr[t] if 0 <= t < len(arr) else f"种类{t}"
    return f"{sn} · {tn}"


def parse_item_key(text: str):
    parts = text.split(":")
    try:
        s = int(parts[0])
    except ValueError:
        return None
    raw = parts[1] if len(parts) > 1 else ""
    if raw == "":
        return [s, None]
    try:
        return [s, int(raw)]
    except ValueError:
        return None


def norm_items(raw) -> list:
    """后端 items 兼容 number / [s,t] / {s,t} 三种写法"""
    out = []
    for x in raw or []:
        if isinstance(x, (int, float)):
            out.append([int(x), None])
        elif isinstance(x, (list, tuple)) and x:
            s = int(x[0])
            if s < 0:
                continue
            t = x[1] if len(x) > 1 else None
            out.append([s, int(t) if isinstance(t, (int, float)) and t >= 0 else None])
        elif isinstance(x, dict):
            s = x.get("s", x.get("subject"))
            if not isinstance(s, (int, float)) or s < 0:
                continue
            t = x.get("t", x.get("type"))
            out.append([int(s), int(t) if isinstance(t, (int, float)) and t >= 0 else None])
    return out


def flatten_items(names: dict, types: dict) -> list:
    """把科目和种类摊平成一项一项，供布置时挑选"""
    out = []
    for s in sorted(int(k) for k in names if str(k).isdigit()):
        arr = types.get(str(s), [])
        if not arr:
            out.append([s, None])
        else:
            out.extend([s, i] for i in range(len(arr)))
    return out


def required_items(req: dict) -> list:
    """有种类配置时按项显示，否则退回科目"""
    items = norm_items(req.get("items"))
    if items:
        return items
    return [[s, None] for s in req.get("required", [])]


def parse_item_list(text: str, all_items: list) -> list:
    """逗号分隔："0,3:1"（下标或 科目:种类）；all / * 表示全选"""
    if text in ("all", "*"):
        return list(all_items)
    out, seen = [], set()
    for token in text.replace("，", ",").split(","):
        token = token.strip()
        if not token:
            continue
        if ":" in token:
            it = parse_item_key(token)
            if it is None:
                raise SystemExit(f"非法的项: {token}")
        else:
            try:
                idx = int(token)
            except ValueError:
                raise SystemExit(f"非法的项下标: {token}")
            if idx < 0 or idx >= len(all_items):
                raise SystemExit(f"非法的项下标: {token}")
            it = all_items[idx]
        key = item_key(it)
        if key not in seen:
            seen.add(key)
            out.append(it)
    if not out:
        raise SystemExit("请至少选择一项作业")
    return out


def today() -> str:
    return date.today().isoformat()


def now_text() -> str:
    return datetime.now().strftime("%Y/%m/%d %H:%M:%S")


# ---------------- 数据整形 ----------------

def score_of(scores: dict, sid: str) -> float:
    v = scores.get(sid)
    if isinstance(v, list) and len(v) > 1:
        return float(v[1] or 0)
    if isinstance(v, dict):
        return float(v.get("score") or 0)
    return 0.0


def name_of(scores: dict, sid: str) -> str:
    v = scores.get(sid)
    if isinstance(v, list) and v:
        return str(v[0])
    if isinstance(v, dict):
        return str(v.get("name") or f"学号{sid}")
    return f"学号{sid}"


def set_score(scores: dict, sid: str, value: float) -> None:
    v = scores.get(sid)
    if isinstance(v, list):
        v[1] = value
    elif isinstance(v, dict):
        v["score"] = value
    else:
        scores[sid] = [f"学号{sid}", value]


def gold_of(data: dict, sid: str) -> float:
    return float((data.get("gold") or {}).get(sid, {}).get("amount") or 0)


def set_gold(data: dict, sid: str, value: float) -> None:
    data.setdefault("gold", {}).setdefault(sid, {})["amount"] = value


def add_log(data: dict, action: str, sid: str, name: str, change: float, current: float, reason: str) -> None:
    logs = data.setdefault("logs", [])
    logs.insert(0, {
        "timestamp": now_text(), "action": action, "student_id": sid, "student_name": name,
        "score_change": change, "current_score": current, "reason": reason,
        "page": "python-cli", "user_role": "teacher",
    })
    del logs[2000:]


def need_config(api: Api) -> None:
    if not api.class_id or not api.password:
        raise SystemExit("还没配置：先跑 openstu.py config --class 51 --password xxx")


# ---------------- 命令 ----------------

def cmd_config(args):
    cfg = load_config()
    if args.server:
        cfg["server"] = args.server
    if args.class_id:
        cfg["class_id"] = args.class_id
    if args.password:
        cfg["password"] = args.password
    if args.show:
        shown = dict(cfg)
        shown["password"] = "（已设置）" if cfg["password"] else "（未设置）"
        print(json.dumps(shown, ensure_ascii=False, indent=2))
    else:
        save_config(cfg)
        print("✓ 已保存到", CONFIG_PATH)


def cmd_classes(args):
    for c in Api(load_config()).classes():
        print(f"{c.get('id', ''):>8}  {c.get('name', '')}")


def cmd_status(args):
    api = Api(load_config()); need_config(api)
    req = api.required(args.date)
    names = req.get("subjectNames", {})
    types = req.get("types", {})
    items = required_items(req)
    print(f"{req.get('date')} · 已交 {req.get('submitted', 0)}/{req.get('total', 0)}")
    if not items:
        print("今日应交: （全交齐或无作业）")
        return
    print(f"应交作业（{len(items)} 项，下标可用于 submit --item / arrange --items）:")
    for i, it in enumerate(items):
        print(f"  [{i}] {item_label(it, names, types)}  ({item_key(it)})")
    if req.get("itemsTotal"):
        print(f"按项统计: {req.get('itemsSubmitted', 0)}/{req['itemsTotal']} 项")


def cmd_list(args):
    api = Api(load_config()); need_config(api)
    r = api.roster()
    students = r.get("students", {})
    for sid in sorted(students, key=lambda x: int(x) if x.isdigit() else 0):
        print(f"{sid:>4}  {students[sid]}")


def cmd_scores(args):
    api = Api(load_config()); need_config(api)
    data = api.data()
    scores = data.get("scores", {})
    rows = [(sid, name_of(scores, sid), score_of(scores, sid), gold_of(data, sid))
            for sid in scores if sid != "0"]
    rows.sort(key=lambda r: r[3] if args.gold else r[2], reverse=True)
    for i, (sid, name, sc, g) in enumerate(rows[:args.top or len(rows)], 1):
        print(f"{i:>3}. {name:<8} {sid:>4}  分数 {sc:>6.1f}  金币 {g:>6.1f}")


def cmd_score(args):
    api = Api(load_config()); need_config(api)
    data = api.data(); scores = data.setdefault("scores", {})
    if args.student not in scores:
        raise SystemExit(f"没有学号 {args.student}")
    name = name_of(scores, args.student)
    old = score_of(scores, args.student)
    new = old + args.delta
    set_score(scores, args.student, new)
    add_log(data, "分数调整", args.student, name, args.delta, new, args.reason or "")
    api.save(data)
    print(f"✓ {name} 分数 {old} → {new}")


def cmd_gold(args):
    api = Api(load_config()); need_config(api)
    data = api.data(); scores = data.setdefault("scores", {})
    if args.student not in scores:
        raise SystemExit(f"没有学号 {args.student}")
    name = name_of(scores, args.student)
    old = gold_of(data, args.student)
    new = max(0.0, old + args.delta)
    set_gold(data, args.student, new)
    add_log(data, "金币调整", args.student, name, args.delta, new, args.reason or "")
    api.save(data)
    print(f"✓ {name} 金币 {old} → {new}")


def cmd_gacha(args):
    api = Api(load_config()); need_config(api)
    if not (datetime.now().weekday() == 4 and datetime.now().hour >= 12):
        raise SystemExit("抽奖只在周五 12:00 之后开放")
    data = api.data(); scores = data.get("scores", {})
    if args.student not in scores:
        raise SystemExit(f"没有学号 {args.student}")
    cost = 1600.0 if args.times >= 10 else 160.0
    gold = gold_of(data, args.student)
    if gold < cost:
        raise SystemExit(f"金币不够：现有 {gold}，需要 {cost}")
    pool = []
    rewards = data.get("rewards", {})
    for rarity, arr in rewards.items():
        if rarity == "hidden_rewards" or not isinstance(arr, list):
            continue
        for r in arr:
            pool.append((max(int(r.get("probability", 1)), 1), rarity, r))
    for r in rewards.get("hidden_rewards", []) or []:
        pool.append((max(int(r.get("probability", 1)), 1), "SP", r))
    total = sum(p[0] for p in pool)
    name = name_of(scores, args.student); score = score_of(scores, args.student)
    lines = []
    for _ in range(10 if args.times >= 10 else 1):
        pick = random.randrange(total) if total else -1
        chosen = None
        for w, rarity, r in pool:
            if pick < 0:
                break
            pick -= w
            if pick < 0:
                chosen = (rarity, r); break
        if not chosen:
            lines.append("谢谢参与"); continue
        rarity, r = chosen
        gain = float(r.get("score", 0) or 0)
        score += gain
        lines.append(f"[{rarity}] {r.get('name', '奖励')}" + (f" +{gain:g} 学分" if gain else ""))
    set_score(scores, args.student, score)
    set_gold(data, args.student, gold - cost)
    add_log(data, "十连抽消耗" if args.times >= 10 else "抽奖消耗", args.student, name,
            -cost, gold - cost, f"{args.times} 次")
    api.save(data)
    for line in lines:
        print("  " + line)
    print(f"金币 {gold} → {gold - cost} · 学分 {score}")


def cmd_journal(args):
    api = Api(load_config()); need_config(api)
    res = api.call(f"/api/class/{api.class_id}/journal/{args.student}")
    text = res.get("journal", "")
    print(text or "（还没有历程记录）")


def cmd_journal_add(args):
    api = Api(load_config()); need_config(api)
    api.call(f"/api/class/{api.class_id}/journal", "POST",
             {"student_id": str(args.student), "content": args.content})
    print("✓ 已追加")


def cmd_logs(args):
    api = Api(load_config()); need_config(api)
    logs = api.data().get("logs", [])
    if not logs:
        print("（暂无日志）"); return
    for l in logs[:args.n]:
        print(f"{l.get('timestamp', ''):<20} {l.get('action', ''):<8} {l.get('student_id', ''):>4} "
              f"{float(l.get('score_change', 0)):+6.1f}  {l.get('reason', '')}")


def cmd_groups(args):
    api = Api(load_config()); need_config(api)
    data = api.data(); groups = data.get("groups", {}); scores = data.get("scores", {})
    if not groups:
        print("（还没有分组）"); return
    for g, members in groups.items():
        vals = [score_of(scores, m) for m in members if m != "0"]
        avg = sum(vals) / len(vals) if vals else 0
        print(f"{g}: " + "、".join(f"{m} {name_of(scores, m)}" for m in members if m != "0") + f"  均分 {avg:.1f}")


def cmd_types(args):
    api = Api(load_config()); need_config(api)
    meta = api.meta()
    types = meta.get("types", {})
    names = meta.get("subjectNames", {})
    if not types:
        print("（没配作业种类：按整科已交计）"); return
    for k, arr in types.items():
        print(f"{names.get(k, '科目' + k)}: " + " ".join(f"{i}={v}" for i, v in enumerate(arr)))


def cmd_init(args):
    api = Api(load_config()); need_config(api)
    subjects = [s.strip() for s in args.subjects.split(",") if s.strip()]
    if not subjects:
        raise SystemExit("--subjects 至少要有一个科目")
    types = {}
    if args.types:
        for spec in args.types.split(";"):
            if "=" not in spec:
                continue
            subj, vals = spec.split("=", 1)
            subj = subj.strip()
            if subj not in subjects:
                raise SystemExit(f"--types 里的科目不存在：{subj}")
            items = [v.strip() for v in vals.replace("，", ",").replace("、", ",").split(",") if v.strip()]
            if items:
                types[str(subjects.index(subj))] = items
    body = {
        "student_count": args.students,
        "subject_count": len(subjects),
        "subject_names": {str(i): s for i, s in enumerate(subjects)},
    }
    if types:
        body["types"] = types
    api.call(f"/api/class/{api.class_id}/homework/init", "POST", body)
    print(f"✓ 初始化 {args.students} 人 × {len(subjects)} 科" +
          (f"（{len(types)} 科配了种类）" if types else ""))


def cmd_items(args):
    """全部可选作业项（布置前先看这个）"""
    api = Api(load_config()); need_config(api)
    meta = api.meta()
    names = meta.get("subjectNames", {})
    types = meta.get("types", {})
    all_items = flatten_items(names, types)
    if not all_items:
        print("还没初始化作业系统。"); return
    print(f"全部作业项（共 {len(all_items)} 项）:")
    for i, it in enumerate(all_items):
        print(f"  [{i}] {item_label(it, names, types)}  ({item_key(it)})")


def cmd_arrange(args):
    """布置作业：按项写当天应交清单"""
    api = Api(load_config()); need_config(api)
    meta = api.meta()
    names = meta.get("subjectNames", {})
    types = meta.get("types", {})
    all_items = flatten_items(names, types)
    if not all_items:
        raise SystemExit("还没初始化作业系统，先跑 init")
    spec = args.items or ("all" if args.all else "")
    if not spec:
        raise SystemExit("要用 --items 指定项（下标或 科目:种类，逗号分隔），或 --all 全选。先看 items")
    picked = parse_item_list(spec, all_items)

    d = args.date or today()
    # 后端 /day 整日覆盖写库：先拿当天真实数据，别把别人已交的刷掉
    day_rows = None
    full = api.all_homework()
    frm = full.get("dateFrom") or ""
    if frm:
        idx = (date.fromisoformat(d) - date.fromisoformat(frm)).days
        data = full.get("data") or []
        if 0 <= idx < len(data):
            day_rows = data[idx]
    api.arrange(d, picked, meta.get("studentCount", 1), meta.get("subjectCount", 1), day_rows)
    print(f"✓ 已布置 {d} 的作业（{len(picked)} 项）")
    for it in picked:
        print(f"  · {item_label(it, names, types)}")


def cmd_submit(args):
    """按项登记已交"""
    api = Api(load_config()); need_config(api)
    req = api.required(args.date)
    names = req.get("subjectNames", {})
    types = req.get("types", {})
    items = required_items(req)

    if args.item is not None:
        if args.item < 0 or args.item >= len(items):
            raise SystemExit("非法的项下标，先看 status")
        it = items[args.item]
    elif args.subject is not None:
        it = [args.subject, args.type]
    else:
        raise SystemExit("要用 --item 指定项下标（见 status），或 --subject/--type")

    r = api.submit(args.student, it[0], args.date, it[1])
    tail = "已登记" if r.get("changed") else "原本就已交（未重复计分）"
    print(f"✓ 学号 {r.get('student_id')} · {r.get('target_date')} · "
          f"{item_label(it, names, types)} · {tail}")


def cmd_swipe(args):
    """刷卡登记：只发 uid，服务端按卡绑定的那一格记"""
    api = Api(load_config()); need_config(api)
    r = api.submit_swipe(args.uid)
    tail = "已登记" if r.get("changed") else "这一项之前就交过了"
    t = r.get("type_id")
    extra = f" · 种类 {t}" if isinstance(t, int) else ""
    print(f"✓ 学号 {r.get('student_id')} · {r.get('target_date')} · "
          f"科目 {r.get('subject_id')}{extra} · {tail}")


def cmd_uids(args):
    api = Api(load_config()); need_config(api)
    resp = api.call(f"/api/class/{api.class_id}/uuids")
    meta = api.meta()
    names = meta.get("subjectNames", {})
    types = meta.get("types", {})

    def hex_of(v):
        if isinstance(v, list):
            return ":".join(f"{int(b):02X}" for b in v)
        return str(v)

    # 三维绑卡：学号 → 科目 → 种类 → UID，一张卡对应一项作业
    three = resp.get("uuids3") or {}
    if three:
        rows = []
        for sid, by_subject in three.items():
            if sid == "__legacy":
                for lsid, uid in by_subject.items():
                    rows.append(f"{lsid:>4}  {hex_of(uid):<24} （老卡，仅学号）")
                continue
            for sj, by_type in by_subject.items():
                for tp, uid in by_type.items():
                    it = [int(sj), int(tp)]
                    rows.append(f"{sid:>4}  {hex_of(uid):<24} {item_label(it, names, types)}")
        if not rows:
            print("（还没有绑定任何卡）"); return
        print(f"已绑定 {len(rows)} 张卡（每张卡对应一项作业）")
        for r in rows:
            print(r)
        return

    uuids = resp.get("uuids", {})
    if not uuids:
        print("（还没有绑定任何卡）"); return
    for sid, uid in uuids.items():
        print(f"{sid:>4}  {hex_of(uid)}")


def cmd_uid(args):
    api = Api(load_config()); need_config(api)
    body = {"uid": args.uid, "student_id": args.student}
    if args.subject is not None:
        body["subject_id"] = args.subject
    if args.type is not None:
        body["type_id"] = args.type
    api.call(f"/api/class/{api.class_id}/uuids/add", "POST", body)
    # 一张卡绑死一格「学号 × 科目 × 种类」，刷卡时服务端直接按这一格登记
    what = "仅学号"
    if args.subject is not None:
        meta = api.meta()
        what = item_label([args.subject, args.type], meta.get("subjectNames", {}),
                          meta.get("types", {}))
    print(f"✓ 已绑定 {args.uid} → {args.student} · {what}")


def cmd_positions(args):
    api = Api(load_config()); need_config(api)
    pos = api.data().get("positions", {})
    lst = pos.get("list", {})
    if not lst:
        print("（还没有职位）"); return
    for name, item in lst.items():
        members = item.get("members", [])
        print(f"👔 {name}  月薪 {item.get('salary', 0)} · " + ("、".join(members) if members else "（空缺）"))
    print("上次发薪:", pos.get("lastPayDate") or "从未")


def cmd_position_add(args):
    api = Api(load_config()); need_config(api)
    data = api.data()
    pos = data.setdefault("positions", {"list": {}, "defaultSalary": 5, "lastPayDate": None})
    pos.setdefault("list", {})[args.name] = {"salary": args.salary, "members": []}
    api.save(data)
    print(f"✓ 已添加职位「{args.name}」月薪 {args.salary}")


def cmd_position_join(args):
    api = Api(load_config()); need_config(api)
    data = api.data()
    lst = data.setdefault("positions", {}).setdefault("list", {})
    if args.name not in lst:
        raise SystemExit(f"没有这个职位: {args.name}")
    members = lst[args.name].setdefault("members", [])
    if str(args.student) not in members:
        members.append(str(args.student))
    api.save(data)
    print(f"✓ 已把 {args.student} 登记到「{args.name}」")


def cmd_pay(args):
    api = Api(load_config()); need_config(api)
    data = api.data()
    lst = data.get("positions", {}).get("list", {})
    if not lst:
        raise SystemExit("（还没有职位）")
    total = 0.0; people = 0
    for name, item in lst.items():
        for m in item.get("members", []):
            set_gold(data, m, gold_of(data, m) + float(item.get("salary", 0)))
            total += float(item.get("salary", 0)); people += 1
    data.setdefault("positions", {})["lastPayDate"] = today()
    api.save(data)
    print(f"✓ 发放 {people} 人次，共 {total:g} 金币")


def cmd_exam(args):
    api = Api(load_config()); need_config(api)
    data = api.data(); exams = data.get("examScores", {})
    if not exams:
        print("（还没有考试记录）"); return
    scores = data.get("scores", {})
    for sid, arr in exams.items():
        if args.student and sid != str(args.student):
            continue
        print(f"\n学号 {sid} {name_of(scores, sid)}")
        for e in arr:
            full = float(e.get("full", 0) or 0)
            sc = float(e.get("score", 0) or 0)
            print(f"  {e.get('date', ''):<12} {e.get('subject', ''):<6} {e.get('name', ''):<12} "
                  f"{sc:>5g}/{full:g}  ({sc / full * 100:.0f}%)" if full else
                  f"  {e.get('date', '')} {e.get('subject', '')} {e.get('name', '')} {sc:g}")


def cmd_exam_add(args):
    api = Api(load_config()); need_config(api)
    data = api.data()
    if str(args.student) not in data.get("scores", {}):
        raise SystemExit(f"没有学号 {args.student}")
    data.setdefault("examScores", {}).setdefault(str(args.student), []).append({
        "id": str(int(datetime.now().timestamp())), "date": args.date or today(),
        "name": args.name, "subject": args.subject, "score": args.score, "full": args.full,
    })
    api.save(data)
    print(f"✓ 已录入 {args.student} 的 {args.subject} {args.name}：{args.score:g}/{args.full:g}")


def cmd_report(args):
    api = Api(load_config()); need_config(api)
    data = api.data()
    dr = (data.get("dailyReport") or {}).get(today())
    print(f"每日汇报 · {today()}")
    if not dr:
        print("  今日还没有汇报记录")
    else:
        print(f"  状态: {'✅ 已全部汇报' if dr.get('allReported') else '⭕ 未完成'}  最后汇报: {dr.get('lastReportTime') or '-'}")
    scores = [v for k, v in data.get("scores", {}).items() if k != "0"]
    avg = sum(score_of(data.get("scores", {}), k) for k in data.get("scores", {}) if k != "0")
    print(f"  全班 {len(scores)} 人，平均分 {avg / len(scores) if scores else 0:.1f}")


def cmd_backup(args):
    api = Api(load_config()); need_config(api)
    data = api.data()
    path = Path(args.path or "openstu-backup.json")
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"✓ 已导出 {path}（{path.stat().st_size} 字节）")


def cmd_restore(args):
    """导入整班备份：与当前数据合并后整包保存（兼容 {data:{...}} 外包裹）。"""
    api = Api(load_config()); need_config(api)
    path = Path(args.path)
    if not path.exists():
        raise SystemExit(f"找不到文件 {path}")
    try:
        raw = json.loads(path.read_text(encoding="utf-8"))
    except Exception as e:
        raise SystemExit(f"JSON 解析失败：{e}")
    incoming = raw["data"] if isinstance(raw, dict) and "scores" not in raw and isinstance(raw.get("data"), dict) else raw
    if not isinstance(incoming, dict):
        raise SystemExit("备份文件结构不对（顶层应为对象）")

    data = api.data()
    merged = 0
    for k, v in incoming.items():
        if k == "METADATA":
            continue
        if k == "logs" and isinstance(v, list):
            old = data.get("logs") or []
            all_logs = [x for x in (v + old) if isinstance(x, dict)]
            all_logs.sort(key=lambda x: str(x.get("timestamp", "")), reverse=True)
            data["logs"] = all_logs[:2000]
        elif isinstance(v, dict) and isinstance(data.get(k), dict):
            data[k].update(v)
        else:
            data[k] = v
        merged += 1
    api.save(data)
    print(f"✓ 已导入 {merged} 个数据键（日志已按时间合并，最多 2000 条）")


def cmd_punish(args):
    api = Api(load_config()); need_config(api)
    data = api.data()
    scores = data.get("scores", {})
    sid = str(args.student)
    if sid not in scores:
        raise SystemExit(f"没有学号 {sid}")
    name = name_of(scores, sid)

    if args.complete:
        up = data.get("userPunishments") or {}
        active = (up.get("active") or {}).get(sid) or []
        idx = next((i for i, p in enumerate(active) if str(p.get("id")) == str(args.complete)), -1)
        if idx < 0:
            raise SystemExit("找不到这条惩罚")
        pun = active[idx]
        raw = pun.get("success_gold") if args.success else pun.get("fail_gold")
        final = float(raw or 0)
        set_gold(data, sid, gold_of(data, sid) + final)
        from datetime import timezone
        pun.update({
            "status": "completed",
            "completion_time": datetime.now(timezone.utc).isoformat(),
            "result": "成功完成" if args.success else "未能完成",
            "final_gold": final,
            "witness": name_of(scores, str(args.witness)) if args.witness else "未知",
            "witness_id": str(args.witness or ""),
        })
        completed = up.setdefault("completed", {}).setdefault(sid, [])
        completed.append(dict(pun))
        active.pop(idx)
        add_log(data, "完成惩罚", sid, name, final, score_of(scores, sid),
                f"惩罚: {pun.get('name')}, 结果: {'success' if args.success else 'fail'}, 金币: {final}")
        api.save(data)
        print(f"✓ 惩罚完成，获得 {final:g} 金币")
        return

    sc = score_of(scores, sid)
    if sc >= 100:
        raise SystemExit(f"分数需低于 100 才能抽取（当前 {sc:g}）")
    pool = []
    cfg = (data.get("punishments") or {}).get("punishments") or {}
    for rarity, items in cfg.items():
        if not isinstance(items, list):
            continue
        for p in items:
            if isinstance(p, dict):
                weight = max(1, int(p.get("probability") or 1))
                pool.extend([(rarity, p)] * weight)
    if not pool:
        raise SystemExit("班级数据里没有可用惩罚")

    rarity, pun = random.choice(pool)
    t = pun.get("time") or ["", ""]
    limit = t[0] if len(t) > 0 else ""
    duration = t[1] if len(t) > 1 else ""
    if isinstance(limit, str) and limit.endswith("d") and limit[:-1].isdigit():
        deadline = datetime.now() + timedelta(days=int(limit[:-1]))
    else:
        deadline = datetime.now() + timedelta(hours=1)
    s = pun.get("score") or [0, 0]
    succ = float(s[0] if len(s) > 0 else 0) * 10
    fail = float(s[1] if len(s) > 1 else 0) * 10

    up = data.setdefault("userPunishments", {"active": {}, "completed": {}})
    active = up.setdefault("active", {}).setdefault(sid, [])
    active.append({
        "id": str(int(datetime.now().timestamp() * 1000)),
        "name": pun.get("name", ""), "description": pun.get("description", ""),
        "rarity": rarity, "time_limit": limit, "task_duration": duration,
        "success_gold": succ, "fail_gold": fail,
        "deadline": deadline.isoformat(), "draw_time": datetime.now().isoformat(),
        "status": "active",
    })
    add_log(data, "抽取惩罚", sid, name, 0, sc, f"抽到: {pun.get('name')}")
    api.save(data)
    print(f"🎯 抽到【{rarity}】{pun.get('name')}  成功 +{succ:g} / 失败 {fail:g} 金币  时限 {limit}")


def cmd_account_name(args):
    api = Api(load_config()); need_config(api)
    data = api.data()
    users = data.get("users") or {}
    if args.user not in users:
        raise SystemExit(f"找不到用户 {args.user}")
    users[args.user]["display_name"] = args.name
    api.save(data)
    print(f"✓ {args.user} 的显示名称已改为「{args.name}」")


def cmd_account_pass(args):
    api = Api(load_config()); need_config(api)
    if args.new != args.confirm:
        raise SystemExit("两次输入的新密码不一致")
    if len(args.new) < 4:
        raise SystemExit("新密码至少 4 位")
    data = api.data()
    users = data.get("users") or {}
    if args.user not in users:
        raise SystemExit(f"找不到用户 {args.user}")
    stored = str(users[args.user].get("password") or "")
    old_hash = hashlib.sha256(args.old.encode()).hexdigest()
    ok = stored[7:] == old_hash if stored.startswith("hashed:") else stored == args.old
    if not ok:
        raise SystemExit("当前密码错误")
    users[args.user]["password"] = "hashed:" + hashlib.sha256(args.new.encode()).hexdigest()
    api.save(data)
    print("✓ 密码已修改（sha256 存储）")


def cmd_account(args):
    api = Api(load_config())
    print(f"服务器: {api.server}\n班级: {api.class_id or '（未设置）'}\n"
          f"密码: {'（已设置）' if api.password else '（未设置）'}")
    try:
        for c in api.classes():
            if c.get("id") == api.class_id:
                print("班级名称:", c.get("name"))
    except SystemExit:
        pass


# ---------------- 入口 ----------------

def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(prog="openstu.py", description="OpenStu 命令行（Python 版）")
    sub = p.add_subparsers(dest="cmd")

    s = sub.add_parser("config", help="配置服务器/班级/密码")
    s.add_argument("--server")
    s.add_argument("--class", dest="class_id")
    s.add_argument("--password")
    s.add_argument("--show", action="store_true")
    s.set_defaults(func=cmd_config)

    for name, fn, h in [
        ("classes", cmd_classes, "列出公开班级"),
        ("status", cmd_status, "今日应交与进度"),
        ("list", cmd_list, "名册"),
        ("scores", cmd_scores, "分数/金币排行"),
        ("logs", cmd_logs, "操作日志"),
        ("groups", cmd_groups, "分组与组均分"),
        ("types", cmd_types, "已配作业种类"),
        ("items", cmd_items, "全部可选作业项（科目·种类）"),
        ("uids", cmd_uids, "卡号字典"),
        ("positions", cmd_positions, "职位列表"),
        ("pay", cmd_pay, "给所有班干发工资"),
        ("exam", cmd_exam, "考试记录"),
        ("report", cmd_report, "每日汇报状态"),
        ("backup", cmd_backup, "导出整班 JSON"),
        ("restore", cmd_restore, "导入整班 JSON 备份（合并保存）"),
        ("account", cmd_account, "显示连接信息"),
    ]:
        s = sub.add_parser(name, help=h)
        s.set_defaults(func=fn)
        if name == "status":
            s.add_argument("--date", default="")
        if name == "scores":
            s.add_argument("--top", type=int, default=0)
            s.add_argument("--gold", action="store_true")
        if name == "logs":
            s.add_argument("--n", type=int, default=30)
        if name == "exam":
            s.add_argument("student", nargs="?", default="")
        if name == "backup":
            s.add_argument("path", nargs="?", default="")
        if name == "restore":
            s.add_argument("path", help="备份 JSON 路径")

    s = sub.add_parser("score", help="加减分")
    s.add_argument("student"); s.add_argument("delta", type=float)
    s.add_argument("--reason", default="")
    s.set_defaults(func=cmd_score)

    s = sub.add_parser("gold", help="加减金币")
    s.add_argument("student"); s.add_argument("delta", type=float)
    s.add_argument("--reason", default="")
    s.set_defaults(func=cmd_gold)

    s = sub.add_parser("gacha", help="抽奖")
    s.add_argument("student"); s.add_argument("--times", type=int, default=1)
    s.set_defaults(func=cmd_gacha)

    s = sub.add_parser("journal", help="读学生历程")
    s.add_argument("student", type=int); s.set_defaults(func=cmd_journal)

    s = sub.add_parser("journal-add", help="追加学生历程")
    s.add_argument("student", type=int); s.add_argument("content")
    s.set_defaults(func=cmd_journal_add)

    s = sub.add_parser("init", help="作业系统初始化")
    s.add_argument("--students", type=int, required=True)
    s.add_argument("--subjects", required=True)
    s.add_argument("--types", default="", help="可选：语文=单元卷,练习册;数学=口算")
    s.set_defaults(func=cmd_init)

    s = sub.add_parser("punish", help="抽取 / 完成惩罚")
    s.add_argument("--student", required=True, help="学号")
    s.add_argument("--complete", default="", help="要完成的惩罚 ID（留空=抽取）")
    s.add_argument("--witness", default="", help="见证人学号")
    s.add_argument("--fail", dest="success", action="store_false", help="标记为未完成")
    s.set_defaults(func=cmd_punish, success=True)

    s = sub.add_parser("account-name", help="改账号显示名称")
    s.add_argument("--user", required=True, help="用户名（users 的键）")
    s.add_argument("--name", required=True)
    s.set_defaults(func=cmd_account_name)

    s = sub.add_parser("account-pass", help="改账号密码")
    s.add_argument("--user", required=True)
    s.add_argument("--old", required=True)
    s.add_argument("--new", required=True)
    s.add_argument("--confirm", required=True)
    s.set_defaults(func=cmd_account_pass)

    s = sub.add_parser("arrange", help="布置作业（按项）")
    s.add_argument("--items", default="", help="项下标或 科目:种类，逗号分隔")
    s.add_argument("--all", action="store_true", help="布置全部项")
    s.add_argument("--date", default="")
    s.set_defaults(func=cmd_arrange)

    s = sub.add_parser("submit", help="登记已交（按项）")
    s.add_argument("student", type=int)
    s.add_argument("--item", type=int, help="项下标，见 status / items")
    s.add_argument("--subject", type=int)
    s.add_argument("--type", type=int)
    s.add_argument("--date", default="")
    s.set_defaults(func=cmd_submit)

    s = sub.add_parser("swipe", help="刷卡登记（卡自带学号·科目·种类）")
    s.add_argument("uid")
    s.set_defaults(func=cmd_swipe)

    s = sub.add_parser("uid", help="绑定卡号")
    s.add_argument("uid"); s.add_argument("student", type=int)
    s.add_argument("--subject", type=int); s.add_argument("--type", type=int)
    s.set_defaults(func=cmd_uid)

    s = sub.add_parser("position-add", help="添加职位")
    s.add_argument("name"); s.add_argument("--salary", type=float, default=5)
    s.set_defaults(func=cmd_position_add)

    s = sub.add_parser("position-join", help="登记任职")
    s.add_argument("name"); s.add_argument("student", type=int)
    s.set_defaults(func=cmd_position_join)

    s = sub.add_parser("exam-add", help="录入考试成绩")
    s.add_argument("student", type=int); s.add_argument("subject"); s.add_argument("name")
    s.add_argument("score", type=float); s.add_argument("--full", type=float, default=100)
    s.add_argument("--date", default="")
    s.set_defaults(func=cmd_exam_add)

    return p


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    if not getattr(args, "func", None):
        parser.print_help()
        return 0
    args.func(args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
