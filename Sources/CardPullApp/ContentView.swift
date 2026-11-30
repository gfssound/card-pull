import SwiftUI
import AppKit
import UniformTypeIdentifiers
import CardPullCore

/// A day in the date sidebar.
struct DayGroup: Identifiable {
    let key: Int
    var rec = 0, tx = 0
    var ids: [TakeRow.ID] = []
    var code = ""
    var id: Int { key }
}

enum ShowFilter: String, CaseIterable, Identifiable {
    case all = "All", recorder = "Recorder", transmitter = "Transmitter", needsTX = "Needs a transmitter"
    var id: String { rawValue }
}

struct ContentView: View {
    @EnvironmentObject var model: CardModel
    @State private var sortOrder = [KeyPathComparator(\TakeRow.dayKey), KeyPathComparator(\TakeRow.startSec)]
    @State private var filter = ""
    @State private var show: ShowFilter = .all
    @State private var showTracks = false
    @State private var showLog = false
    @State private var selectedGroup: String? = nil
    @State private var collapsedCards = Set<UUID>()
    @AppStorage("groupBy") private var groupBy = "date"
    @AppStorage("inspectorTab") private var inspectorTab = "convert"
    private static let allKey = "__all__"
    private static let cardPrefix = "card|"
    private static let datePrefix = "date|"

    private var days: [DayGroup] {
        var g: [Int: DayGroup] = [:]
        for r in model.takes {
            var d = g[r.dayKey] ?? DayGroup(key: r.dayKey)
            if r.isTX { d.tx += 1 } else { d.rec += 1 }
            d.ids.append(r.id)
            if d.code.isEmpty { d.code = r.dayCode }
            g[r.dayKey] = d
        }
        return g.values.sorted { a, b in
            if (a.key < 0) != (b.key < 0) { return a.key >= 0 }
            return a.key > b.key
        }
    }

    private var selectedDay: Int? {
        guard let k = selectedGroup, k.hasPrefix(Self.datePrefix) else { return nil }
        return Int(k.dropFirst(Self.datePrefix.count))
    }

    private var groupRows: [TakeRow] {
        guard let key = selectedGroup, key != Self.allKey else { return model.takes }
        if let d = selectedDay { return model.takes.filter { $0.dayKey == d } }
        if key.hasPrefix(Self.cardPrefix) {
            let id = String(key.dropFirst(Self.cardPrefix.count))
            return model.takes.filter { $0.cardID.uuidString == id }
        }
        return model.takes.filter { $0.folderKey == key }
    }

    private var visibleTakes: [TakeRow] {
        var rows = groupRows
        switch show {
        case .all: break
        case .recorder: rows = rows.filter { !$0.isTX }
        case .transmitter: rows = rows.filter { $0.isTX }
        case .needsTX: rows = rows.filter { !$0.isTX && $0.coverage.isEmpty }
        }
        guard !filter.isEmpty else { return rows }
        let f = filter.lowercased()
        return rows.filter {
            $0.folder.lowercased().contains(f) || $0.scene.lowercased().contains(f) ||
            $0.note.lowercased().contains(f) || $0.trackNames.lowercased().contains(f) ||
            $0.unit.lowercased().contains(f)
        }
    }

    private var colorScheme: ColorScheme? {
        switch model.appearance { case .system: return nil; case .dark: return .dark; case .light: return .light }
    }

    var body: some View {
        VStack(spacing: 0) {
            topBar
            Divider()
            HSplitView {
                sidebar
                    .frame(minWidth: 190, idealWidth: 230, maxWidth: 340)
                mainArea
                    .frame(minWidth: 560)
                InspectorView(tab: $inspectorTab, showTracks: $showTracks, selectedDayCode: selectedDayCode)
                    .frame(minWidth: 280, idealWidth: 300, maxWidth: 360)
            }
            Divider()
            statusBar
        }
        .frame(minWidth: 1100, minHeight: 700)
        .preferredColorScheme(colorScheme)
        .onChange(of: model.takes.map(\.id)) { _ in fixSelectionGroup() }
        .onChange(of: groupBy) { _ in selectedGroup = nil; fixSelectionGroup() }
        .onAppear { fixSelectionGroup() }
        .sheet(isPresented: $showTracks) { TrackSelectView().environmentObject(model) }
    }

