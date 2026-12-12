import SwiftUI

@main
struct OpenStuWatchApp: App {
    var body: some Scene { WindowGroup { WatchRootView() } }
}

struct WatchRootView: View {
    @StateObject private var model = AppModel()
    @State private var showMore = false
    @State private var showArrange = false
    @State private var push: (id: Int, name: String)?

    var body: some View {
        NavigationStack {
            List {
                if let req = model.required {
                    Section {
                        VStack(alignment: .leading) {
                            Text("\(req.submitted)/\(req.total)").font(.title2.bold())
                            ProgressView(value: req.total > 0 ? Double(req.submitted) / Double(req.total) : 0)
                        }
                    }
                }
                Section("学生") {
                    ForEach(model.roster?.sorted ?? [], id: \.id) { st in
                        Button {
                            push = st
                        } label: {
                            HStack {
                                Text("\(st.id)").monospacedDigit()
                                Text(st.name).lineLimit(1)
                                Spacer()
                                if !model.todayItems.isEmpty {
                                    Text("\(model.itemDoneCount(st.id))/\(model.todayItems.count)").font(.caption2)
                                }
                            }
                        }
                    }
                }
            }
            .navigationTitle("OpenStu")
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    Button { Task { await model.refresh() } } label: { Image(systemName: "arrow.clockwise") }
                }
                ToolbarItem(placement: .topBarLeading) {
                    NavigationLink { DeviceView(model: model) } label: { Image(systemName: "cable.connector") }
                }
                ToolbarItem(placement: .bottomBar) {
                    Button { showMore = true } label: { Image(systemName: "square.grid.2x2") }
                }
                ToolbarItem(placement: .bottomBar) {
                    Button { showArrange = true } label: { Image(systemName: "calendar.badge.plus") }
                }
            }
            .navigationDestination(item: $push) { st in
                SubjectList(model: model, student: st)
            }
            .task { if model.configured { await model.refresh() } }
            .sheet(isPresented: $showMore) { MoreView(model: model) }
            .sheet(isPresented: $showArrange) { ArrangeView(model: model) }
        }
    }
}

struct SubjectList: View {
    @ObservedObject var model: AppModel
    let student: (id: Int, name: String)

    var body: some View {
        List {
            if !model.todayItems.isEmpty {
                ForEach(Array(model.todayItems.enumerated()), id: \.element.key) { idx, item in
                    let done = model.itemDone(student.id, idx)
                    Button {
                        Task { await model.submit(student: student, item: item) }
                    } label: {
                        HStack {
                            Text(model.itemLabel(item))
                            Spacer()
                            if done { Image(systemName: "checkmark").foregroundStyle(.green) }
                        }
                    }
                    .disabled(done)
                }
            } else {
                Text("没有今日数据").font(.caption)
            }
        }
        .navigationTitle("\(student.id) \(student.name)")
    }
}
