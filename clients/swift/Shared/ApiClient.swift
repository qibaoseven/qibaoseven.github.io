import Foundation
// Linux 上 URLSession / HTTPURLResponse 在 FoundationNetworking 里；
// 非 Darwin 平台没有 CryptoKit，用 swift-crypto 的同名 API 顶替。
#if canImport(FoundationNetworking)
import FoundationNetworking
#endif
#if canImport(CryptoKit)
import CryptoKit
#else
import Crypto
#endif

struct ClassInfo: Decodable, Identifiable { let id: String; let name: String }

struct Roster: Decodable {
    let classId: String
    let count: Int
    let students: [String: String]
    var sorted: [(id: Int, name: String)] {
        students.compactMap { k, v in Int(k).map { (id: $0, name: v) } }.sorted { $0.id < $1.id }
    }
}

/// 一项作业 = 科目 + 种类。type 为 nil 表示这一科没配种类，整科算一项。
/// 作业一直是按「项」布置和存储的，科目只是项的第一维。
struct HwItem: Decodable, Hashable, Identifiable {
    let subject: Int
    let type: Int?

    init(subject: Int, type: Int? = nil) {
        self.subject = subject
        self.type = type
    }

    /// 选项键形如 "3:0"，没种类时是 "3:"，和网页端一致
    var key: String { "\(subject):" + (type.map(String.init) ?? "") }
    var id: String { key }

    func label(_ names: [String: String], _ types: [String: [String]]) -> String {
        let sn = names[String(subject)] ?? "科目\(subject)"
        guard let t = type else { return sn }
        let list = types[String(subject)] ?? []
        let tn = t < list.count ? list[t] : "种类\(t)"
        return "\(sn) · \(tn)"
    }

    /// 提交给后端的形态：[科目, 种类|null]
    var jsonValue: [Any] { [subject, type.map { $0 as Any } ?? NSNull()] }

    init?(key: String) {
        let parts = key.split(separator: ":", omittingEmptySubsequences: false)
        guard let s = Int(parts[0]) else { return nil }
        let raw = parts.count > 1 ? String(parts[1]) : ""
        if raw.isEmpty { self.init(subject: s, type: nil); return }
        guard let t = Int(raw) else { return nil }
        self.init(subject: s, type: t)
    }

    /// 后端 items 兼容 number / [s,t] / {s,t} 三种写法
    init(from decoder: Decoder) throws {
        let c = try decoder.singleValueContainer()
        if let n = try? c.decode(Int.self) {
            self.init(subject: n, type: nil); return
        }
        if let arr = try? c.decode([Int?].self), let s = arr.first ?? nil {
            let t = arr.count > 1 ? arr[1] : nil
            self.init(subject: s, type: (t ?? -1) >= 0 ? t : nil); return
        }
        let o = try decoder.container(keyedBy: AnyKey.self)
        let s = (try? o.decodeIfPresent(Int.self, forKey: AnyKey("s"))) ?? nil
            ?? (try? o.decodeIfPresent(Int.self, forKey: AnyKey("subject"))) ?? nil
        guard let subject = s else {
            throw DecodingError.dataCorrupted(.init(codingPath: decoder.codingPath,
                                                    debugDescription: "作业项缺少科目"))
        }
        let t = (try? o.decodeIfPresent(Int.self, forKey: AnyKey("t"))) ?? nil
            ?? (try? o.decodeIfPresent(Int.self, forKey: AnyKey("type"))) ?? nil
        self.init(subject: subject, type: (t ?? -1) >= 0 ? t : nil)
    }

    /// 把科目和种类摊平成一项一项，供布置时多选
    static func flatten(_ names: [String: String], _ types: [String: [String]]) -> [HwItem] {
        var out: [HwItem] = []
        for s in names.keys.compactMap({ Int($0) }).sorted() {
            let list = types[String(s)] ?? []
            if list.isEmpty { out.append(HwItem(subject: s)) }
            else { for i in 0..<list.count { out.append(HwItem(subject: s, type: i)) } }
        }
        return out
    }
}