    private var selectedDayCode: String? {
        guard let d = selectedDay else { return nil }
        let code = model.takes.first { $0.dayKey == d && !$0.dayCode.isEmpty }?.dayCode ?? ""
        return code.isEmpty ? nil : code
    }

    /// Default to the newest day (or first folder); keep the current choice while it exists.
    private func fixSelectionGroup() {
        if let cur = selectedGroup {
            if cur == Self.allKey { return }
            if let d = selectedDay, days.contains(where: { $0.key == d }) { return }
            if cur.hasPrefix(Self.cardPrefix), model.cards.contains(where: { Self.cardPrefix + $0.id.uuidString == cur }) { return }
            if model.folders.contains(where: { $0.id == cur }) { return }
        }
        if groupBy == "date" { selectedGroup = days.first.map { Self.datePrefix + String($0.key) } }
        else { selectedGroup = model.folders.first?.id }
    }

    // MARK: top bar

    private var topBar: some View {
        HStack(spacing: 10) {
            Text("CardPull").font(.headline)
            Button { chooseCard() } label: { Label("Add Card…", systemImage: "sdcard") }
            Button { model.findCards() } label: { Label("Find Cards", systemImage: "magnifyingglass") }
                .help("Look in /Volumes for Zaxcom recorder and transmitter cards")
            Button("Remove All") { model.removeAllCards() }.disabled(model.cards.isEmpty || model.isConverting)
            Spacer()
            TextField("Search scene, note, track…", text: $filter)
                .textFieldStyle(.roundedBorder).frame(width: 230)
            Picker("Appearance", selection: $model.appearance) {
                Label("System", systemImage: "circle.lefthalf.filled").tag(AppAppearance.system)
                Label("Dark", systemImage: "moon").tag(AppAppearance.dark)
                Label("Daylight", systemImage: "sun.max").tag(AppAppearance.light)
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            .frame(width: 210)
            .help("Appearance: follow macOS, dark, or daylight (light)")
        }
        .padding(.horizontal, 12).padding(.vertical, 8)
    }

    // MARK: sidebar

    private var sidebar: some View {
        VStack(spacing: 0) {
            Picker("Group by", selection: $groupBy) {
                Text("Date").tag("date")
                Text("Card & folder").tag("card")
            }
            .pickerStyle(.segmented).labelsHidden()
            .padding(8)
            List(selection: $selectedGroup) {
                if groupBy == "date" { dateList } else { cardList }
            }
            .listStyle(.sidebar)
            Text(groupBy == "date" ? "Dates come from user bits and folder names." : "\(model.cards.count) card(s), read-only")
                .font(.caption).foregroundStyle(.secondary)
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(8)
        }
    }

    @ViewBuilder private var dateList: some View {
        if !model.takes.isEmpty {
            countRow(name: "All Takes", icon: "tray.full", ids: model.takes.map(\.id)).tag(Self.allKey)
        }
        let groups = Dictionary(grouping: days, by: { RecDate.month($0.key) })
        let order = days.reduce(into: [String]()) { acc, d in let m = RecDate.month(d.key); if !acc.contains(m) { acc.append(m) } }
        ForEach(order, id: \.self) { month in
            Section(month) {
                ForEach(groups[month] ?? []) { d in
                    dayRow(d).tag(Self.datePrefix + String(d.key))
                        .contextMenu {
                            Button("Select All Takes on \(RecDate.short(d.key))") { model.select(d.ids) }
                            Button("Deselect Takes on \(RecDate.short(d.key))") { model.deselect(d.ids) }
                        }
                }
            }
        }
    }

    private func dayRow(_ d: DayGroup) -> some View {
        let sel = d.ids.reduce(0) { $0 + (model.selection.contains($1) ? 1 : 0) }
        return HStack(spacing: 6) {
            Text(RecDate.short(d.key)).lineLimit(1)
            Spacer()
            if sel > 0 { Text("\(sel)✓").font(.caption).foregroundStyle(Color.accentColor) }
            if d.rec > 0 { Text("\(d.rec) rec").font(.caption).foregroundStyle(.secondary) }
            if d.tx > 0 { Text("\(d.tx) TX").font(.caption).foregroundStyle(Color.orange) }
        }
        .monospacedDigit()
    }

    @ViewBuilder private var cardList: some View {
        if !model.folders.isEmpty {
            countRow(name: "All Takes", icon: "tray.full", ids: model.takes.map(\.id)).tag(Self.allKey)
        }
        Section("Cards") {
            ForEach(model.cards) { card in
                DisclosureGroup(isExpanded: Binding(
                    get: { !collapsedCards.contains(card.id) },
                    set: { open in if open { collapsedCards.remove(card.id) } else { collapsedCards.insert(card.id) } })
                ) {
                    ForEach(model.folders.filter { $0.cardID == card.id }) { f in
                        countRow(name: f.name, icon: "folder", ids: f.takeIDs)
                            .tag(f.id)
                            .contextMenu {
                                Button("Select All Takes in \(f.name)") { model.select(f.takeIDs) }
                                Button("Deselect Takes in \(f.name)") { model.deselect(f.takeIDs) }
                            }
                    }
                } label: {
                    let ids = model.takes.filter { $0.cardID == card.id }.map(\.id)
                    let isTX = cp_card_is_transmitter(card.handle) != 0
                    countRow(name: card.displayName, icon: isTX ? "antenna.radiowaves.left.and.right" : "sdcard.fill", ids: ids)
                        .fontWeight(.semibold)
                        .tag(Self.cardPrefix + card.id.uuidString)
                        .help(card.url.path)
                        .contextMenu {
                            Button("Select All Takes on This Card") { model.select(ids) }
                            Button("Deselect Takes on This Card") { model.deselect(ids) }
                        }
                }
            }
        }
    }

    private func countRow(name: String, icon: String, ids: [TakeRow.ID]) -> some View {
        let sel = ids.reduce(0) { $0 + (model.selection.contains($1) ? 1 : 0) }
        return HStack {
            Label(name, systemImage: icon).lineLimit(1)
            Spacer()
            Text(sel > 0 ? "\(sel)/\(ids.count)" : "\(ids.count)")
                .font(.caption).monospacedDigit()
                .foregroundStyle(sel > 0 ? Color.accentColor : Color.secondary)
        }
    }

    // MARK: main

    private var title: String {
        guard let key = selectedGroup, key != Self.allKey else { return "All Takes" }
        if let d = selectedDay { return RecDate.long(d) }
        if key.hasPrefix(Self.cardPrefix) {
            return model.cards.first { Self.cardPrefix + $0.id.uuidString == key }?.displayName ?? ""
        }
        return model.folders.first { $0.id == key }?.name ?? ""
    }

    private var subtitle: String {
        let rows = groupRows
        let rec = rows.filter { !$0.isTX }, tx = rows.count - rec.count
        var parts: [String] = []
        if !rec.isEmpty { parts.append("\(rec.count) recorder take\(rec.count == 1 ? "" : "s")") }
        if tx > 0 { parts.append("\(tx) transmitter take\(tx == 1 ? "" : "s")") }
        let covered = rec.filter { !$0.coverage.isEmpty }.count
        if tx > 0 && !rec.isEmpty { parts.append("transmitters cover \(covered) of \(rec.count)") }
        return parts.joined(separator: " · ")
    }

    private var mainArea: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(alignment: .firstTextBaseline, spacing: 12) {
                Text(title).font(.title2.weight(.bold)).lineLimit(1)
                Text(subtitle).foregroundStyle(.secondary).lineLimit(1)
                Spacer()
            }
            .padding(.horizontal, 16).padding(.top, 12)
            HStack(spacing: 8) {
                Picker("Show", selection: $show) {
                    ForEach(ShowFilter.allCases) { Text($0.rawValue).tag($0) }
                }
                .pickerStyle(.segmented).labelsHidden().frame(maxWidth: 480)
                Spacer()
                Button("Select All") { model.select(visibleTakes.map(\.id)) }.disabled(visibleTakes.isEmpty)
                Button("Deselect All") { model.clearSelection() }.disabled(model.selection.isEmpty)
            }
            .padding(.horizontal, 16).padding(.vertical, 8)
            takeTable
        }
    }

    /// Selection as seen by the table: only the visible rows. Changes made in the
    /// table leave selections elsewhere untouched.
    private var tableSelection: Binding<Set<TakeRow.ID>> {
        Binding(
            get: { model.selection.intersection(visibleTakes.map(\.id)) },
            set: { newValue in
                let visible = Set(visibleTakes.map(\.id))
                model.selection = model.selection.subtracting(visible).union(newValue)
            })
    }

    private var takeTable: some View {
        Table(visibleTakes, selection: tableSelection, sortOrder: $sortOrder) {
            TableColumn("Source", value: \.source) { SourceBadge(isTX: $0.isTX) }.width(58)
            TableColumn("Timecode", value: \.startSec) { Text($0.timecode).monospacedDigit() }.width(92)
            TableColumn("Take", value: \.takeLabel) { r in
                Text(r.takeLabel).fontWeight(.semibold).foregroundStyle(r.isTX ? Color.orange : Color.primary)
            }
            TableColumn("Note", value: \.note)
            TableColumn("Trk", value: \.tracks) { Text("\($0.tracks)").monospacedDigit() }.width(32)
            TableColumn("Transmitter", value: \.coverage) { r in
                if r.isTX { Text("—").foregroundStyle(.secondary) }
                else if r.coverage.isEmpty { Text("none").foregroundStyle(.secondary) }
                else { Text("● " + r.coverage).foregroundStyle(Color.orange) }
            }.width(110)
            TableColumn("Length", value: \.seconds) { Text($0.duration).monospacedDigit() }.width(70)
            TableColumn("Folder", value: \.folder) { r in Text(r.folder).foregroundStyle(.secondary).help(r.card) }
            TableColumn("Tracks", value: \.trackNames) { r in Text(r.trackNames).foregroundStyle(.secondary).lineLimit(1).help(r.trackNames) }
        }
        .onChange(of: sortOrder) { order in model.takes.sort(using: order) }
        .overlay {
            if model.takes.isEmpty {
                VStack(spacing: 6) {
                    Image(systemName: "sdcard").font(.system(size: 36)).foregroundStyle(.secondary)
                    Text("Add a recorder or transmitter card").font(.headline)
                    Text("Choose the card (or its ZFILES folder), or click Find Cards.")
                        .foregroundStyle(.secondary)
                }
            }
        }
    }

    // MARK: status

    private var statusBar: some View {
        HStack(spacing: 10) {
            Circle().fill(model.isConverting ? Color.orange : Color.green).frame(width: 8, height: 8)
            Text(statusText).font(.callout).foregroundStyle(.secondary).lineLimit(1).truncationMode(.middle)
            Spacer()
            if model.isConverting {
                ProgressView(value: model.progress).frame(width: 200)
                Text(model.progressText).font(.callout).monospacedDigit().frame(width: 120, alignment: .leading).lineLimit(1)
                Button("Stop") { model.stop() }
            }
            Button { showLog.toggle() } label: { Label("Log", systemImage: "text.alignleft") }
                .popover(isPresented: $showLog, arrowEdge: .top) {
                    LogView().environmentObject(model).frame(width: 640, height: 320)
                }
            Text("Cards are opened read-only").font(.callout).foregroundStyle(.secondary)
        }
        .padding(.horizontal, 12).padding(.vertical, 6)
    }

    private var statusText: String {
        if let last = model.log.last { return last }
        return "Ready"
    }

    private func chooseCard() {
        let p = NSOpenPanel()
        p.canChooseDirectories = true
        p.canChooseFiles = true
        p.allowsMultipleSelection = true
        p.message = "Choose a Zaxcom recorder or transmitter card, its ZFILES folder, or ZDIR.ZZZ"
        p.prompt = "Add"
        if p.runModal() == .OK { p.urls.forEach { model.addCard($0) } }
    }
}

