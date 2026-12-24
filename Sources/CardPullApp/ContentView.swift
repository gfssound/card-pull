import SwiftUI
import AppKit
import UniformTypeIdentifiers
import CardPullCore

// MARK: - Theme (matches the A8 design: dark, and a daylight palette from A)

extension Color {
    init(hex: UInt32) {
        self.init(.sRGB, red: Double((hex >> 16) & 0xFF) / 255, green: Double((hex >> 8) & 0xFF) / 255,
                  blue: Double(hex & 0xFF) / 255, opacity: 1)
    }
}

struct Theme {
    let window, bar, barLine, side, panel, text, sub, line, rowLine, accent, sel, txRow: Color
    let chipOn, field, segBg, segOn, button, buttonLine, orange, recFg, recBg, txFg, txBg, ok: Color

    static let dark = Theme(
        window: Color(hex: 0x1C1C1E), bar: Color(hex: 0x2A2A2D), barLine: Color(hex: 0x111113), side: Color(hex: 0x252528),
        panel: Color(hex: 0x222224), text: Color(hex: 0xF5F5F7), sub: Color(hex: 0xA1A1A6), line: Color(hex: 0x38383C),
        rowLine: Color(hex: 0x2C2C2E), accent: Color(hex: 0xD93A33), sel: Color(hex: 0x3D1D1F), txRow: Color(hex: 0x1C1C1E),
        chipOn: Color(hex: 0x3A3A3D), field: Color(hex: 0x2C2C2E), segBg: Color(hex: 0x1C1C1E), segOn: Color(hex: 0x48484C),
        button: Color(hex: 0x3A3A3D), buttonLine: Color(hex: 0x48484C), orange: Color(hex: 0xFFB340),
        recFg: Color(hex: 0x64B5FF), recBg: Color(hex: 0x10304F), txFg: Color(hex: 0xE5E5EA), txBg: Color(hex: 0x444447),
        ok: Color(hex: 0x30D158))

    static let light = Theme(
        window: Color(hex: 0xFFFFFF), bar: Color(hex: 0xF6F6F8), barLine: Color(hex: 0xE3E3E8), side: Color(hex: 0xF3F3F6),
        panel: Color(hex: 0xFBFBFD), text: Color(hex: 0x1D1D1F), sub: Color(hex: 0x6E6E73), line: Color(hex: 0xE3E3E8),
        rowLine: Color(hex: 0xECECF0), accent: Color(hex: 0xC8241B), sel: Color(hex: 0xFDECEC), txRow: Color(hex: 0xFFFFFF),
        chipOn: Color(hex: 0xE8E8ED), field: Color(hex: 0xFFFFFF), segBg: Color(hex: 0xE8E8ED), segOn: Color(hex: 0xFFFFFF),
        button: Color(hex: 0xFFFFFF), buttonLine: Color(hex: 0xD9D9DF), orange: Color(hex: 0xB45309),
        recFg: Color(hex: 0x0A64D8), recBg: Color(hex: 0xE6F0FD), txFg: Color(hex: 0x48484C), txBg: Color(hex: 0xE9E9EA),
        ok: Color(hex: 0x28C840))
}

private struct ThemeKey: EnvironmentKey { static let defaultValue = Theme.dark }
extension EnvironmentValues {
    var theme: Theme {
        get { self[ThemeKey.self] }
        set { self[ThemeKey.self] = newValue }
    }
}

/// A day in the date sidebar.
struct DayGroup: Identifiable {
    let key: Int
    var rec = 0, tx = 0, wav = 0
    var ids: [TakeRow.ID] = []
    var code = ""
    var id: Int { key }
}

enum ShowFilter: String, CaseIterable, Identifiable {
    case all = "All", recorder = "Recorder", transmitter = "Transmitters"
    var id: String { rawValue }
}

// MARK: - small controls

struct SegControl<T: Hashable>: View {
    @Environment(\.theme) var t
    let items: [(T, String)]
    @Binding var selection: T
    var height: CGFloat = 28

    var body: some View {
        HStack(spacing: 0) {
            ForEach(items.indices, id: \.self) { i in
                let item = items[i]
                Button { selection = item.0 } label: {
                    Text(item.1)
                        .font(.system(size: 12, weight: .medium))
                        .lineLimit(1)
                        .foregroundColor(selection == item.0 ? t.text : t.sub)
                        .frame(maxWidth: .infinity)
                        .frame(height: height)
                        .background(RoundedRectangle(cornerRadius: 6).fill(selection == item.0 ? t.segOn : Color.clear))
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
            }
        }
        .padding(2)
        .background(RoundedRectangle(cornerRadius: 8).fill(t.segBg))
    }
}

struct ThemedButtonStyle: ButtonStyle {
    @Environment(\.theme) var t
    @Environment(\.isEnabled) var isEnabled
    var prominent = false
    var height: CGFloat = 32
    var fullWidth = false
    var small = false
    var square = false          // an icon button, as wide as it is tall
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .font(.system(size: small ? 12 : 13, weight: prominent ? .semibold : .medium))
            .foregroundColor(prominent ? .white : t.text)
            .padding(.horizontal, square ? 0 : (small ? 12 : 14))
            .frame(width: square ? height : nil)
            .frame(maxWidth: fullWidth ? .infinity : nil)
            .frame(height: height)
            .background(RoundedRectangle(cornerRadius: small ? 7 : 8).fill(prominent ? t.accent : t.button))
            .overlay(RoundedRectangle(cornerRadius: small ? 7 : 8).stroke(prominent ? Color.clear : t.buttonLine))
            .opacity(!isEnabled ? 0.45 : (configuration.isPressed ? 0.8 : 1))
            .contentShape(Rectangle())
    }
}

struct Badge: View {
    @Environment(\.theme) var t
    let isTX: Bool
    var imported = false
    var body: some View {
        Text(imported ? "WAV" : (isTX ? "TX" : "REC"))
            .font(.system(size: 10, weight: .semibold))
            .foregroundColor(imported ? t.sub : (isTX ? t.txFg : t.recFg))
            .padding(.horizontal, 6).padding(.vertical, 2)
            .background(RoundedRectangle(cornerRadius: 4).fill(imported ? t.field : (isTX ? t.txBg : t.recBg)))
            .overlay(RoundedRectangle(cornerRadius: 4).stroke(imported ? t.line : Color.clear))
    }
}

/// One entry of a PopupButton menu.
struct PopupItem {
    let title: String
    var checked = false
    let action: () -> Void
}

final class MenuAnchorBox { weak var view: NSView? }

/// Invisible view behind a PopupButton, used to place its menu.
struct MenuAnchor: NSViewRepresentable {
    let box: MenuAnchorBox
    func makeNSView(context: Context) -> NSView { let v = NSView(); box.view = v; return v }
    func updateNSView(_ nsView: NSView, context: Context) { box.view = nsView }
}

final class ClosureMenuItem: NSMenuItem {
    private let handler: () -> Void
    init(title: String, checked: Bool, handler: @escaping () -> Void) {
        self.handler = handler
        super.init(title: title, action: #selector(fire), keyEquivalent: "")
        self.target = self
        self.state = checked ? .on : .off
    }
    required init(coder: NSCoder) { fatalError("not used") }
    @objc private func fire() { handler() }
}

/// A themed dropdown field. (SwiftUI's Menu on macOS drops a custom label's box and
/// background, so this draws the field itself and pops up a standard menu under it.)
struct PopupButton: View {
    @Environment(\.theme) var t
    let title: String
    let items: [PopupItem]
    var height: CGFloat = 32
    var fullWidth = true
    @State var anchor = MenuAnchorBox()   // not private: keeps the memberwise init internal

    var body: some View {
        Button { show() } label: {
            HStack(spacing: 8) {
                Text(title).foregroundColor(t.text).lineLimit(1)
                if fullWidth { Spacer(minLength: 4) }
                Image(systemName: "chevron.up.chevron.down").font(.system(size: 9)).foregroundColor(t.sub)
            }
            .font(.system(size: 13))
            .padding(.horizontal, fullWidth ? 8 : 10)
            .frame(maxWidth: fullWidth ? .infinity : nil)
            .frame(height: height)
            .background(RoundedRectangle(cornerRadius: 7).fill(t.field))
            .overlay(RoundedRectangle(cornerRadius: 7).stroke(t.line))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .background(MenuAnchor(box: anchor))
    }

    private func show() {
        guard let v = anchor.view else { return }
        let menu = NSMenu()
        menu.autoenablesItems = false
        for item in items { menu.addItem(ClosureMenuItem(title: item.title, checked: item.checked, handler: item.action)) }
        menu.popUp(positioning: nil, at: NSPoint(x: 0, y: -4), in: v)
    }
}

/// "Remove ▾" beside Select All / Clear: removes the selected files, or a whole card.
/// Only takes them out of Card Pull; nothing on disk is deleted.
struct RemoveMenuButton: View {
    @EnvironmentObject var model: CardModel
    @State var anchor = MenuAnchorBox()   // not private: keeps the memberwise init internal

