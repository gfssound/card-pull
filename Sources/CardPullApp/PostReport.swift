import SwiftUI
import CardPullCore

/// A column the post report can have (from the core's list).
struct PostColumn: Identifiable {
    let id: String, label: String, desc: String
    let group: Int          // 0 sound report, 1 conform
    let isDefault: Bool

    static let all: [PostColumn] = (0..<Int(cp_post_column_count())).map { i in
        let k = Int32(i)
        return PostColumn(id: String(cString: cp_post_column_id(k)), label: String(cString: cp_post_column_label(k)),
                          desc: String(cString: cp_post_column_desc(k)), group: Int(cp_post_column_group(k)),
                          isDefault: cp_post_column_default(k) != 0)
    }
    static func named(_ id: String) -> PostColumn? { all.first { $0.id == id } }
}

/// What the post report has and which other reports Conform keeps. Saved between launches.
struct PostReportSettings: Codable, Equatable {
    var enabled = true
    var csv = true
    var pdf = true
    var workflowInReport = true
    var workflowFile = true
    var keepConformReport = true
    var keepSoundReports = true
    var order: [String] = []        // every column, in report order
    var on: [String] = []           // the ones in the report
    var production = ""
    var mixer = ""
    var phone = ""
    var email = ""
    var notes = ""

    static func defaults() -> PostReportSettings {
        var s = PostReportSettings()
        s.order = PostColumn.all.map(\.id)
        s.on = PostColumn.all.filter(\.isDefault).map(\.id)
        return s
    }

    static func load() -> PostReportSettings {
        var s = (UserDefaults.standard.data(forKey: "postReport")).flatMap { try? JSONDecoder().decode(PostReportSettings.self, from: $0) } ?? defaults()
        let ids = PostColumn.all.map(\.id)
        s.order = s.order.filter { ids.contains($0) } + ids.filter { !s.order.contains($0) }   // new columns go last
        s.on = s.on.filter { ids.contains($0) }
        return s
    }

    func save() { if let d = try? JSONEncoder().encode(self) { UserDefaults.standard.set(d, forKey: "postReport") } }

    /// The chosen columns, in order, for the core.
    var columnList: String { order.filter { on.contains($0) }.joined(separator: ",") }

    /// One line for the Conform panel.
    var summary: String {
        guard enabled, csv || pdf || workflowFile else { return "Off" }
        var parts: [String] = []
        if csv && pdf { parts.append("CSV + PDF") } else if csv { parts.append("CSV") } else if pdf { parts.append("PDF") }
        if workflowFile { parts.append("Transmitter Workflow") }
        return parts.joined(separator: " · ")
    }
}

struct PostReportError: Error, CustomStringConvertible { let message: String; var description: String { message } }

extension CardModel {
    /// Writes the post report for a finished run. Returns the files written, or an error.
    nonisolated static func writePostReport(_ s: PostReportSettings, out: String, dirs: [String], mode: ConformMode,
                                            align: Bool, offsetMs: Double, replaceTrack: String, matchLevel: Bool,
                                            recorderSource: String, txCards: [String], app: String) -> Result<[String], PostReportError> {
        var keep: [UnsafeMutablePointer<CChar>?] = []
        func c(_ s: String) -> UnsafeMutablePointer<CChar>? { let p = strdup(s); keep.append(p); return p }
        defer { keep.forEach { free($0) } }
        var o = cp_post_report_options()
        cp_post_report_options_default(&o)
        o.columns = UnsafePointer(c(s.columnList))
        o.csv = s.csv ? 1 : 0; o.pdf = s.pdf ? 1 : 0
        o.workflow_in_report = s.workflowInReport ? 1 : 0; o.workflow_file = s.workflowFile ? 1 : 0
        o.production = UnsafePointer(c(s.production)); o.mixer = UnsafePointer(c(s.mixer))
        o.phone = UnsafePointer(c(s.phone)); o.email = UnsafePointer(c(s.email)); o.notes = UnsafePointer(c(s.notes))
        o.app = UnsafePointer(c(app))
        o.mode = Int32(mode.rawValue)
        o.auto_align = align ? 1 : 0; o.match_level = matchLevel ? 1 : 0; o.offset_ms = offsetMs
        o.replace_track = UnsafePointer(c(replaceTrack))
        o.recorder_source = UnsafePointer(c(recorderSource))
        let txs: [UnsafePointer<CChar>?] = txCards.map { UnsafePointer(c($0)) }
        let ds: [UnsafePointer<CChar>?] = dirs.map { UnsafePointer(c($0)) }
        var written = [CChar](repeating: 0, count: 8192), err = [CChar](repeating: 0, count: 512)
        let n: Int32 = txs.withUnsafeBufferPointer { tb in
            ds.withUnsafeBufferPointer { db in
                o.tx_cards = tb.baseAddress; o.ntx = Int32(tb.count)
                return cp_write_post_report(out, db.baseAddress, Int32(db.count), &o, &written, 8192, &err, 512)
            }
        }
        if n < 0 { return .failure(PostReportError(message: String(cString: err))) }
        return .success(String(cString: written).split(separator: "\n").map(String.init))
    }
}