struct SourceBadge: View {
    let isTX: Bool
    var body: some View {
        Text(isTX ? "TX" : "REC")
            .font(.caption2.weight(.bold))
            .padding(.horizontal, 6).padding(.vertical, 2)
            .foregroundStyle(isTX ? Color.orange : Color.blue)
            .background((isTX ? Color.orange : Color.blue).opacity(0.18), in: RoundedRectangle(cornerRadius: 4))
    }
}

// MARK: - inspector

struct InspectorView: View {
    @EnvironmentObject var model: CardModel
    @Binding var tab: String
    @Binding var showTracks: Bool
    let selectedDayCode: String?

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Picker("Panel", selection: $tab) {
                Text("Convert").tag("convert")
                Text("Conform").tag("conform")
            }
            .pickerStyle(.segmented).labelsHidden()
            ScrollView {
                if tab == "conform" { ConformPanel(selectedDayCode: selectedDayCode) }
                else { ConvertPanel(showTracks: $showTracks) }
            }
            Divider()
            SaveToRow()
            if tab == "conform" {
                Button { model.conform(dayCode: selectedDayCode) } label: {
                    Text(conformButtonTitle).frame(maxWidth: .infinity)
                }
                .buttonStyle(.borderedProminent).controlSize(.large)
                .disabled(model.isConverting || model.outputFolder == nil || model.transmitterCards.isEmpty)
            } else {
                Button { model.convertSelected() } label: {
                    Text(convertButtonTitle).frame(maxWidth: .infinity)
                }
                .buttonStyle(.borderedProminent).controlSize(.large)
                .keyboardShortcut(.return, modifiers: .command)
                .disabled(model.isConverting || model.selection.isEmpty || model.outputFolder == nil)
            }
        }
        .padding(14)
    }

    private var convertButtonTitle: String {
        let n = model.selection.count
        return n == 0 ? "Convert" : "Convert \(n) Take\(n == 1 ? "" : "s")"
    }

    private var conformButtonTitle: String {
        if model.conformMode == .merge { return selectedDayCode == nil ? "Merge Transmitters" : "Merge This Day" }
        if model.conformReport != nil { return "Conform Sound Report" }
        let n = model.takes.filter { model.selection.contains($0.id) && !$0.isTX }.count
        return n == 0 ? "Conform" : "Conform \(n) Recorder Take\(n == 1 ? "" : "s")"
    }
}