/// 解码任意字符串键用
struct AnyKey: CodingKey {
    var stringValue: String
    var intValue: Int? { Int(stringValue) }
    init(_ s: String) { stringValue = s }
    init?(stringValue: String) { self.stringValue = stringValue }
    init?(intValue: Int) { stringValue = String(intValue) }
}

struct RequiredToday: Decodable {
    let date: String
    let required: [Int]
    /// 项级清单：真正按项布置的结果
    let items: [HwItem]
    let subjectNames: [String: String]
    let types: [String: [String]]
    let studentCount: Int
    let submitted: Int
    let total: Int
    /// 项级统计（submitted/total 是「人×科」格子数，给固件进度条用）
    let itemsTotal: Int
    let itemsSubmitted: Int

    func name(_ i: Int) -> String { subjectNames[String(i)] ?? "科目\(i)" }

    /// 有种类配置时按项显示，否则退回科目
    var displayItems: [HwItem] {
        items.isEmpty ? required.map { HwItem(subject: $0) } : items
    }

    func label(_ item: HwItem) -> String { item.label(subjectNames, types) }

    enum CodingKeys: String, CodingKey {
        case date, required, items, subjectNames, types, studentCount, submitted, total
        case itemsTotal, itemsSubmitted
    }

    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        date = try c.decode(String.self, forKey: .date)
        required = (try? c.decode([Int].self, forKey: .required)) ?? []
        items = (try? c.decode([HwItem].self, forKey: .items)) ?? []
        subjectNames = (try? c.decode([String: String].self, forKey: .subjectNames)) ?? [:]
        types = (try? c.decode([String: [String]].self, forKey: .types)) ?? [:]
        studentCount = (try? c.decode(Int.self, forKey: .studentCount)) ?? 0
        submitted = (try? c.decode(Int.self, forKey: .submitted)) ?? 0
        total = (try? c.decode(Int.self, forKey: .total)) ?? 0
        itemsTotal = (try? c.decode(Int.self, forKey: .itemsTotal)) ?? 0
        itemsSubmitted = (try? c.decode(Int.self, forKey: .itemsSubmitted)) ?? 0
    }
}

/// 当天「每人每项」的已交矩阵
struct ItemMarks: Decodable {
    let date: String
    let items: [HwItem]
    let subjectNames: [String: String]
    let types: [String: [String]]
    let studentCount: Int
    let marks: [String: [Bool]]

    func done(_ sid: Int, _ index: Int) -> Bool {
        guard let row = marks[String(sid)], index >= 0, index < row.count else { return false }
        return row[index]
    }

    func doneCount(_ sid: Int) -> Int { (marks[String(sid)] ?? []).filter { $0 }.count }
}

struct HomeworkData: Decodable { let data: [[[Int]]]; let dateFrom: String; let dateTo: String; let totalDays: Int }

struct SubmitResult: Decodable {
    let studentId: Int
    let targetDate: String
    let subjectId: Int
    let typeId: Int?
    let changed: Bool
    enum CodingKeys: String, CodingKey {
        case studentId = "student_id"
        case targetDate = "target_date"
        case subjectId = "subject_id"
        case typeId = "type_id"
        case changed
    }
}

enum ApiError: LocalizedError {
    case http(Int, String)
    var errorDescription: String? { if case let .http(c, m) = self { return "HTTP \(c) · \(m)" }; return nil }
}

