import SwiftUI
import AppKit

struct ContentView: View {
    @EnvironmentObject var model: CardModel
    @State private var sortOrder = [KeyPathComparator(\TakeRow.folder), KeyPathComparator(\TakeRow.slot)]
    @State private var filter = ""
    @State private var showTracks = false
    @State private var selectedFolder: String? = nil
    @State private var collapsedCards = Set<UUID>()
    private static let allKey = "__all__"
    private static let cardPrefix = "card|"

    private var visibleTakes: [TakeRow] {
        var rows = model.takes
        if let key = selectedFolder, key != Self.allKey {
            if key.hasPrefix(Self.cardPrefix) {
                let id = String(key.dropFirst(Self.cardPrefix.count))
                rows = rows.filter { $0.cardID.uuidString == id }
            } else {
                rows = rows.filter { $0.folderKey == key }
            }
        }
        guard !filter.isEmpty else { return rows }
        let f = filter.lowercased()
        return rows.filter {
            $0.folder.lowercased().contains(f) || $0.scene.lowercased().contains(f) ||
            $0.note.lowercased().contains(f) || $0.trackNames.lowercased().contains(f)
        }
    }

    var body: some View {
        VStack(spacing: 0) {
            sourceBar
            Divider()
            HSplitView {
                folderSidebar
                    .frame(minWidth: 170, idealWidth: 210, maxWidth: 340)
                takeTable
                    .frame(minWidth: 600)
            }
            Divider()
            OptionsView(showTracks: $showTracks)
                .padding(12)
            Divider()
            outputBar
            LogView()
                .frame(minHeight: 90, idealHeight: 120)
        }
        .frame(minWidth: 1020, minHeight: 740)
        .onChange(of: model.folders.map(\.id)) { ids in
            // Default to the first folder; keep the current choice while it still exists.
            if let cur = selectedFolder,
               cur == Self.allKey || ids.contains(cur) ||
               (cur.hasPrefix(Self.cardPrefix) && model.cards.contains { Self.cardPrefix + $0.id.uuidString == cur }) { return }
            selectedFolder = ids.first
        }
        .sheet(isPresented: $showTracks) { TrackSelectView().environmentObject(model) }
    }

    // MARK: sources

    private var sourceBar: some View {
        HStack(spacing: 8) {
            Button { chooseCard() } label: { Label("Add Card…", systemImage: "sdcard") }
            Button { model.findCards() } label: { Label("Find Cards", systemImage: "magnifyingglass") }
                .help("Look in /Volumes for Zaxcom recorder and transmitter cards")
            Button("Remove All") { model.removeAllCards() }.disabled(model.cards.isEmpty)
            Divider().frame(height: 18)
            Button("Select All") { model.select(visibleTakes.map(\.id)) }
                .help("Select every take shown in the list")
                .disabled(visibleTakes.isEmpty)
            Button("Deselect All") { model.clearSelection() }
                .help("Clear the selection in every folder")
                .disabled(model.selection.isEmpty)
            Spacer()
            TextField("Filter scene, folder, note, track…", text: $filter)
                .textFieldStyle(.roundedBorder).frame(width: 240)
        }
        .padding(10)
    }