struct SaveToRow: View {
    @EnvironmentObject var model: CardModel
    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text("Save to").font(.caption).foregroundStyle(.secondary)
            HStack {
                Text(model.outputFolder?.path ?? "Not chosen")
                    .foregroundStyle(model.outputFolder == nil ? Color.secondary : Color.primary)
                    .lineLimit(1).truncationMode(.middle)
                Spacer()
                Button("Change…") { choose() }
            }
        }
    }
    private func choose() {
        let p = NSOpenPanel()
        p.canChooseDirectories = true
        p.canChooseFiles = false
        p.canCreateDirectories = true
        p.prompt = "Choose"
        if p.runModal() == .OK, let u = p.url { model.outputFolder = u }
    }
}

struct ConvertPanel: View {
    @EnvironmentObject var model: CardModel
    @Binding var showTracks: Bool

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Picker("File type", selection: $model.outputType) {
                ForEach(OutputType.allCases) { Text($0.rawValue).tag($0) }
            }
            Picker("Bit depth", selection: $model.bitDepth) {
                ForEach(BitDepth.allCases) { Text($0.label).tag($0) }
            }
            Picker("Sample rate", selection: $model.outputRate) {
                ForEach(OutputRate.allCases) { Text($0.label).tag($0) }
            }
            Text("Transmitter takes convert to 48 kHz unless you pick another rate.")
                .font(.caption).foregroundStyle(.secondary)
            Picker("Max file size", selection: $model.maxFileSize) {
                ForEach(MaxFileSize.allCases) { Text($0.label).tag($0) }
            }
            Picker("Timecode", selection: $model.timecodeMode) {
                ForEach(TimecodeMode.allCases) { Text($0.rawValue).tag($0) }
            }
            HStack {
                Text("TC offset")
                TextField("0", value: $model.tcOffsetMs, format: .number).frame(width: 70)
                Text("ms").foregroundStyle(.secondary)
            }
            Text("Only convert timecode range").font(.caption).foregroundStyle(.secondary)
            HStack {
                TextField("From HH:MM:SS:FF", text: $model.tcFrom)
                    .foregroundStyle(model.tcFrom.isEmpty || CardModel.isValidTimecode(model.tcFrom) ? Color.primary : Color.red)
                Text("to")
                TextField("To HH:MM:SS:FF", text: $model.tcTo)
                    .foregroundStyle(model.tcTo.isEmpty || CardModel.isValidTimecode(model.tcTo) ? Color.primary : Color.red)
            }
            Toggle("Write sound report (CSV)", isOn: $model.soundReport)
            Toggle("Prefix scene/take to file names", isOn: $model.sceneTakeNames)
            Toggle("Stamp 47.952/48.048 kHz as 48 kHz", isOn: $model.force48k)
            Toggle("Skip files that already exist", isOn: $model.skipExisting)
            HStack {
                Button("Tracks…") { showTracks = true }
                Text(trackSummary).font(.caption).foregroundStyle(.secondary)
            }
        }
        .disabled(model.isConverting)
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    private var trackSummary: String {
        let m = model.trackSelect & 0xFFFFFF
        if m == 0xFFFFFF { return "All tracks" }
        let on = (0..<24).filter { m >> $0 & 1 == 1 }.map { "\($0 + 1)" }
        return on.isEmpty ? "No tracks!" : "Tracks " + on.joined(separator: ",")
    }
}