    var body: some View {
        Button { show() } label: {
            HStack(spacing: 5) {
                Text("Remove")
                Image(systemName: "chevron.down").font(.system(size: 8, weight: .bold))
            }
        }
        .buttonStyle(ThemedButtonStyle(height: 28, small: true))
        .background(MenuAnchor(box: anchor))
        .disabled(model.isBusy || (model.selection.isEmpty && model.cards.isEmpty && model.importedRows.isEmpty))
        .help("Take the selected files, or a whole card, out of Card Pull. Nothing on disk is deleted.")
    }

    private func show() {
        guard let v = anchor.view else { return }
        let m = model
        let menu = NSMenu()
        menu.autoenablesItems = false
        let n = m.selection.count
        let sel = ClosureMenuItem(title: n == 0 ? "Remove Selected Files" : "Remove \(n) Selected File\(n == 1 ? "" : "s")", checked: false) { m.removeSelected() }
        sel.isEnabled = n > 0
        menu.addItem(sel)
        if !m.cards.isEmpty || !m.importedRows.isEmpty { menu.addItem(.separator()) }
        for card in m.cards {
            menu.addItem(ClosureMenuItem(title: "Remove Card \(card.displayName)", checked: false) { m.removeCard(card) })
        }
        if !m.importedRows.isEmpty {
            menu.addItem(ClosureMenuItem(title: "Remove Imported Audio", checked: false) { m.removeImportedAudio() })
        }
        menu.popUp(positioning: nil, at: NSPoint(x: 0, y: -4), in: v)
    }
}

struct FieldMenu<T: Hashable>: View {
    @Environment(\.theme) var t
    let label: String
    let options: [(T, String)]
    @Binding var selection: T
    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(label).font(.system(size: 12)).foregroundColor(t.sub)
            PopupButton(title: options.first { $0.0 == selection }?.1 ?? "",
                        items: options.map { o in PopupItem(title: o.1, checked: o.0 == selection, action: { selection = o.0 }) })
        }
    }
}

struct ThemedField: View {
    @Environment(\.theme) var t
    let placeholder: String
    @Binding var text: String
    var mono = false
    var invalid = false
    var body: some View {
        TextField(placeholder, text: $text)
            .textFieldStyle(.plain)
            .font(mono ? .system(size: 13, design: .monospaced) : .system(size: 13))
            .foregroundColor(invalid ? .red : t.text)
            .padding(.horizontal, 8)
            .frame(height: 30)
            .background(RoundedRectangle(cornerRadius: 7).fill(t.field))
            .overlay(RoundedRectangle(cornerRadius: 7).stroke(t.line))
    }
}

struct CheckRow: View {
    @Environment(\.theme) var t
    let title: String
    @Binding var isOn: Bool
    var body: some View {
        Toggle(isOn: $isOn) { Text(title).font(.system(size: 13)).foregroundColor(t.text) }
            .toggleStyle(.checkbox)
    }
}

private func sectionLabel(_ s: String, _ t: Theme) -> some View {
    Text(s.uppercased()).font(.system(size: 11, weight: .semibold)).tracking(0.6).foregroundColor(t.sub)
}

// MARK: - window

struct ContentView: View {
    @EnvironmentObject var model: CardModel
    @Environment(\.colorScheme) private var systemScheme
    @State private var filter = ""
    @State private var show: ShowFilter = .all
    @State private var showTracks = false
    @State private var showLog = false
    @State private var selectedGroup: String? = nil
    @State private var expandedCards = Set<UUID>()        // cards start collapsed
    @State private var expandedRoots = Set<String>()      // imported folders with folders inside
    @State private var toggledMonths = Set<String>()      // newest month starts open, others closed
    @State private var anchorID: TakeRow.ID? = nil
    @AppStorage("groupBy") private var groupBy = "date"
    @AppStorage("inspectorTab") private var inspectorTab = "convert"
    @AppStorage("mainView") private var mainView = "files"
    @StateObject private var player = PlaybackEngine()
    @State private var showDrops = false
    private static let allKey = "__all__"
    private static let cardPrefix = "card|"
    private static let rootPrefix = "root|"
    private static let datePrefix = "date|"

    private var theme: Theme {
        switch model.appearance {
        case .dark: return .dark
        case .light: return .light
        case .system: return systemScheme == .dark ? .dark : .light
        }
    }
    private var isDarkLook: Bool {
        switch model.appearance { case .dark: return true; case .light: return false; case .system: return systemScheme == .dark }
    }
    private var colorScheme: ColorScheme? {
        switch model.appearance { case .system: return nil; case .dark: return .dark; case .light: return .light }
    }

    var body: some View {
        let t = theme
        VStack(spacing: 0) {
            topBar(t)
            Rectangle().fill(t.barLine).frame(height: 1)
            if mainView == "sync" {
                SyncView()
            } else if mainView == "play" {
                PlaybackView(player: player, rows: visibleTakes, groupTitle: title)
            } else {
                HStack(spacing: 0) {
                    sidebar(t).frame(width: 240)
                    Rectangle().fill(t.barLine).frame(width: 1)
                    mainArea(t).frame(minWidth: 560, maxWidth: .infinity)
                    Rectangle().fill(t.barLine).frame(width: 1)
                    InspectorView(tab: $inspectorTab, showTracks: $showTracks, selectedDayCode: selectedDayCode,
                                  coverageNote: coverageNote)
                        .frame(width: 290)
                        .background(t.panel)
                }
            }
            Rectangle().fill(t.barLine).frame(height: 1)
            statusBar(t)
        }
        .overlay {
            if model.jobPanelShown { JobPanelView() }
        }
        .background(t.window)
        .environment(\.theme, t)
        .foregroundColor(t.text)
        .frame(minWidth: 1180, minHeight: 720)
        .ignoresSafeArea(.container, edges: .top)
        .preferredColorScheme(colorScheme)
        .onChange(of: model.takes.map(\.id)) { _ in fixSelectionGroup() }
        .onChange(of: groupBy) { _ in selectedGroup = nil; fixSelectionGroup() }
        .onAppear { fixSelectionGroup() }
        .sheet(isPresented: $showTracks) { TrackSelectView().environmentObject(model) }
        .sheet(isPresented: $model.showEditInfo) { EditInfoView(ids: Array(model.selection)).environmentObject(model) }
        .alert(item: $model.ejectResult) { r in Alert(title: Text(r.title), message: Text(r.message)) }
        .sheet(isPresented: $showDrops) {
            DropReportView(play: { id, sec in
                mainView = "play"
                Task { await player.load(key: id, model: model); player.seek(seconds: max(0, sec - 1)) }
            })
            .environmentObject(model)
            .environment(\.theme, theme)
        }
    }

    // MARK: data