// MARK: - the configurator

struct PostReportView: View {
    @EnvironmentObject var model: CardModel
    @Environment(\.dismiss) private var dismiss
    @Environment(\.theme) private var t

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack {
                VStack(alignment: .leading, spacing: 3) {
                    Text("Post Report").font(.system(size: 17, weight: .semibold))
                    Text("One report for post production after each Conform, with the sound report's columns and the conform's.")
                        .font(.system(size: 12)).foregroundColor(t.sub)
                }
                Spacer()
                Toggle("Write a Post Report", isOn: $model.postReport.enabled).toggleStyle(.switch)
            }
            .padding(.horizontal, 20).padding(.top, 18).padding(.bottom, 14)
            Divider()
            HStack(alignment: .top, spacing: 0) {
                ScrollView { leftColumn.padding(20) }.frame(width: 330)
                Divider()
                columnsList.frame(maxWidth: .infinity)
            }
            .disabled(!model.postReport.enabled)
            .opacity(model.postReport.enabled ? 1 : 0.5)
            Divider()
            HStack {
                Button("Reset to Defaults") {
                    let keep = model.postReport
                    var d = PostReportSettings.defaults()
                    d.production = keep.production; d.mixer = keep.mixer; d.phone = keep.phone; d.email = keep.email; d.notes = keep.notes
                    model.postReport = d
                }
                Spacer()
                Button("Done") { dismiss() }.keyboardShortcut(.defaultAction)
            }
            .padding(.horizontal, 20).padding(.vertical, 14)
        }
        .frame(width: 860, height: 640)
    }

    private var leftColumn: some View {
        VStack(alignment: .leading, spacing: 10) {
            label("Files")
            Toggle("Post report (CSV)", isOn: $model.postReport.csv)
            Toggle("Post report (PDF)", isOn: $model.postReport.pdf)
            Toggle("Transmitter workflow in the report", isOn: $model.postReport.workflowInReport)
            Toggle("Transmitter workflow as its own PDF", isOn: $model.postReport.workflowFile)
            Text("Written to the output folder: PostReport_‹folder›.csv / .pdf and TransmitterWorkflow_‹folder›.pdf.")
                .font(.system(size: 11)).foregroundColor(t.sub).fixedSize(horizontal: false, vertical: true)

            label("Also Keep").padding(.top, 8)
            Toggle("ConformReport.csv", isOn: $model.postReport.keepConformReport)
            Toggle("Sound reports (Transmitters Only, Merge)", isOn: $model.postReport.keepSoundReports)
            Text("Turned off, ConformReport.csv is kept as a hidden file so the Sync tab still works.")
                .font(.system(size: 11)).foregroundColor(t.sub).fixedSize(horizontal: false, vertical: true)

            label("Report Header").padding(.top, 8)
            field("Production", $model.postReport.production)
            field("Sound Mixer", $model.postReport.mixer)
            field("Phone", $model.postReport.phone)
            field("Email", $model.postReport.email)
            VStack(alignment: .leading, spacing: 4) {
                Text("Notes").font(.system(size: 12)).foregroundColor(t.sub)
                TextEditor(text: $model.postReport.notes)
                    .font(.system(size: 12)).frame(height: 70)
                    .overlay(RoundedRectangle(cornerRadius: 6).stroke(t.line))
            }
        }
        .toggleStyle(.checkbox)
        .font(.system(size: 13))
    }

    private var columnsList: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack {
                label("Columns")
                Spacer()
                Text("\(model.postReport.on.count) of \(PostColumn.all.count)").font(.system(size: 11)).foregroundColor(t.sub)
                Button("All") { model.postReport.on = model.postReport.order }.buttonStyle(.link).font(.system(size: 12))
                Button("None") { model.postReport.on = [] }.buttonStyle(.link).font(.system(size: 12))
            }
            .padding(.horizontal, 16).padding(.top, 16).padding(.bottom, 8)
            Text("Drag to reorder. Columns marked Sound Report are the regular sound report's; Conform ones come from the conform.")
                .font(.system(size: 11)).foregroundColor(t.sub).padding(.horizontal, 16).padding(.bottom, 6)
            List {
                ForEach(model.postReport.order, id: \.self) { id in
                    if let c = PostColumn.named(id) { columnRow(c) }
                }
                .onMove { from, to in model.postReport.order.move(fromOffsets: from, toOffset: to) }
            }
            .listStyle(.plain)
        }
    }

    private func columnRow(_ c: PostColumn) -> some View {
        let on = Binding(get: { model.postReport.on.contains(c.id) },
                         set: { v in
                             if v { if !model.postReport.on.contains(c.id) { model.postReport.on.append(c.id) } }
                             else { model.postReport.on.removeAll { $0 == c.id } }
                         })
        let i = model.postReport.order.firstIndex(of: c.id) ?? 0
        return HStack(spacing: 10) {
            Toggle("", isOn: on).toggleStyle(.checkbox).labelsHidden()
            VStack(alignment: .leading, spacing: 1) {
                Text(c.label).font(.system(size: 12, weight: .medium, design: .monospaced))
                Text(c.desc).font(.system(size: 11)).foregroundColor(t.sub).lineLimit(1)
            }
            Spacer()
            Text(c.group == 0 ? "Sound Report" : "Conform")
                .font(.system(size: 10, weight: .medium)).foregroundColor(t.sub)
                .padding(.horizontal, 6).padding(.vertical, 2)
                .background(RoundedRectangle(cornerRadius: 4).stroke(t.line))
            Button { move(i, -1) } label: { Image(systemName: "chevron.up") }.buttonStyle(.borderless).disabled(i == 0)
            Button { move(i, 1) } label: { Image(systemName: "chevron.down") }.buttonStyle(.borderless)
                .disabled(i == model.postReport.order.count - 1)
        }
        .padding(.vertical, 3)
        .opacity(model.postReport.on.contains(c.id) ? 1 : 0.6)
    }

    private func move(_ i: Int, _ d: Int) {
        let j = i + d
        guard j >= 0, j < model.postReport.order.count else { return }
        model.postReport.order.swapAt(i, j)
    }

    private func label(_ s: String) -> some View {
        Text(s.uppercased()).font(.system(size: 11, weight: .semibold)).tracking(0.6).foregroundColor(t.sub)
    }

    private func field(_ title: String, _ v: Binding<String>) -> some View {
        HStack(spacing: 8) {
            Text(title).font(.system(size: 12)).foregroundColor(t.sub).frame(width: 82, alignment: .leading)
            TextField("", text: v).textFieldStyle(.roundedBorder).font(.system(size: 12))
        }
    }
}