struct ConformPanel: View {
    @EnvironmentObject var model: CardModel
    let selectedDayCode: String?

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            VStack(alignment: .leading, spacing: 6) {
                ForEach([ConformMode.add, .txOnly, .replace, .merge]) { m in
                    Button { model.conformMode = m } label: {
                        HStack(alignment: .top, spacing: 8) {
                            Image(systemName: model.conformMode == m ? "largecircle.fill.circle" : "circle")
                                .foregroundStyle(model.conformMode == m ? Color.accentColor : Color.secondary)
                            VStack(alignment: .leading, spacing: 2) {
                                Text(m.title).fontWeight(.semibold)
                                Text(m.detail).font(.caption).foregroundStyle(.secondary)
                            }
                            Spacer(minLength: 0)
                        }
                        .padding(8)
                        .background(RoundedRectangle(cornerRadius: 8)
                            .fill(model.conformMode == m ? Color.accentColor.opacity(0.15) : Color.clear))
                        .overlay(RoundedRectangle(cornerRadius: 8)
                            .stroke(model.conformMode == m ? Color.accentColor : Color.secondary.opacity(0.3)))
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                }
            }

            section("Transmitters") {
                if model.transmitterCards.isEmpty {
                    Text("Load a transmitter card (Find Cards finds them).").font(.caption).foregroundStyle(.secondary)
                } else {
                    ForEach(model.transmitterCards) { c in
                        Label(c.label, systemImage: "antenna.radiowaves.left.and.right").foregroundStyle(Color.orange)
                    }
                }
            }

            if model.conformMode == .merge {
                section("Day") {
                    Text(selectedDayCode == nil ? "Every day on the cards. Pick a date in the sidebar to merge just that day."
                                                : "The day selected in the sidebar.")
                        .font(.caption).foregroundStyle(.secondary)
                }
            } else {
                section("Recorder files") {
                    if let r = model.conformReport {
                        HStack {
                            Text(r.lastPathComponent).lineLimit(1).truncationMode(.middle)
                            Spacer()
                            Button("Clear") { model.conformReport = nil }
                        }
                    } else {
                        let n = model.takes.filter { model.selection.contains($0.id) && !$0.isTX }.count
                        Text(n == 0 ? "Select recorder takes (they're converted first), or use an existing sound report."
                                    : "\(n) selected recorder take\(n == 1 ? "" : "s"), converted first as poly WAVs.")
                            .font(.caption).foregroundStyle(.secondary)
                        Button("Use Sound Report…") { chooseReport() }
                    }
                }
            }

            section("Latency") {
                Toggle("Measure latency and drift", isOn: $model.conformAlign)
                HStack {
                    Text(model.conformAlign ? "If not measurable" : "Fixed offset")
                    TextField("0", value: $model.conformOffsetMs, format: .number).frame(width: 60)
                    Text("ms").foregroundStyle(.secondary)
                }
            }

            if model.conformMode == .replace {
                section("Replace") {
                    TextField("Track (blank = the matching track)", text: $model.conformReplaceTrack)
                    Toggle("Match the replaced track's level", isOn: $model.conformMatchLevel)
                }
            }

            if !model.conformResults.isEmpty {
                section("Results") {
                    VStack(alignment: .leading, spacing: 4) {
                        ForEach(Array(model.conformResults.suffix(40).enumerated()), id: \.offset) { item in
                            Text(item.element).font(.system(.caption, design: .monospaced)).textSelection(.enabled)
                        }
                    }
                }
            }
        }
        .disabled(model.isConverting)
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    private func section<C: View>(_ title: String, @ViewBuilder _ content: () -> C) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(title.uppercased()).font(.caption2.weight(.semibold)).foregroundStyle(.secondary)
            content()
        }
    }

    private func chooseReport() {
        let p = NSOpenPanel()
        p.canChooseFiles = true
        p.canChooseDirectories = false
        p.allowedContentTypes = [.commaSeparatedText]
        p.message = "Choose a sound report CSV; its WAV files must be in the same folder"
        if p.runModal() == .OK, let u = p.url { model.conformReport = u }
    }
}