    private var days: [DayGroup] {
        var g: [Int: DayGroup] = [:]
        for r in model.takes {
            var d = g[r.dayKey] ?? DayGroup(key: r.dayKey)
            if r.isImported { d.wav += 1 } else if r.isTX { d.tx += 1 } else { d.rec += 1 }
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

    private var selectedDayCode: String? {
        guard let d = selectedDay else { return nil }
        let code = model.takes.first { $0.dayKey == d && !$0.dayCode.isEmpty }?.dayCode ?? ""
        return code.isEmpty ? nil : code
    }

    private var groupRows: [TakeRow] {
        guard let key = selectedGroup, key != Self.allKey else { return model.takes }
        if let d = selectedDay { return model.takes.filter { $0.dayKey == d } }
        if key.hasPrefix(Self.cardPrefix) {
            let id = String(key.dropFirst(Self.cardPrefix.count))
            return model.takes.filter { $0.cardID.uuidString == id }
        }
        if key.hasPrefix(Self.rootPrefix) {
            let root = String(key.dropFirst(Self.rootPrefix.count))
            return model.takes.filter { $0.isImported && $0.importRoot == root }
        }
        return model.takes.filter { $0.folderKey == key }
    }

    private var visibleTakes: [TakeRow] {
        var rows = groupRows
        // The file filter applies only to the date view; a card view shows the whole card.
        switch groupBy == "date" ? show : .all {
        case .all: break
        case .recorder: rows = rows.filter { !$0.isTX }
        case .transmitter: rows = rows.filter { $0.isTX }
        }
        if !filter.isEmpty {
            let f = filter.lowercased()
            rows = rows.filter {
                $0.folder.lowercased().contains(f) || $0.scene.lowercased().contains(f) ||
                $0.note.lowercased().contains(f) || $0.trackNames.lowercased().contains(f) ||
                $0.unit.lowercased().contains(f)
            }
        }
        if groupBy == "date" || selectedDay != nil {
            rows.sort { ($0.dayKey, $0.startSec) < ($1.dayKey, $1.startSec) }
        }
        return rows
    }

    /// "2 of 27 have no LAV02 coverage" for the current day/folder.
    private var coverageNote: String {
        let rec = groupRows.filter { !$0.isTX }
        let units = Set(model.takes.filter(\.isTX).map(\.unit)).sorted().joined(separator: ", ")
        guard !rec.isEmpty, !units.isEmpty else { return "" }
        let none = rec.filter { $0.coverage.isEmpty }.count
        return none == 0 ? "Every recorder take has \(units) coverage" : "\(none) of \(rec.count) have no \(units) coverage"
    }

    private func fixSelectionGroup() {
        if let cur = selectedGroup {
            if cur == Self.allKey { return }
            if let d = selectedDay, days.contains(where: { $0.key == d }) { return }
            if cur.hasPrefix(Self.cardPrefix), model.cards.contains(where: { Self.cardPrefix + $0.id.uuidString == cur }) { return }
            if cur == Self.cardPrefix + CardModel.importedCardID.uuidString, !model.importedRows.isEmpty { return }
            if model.folders.contains(where: { $0.id == cur }) { return }
        }
        if groupBy == "date" { selectedGroup = days.first.map { Self.datePrefix + String($0.key) } }
        else { selectedGroup = model.folders.first?.id }
    }

    // MARK: top bar

    private func topBar(_ t: Theme) -> some View {
        HStack(spacing: 16) {
            Color.clear.frame(width: 62)          // traffic lights
            Text("Card Pull").font(.system(size: 14, weight: .semibold))
            SegControl(items: [("files", "Files"), ("sync", "Sync"), ("play", "Playback")], selection: $mainView).frame(width: 240)
            Spacer()
            HStack(spacing: 8) {
                Image(systemName: "magnifyingglass").font(.system(size: 12)).foregroundColor(t.sub)
                TextField("Search", text: $filter).textFieldStyle(.plain).font(.system(size: 13))
            }
            .padding(.horizontal, 10)
            .frame(width: 200, height: 32)
            .background(RoundedRectangle(cornerRadius: 8).fill(t.window))
            .overlay(RoundedRectangle(cornerRadius: 8).stroke(t.line))
            Button("Import Audio") { model.chooseAudio() }
                .buttonStyle(ThemedButtonStyle())
                .help("List WAV / BWF files from outside a card with your takes")
            Button("Add Cards") { model.chooseCard() }
                .buttonStyle(ThemedButtonStyle())
                .help("Pick a card, its ZFILES folder, or ZDIR.ZZZ")
            Button("Find Cards") { model.findCards() }
                .buttonStyle(ThemedButtonStyle())
                .help("Look in /Volumes for Zaxcom recorder and transmitter cards")
            // Dark / Daylight: the sun switches to Daylight, the moon back to Dark (View ▸ Appearance has System too)
            Button { model.appearance = isDarkLook ? .light : .dark } label: {
                Image(systemName: isDarkLook ? "sun.max" : "moon").font(.system(size: 14))
            }
                .buttonStyle(ThemedButtonStyle(square: true))
                .help(isDarkLook ? "Switch to Daylight" : "Switch to Dark")
                .accessibilityLabel(isDarkLook ? "Switch to Daylight" : "Switch to Dark")
        }
        .padding(.leading, 16).padding(.trailing, 16)
        .frame(height: 52)
        .background(t.bar)
    }

    // MARK: sidebar

    private func sidebar(_ t: Theme) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            SegControl(items: [("date", "Date"), ("card", "Card & Folder")], selection: $groupBy, height: 30)
                .padding(.horizontal, 10).padding(.top, 12).padding(.bottom, 6)
            ScrollView {
                VStack(alignment: .leading, spacing: 2) {
                    if groupBy == "date" { dateList(t) } else { cardList(t) }
                }
                .padding(.horizontal, 10).padding(.bottom, 10)
            }
            if groupBy != "date" {
                Text("Cards are opened read-only.")
                    .font(.system(size: 12)).foregroundColor(t.sub)
                    .lineSpacing(3)
                    .padding(.horizontal, 18).padding(.vertical, 10)
            }
        }
        .background(t.side)
    }

    private func sideRow<C: View>(_ t: Theme, selected: Bool, indent: CGFloat = 8, action: @escaping () -> Void,
                                  @ViewBuilder content: () -> C) -> some View {
        Button(action: action) {
            HStack(spacing: 8) { content() }
                .font(.system(size: 13))
                .foregroundColor(selected ? .white : t.text)
                .padding(.leading, indent).padding(.trailing, 8)
                .frame(height: 30)
                .background(RoundedRectangle(cornerRadius: 6).fill(selected ? t.accent : Color.clear))
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
    }

    /// ⏏ at the end of a card's row.
    private func ejectButton(_ t: Theme, selected: Bool, name: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: "eject.fill").font(.system(size: 10))
                .foregroundColor(selected ? .white.opacity(0.85) : t.sub)
                .frame(width: 18, height: 22).contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .padding(.trailing, 4)
        .disabled(model.isBusy || model.ejecting)
        .help("Eject \(name)")
        .accessibilityLabel("Eject \(name)")
    }

