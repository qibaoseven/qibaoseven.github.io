import SwiftUI

/// 设备管理（五端共用）
/// 串口 / 刷录：Apple 平台与 tvOS/watchOS 都拿不到 USB 串口栈，直接写"无法使用"，
/// 但"手动填 UID"是可用的，走 /uuids/add。
struct DeviceView: View {
    @ObservedObject var model: AppModel
    @Environment(\.dismiss) private var dismiss

    @State private var uid = ""
    @State private var studentIndex = 0
    @State private var subjectIndex = 0

    private var platformName: String {
        #if os(iOS)
        return "iOS / iPadOS"
        #elseif os(macOS)
        return "macOS"
        #elseif os(tvOS)
        return "tvOS"
        #elseif os(watchOS)
        return "watchOS"
        #elseif os(visionOS)
        return "visionOS"
        #else
        return "Apple 平台"
        #endif
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            HStack {
                Text("设备管理").font(.title2.bold())
                Spacer()
                Button("关闭") { dismiss() }
            }

            #if os(macOS)
            MacSerialSection()
            #else
            capabilityCard(
                title: "⚡ 自动刷录固件",
                reason: "\(platformName) 不向第三方开放 USB 串口，连 esptool 需要的串口端点都拿不到，因此无法在端内刷录。",
                action: "替代：把板子插到电脑 → 网页端「硬件登记 → ⚡ 自动刷录」；或电脑执行 esptool.py --port <端口> write_flash 0x0 openstu-v0.46-hw4-1M64.bin"
            )

            capabilityCard(
                title: "🔌 串口查看 UID",
                reason: "\(platformName) 没有 Web Serial 等价能力，读不到读卡器吐的 UID 行。",
                action: "替代：电脑上用网页端连接，或手动把 UID 抄到下面输入框。"
            )
            #endif

            manualform

            if let m = model.message {
                Text(m).font(.caption).foregroundStyle(.blue)
            }
            Spacer()
        }
        .padding(20)
    }

    private func capabilityCard(title: String, reason: String, action: String) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(title).font(.headline)
            Text("✖ 无法使用 —— \(reason)")
                .font(.caption).foregroundStyle(.red)
            Text(action).font(.caption2).foregroundStyle(.secondary)
            Button("无法使用（此端不支持）") {}
                .disabled(true)
                .buttonStyle(.bordered)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(12)
        .background(.thinMaterial, in: RoundedRectangle(cornerRadius: 12))
    }

    private var manualform: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text("✍ 手动填写 UID").font(.headline)
            Text("卡面或读卡器上抄下来的 UID，1~7 字节，如 12:34:56:78:9A:BC:DE").font(.caption).foregroundStyle(.secondary)
            TextField("UID", text: $uid)
                .textFieldStyle(.roundedBorder)
                #if os(iOS)
                .textInputAutocapitalization(.characters)
                .autocorrectionDisabled()
                #endif

            if let roster = model.roster?.sorted, !roster.isEmpty {
                Picker("学号", selection: $studentIndex) {
                    ForEach(Array(roster.enumerated()), id: \.offset) { i, st in
                        Text("\(st.id) \(st.name)").tag(i)
                    }
                }
                // 绑的是「科目 · 种类」这一项，一张卡对应一项作业
                if !model.allItems.isEmpty {
                    Picker("作业项（可选）", selection: $subjectIndex) {
                        Text("只绑学号").tag(0)
                        ForEach(Array(model.allItems.enumerated()), id: \.element.key) { i, item in
                            Text(model.itemLabel(item)).tag(i + 1)
                        }
                    }
                }
                Button("提交绑定") {
                    guard studentIndex < roster.count else { return }
                    let sid = roster[studentIndex].id
                    let all = model.allItems
                    let item: HwItem? = (subjectIndex > 0 && subjectIndex <= all.count) ? all[subjectIndex - 1] : nil
                    Task { await model.addUid(uid: uid.trimmingCharacters(in: .whitespaces), studentId: sid, item: item) }
                }
                .buttonStyle(.borderedProminent)
                .disabled(uid.trimmingCharacters(in: .whitespaces).isEmpty)
            } else {
                Text("名册没加载，先回主界面刷新一次").font(.caption).foregroundStyle(.orange)
            }
        }
        .padding(12)
        .background(.thinMaterial, in: RoundedRectangle(cornerRadius: 12))
    }
}

#if os(macOS)
/// macOS 专属：/dev/cu.* 串口直连，读 UID、发命令
struct MacSerialSection: View {
    @StateObject private var serial = MacSerial()
    @State private var port = ""
    @State private var cmd = "UID"

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text("🔌 串口连接（macOS 可用）").font(.headline)
            HStack {
                Picker("串口", selection: $port) {
                    Text("未选择").tag("")
                    ForEach(serial.ports, id: \.self) { p in Text(p).tag(p) }
                }
                Button("刷新") { serial.refresh() }
                Button(serial.connected ? "断开" : "连接") {
                    if serial.connected { serial.close() } else { serial.connect(port) }
                }
            }
            HStack {
                TextField("要发给板子的命令，如 UID", text: $cmd).textFieldStyle(.roundedBorder)
                Button("发送") { serial.send(cmd) }
            }
            if !serial.lastUID.isEmpty {
                Text("读到 UID：\(serial.lastUID)").font(.callout).textSelection(.enabled)
            }
            ScrollView { Text(serial.log.isEmpty ? "（还没有串口输出）" : serial.log).font(.caption2.monospaced()) }
                .frame(height: 120)
        }
        .padding(12)
        .background(.thinMaterial, in: RoundedRectangle(cornerRadius: 12))
        .onAppear { serial.refresh(); if port.isEmpty, let f = serial.ports.first { port = f } }
    }
}
#endif
