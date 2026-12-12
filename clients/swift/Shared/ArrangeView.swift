import SwiftUI

/// 布置作业：把所有「科目 · 种类」摊平成一项一项勾选，
/// 选中的项写成当天应交清单，并把这些项的提交位清 0。
/// 七个客户端同一口径，这里给 Swift 各平台共用。
struct ArrangeView: View {
    @ObservedObject var model: AppModel
    @Environment(\.dismiss) private var dismiss

    @State private var date: String = ""
    @State private var picked: Set<String> = []

    var body: some View {
        NavigationStack {
            Form {
                Section("日期") {
                    TextField("YYYY-MM-DD", text: $date)
                    #if os(iOS)
                        .textInputAutocapitalization(.never)
                        .keyboardType(.numbersAndPunctuation)
                    #endif
                }
                Section("今天要交的作业项（共 \(model.allItems.count) 项可选）") {
                    if model.allItems.isEmpty {
                        Text("还没拿到作业配置，先刷新一下").foregroundStyle(.secondary)
                    } else {
                        ForEach(model.allItems) { item in
                            Button {
                                if picked.contains(item.key) { picked.remove(item.key) }
                                else { picked.insert(item.key) }
                            } label: {
                                HStack {
                                    Image(systemName: picked.contains(item.key) ? "checkmark.square.fill" : "square")
                                        .foregroundStyle(picked.contains(item.key) ? Color.accentColor : .secondary)
                                    Text(model.itemLabel(item)).foregroundStyle(.primary)
                                    Spacer()
                                }
                            }
                            .buttonStyle(.plain)
                        }
                    }
                }
                if let m = model.message {
                    Section { Text(m).font(.caption).foregroundStyle(.blue) }
                }
            }
            .navigationTitle("布置作业")
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("取消") { dismiss() }
                }
                ToolbarItem(placement: .confirmationAction) {
                    Button("布置 \(picked.count) 项") {
                        let items = picked.sorted().compactMap { HwItem(key: $0) }
                        let d = date
                        Task {
                            await model.arrange(date: d, items: items)
                            dismiss()
                        }
                    }
                    .disabled(picked.isEmpty || date.count != 10 || model.loading)
                }
            }
            .onAppear {
                if date.isEmpty { date = model.required?.date ?? ApiClient.today() }
            }
        }
    }
}