    @ViewBuilder private func dateList(_ t: Theme) -> some View {
        let all = days
        let months = all.reduce(into: [String]()) { acc, d in let m = RecDate.month(d.key); if !acc.contains(m) { acc.append(m) } }
        ForEach(months, id: \.self) { month in
            let open = (month == months.first) != toggledMonths.contains(month)
            let monthDays = all.filter { RecDate.month($0.key) == month }
            Button {
                if toggledMonths.contains(month) { toggledMonths.remove(month) } else { toggledMonths.insert(month) }
            } label: {
                HStack(spacing: 6) {
                    Image(systemName: open ? "chevron.down" : "chevron.right")
                        .font(.system(size: 9, weight: .bold)).frame(width: 10)
                    Text(month.uppercased()).font(.system(size: 11, weight: .semibold)).tracking(0.6)
                    Spacer()
                    if !open {
                        Text("\(monthDays.count) day\(monthDays.count == 1 ? "" : "s")").font(.system(size: 11))
                    }
                }
                .foregroundColor(t.sub)
                .padding(.horizontal, 8).padding(.top, 14).padding(.bottom, 4)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            if open {
                ForEach(monthDays) { d in dayRow(t, d) }
            }
        }
    }

    private func dayRow(_ t: Theme, _ d: DayGroup) -> some View {
        let key = Self.datePrefix + String(d.key)
        let on = selectedGroup == key
        let sel = d.ids.reduce(0) { $0 + (model.selection.contains($1) ? 1 : 0) }
        return sideRow(t, selected: on, action: { selectedGroup = key }) {
            Text(RecDate.short(d.key))
            Spacer()
            if sel > 0 { Text("\(sel) sel").foregroundColor(on ? .white : t.accent) }
            Text([d.rec > 0 ? "\(d.rec) REC" : "", d.tx > 0 ? "\(d.tx) TX" : "", d.wav > 0 ? "\(d.wav) WAV" : ""].filter { !$0.isEmpty }.joined(separator: " / "))
                .foregroundColor(on ? .white : t.sub)
        }
        .monospacedDigit()
        .contextMenu {
            Button("Select All Takes on \(RecDate.short(d.key))") { model.select(d.ids) }
            Button("Deselect Takes on \(RecDate.short(d.key))") { model.deselect(d.ids) }
        }
    }

    @ViewBuilder private func cardList(_ t: Theme) -> some View {
        ForEach(model.cards) { card in
            let isTX = cp_card_is_transmitter(card.handle) != 0
            // A card with one folder (a transmitter's, named like the card) has nothing to open.
            let nested = model.folders.filter { $0.cardID == card.id }.count > 1
            let open = nested && expandedCards.contains(card.id)
            let ids = model.takes.filter { $0.cardID == card.id }.map(\.id)
            let key = Self.cardPrefix + card.id.uuidString
            let ejectable = CardModel.ejectableVolume(of: card.url) != nil
            HStack(spacing: 0) {
                if nested {
                    Button {
                        if open { expandedCards.remove(card.id) } else { expandedCards.insert(card.id) }
                    } label: {
                        Image(systemName: open ? "chevron.down" : "chevron.right")
                            .font(.system(size: 9, weight: .bold)).foregroundColor(t.sub)
                            .frame(width: 18, height: 30).contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                } else {
                    Color.clear.frame(width: 18, height: 30)
                }
                sideRow(t, selected: selectedGroup == key, indent: 4, action: { selectedGroup = key }) {
                    Image(systemName: isTX ? "antenna.radiowaves.left.and.right" : "sdcard")
                        .foregroundColor(selectedGroup == key ? .white : t.sub)
                    Text(card.displayName).fontWeight(.semibold).lineLimit(1)
                    Spacer()
                    Badge(isTX: isTX)
                    if ejectable { Color.clear.frame(width: 16, height: 1) }
                }
                .overlay(alignment: .trailing) {
                    if ejectable { ejectButton(t, selected: selectedGroup == key, name: card.displayName) { model.eject([card.url]) } }
                }
            }
            .help(card.url.path)
            .contextMenu {
                Button("Select All Takes on This Card") { model.select(ids) }
                Button("Deselect Takes on This Card") { model.deselect(ids) }
                Divider()
                Button("Remove Card") { model.removeCard(card) }.disabled(model.isBusy)
                if ejectable { Button("Eject \(card.displayName)") { model.eject([card.url]) }.disabled(model.isBusy || model.ejecting) }
            }
            if open {
                ForEach(model.folders.filter { $0.cardID == card.id }) { f in
                    let sel = f.takeIDs.reduce(0) { $0 + (model.selection.contains($1) ? 1 : 0) }
                    sideRow(t, selected: selectedGroup == f.id, indent: 36, action: { selectedGroup = f.id }) {
                        Text(f.name).lineLimit(1)
                        Spacer()
                        Text(sel > 0 ? "\(sel) / \(f.takeIDs.count)" : "\(f.takeIDs.count)")
                            .foregroundColor(selectedGroup == f.id ? .white : (sel > 0 ? t.accent : t.sub))
                    }
                    .monospacedDigit()
                    .contextMenu {
                        Button("Select All Takes in \(f.name)") { model.select(f.takeIDs) }
                        Button("Deselect Takes in \(f.name)") { model.deselect(f.takeIDs) }
                        Divider()
                        Button("Remove Folder") { model.removeTakes(Set(f.takeIDs)) }.disabled(model.isBusy)
                    }
                }
            }
        }
        if !model.importedRows.isEmpty { importedGroup(t) }
    }

    /// Imported audio in the Card & Folder view: a row per folder imported (or mirror card), like a
    /// card's, with its own folders underneath when it has more than one.
    @ViewBuilder private func importedGroup(_ t: Theme) -> some View {
        let rows = model.takes.filter { $0.isImported }
        let roots = rows.reduce(into: [String]()) { if !$0.contains($1.importRoot) { $0.append($1.importRoot) } }
        ForEach(roots, id: \.self) { root in
            let mine = rows.filter { $0.importRoot == root }
            let ids = mine.map(\.id)
            let subs = model.folders.filter { f in f.cardID == CardModel.importedCardID && mine.contains { $0.folderKey == f.id } }
                .sorted { $0.name.localizedStandardCompare($1.name) == .orderedAscending }
            let nested = subs.count > 1 || subs.first.map { $0.id != "\(CardModel.importedCardID.uuidString)|\(root)" } ?? false
            let open = expandedRoots.contains(root)
            let key = Self.rootPrefix + root
            let ejectable = CardModel.ejectableVolume(of: URL(fileURLWithPath: root)) != nil
            HStack(spacing: 0) {
                Button {
                    if open { expandedRoots.remove(root) } else { expandedRoots.insert(root) }
                } label: {
                    Image(systemName: open ? "chevron.down" : "chevron.right")
                        .font(.system(size: 9, weight: .bold)).foregroundColor(t.sub)
                        .frame(width: 18, height: 30).contentShape(Rectangle())
                        .opacity(nested ? 1 : 0)
                }
                .buttonStyle(.plain)
                .disabled(!nested)
                sideRow(t, selected: selectedGroup == key, indent: 4, action: { selectedGroup = key }) {
                    Image(systemName: "folder").foregroundColor(selectedGroup == key ? .white : t.sub)
                    Text(Self.rootName(root)).fontWeight(.semibold).lineLimit(1)
                    Spacer()
                    Badge(isTX: false, imported: true)
                    if ejectable { Color.clear.frame(width: 16, height: 1) }
                }
                .overlay(alignment: .trailing) {
                    if ejectable { ejectButton(t, selected: selectedGroup == key, name: Self.rootName(root)) { model.eject([URL(fileURLWithPath: root)]) } }
                }
            }
            .help(root)
            .contextMenu {
                Button("Select All Files in \(Self.rootName(root))") { model.select(ids) }
                Button("Deselect Files in \(Self.rootName(root))") { model.deselect(ids) }
                Divider()
                Button("Remove \(Self.rootName(root))") { model.removeTakes(Set(ids)) }.disabled(model.isBusy)
                if ejectable { Button("Eject the Card \(Self.rootName(root)) Is On") { model.eject([URL(fileURLWithPath: root)]) }.disabled(model.isBusy || model.ejecting) }
            }
            if nested && open {
                ForEach(subs) { f in
                    sideRow(t, selected: selectedGroup == f.id, indent: 36, action: { selectedGroup = f.id }) {
                        Text(f.name).lineLimit(1)
                        Spacer()
                        Text("\(f.takeIDs.count)").foregroundColor(selectedGroup == f.id ? .white : t.sub)
                    }
                    .monospacedDigit()
                }
            }
        }
    }

    /// "MIRROR128" for /Volumes/MIRROR128, "/" for the root.
    static func rootName(_ path: String) -> String {
        let n = (path as NSString).lastPathComponent
        return n.isEmpty ? path : n
    }

    // MARK: main

    private var title: String {
        guard let key = selectedGroup, key != Self.allKey else { return "All Takes" }
        if let d = selectedDay { return RecDate.long(d) }
        if key.hasPrefix(Self.cardPrefix) {
            if key == Self.cardPrefix + CardModel.importedCardID.uuidString { return "Imported Audio" }
        }
        if key.hasPrefix(Self.rootPrefix) { return Self.rootName(String(key.dropFirst(Self.rootPrefix.count))) }
        if key.hasPrefix(Self.cardPrefix) {
            return model.cards.first { Self.cardPrefix + $0.id.uuidString == key }?.displayName ?? ""
        }
        return model.folders.first { $0.id == key }?.name ?? ""
    }

    private var subtitle: String {
        let rows = groupRows
        let rec = rows.filter { !$0.isTX }.count, tx = rows.count - rec
        var parts: [String] = []
        if rec > 0 { parts.append("\(rec) recorder take\(rec == 1 ? "" : "s")") }
        if tx > 0 { parts.append("\(tx) transmitter take\(tx == 1 ? "" : "s")") }
        return parts.isEmpty ? "" : parts.joined(separator: " · ") + (groupBy == "date" ? ", sorted by timecode" : "")
    }

    private func fileFilter(_ t: Theme) -> some View {
        HStack(spacing: 6) {
            Text("File Filter").font(.system(size: 12)).foregroundColor(t.sub)
            PopupButton(title: show.rawValue,
                        items: ShowFilter.allCases.map { f in PopupItem(title: f.rawValue, checked: f == show, action: { show = f }) },
                        height: 30, fullWidth: false)
                .fixedSize()
                .accessibilityLabel("File Filter")
        }
    }

    private func mainArea(_ t: Theme) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(alignment: .firstTextBaseline, spacing: 12) {
                Text(title).font(.system(size: 20, weight: .bold)).lineLimit(1)
                Text(subtitle).font(.system(size: 13)).foregroundColor(t.sub).lineLimit(1)
                Spacer()
            }
            .padding(.horizontal, 20).padding(.top, 16).padding(.bottom, 6)
            HStack(spacing: 6) {
                if groupBy == "date" { fileFilter(t) }
                Spacer()
                if !model.dropRows.isEmpty {
                    Button("Select Dropouts") { model.selectDropoutFiles() }
                        .buttonStyle(ThemedButtonStyle(height: 28, small: true))
                        .help("Select every file the dropout check found dropouts in")
                }
                Button("Edit Info…") { model.showEditInfo = true }
                    .buttonStyle(ThemedButtonStyle(height: 28, small: true))
                    .disabled(model.selection.isEmpty)
                    .help("Correct scene, take, note, circled, date and track names of the selected takes (⌘I)")
                Button("Select All") { model.select(visibleTakes.map(\.id)) }
                    .buttonStyle(ThemedButtonStyle(height: 28, small: true))
                    .disabled(visibleTakes.isEmpty)
                Button("Clear") { model.clearSelection() }
                    .buttonStyle(ThemedButtonStyle(height: 28, small: true))
                    .disabled(model.selection.isEmpty)
                RemoveMenuButton()
            }
            .frame(height: 30)
            .padding(.horizontal, 20).padding(.top, 4).padding(.bottom, 8)
            takeList(t)
        }
    }