    private var folderSidebar: some View {
        List(selection: $selectedFolder) {
            if !model.folders.isEmpty {
                folderRow(name: "All Takes", icon: "tray.full", ids: model.takes.map(\.id))
                    .tag(Self.allKey)
            }
            Section("Cards") {
                ForEach(model.cards) { card in
                    DisclosureGroup(isExpanded: Binding(
                        get: { !collapsedCards.contains(card.id) },
                        set: { open in if open { collapsedCards.remove(card.id) } else { collapsedCards.insert(card.id) } })
                    ) {
                        ForEach(model.folders.filter { $0.cardID == card.id }) { f in
                            folderRow(name: f.name, icon: "folder", ids: f.takeIDs)
                                .tag(f.id)
                                .contextMenu {
                                    Button("Select All Takes in \(f.name)") { model.select(f.takeIDs) }
                                    Button("Deselect Takes in \(f.name)") { model.deselect(f.takeIDs) }
                                }
                        }
                    } label: {
                        let ids = model.takes.filter { $0.cardID == card.id }.map(\.id)
                        folderRow(name: card.displayName, icon: "sdcard.fill", ids: ids)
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
        .listStyle(.sidebar)
    }

    private func folderRow(name: String, icon: String, ids: [TakeRow.ID]) -> some View {
        let sel = ids.reduce(0) { $0 + (model.selection.contains($1) ? 1 : 0) }
        return HStack {
            Label(name, systemImage: icon).lineLimit(1)
            Spacer()
            Text(sel > 0 ? "\(sel)/\(ids.count)" : "\(ids.count)")
                .font(.caption).monospacedDigit()
                .foregroundStyle(sel > 0 ? Color.accentColor : Color.secondary)
        }
    }

    /// Selection as seen by the table: only the visible rows. Changes made in the
    /// table leave selections in other folders untouched.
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
            TableColumn("Folder", value: \.folder)
            TableColumn("#", value: \.slot) { Text($0.slotText).monospacedDigit() }.width(40)
            TableColumn("Scene", value: \.scene)
            TableColumn("Take", value: \.take).width(50)
            TableColumn("Note", value: \.note)
            TableColumn("Start TC", value: \.timecode) { Text($0.timecode).monospacedDigit() }.width(90)
            TableColumn("Length", value: \.seconds) { Text($0.duration).monospacedDigit() }.width(70)
            TableColumn("FPS", value: \.fps).width(65)
            TableColumn("Trk", value: \.tracks) { Text("\($0.tracks)") }.width(32)
            TableColumn("Tracks", value: \.trackNames)
        }
        .onChange(of: sortOrder) { order in model.takes.sort(using: order) }
        .overlay {
            if model.takes.isEmpty {
                VStack(spacing: 6) {
                    Image(systemName: "sdcard").font(.system(size: 36)).foregroundStyle(.secondary)
                    Text("Add a recorder card or folder").font(.headline)
                    Text("Choose the card root (or its ZFILES folder), or click Find Cards.")
                        .foregroundStyle(.secondary)
                }
            }
        }
    }

    // MARK: output

    private var outputBar: some View {
        HStack(spacing: 10) {
            Button { chooseOutput() } label: { Label("Output Folder…", systemImage: "folder") }
            Text(model.outputFolder?.path ?? "Not assigned")
                .foregroundStyle(model.outputFolder == nil ? Color.secondary : Color.primary)
                .lineLimit(1).truncationMode(.middle)
            Spacer()
            if model.isConverting {
                ProgressView(value: model.progress).frame(width: 220)
                Text(model.progressText).monospacedDigit().frame(width: 140, alignment: .leading)
                Button("Stop") { model.stop() }
            } else {
                Text(selectionSummary).foregroundStyle(.secondary)
                Button { model.convertSelected() } label: { Label("Convert", systemImage: "arrow.down.doc") }
                    .keyboardShortcut(.return, modifiers: .command)
                    .buttonStyle(.borderedProminent)
                    .disabled(model.selection.isEmpty || model.outputFolder == nil)
            }
        }
        .padding(10)
    }

    private var selectionSummary: String {
        let n = model.selection.count
        guard n > 0 else { return "No takes selected" }
        let gb = Double(model.selectedBytes) / 1_000_000_000
        return String(format: "%d take%@ selected (%.1f GB on card)", n, n == 1 ? "" : "s", gb)
    }

    private func chooseCard() {
        let p = NSOpenPanel()
        p.canChooseDirectories = true
        p.canChooseFiles = true
        p.allowsMultipleSelection = true
        p.message = "Choose a Zaxcom card, its ZFILES folder, or ZDIR.ZZZ"
        p.prompt = "Add"
        if p.runModal() == .OK { p.urls.forEach { model.addCard($0) } }
    }

    private func chooseOutput() {
        let p = NSOpenPanel()
        p.canChooseDirectories = true
        p.canChooseFiles = false
        p.canCreateDirectories = true
        p.prompt = "Choose"
        if p.runModal() == .OK, let u = p.url { model.outputFolder = u }
    }
}

struct OptionsView: View {
    @EnvironmentObject var model: CardModel
    @Binding var showTracks: Bool

    var body: some View {
        HStack(alignment: .top, spacing: 24) {
            VStack(alignment: .leading, spacing: 8) {
                Picker("File type", selection: $model.outputType) {
                    ForEach(OutputType.allCases) { Text($0.rawValue).tag($0) }
                }.frame(width: 250)
                Picker("Bit depth", selection: $model.bitDepth) {
                    ForEach(BitDepth.allCases) { Text($0.label).tag($0) }
                }.frame(width: 250)
                Picker("Sample rate", selection: $model.outputRate) {
                    ForEach(OutputRate.allCases) { Text($0.label).tag($0) }
                }.frame(width: 250)
                Picker("Max file size", selection: $model.maxFileSize) {
                    ForEach(MaxFileSize.allCases) { Text($0.label).tag($0) }
                }.frame(width: 250)
            }
            VStack(alignment: .leading, spacing: 8) {
                Picker("Timecode", selection: $model.timecodeMode) {
                    ForEach(TimecodeMode.allCases) { Text($0.rawValue).tag($0) }
                }.frame(width: 230)
                HStack {
                    Text("TC offset")
                    TextField("0", value: $model.tcOffsetMs, format: .number).frame(width: 70)
                    Text("ms").foregroundStyle(.secondary)
                }
                Text("Only convert timecode range").font(.caption).foregroundStyle(.secondary).padding(.top, 4)
                HStack {
                    TextField("From HH:MM:SS:FF", text: $model.tcFrom).frame(width: 110)
                        .foregroundStyle(model.tcFrom.isEmpty || CardModel.isValidTimecode(model.tcFrom) ? Color.primary : Color.red)
                    Text("to")
                    TextField("To HH:MM:SS:FF", text: $model.tcTo).frame(width: 110)
                        .foregroundStyle(model.tcTo.isEmpty || CardModel.isValidTimecode(model.tcTo) ? Color.primary : Color.red)
                }
            }
            VStack(alignment: .leading, spacing: 6) {
                Toggle("Prefix scene/take to file names", isOn: $model.sceneTakeNames)
                Toggle("Stamp 47.952/48.048 kHz as 48 kHz", isOn: $model.force48k)
                Toggle("Skip files that already exist", isOn: $model.skipExisting)
                Toggle("Write sound report (CSV)", isOn: $model.soundReport)
            }
            VStack(alignment: .leading, spacing: 6) {
                Button("Tracks…") { showTracks = true }
                Text(trackSummary).font(.caption).foregroundStyle(.secondary).frame(width: 150, alignment: .leading)
            }
            Spacer()
        }
        .disabled(model.isConverting)
    }

    private var trackSummary: String {
        let m = model.trackSelect & 0xFFFFFF
        if m == 0xFFFFFF { return "All tracks" }
        let on = (0..<24).filter { m >> $0 & 1 == 1 }.map { "\($0 + 1)" }
        return on.isEmpty ? "No tracks!" : "Tracks " + on.joined(separator: ",")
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
