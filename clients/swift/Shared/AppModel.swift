import SwiftUI
import Combine

@MainActor
final class AppModel: ObservableObject {
    @Published var server: String = "https://os-stu.netlify.app"
    @Published var classId: String = ""
    @Published var password: String = ""
    @Published var configured: Bool = false

    @Published var required: RequiredToday?
    @Published var roster: Roster?
    @Published var marks: [Int: [Int: Bool]] = [:]
    /// 每人每项是否已交，与 required.displayItems 一一对应
    @Published var itemMarks: ItemMarks?
    /// 作业配置（学生数/科目数），布置作业要用
    @Published var studentCount: Int = 0
    @Published var subjectCount: Int = 0
    @Published var loading = false
    @Published var message: String?

    private let api = ApiClient()

    init() {
        let d = UserDefaults.standard
        server = d.string(forKey: "server") ?? "https://os-stu.netlify.app"
        classId = d.string(forKey: "class_id") ?? ""
        password = d.string(forKey: "password") ?? ""
        configured = !classId.isEmpty && !password.isEmpty
    }

    func save() {
        let d = UserDefaults.standard
        d.set(server, forKey: "server"); d.set(classId, forKey: "class_id"); d.set(password, forKey: "password")
        configured = !classId.isEmpty && !password.isEmpty
    }

    func fetchClasses() async -> [ClassInfo] {
        await api.configure(server, classId, password)
        return (try? await api.classes()) ?? []
    }

    func refresh() async {
        await api.configure(server, classId, password)
        loading = true; defer { loading = false }
        do {
            let req = try await api.required()
            required = req
            roster = try await api.roster()
            marks = Self.matrix(try await api.homework(), date: req.date)
            itemMarks = try? await api.itemMarks(date: req.date)
            studentCount = req.studentCount
            subjectCount = req.subjectNames.count
            message = nil
        } catch { message = error.localizedDescription }
    }

    /// 按项登记：一项 = 科目 + 种类，跟网页端同一口径
    func submit(student: (id: Int, name: String), item: HwItem) async {
        guard let date = required?.date else { return }
        await api.configure(server, classId, password)
        do {
            let r = try await api.submit(studentId: student.id, item: item, date: date)
            let name = required?.label(item) ?? "科目\(item.subject)"
            message = r.changed ? "已登记 \(student.name) · \(name)" : "\(student.name) · \(name) 原本已交"
            await refresh()
        } catch { message = "失败: \(error.localizedDescription)" }
    }

    /// 刷卡登记：只发 uid，服务端按卡绑定的那一格记
    func submitSwipe(uid: String) async {
        await api.configure(server, classId, password)
        do {
            let r = try await api.submitSwipe(uid: uid)
            message = r.changed ? "刷卡登记成功" : "这一项之前就交过了"
            await refresh()
        } catch { message = "刷卡登记失败: \(error.localizedDescription)" }
    }

    /// 布置作业：把选中的项写成当天应交清单
    func arrange(date: String, items: [HwItem]) async {
        guard !items.isEmpty else { message = "请至少选择一项作业"; return }
        await api.configure(server, classId, password)
        loading = true; defer { loading = false }
        do {
            try await api.arrange(date: date, items: items,
                                  studentCount: studentCount, subjectCount: subjectCount)
            message = "已布置 \(date) 的作业（\(items.count) 项）"
            await refresh()
        } catch { message = "布置失败: \(error.localizedDescription)" }
    }

    /// 今日应交的作业项
    var todayItems: [HwItem] { required?.displayItems ?? [] }

    /// meta 摊平出的全部可选项，供布置界面多选
    var allItems: [HwItem] {
        guard let r = required else { return [] }
        return HwItem.flatten(r.subjectNames, r.types)
    }

    func itemLabel(_ item: HwItem) -> String { required?.label(item) ?? "科目\(item.subject)" }

    func itemDone(_ sid: Int, _ index: Int) -> Bool { itemMarks?.done(sid, index) ?? false }

    func itemDoneCount(_ sid: Int) -> Int { itemMarks?.doneCount(sid) ?? 0 }

    /// 绑卡：一张卡绑死一格「学号 × 科目 × 种类」，刷卡时服务端直接按这一格登记
    func addUid(uid: String, studentId: Int, item: HwItem?) async {
        guard let date = required?.date else { message = "还没有今日数据，先刷新"; return }
        await api.configure(server, classId, password)
        do {
            _ = try await api.addUid(uid: uid, studentId: studentId,
                                     subjectId: item?.subject, date: date, typeId: item?.type)
            let what = item.map { itemLabel($0) } ?? "仅学号"
            message = "已绑定 \(uid) → 学号 \(studentId) · \(what)"
        } catch { message = "绑定失败: \(error.localizedDescription)" }
    }

    static func matrix(_ hw: HomeworkData, date: String) -> [Int: [Int: Bool]] {
        let f = DateFormatter(); f.dateFormat = "yyyy-MM-dd"
        guard let from = f.date(from: hw.dateFrom), let to = f.date(from: date) else { return [:] }
        let idx = Calendar.current.dateComponents([.day], from: from, to: to).day ?? -1
        guard idx >= 0, idx < hw.data.count else { return [:] }
        var out: [Int: [Int: Bool]] = [:]
        for (sid, row) in hw.data[idx].enumerated() where sid > 0 {
            out[sid] = row.enumerated().reduce(into: [:]) { $0[$1.offset] = $1.element != 0 }
        }
        return out
    }
}