    /// The list's column widths. Drag a header's right edge to resize a column (double-click it
    /// to put it back); Scene takes what's left, at least its width. Saved between launches.
    struct ColWidths: Codable, Equatable {
        static let check: CGFloat = 28
        var source: CGFloat = 60, start: CGFloat = 96, end: CGFloat = 96, ub: CGFloat = 92, scene: CGFloat = 60
        var take: CGFloat = 52, tracks: CGFloat = 72, tx: CGFloat = 116, len: CGFloat = 64
        var total: CGFloat { Self.check + source + start + end + ub + scene + take + tracks + tx + len }
    }
    @AppStorage("columnWidths") private var columnWidthsData = ""
    @State private var dragStartWidth: CGFloat? = nil
    private var col: ColWidths {
        (columnWidthsData.data(using: .utf8)).flatMap { try? JSONDecoder().decode(ColWidths.self, from: $0) } ?? ColWidths()
    }
    private func setCol(_ c: ColWidths) {
        if let d = try? JSONEncoder().encode(c), let s = String(data: d, encoding: .utf8) { columnWidthsData = s }
    }

    /// A header cell with a resize handle on its right edge.
    private func header(_ title: String, _ kp: WritableKeyPath<ColWidths, CGFloat>, align: Alignment = .leading, flexible: Bool = false) -> some View {
        Text(title)
            .frame(minWidth: col[keyPath: kp], maxWidth: flexible ? .infinity : col[keyPath: kp], alignment: align)
            .overlay(alignment: .trailing) {
                Rectangle().fill(Color.clear).frame(width: 9, height: 30).contentShape(Rectangle())
                    .offset(x: 4)
                    .onHover { inside in if inside { NSCursor.resizeLeftRight.push() } else { NSCursor.pop() } }
                    .gesture(DragGesture(minimumDistance: 1, coordinateSpace: .global)
                        .onChanged { v in
                            if dragStartWidth == nil { dragStartWidth = col[keyPath: kp] }
                            var c = col; c[keyPath: kp] = max(36, (dragStartWidth ?? 60) + v.translation.width); setCol(c)
                        }
                        .onEnded { _ in dragStartWidth = nil })
                    .onTapGesture(count: 2) { var c = col; c[keyPath: kp] = ColWidths()[keyPath: kp]; setCol(c) }
                    .help("Drag to resize · double-click to reset")
            }
    }

    private func takeList(_ t: Theme) -> some View {
        let rows = visibleTakes
        let c = col
        return GeometryReader { geo in
        ScrollView(.horizontal) {
        VStack(spacing: 0) {
            HStack(spacing: 0) {
                Text("").frame(width: ColWidths.check)
                header("Source", \.source)
                header("Start", \.start)
                header("End", \.end)
                header("UBits", \.ub)
                header("Scene", \.scene, flexible: true)
                header("Take", \.take)
                header("Tracks", \.tracks)
                header("Transmitter", \.tx)
                header("Length", \.len, align: .trailing)
            }
            .font(.system(size: 12, weight: .medium)).foregroundColor(t.sub)
            .padding(.horizontal, 20).frame(height: 30)
            ScrollView {
                LazyVStack(spacing: 0) {
                    ForEach(rows) { r in row(t, r, rows: rows, c: c) }
                }
                .padding(.horizontal, 12)
            }
            .overlay {
                if model.takes.isEmpty {
                    VStack(spacing: 10) {
                        Image(systemName: "sdcard").font(.system(size: 34)).foregroundColor(t.sub)
                        Text("Insert a recorder or transmitter card").font(.system(size: 15, weight: .semibold))
                        Text("Cards are read, never written.").font(.system(size: 13)).foregroundColor(t.sub)
                        HStack {
                            Button("Find Cards") { model.findCards() }.buttonStyle(ThemedButtonStyle(prominent: true))
                            Button("Add Cards") { model.chooseCard() }.buttonStyle(ThemedButtonStyle())
                        }
                    }
                }
            }
        }
        .frame(width: max(geo.size.width, c.total + 40), height: geo.size.height)
        }
        .scrollIndicators(c.total + 40 > geo.size.width ? .visible : .hidden)
        }
    }

    private func row(_ t: Theme, _ r: TakeRow, rows: [TakeRow], c: ColWidths) -> some View {
        let on = model.selection.contains(r.id)
        return HStack(spacing: 0) {
            Toggle("", isOn: Binding(get: { model.selection.contains(r.id) },
                                     set: { v in if v { model.selection.insert(r.id) } else { model.selection.remove(r.id) }; anchorID = r.id }))
                .toggleStyle(.checkbox).labelsHidden()
                .frame(width: ColWidths.check, alignment: .leading)
            HStack(spacing: 4) {
                Badge(isTX: r.isTX, imported: r.isImported)
                if r.isImported, let d = model.drops[r.filePath], !d.isEmpty {
                    Image(systemName: "exclamationmark.triangle.fill").font(.system(size: 11)).foregroundColor(.red)
                        .help("RF dropouts on " + d.map { r.trackLabel($0.track) }.joined(separator: ", "))
                }
            }
            .frame(width: c.source, alignment: .leading)
            Text(r.timecode).font(.system(size: 12, design: .monospaced)).lineLimit(1).frame(width: c.start, alignment: .leading)
            Text(r.endTimecode).font(.system(size: 12, design: .monospaced)).foregroundColor(t.sub).lineLimit(1)
                .frame(width: c.end, alignment: .leading)
            (Text(r.userBits).font(.system(size: 12, design: .monospaced)).foregroundColor(t.sub) + editDot(r, "ub"))
                .lineLimit(1).help(r.edited.contains("ub") ? "Edited in Card Pull · the card says \(r.origUserBits)" : "")
                .frame(width: c.ub, alignment: .leading)
            (Text(r.sceneColumn).fontWeight(.semibold).foregroundColor(t.text) + editDot(r, "scene") + Text(r.circled ? " ◉" : ""))
                .lineLimit(1).help(r.edited.contains("scene") ? "Edited in Card Pull · the card says \(r.origScene.isEmpty ? "(empty)" : r.origScene)" : "")
                .frame(minWidth: c.scene, maxWidth: .infinity, alignment: .leading)
            (Text(r.takeColumn).fontWeight(.semibold).foregroundColor(t.text) + editDot(r, "take"))
                .lineLimit(1).help(r.edited.contains("take") ? "Edited in Card Pull · the card says \(r.origTake.isEmpty ? "(empty)" : r.origTake)" : "")
                .frame(width: c.take, alignment: .leading)
            Text("\(r.tracks) track\(r.tracks == 1 ? "" : "s")").foregroundColor(t.sub).lineLimit(1).frame(width: c.tracks, alignment: .leading)
            HStack(spacing: 4) {
                if r.isTX { Text("") }
                else if r.coverage.isEmpty { Text("no transmitter").foregroundColor(t.sub) }
                else { Text(r.coverage).foregroundColor(t.text) }
                if r.isImported && model.dropChecking.contains(r.filePath) { Text("· checking…").foregroundColor(t.sub) }
            }
            .font(.system(size: 12)).lineLimit(1).frame(width: c.tx, alignment: .leading)
            Text(r.duration).monospacedDigit().lineLimit(1).frame(width: c.len, alignment: .trailing)
        }
        .font(.system(size: 13))
        .padding(.horizontal, 8)
        .frame(height: 33)
        .background(on ? t.sel : Color.clear)
        .overlay(alignment: .top) { Rectangle().fill(t.rowLine).frame(height: 1) }
        .contentShape(Rectangle())
        .onTapGesture { click(r, rows: rows) }
        .contextMenu {
            Button("Edit Info…") {
                if !model.selection.contains(r.id) { model.clearSelection(); model.select([r.id]) }
                model.showEditInfo = true
            }
            Button("Revert to Card") {
                model.revertInfo(model.selection.contains(r.id) ? Array(model.selection) : [r.id])
            }
            .disabled(!(model.selection.contains(r.id) ? model.takes.contains { model.selection.contains($0.id) && !$0.edited.isEmpty } : !r.edited.isEmpty))
        }
        .help(r.isImported ? "Imported: \(r.filePath)" + (r.trackNames.isEmpty ? "" : " · \(r.trackNames)")
                           : (r.trackNames.isEmpty ? r.folder : "\(r.folder) · \(r.trackNames)"))
    }