struct TrackSelectView: View {
    @EnvironmentObject var model: CardModel
    @Environment(\.dismiss) private var dismiss
    private let cols = Array(repeating: GridItem(.fixed(52)), count: 8)

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("Source tracks to convert").font(.headline)
            LazyVGrid(columns: cols, alignment: .leading, spacing: 8) {
                ForEach(0..<24, id: \.self) { i in
                    Toggle("\(i + 1)", isOn: Binding(
                        get: { model.trackSelect >> i & 1 == 1 },
                        set: { on in
                            if on { model.trackSelect |= (1 << i) } else { model.trackSelect &= ~(1 << i) }
                        }))
                }
            }
            HStack {
                Button("Select All") { model.trackSelect = 0xFFFFFF }
                Button("Deselect All") { model.trackSelect = 0 }
                Spacer()
                Button("Done") { dismiss() }.keyboardShortcut(.defaultAction)
            }
        }
        .padding(20)
        .frame(width: 470)
    }
}

struct LogView: View {
    @EnvironmentObject var model: CardModel
    var body: some View {
        ScrollViewReader { proxy in
            ScrollView {
                LazyVStack(alignment: .leading, spacing: 2) {
                    ForEach(Array(model.log.enumerated()), id: \.offset) { item in
                        Text(item.element).font(.system(.caption, design: .monospaced)).textSelection(.enabled).id(item.offset)
                    }
                }
                .padding(8)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            .background(Color(nsColor: .textBackgroundColor))
            .onChange(of: model.log.count) { n in if n > 0 { proxy.scrollTo(n - 1, anchor: .bottom) } }
        }
    }
}