actor ApiClient {
    var server = "https://os-stu.netlify.app"
    var classId = ""
    var password = ""

    func configure(_ server: String, _ classId: String, _ password: String) {
        var s = server.trimmingCharacters(in: .whitespaces)
        while s.hasSuffix("/") { s.removeLast() }
        self.server = s; self.classId = classId.trimmingCharacters(in: .whitespaces); self.password = password
    }

    static func sha256Hex(_ s: String) -> String {
        SHA256.hash(data: Data(s.utf8)).map { String(format: "%02x", $0) }.joined()
    }

    private func hash(_ s: String) -> String { Self.sha256Hex(s) }

    private func call(_ path: String, method: String = "GET", body: [String: Any]? = nil, auth: Bool = true) async throws -> Data {
        var req = URLRequest(url: URL(string: server + path)!)
        req.httpMethod = method
        req.timeoutInterval = 18
        req.setValue("application/json", forHTTPHeaderField: "Accept")
        if auth && !classId.isEmpty {
            req.setValue(password, forHTTPHeaderField: "X-Password")
            req.setValue(hash(password), forHTTPHeaderField: "X-Password-Hash")
        }
        if let body {
            req.httpBody = try JSONSerialization.data(withJSONObject: body)
            req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        }
        let (data, resp) = try await URLSession.shared.data(for: req)
        let code = (resp as? HTTPURLResponse)?.statusCode ?? 0
        guard (200..<300).contains(code) else {
            var msg = ""
            if let o = try? JSONSerialization.jsonObject(with: data) as? [String: Any] {
                if let e = o["error"] as? String { msg += " · " + e }
                if let c = o["code"] as? String { msg += " (\(c))" }
            }
            throw ApiError.http(code, msg)
        }
        return data
    }

    func classes() async throws -> [ClassInfo] { try JSONDecoder().decode([ClassInfo].self, from: try await call("/api/classes", auth: false)) }
    func roster() async throws -> Roster { try JSONDecoder().decode(Roster.self, from: try await call("/api/class/\(classId)/students")) }
    func required() async throws -> RequiredToday {
        try JSONDecoder().decode(RequiredToday.self, from: try await call("/api/class/\(classId)/homework/required?date=\(Self.today())"))
    }
    func homework() async throws -> HomeworkData { try JSONDecoder().decode(HomeworkData.self, from: try await call("/api/class/\(classId)/homework")) }
    /// 绑卡绑的是一格「学号 × 科目 × 种类」，一张卡就对应一项作业
    func addUid(uid: String, studentId: Int, subjectId: Int? = nil, date: String? = nil,
                typeId: Int? = nil) async throws -> [String: Any] {
        var body: [String: Any] = ["uid": uid, "student_id": studentId]
        if let subjectId { body["subject_id"] = subjectId }
        if let date { body["target_date"] = date }
        if let typeId, typeId >= 0 { body["type_id"] = typeId }
        let data = try await call("/api/class/\(classId)/uuids/add", method: "POST", body: body)
        return (try? JSONSerialization.jsonObject(with: data) as? [String: Any]) ?? [:]
    }

    /// 按项登记：一项 = 科目 + 种类，跟网页端同一口径
    func submit(studentId: Int, subjectId: Int, date: String, typeId: Int? = nil) async throws -> SubmitResult {
        var body: [String: Any] = ["student_id": studentId, "target_date": date, "subject_id": subjectId]
        if let typeId, typeId >= 0 { body["type_id"] = typeId }
        return try JSONDecoder().decode(SubmitResult.self, from: try await call("/api/class/\(classId)/homework/update", method: "POST", body: body))
    }

    func submit(studentId: Int, item: HwItem, date: String) async throws -> SubmitResult {
        try await submit(studentId: studentId, subjectId: item.subject, date: date, typeId: item.type)
    }

    /// 刷卡登记：一张卡就绑死了一格「学号 × 科目 × 种类」，
    /// 只发 uid，服务端按卡自己查出该记哪一项，不用带科目和日期。
    func submitSwipe(uid: String) async throws -> SubmitResult {
        try JSONDecoder().decode(SubmitResult.self, from: try await call("/api/class/\(classId)/homework/update", method: "POST", body: ["uid": uid]))
    }

    /// 当天「每人每项」的已交状态。项级界面靠它精确置灰，
    /// 只看科目位会把没交的种类也当成已交。
    func itemMarks(date: String) async throws -> ItemMarks {
        try JSONDecoder().decode(ItemMarks.self, from: try await call("/api/class/\(classId)/homework/items?date=\(date)"))
    }

    /// 布置作业：按项（科目·种类）登记当天应交清单。
    /// 后端 /day 是整日覆盖写库，所以必须先把当天所有人的真实数据取回来，
    /// 只把选中科目的提交位清 0，别人的记录原样保留。
    func arrange(date: String, items: [HwItem], studentCount: Int, subjectCount: Int) async throws {
        guard !items.isEmpty else { throw ApiError.http(0, "请至少选择一项作业") }
        let stuCount = max(1, studentCount)
        let subjCount = max(1, subjectCount)
        let subjectKeys = Set(items.map { $0.subject })

        // 先拉当天真实数据；拉不到就退化成全 0，至少不污染别人
        var dayRows: [[Int]]? = nil
        if let full = try? await homework(), !full.dateFrom.isEmpty {
            let idx = Self.dayIndex(from: full.dateFrom, to: date)
            if idx >= 0 && idx < full.data.count { dayRows = full.data[idx] }
        }

        var dayData: [[Int]] = []
        for i in 0...stuCount {          // 0...stuCount，含 0 号哨兵行
            let src = (dayRows != nil && i < dayRows!.count) ? dayRows![i] : nil
            var row: [Int] = []
            for s in 0..<subjCount {
                var v = (src != nil && s < src!.count) ? src![s] : 0
                if subjectKeys.contains(s) { v = 0 }   // 布置 = 记为未提交
                row.append(v)
            }
            dayData.append(row)
        }

        let reqItems: [[Any]] = items.map { $0.jsonValue }
        let body: [String: Any] = ["target_date": date, "day_data": dayData, "required_items": reqItems]
        _ = try await call("/api/class/\(classId)/homework/day", method: "POST", body: body)
    }

    /// 两个 YYYY-MM-DD 之间差几天
    static func dayIndex(from: String, to: String) -> Int {
        let f = DateFormatter()
        f.dateFormat = "yyyy-MM-dd"
        f.timeZone = TimeZone(identifier: "Asia/Shanghai")
        guard let a = f.date(from: from), let b = f.date(from: to) else { return -1 }
        return Int((b.timeIntervalSince(a) / 86400).rounded())
    }

    // ---------- 班级数据 / 初始化 / 历程 ----------
    func classData() async throws -> [String: Any] {
        let data = try await call("/api/class/\(classId)")
        let obj = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
        return obj?["data"] as? [String: Any] ?? [:]
    }

    func saveClassData(_ data: [String: Any]) async throws {
        _ = try await call("/api/class/\(classId)", method: "POST", body: ["data": data])
    }

    func meta() async throws -> [String: Any] {
        let data = try await call("/api/class/\(classId)/homework/meta")
        return (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] ?? [:]
    }

    func initHomework(students: Int, subjects: [String], types: [Int: [String]] = [:]) async throws {
        var names: [String: String] = [:]
        for (i, s) in subjects.enumerated() { names[String(i)] = s }
        var body: [String: Any] = ["student_count": students, "subject_count": subjects.count, "subject_names": names]
        if !types.isEmpty {
            var t: [String: [String]] = [:]
            for (i, list) in types where !list.isEmpty { t[String(i)] = list }
            body["types"] = t
        }
        _ = try await call("/api/class/\(classId)/homework/init", method: "POST", body: body)
    }

    func journal(studentId: Int) async throws -> String {
        let data = try await call("/api/class/\(classId)/journal/\(studentId)")
        let obj = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
        return obj?["journal"] as? String ?? ""
    }

    func journalAdd(studentId: Int, text: String, operatorName: String?) async throws {
        var body: [String: Any] = ["student_id": String(studentId), "content": text]
        if let operatorName, !operatorName.isEmpty {
            body["operator_name"] = operatorName
            body["operator_role"] = "admin"
        }
        _ = try await call("/api/class/\(classId)/journal", method: "POST", body: body)
    }

    static func today() -> String {
        let f = DateFormatter(); f.dateFormat = "yyyy-MM-dd"; return f.string(from: Date())
    }
}