    /// A dot after a value changed in Edit Info.
    private func editDot(_ r: TakeRow, _ f: String) -> Text {
        r.edited.contains(f) && !(r.isTX && f != "ub") ? Text(" •").fontWeight(.bold).foregroundColor(.accentColor) : Text("")
    }

    /// Click toggles a take; shift-click selects the range from the last click.
    private func click(_ r: TakeRow, rows: [TakeRow]) {
        if NSEvent.modifierFlags.contains(.shift), let a = anchorID,
           let i = rows.firstIndex(where: { $0.id == a }), let j = rows.firstIndex(where: { $0.id == r.id }) {
            model.select(rows[min(i, j)...max(i, j)].map(\.id))
        } else if model.selection.contains(r.id) {
            model.selection.remove(r.id)
        } else {
            model.selection.insert(r.id)
        }
        anchorID = r.id
    }

    // MARK: status

    /// "⚠ Dropouts in N Files", which opens the dropout report.
    @ViewBuilder private var dropsLink: some View {
        if !model.dropRows.isEmpty {
            let n = model.dropRows.count
            Button("⚠ Dropouts in \(n) File\(n == 1 ? "" : "s")") { showDrops = true }
                .buttonStyle(.plain).foregroundColor(.red).font(.system(size: 12, weight: .semibold)).lineLimit(1).fixedSize()
        }
    }

    private func statusBar(_ t: Theme) -> some View {
        HStack(spacing: 12) {
            Circle().fill(model.isConverting || !model.dropChecking.isEmpty ? t.orange : t.ok).frame(width: 8, height: 8)
                .padding(.trailing, -4)   // a little closer to the text it describes
            // The left of the bar belongs to the RF dropout check: its progress while it runs, then its
            // result, which stays. Convert and Conform report in their progress window, and at the far
            // right once it has been hidden.
            let last = model.log.last.map { String($0.drop { $0 != " " }).trimmingCharacters(in: .whitespaces) } ?? "Ready"
            // Convert / Conform messages stay off the left: the progress window (or the far right) has them
            let jobOK = !model.lastLogFromJob
            if !model.dropChecking.isEmpty {
                Text("Checking for Dropouts: \(Int(model.dropFraction * 100))%").monospacedDigit().foregroundColor(t.text)
                    .lineLimit(1).fixedSize()
                Text(model.dropTimeLeft).monospacedDigit().lineLimit(1).fixedSize()
                dropsLink
            } else if model.dropFinished != nil, model.takes.contains(where: { $0.isImported }) {
                let n = model.dropCheckedCount
                Text("Dropout Check Finished · \(n) File\(n == 1 ? "" : "s")")
                    .fontWeight(.semibold).foregroundColor(t.ok).lineLimit(1).fixedSize()
                    .help("Every imported file has been checked for RF dropouts")
                dropsLink
                Button("Re-Scan") { model.rescanDropouts() }.buttonStyle(.plain).foregroundColor(t.text).fixedSize()
                    .help("Check all the imported audio for RF dropouts again")
            } else {
                dropsLink
            }
            // the newest message, unless it's the dropout check's own (its result is shown instead)
            if model.dropChecking.isEmpty && jobOK
                && !(model.dropFinished != nil && model.takes.contains(where: { $0.isImported }) && CardModel.isDropoutMessage(last)) {
                Text(last).lineLimit(1).truncationMode(.middle)
            }
            Spacer(minLength: 12)
            Button("Log") { showLog.toggle() }.buttonStyle(.plain).foregroundColor(t.sub)
                .popover(isPresented: $showLog, arrowEdge: .top) {
                    LogView().environmentObject(model).frame(width: 640, height: 320)
                }
            // Far right, once the progress window has been hidden: the job's percentage and time left,
            // then its outcome, green or red, until the next job. Click to open the window again.
            if model.jobHidden && (model.isConverting || model.jobResult != nil) {
                Button { model.jobPanelShown = true; model.jobHidden = false } label: {
                    HStack(spacing: 12) {
                        if model.isConverting {
                            Text(model.progressPercent).monospacedDigit().foregroundColor(t.text).lineLimit(1).fixedSize()
                            Text(model.timeRemaining).monospacedDigit().lineLimit(1).fixedSize()
                        } else {
                            let o = CardModel.jobOutcome(title: model.jobTitle, result: model.jobResult ?? "")
                            Text(o.text).fontWeight(.semibold).lineLimit(1).fixedSize()
                                .foregroundColor(o.kind == 0 ? t.ok : o.kind == 1 ? .red : t.text)
                        }
                    }
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .help("Show the progress window")
            }
        }
        .font(.system(size: 12)).foregroundColor(t.sub)
        .padding(.horizontal, 16).frame(height: 32)
        .background(t.bar)
    }
}

// MARK: - inspector

struct InspectorView: View {
    @EnvironmentObject var model: CardModel
    @Environment(\.theme) var t
    @Binding var tab: String
    @Binding var showTracks: Bool
    let selectedDayCode: String?
    let coverageNote: String

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            SegControl(items: [("convert", "Convert"), ("conform", "Conform")], selection: $tab, height: 30)
            ScrollView {
                Group {
                    if tab == "conform" { ConformPanel(selectedDayCode: selectedDayCode) }
                    else { ConvertPanel(showTracks: $showTracks) }
                }
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            if tab == "conform" {
                Rectangle().fill(t.line).frame(height: 1)
                saveTo(suffix: model.conformMode == .merge ? "Conformed/Merged_<date>" : "Conformed/<folder>")
                Button(model.isConverting ? "Show Progress" : conformButtonTitle) {
                    if model.isConverting { model.jobPanelShown = true; model.jobHidden = false }      // the progress window can be hidden
                    else if model.outputFolder == nil { model.chooseOutput() } else { model.conform(dayCode: selectedDayCode) }
                }
                    .buttonStyle(ThemedButtonStyle(prominent: true, height: 40, fullWidth: true))
                    .disabled(!model.isConverting && model.transmitterCards.isEmpty
                              && (model.conformMode == .merge || model.conformOtherFolders.isEmpty))
                if !coverageNote.isEmpty && model.conformMode != .merge {
                    Text(coverageNote).font(.system(size: 11)).foregroundColor(t.sub).frame(maxWidth: .infinity)
                }
            } else {
                Rectangle().fill(t.line).frame(height: 1)
                saveTo(suffix: "Converted/<folder>")
                Button(model.isConverting ? "Show Progress" : convertButtonTitle) {
                    if model.isConverting { model.jobPanelShown = true; model.jobHidden = false } else { model.convertSelected() }
                }
                    .buttonStyle(ThemedButtonStyle(prominent: true, height: 40, fullWidth: true))
                    .keyboardShortcut(.return, modifiers: .command)
                    .disabled(!model.isConverting && (model.selectedCardTakeCount == 0 || model.outputFolder == nil))
            }
        }
        .padding(16)
    }

    private func saveTo(suffix: String?) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            Text("Save To").font(.system(size: 12)).foregroundColor(t.sub)
            HStack(spacing: 8) {
                Text(model.outputFolder.map { Self.short($0) } ?? "Not Chosen").font(.system(size: 13))
                    .foregroundColor(model.outputFolder == nil ? t.sub : t.text)
                    .lineLimit(1).truncationMode(.middle).help(model.outputFolder?.path ?? "")
                Spacer()
                Button(model.outputFolder == nil ? "Choose…" : "Change…") { model.chooseOutput() }
                    .buttonStyle(ThemedButtonStyle(height: 30))
            }
            if let suffix, model.outputFolder != nil {
                Text("Results go in \(suffix)").font(.system(size: 11)).foregroundColor(t.sub)
            }
        }
    }

    static func short(_ u: URL) -> String {
        let parts = u.path.split(separator: "/").map(String.init)
        if parts.count >= 3, parts[0] == "Users" { return parts.dropFirst(2).joined(separator: " › ") }
        return u.path
    }

    private var convertButtonTitle: String {
        let n = model.selectedCardTakeCount
        return n == 0 ? "Convert" : "Convert \(n) Take\(n == 1 ? "" : "s")"
    }

    private var conformButtonTitle: String {
        if model.outputFolder == nil { return "Choose Output Folder…" }
        if model.conformMode == .merge { return selectedDayCode == nil ? "Merge Transmitters" : "Merge This Day" }
        if model.conformRecorderFolder != nil { return "Conform Folder" }
        if model.conformReport != nil { return "Conform Sound Report" }
        let n = model.takes.filter { model.selection.contains($0.id) && !$0.isTX }.count     // recorder takes and imported WAVs
        return n == 0 ? "Conform" : "Conform \(n) File\(n == 1 ? "" : "s")"
    }
}

struct ConvertPanel: View {
    @EnvironmentObject var model: CardModel
    @Environment(\.theme) var t
    @Binding var showTracks: Bool
    @State var more = false

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            sectionLabel("Output", t)
            VStack(alignment: .leading, spacing: 6) {
                Text("Format").font(.system(size: 12)).foregroundColor(t.sub)
                SegControl(items: [(OutputFormat.wav, "WAV"), (OutputFormat.mp3, "MP3"), (OutputFormat.aac, "AAC")],
                           selection: $model.outputFormat, height: 30)
            }
            if model.outputFormat != .wav {
                FieldMenu(label: "Bitrate", options: [128, 192, 256, 320].map { ($0, "\($0) kbps") }, selection: $model.bitrate)
                Text(model.outputFormat == .mp3
                     ? "MP3 files are mono or stereo: takes with more than two tracks become one file per track."
                     : "AAC (.m4a) files are mono or stereo: takes with more than two tracks become one file per track.")
                    .font(.system(size: 11)).foregroundColor(t.sub).fixedSize(horizontal: false, vertical: true)
            }
            VStack(alignment: .leading, spacing: 6) {
                Text("File Type").font(.system(size: 12)).foregroundColor(t.sub)
                SegControl(items: [(OutputType.bwfPoly, "Poly"), (OutputType.bwfMono, "Mono"), (OutputType.rf64, "RF64")], selection: $model.outputType, height: 30)
            }
            LazyVGrid(columns: [GridItem(.flexible(), spacing: 10), GridItem(.flexible())], alignment: .leading, spacing: 10) {
                FieldMenu(label: "Bit Depth", options: BitDepth.allCases.map { ($0, $0.label) }, selection: $model.bitDepth)
                FieldMenu(label: "Sample Rate", options: OutputRate.allCases.map { ($0, $0 == .keep ? "Keep" : $0.label) }, selection: $model.outputRate)
                FieldMenu(label: "Max File Size", options: MaxFileSize.allCases.map { ($0, $0 == .none ? "4 GB" : $0.label) }, selection: $model.maxFileSize)
                FieldMenu(label: "Timecode", options: TimecodeMode.allCases.map { ($0, $0.rawValue) }, selection: $model.timecodeMode)
            }
            HStack(spacing: 10) {
                VStack(alignment: .leading, spacing: 6) {
                    Text("From").font(.system(size: 12)).foregroundColor(t.sub)
                    ThemedField(placeholder: "HH:MM:SS:FF", text: $model.tcFrom, mono: true,
                                invalid: !(model.tcFrom.isEmpty || CardModel.isValidTimecode(model.tcFrom)))
                }
                VStack(alignment: .leading, spacing: 6) {
                    Text("To").font(.system(size: 12)).foregroundColor(t.sub)
                    ThemedField(placeholder: "HH:MM:SS:FF", text: $model.tcTo, mono: true,
                                invalid: !(model.tcTo.isEmpty || CardModel.isValidTimecode(model.tcTo)))
                }
            }
            VStack(alignment: .leading, spacing: 10) {
                CheckRow(title: "Write Sound Report", isOn: $model.soundReport)
                CheckRow(title: "Name Files by Scene & Take", isOn: $model.sceneTakeNames)
                CheckRow(title: "Skip Existing Files", isOn: $model.skipExisting)
            }
            Text("Transmitter takes convert to 48 kHz unless you pick another rate.")
                .font(.system(size: 12)).foregroundColor(t.sub).lineSpacing(3)
                .padding(10).frame(maxWidth: .infinity, alignment: .leading)
                .background(RoundedRectangle(cornerRadius: 8).fill(t.field))
            DisclosureGroup(isExpanded: $more) {
                VStack(alignment: .leading, spacing: 10) {
                    HStack(spacing: 8) {
                        Text("TC Offset").font(.system(size: 13))
                        TextField("0", value: $model.tcOffsetMs, format: .number)
                            .textFieldStyle(.plain).font(.system(size: 13, design: .monospaced))
                            .padding(.horizontal, 8).frame(width: 70, height: 28)
                            .background(RoundedRectangle(cornerRadius: 7).fill(t.field))
                            .overlay(RoundedRectangle(cornerRadius: 7).stroke(t.line))
                        Text("ms").foregroundColor(t.sub)
                    }
                    CheckRow(title: "Stamp 47.952/48.048 kHz as 48 kHz", isOn: $model.force48k)
                    HStack {
                        Button("Tracks…") { showTracks = true }.buttonStyle(ThemedButtonStyle(height: 28))
                        Text(trackSummary).font(.system(size: 12)).foregroundColor(t.sub)
                    }
                }
                .padding(.top, 8)
            } label: {
                Text("More Options").font(.system(size: 12, weight: .medium)).foregroundColor(t.sub)
            }
        }
        .disabled(model.isConverting)
    }

    private var trackSummary: String {
        let m = model.trackSelect & 0xFFFFFF
        if m == 0xFFFFFF { return "All Tracks" }
        let on = (0..<24).filter { m >> $0 & 1 == 1 }.map { "\($0 + 1)" }
        return on.isEmpty ? "No Tracks!" : "Tracks " + on.joined(separator: ",")
    }
}

struct ConformPanel: View {
    @State private var showPostReport = false
    @EnvironmentObject var model: CardModel
    @Environment(\.theme) var t
    let selectedDayCode: String?
    @State var more = false
    @State var measuredOpen = false

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            VStack(alignment: .leading, spacing: 8) {
                ForEach([ConformMode.add, .txOnly, .replace, .merge]) { m in modeCard(m) }
            }
            if model.conformMode != .merge { recorderSource(t); otherRecorder(t) }
            if model.conformMode == .replace { replaceTrackPicker(t) }
            VStack(alignment: .leading, spacing: 6) {
                Text("File Type").font(.system(size: 12)).foregroundColor(t.sub)
                SegControl(items: [(false, "Poly"), (true, "Mono")], selection: $model.conformMono, height: 30)
                Text(model.conformMono ? "One WAV per track (NAME_1.WAV, NAME_2.WAV…), marked as one set." : "One WAV with every track.")
                    .font(.system(size: 11)).foregroundColor(t.sub)
            }
            CheckRow(title: "Measure Latency and Drift", isOn: $model.conformAlign)
            DisclosureGroup(isExpanded: $more) {
                VStack(alignment: .leading, spacing: 10) {
                    if model.conformMode == .merge {
                        Text(selectedDayCode == nil ? "Merges every day on the transmitter cards. Pick a date in the sidebar to merge just that day."
                                                    : "Merges the day selected in the sidebar.")
                            .font(.system(size: 12)).foregroundColor(t.sub)
                    }
                    HStack(spacing: 8) {
                        Text(model.conformAlign ? "If Not Measurable" : "Fixed Offset").font(.system(size: 13))
                        TextField("0", value: $model.conformOffsetMs, format: .number)
                            .textFieldStyle(.plain).font(.system(size: 13, design: .monospaced))
                            .padding(.horizontal, 8).frame(width: 64, height: 28)
                            .background(RoundedRectangle(cornerRadius: 7).fill(t.field))
                            .overlay(RoundedRectangle(cornerRadius: 7).stroke(t.line))
                        Text("ms").foregroundColor(t.sub)
                    }
                }
                .padding(.top, 8)
            } label: {
                Text("More Options").font(.system(size: 12, weight: .medium)).foregroundColor(t.sub)
            }
            HStack(spacing: 8) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("Post Report").font(.system(size: 13)).foregroundColor(t.text)
                    Text(model.postReport.summary).font(.system(size: 11)).foregroundColor(t.sub).lineLimit(1)
                }
                Spacer()
                Button("Configure…") { showPostReport = true }.buttonStyle(ThemedButtonStyle())
            }
            .padding(.top, 2)
            if !model.conformMeasured.isEmpty {
                Button { measuredOpen.toggle() } label: {
                    HStack(spacing: 6) {
                        Image(systemName: measuredOpen ? "chevron.down" : "chevron.right")
                            .font(.system(size: 9, weight: .bold)).frame(width: 10)
                        Text("MEASURED").font(.system(size: 11, weight: .semibold)).tracking(0.6)
                        Spacer()
                        Text("\(model.conformMeasured.count) file\(model.conformMeasured.count == 1 ? "" : "s")")
                            .font(.system(size: 11))
                    }
                    .foregroundColor(t.sub)
                    .padding(.top, 4)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                if measuredOpen {
                VStack(spacing: 0) {
                    ForEach(model.conformMeasured.suffix(60)) { m in
                        HStack(spacing: 8) {
                            Text(m.file).font(.system(size: 12, design: .monospaced)).lineLimit(1).truncationMode(.middle)
                                .frame(maxWidth: .infinity, alignment: .leading)
                            Text(m.track).font(.system(size: 12)).foregroundColor(t.sub).lineLimit(1)
                            Text(m.ms == "—" ? "—" : "\(m.ms) ms").font(.system(size: 12, design: .monospaced))
                                .frame(width: 70, alignment: .trailing)
                        }
                        .padding(.vertical, 8)
                        .overlay(alignment: .top) { Rectangle().fill(t.line).frame(height: 1) }
                    }
                }
                }
            }
        }
        .disabled(model.isConverting)
        .sheet(isPresented: $showPostReport) {
            PostReportView().environmentObject(model).environment(\.theme, t).environment(\.isEnabled, true)
        }
    }

    private func modeCard(_ m: ConformMode) -> some View {
        let on = model.conformMode == m
        return Button { model.conformMode = m } label: {
            HStack(alignment: .top, spacing: 8) {
                ZStack {
                    Circle().stroke(on ? t.accent : t.sub, lineWidth: 1.5).frame(width: 14, height: 14)
                    if on { Circle().fill(t.accent).frame(width: 7, height: 7) }
                }
                .padding(.top, 2)
                VStack(alignment: .leading, spacing: 2) {
                    Text(m.title).font(.system(size: 13, weight: .semibold)).foregroundColor(t.text)
                    Text(m.detail).font(.system(size: 11)).foregroundColor(t.sub).fixedSize(horizontal: false, vertical: true)
                }
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 10).padding(.vertical, 9)
            .background(RoundedRectangle(cornerRadius: 8).fill(on ? t.sel : Color.clear))
            .overlay(RoundedRectangle(cornerRadius: 8).stroke(on ? t.accent : t.line))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
    }

    /// Recorder track names from the selected recorder takes (or all of them).
    private var recorderTrackNames: [String] {
        let rec = model.takes.filter { !$0.isTX && !$0.isImported }
        let sel = rec.filter { model.selection.contains($0.id) }
        var out: [String] = []
        for r in (sel.isEmpty ? rec : sel) {
            for part in r.trackNames.components(separatedBy: "  ") where !part.isEmpty {
                var name = part
                if let i = part.firstIndex(of: ":") { name = String(part[part.index(after: i)...]) }
                if !name.isEmpty && !out.contains(name) { out.append(name) }
            }
        }
        return out
    }

    /// Replace mode: which recorder track the transmitter replaces.
    private func replaceTrackPicker(_ t: Theme) -> some View {
        let names = recorderTrackNames
        let current = model.conformReplaceTrack
        return VStack(alignment: .leading, spacing: 6) {
            Text("Track to Replace").font(.system(size: 12)).foregroundColor(t.sub)
            if names.isEmpty {
                ThemedField(placeholder: "Track name or number (blank = matching track)", text: $model.conformReplaceTrack)
            } else {
                PopupButton(title: current.isEmpty ? "Matching Track (Automatic)" : current,
                            items: [PopupItem(title: "Matching Track (Automatic)", checked: current.isEmpty,
                                              action: { model.conformReplaceTrack = "" })]
                                + names.map { n in PopupItem(title: n, checked: n == current, action: { model.conformReplaceTrack = n }) })
            }
            CheckRow(title: "Match the Replaced Track's Level", isOn: $model.conformMatchLevel)
        }
    }

    private enum RecSource { case selected, folder, report }
    private var recSource: RecSource {
        model.conformRecorderFolder != nil ? .folder : (model.conformReport != nil ? .report : .selected)
    }

    /// Where the recorder files come from: the selected takes (converted first), a folder of
    /// BWF files such as the recorder's mirror card, or an existing sound report.
    private func recorderSource(_ t: Theme) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            Text("Recorder Files").font(.system(size: 12)).foregroundColor(t.sub)
            PopupButton(title: recSource == .folder ? "Mirror Card or BWF Folder" : recSource == .report ? "Sound Report" : "Selected Recorder Takes",
                        items: [
                            PopupItem(title: "Selected Recorder Takes", checked: recSource == .selected,
                                      action: { model.conformRecorderFolder = nil; model.conformReport = nil }),
                            PopupItem(title: "Mirror Card or BWF Folder…", checked: recSource == .folder, action: { chooseRecorderFolder() }),
                            PopupItem(title: "Sound Report…", checked: recSource == .report, action: { chooseReport() }),
                        ])
            Group {
                if let f = model.conformRecorderFolder {
                    Text("\(f.path) — every WAV in it is conformed as it is; nothing is written to it.")
                } else if let r = model.conformReport {
                    Text("\(r.lastPathComponent) — its WAV files must be in the same folder.")
                } else {
                    Text("The selected recorder takes are converted to poly WAV first.")
                }
            }
            .font(.system(size: 11)).foregroundColor(t.sub).lineLimit(2).truncationMode(.middle)
        }
    }

    /// Another recorder's poly WAVs (a second recorder jammed to the same timecode): their tracks
    /// are added to the recorder files they overlap, placed by timecode.
    private func otherRecorder(_ t: Theme) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            Text("Other Recorder").font(.system(size: 12)).foregroundColor(t.sub)
            ForEach(model.conformOtherFolders, id: \.self) { f in
                HStack(spacing: 8) {
                    (Text(f.lastPathComponent).foregroundColor(t.text)
                     + Text(" · " + f.deletingLastPathComponent().path).foregroundColor(t.sub))
                        .font(.system(size: 12)).lineLimit(1).truncationMode(.tail)
                        .frame(maxWidth: .infinity, alignment: .leading).help(f.path)
                    Button("Remove") { model.conformOtherFolders.removeAll { $0 == f } }
                        .buttonStyle(ThemedButtonStyle(height: 28, small: true))
                        .help("Don't use this folder")
                }
            }
            Button(model.conformOtherFolders.isEmpty ? "Add Folder…" : "Add Another…") { chooseOtherFolder() }
                .buttonStyle(ThemedButtonStyle(height: 28, small: true))
            Text(model.conformOtherFolders.isEmpty
                 ? "A second recorder's poly WAVs, jammed to the same timecode: add its card or folder to put its tracks in the conformed files."
                 : "Every track of its WAVs that overlap a recorder file is added, placed by date and timecode (not measured).")
                .font(.system(size: 11)).foregroundColor(t.sub).fixedSize(horizontal: false, vertical: true)
        }
    }

    private func chooseOtherFolder() {
        let p = NSOpenPanel()
        p.canChooseFiles = false
        p.canChooseDirectories = true
        p.allowsMultipleSelection = true
        p.message = "Choose the other recorder's card, or a folder of its poly WAVs"
        if p.runModal() == .OK {
            for u in p.urls where !model.conformOtherFolders.contains(u) && model.conformOtherFolders.count < 16 { model.conformOtherFolders.append(u) }
        }
    }

    private func chooseRecorderFolder() {
        let p = NSOpenPanel()
        p.canChooseFiles = false
        p.canChooseDirectories = true
        p.message = "Choose the recorder's mirror card, or a folder of BWF files"
        if p.runModal() == .OK, let u = p.url { model.conformRecorderFolder = u; model.conformReport = nil }
    }

    private func chooseReport() {
        let p = NSOpenPanel()
        p.canChooseFiles = true
        p.canChooseDirectories = false
        p.allowedContentTypes = [.commaSeparatedText]
        p.message = "Choose a sound report CSV; its WAV files must be in the same folder"
        if p.runModal() == .OK, let u = p.url { model.conformReport = u; model.conformRecorderFolder = nil }
    }
}

struct TrackSelectView: View {
    @EnvironmentObject var model: CardModel
    @Environment(\.dismiss) private var dismiss
    private let cols = Array(repeating: GridItem(.fixed(52)), count: 8)

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("Source Tracks to Convert").font(.headline)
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
