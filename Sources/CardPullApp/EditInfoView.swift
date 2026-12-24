import SwiftUI
import CardPullCore

/// Edit Info: correct the selected takes' scene, take, note, circled, date and track names.
/// Only the fields changed are applied; a field whose takes differ shows "Mixed". Edits stay in
/// Card Pull (the cards are never changed).
struct EditInfoView: View {
    @EnvironmentObject var model: CardModel
    @Environment(\.dismiss) private var dismiss
    @Environment(\.theme) private var t

    let ids: [TakeRow.ID]
    init(ids: [TakeRow.ID]) { self.ids = ids }
    @State private var scene = ""
    @State private var take = ""
    @State private var note = ""
    @State private var date = ""
    @State private var circled = false
    @State private var trackNames: [Int: String] = [:]
    @State private var dirty = Set<String>()
    @State private var swap = false
    @State private var problem = ""
    @State private var loaded = false

    private var rows: [TakeRow] { model.takes.filter { ids.contains($0.id) } }
    private var recs: [TakeRow] { rows.filter { !$0.isTX } }
    private func same<T: Equatable>(_ f: (TakeRow) -> T) -> T? {
        let v = rows.map(f); guard let first = v.first else { return nil }
        return v.allSatisfy { $0 == first } ? first : nil
    }
    private static func dateText(_ ubHex: String) -> String {
        let a = Array(ubHex); guard a.count >= 6, a[0..<6].allSatisfy(\.isNumber) else { return "" }
        return "\(String(a[0...1]))/\(String(a[2...3]))/\(String(a[4...5]))"
    }
    private static func swapped(_ ubHex: String) -> String? {
        guard let ub = UInt32(ubHex, radix: 16) else { return nil }
        var out: UInt32 = 0
        return cp_ub_swap_month_day(ub, &out) == 0 ? String(format: "%08X", out) : nil
    }
    private var trackNumbers: [Int] { Array(Set(rows.flatMap { $0.trackNameByNumber.keys })).sorted() }
    private var cantSwap: TakeRow? { rows.first { Self.swapped($0.userBitsHex) == nil } }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            VStack(alignment: .leading, spacing: 3) {
                Text("Edit Info").font(.system(size: 17, weight: .semibold))
                Text("\(rows.count == 1 ? "This take" : "\(rows.count) takes"): what you change here goes in every file Card Pull writes. The card\(rows.count == 1 ? " is" : "s are") never changed.")
                    .font(.system(size: 12)).foregroundColor(t.sub).fixedSize(horizontal: false, vertical: true)
            }
            .padding(.horizontal, 20).padding(.top, 18).padding(.bottom, 14)
            Divider()
            ScrollView {
                VStack(alignment: .leading, spacing: 10) {
                    if !recs.isEmpty {
                        field("Scene", "scene", $scene, 16)
                        field("Take", "take", $take, 8)
                        field("Note", "note", $note, 32)
                    }
                    HStack {
                        Spacer().frame(width: 94)
                        Toggle(isOn: Binding(get: { circled }, set: { circled = $0; dirty.insert("circled") })) {
                            Text(same({ $0.circled }) == nil && !dirty.contains("circled") ? "Circled (Mixed)" : "Circled")
                        }.toggleStyle(.checkbox)
                    }
                    HStack(spacing: 10) {
                        Text("Date").font(.system(size: 12)).foregroundColor(t.sub).frame(width: 84, alignment: .leading)
                        TextField(dateMixed ? "Mixed" : "MM/DD/YY", text: Binding(get: { date }, set: { date = $0; dirty.insert("date") }))
                            .textFieldStyle(.roundedBorder)
                        Button(swap ? "Month and Day Swapped ✓" : "Swap Month and Day") {
                            swap.toggle(); dirty.remove("date")
                            date = same({ Self.dateText(swap ? (Self.swapped($0.userBitsHex) ?? "") : $0.userBitsHex) }) ?? ""
                        }
                        .disabled(cantSwap != nil)
                        .help(cantSwap.map { "\($0.takeLabel): user bits \($0.userBits) can't be swapped" } ?? "Swap month and day of each take (for user bits set day first)")
                    }
                    Text("MM/DD/YY, from the user bits. Each take keeps the rest of its user bits.")
                        .font(.system(size: 11)).foregroundColor(t.sub).padding(.leading, 94)
                    if !trackNumbers.isEmpty {
                        Text("TRACK NAMES").font(.system(size: 11, weight: .semibold)).foregroundColor(t.sub).padding(.top, 6)
                        ForEach(trackNumbers, id: \.self) { k in
                            field("Track \(k)", "trk\(k)", Binding(get: { trackNames[k] ?? "" }, set: { trackNames[k] = $0 }), 32,
                                  mixed: same({ $0.trackNameByNumber[k] }) == nil)
                        }
                    }
                    if !problem.isEmpty { Text(problem).font(.system(size: 12)).foregroundColor(.red) }
                }
                .padding(20)
            }
            Divider()
            HStack {
                Button("Revert to Card") { model.revertInfo(ids); dismiss() }
                    .disabled(!rows.contains { !$0.edited.isEmpty })
                Spacer()
                Button("Cancel") { dismiss() }.keyboardShortcut(.cancelAction)
                Button("OK") { apply() }.keyboardShortcut(.defaultAction)
            }
            .padding(.horizontal, 20).padding(.vertical, 14)
        }
        .frame(width: 540, height: min(640, CGFloat(330 + trackNumbers.count * 36 + (recs.isEmpty ? 0 : 110))))
        .onAppear(perform: load)
    }

    private var dateMixed: Bool { same({ Self.dateText($0.userBitsHex) }) == nil }

    private func field(_ label: String, _ key: String, _ text: Binding<String>, _ max: Int, mixed: Bool? = nil) -> some View {
        HStack(spacing: 10) {
            Text(label).font(.system(size: 12)).foregroundColor(t.sub).frame(width: 84, alignment: .leading)
            TextField((mixed ?? isMixed(key)) ? "Mixed" : "", text: Binding(get: { text.wrappedValue },
                                                                              set: { text.wrappedValue = String($0.prefix(max)); dirty.insert(key) }))
                .textFieldStyle(.roundedBorder)
        }
    }

    private func isMixed(_ key: String) -> Bool {
        switch key {
        case "scene": return same({ $0.scene }) == nil
        case "take": return same({ $0.take }) == nil
        case "note": return same({ $0.note }) == nil
        default: return false
        }
    }

    private func load() {
        guard !loaded else { return }
        loaded = true
        scene = same({ $0.scene }) ?? ""; take = same({ $0.take }) ?? ""; note = same({ $0.note }) ?? ""
        circled = same({ $0.circled }) ?? false
        date = same({ Self.dateText($0.userBitsHex) }) ?? ""
        for k in trackNumbers { if let v = same({ $0.trackNameByNumber[k] }), let v { trackNames[k] = v } }
    }

    private func apply() {
        var c = TakeChange()
        if dirty.contains("scene") { c.scene = scene }
        if dirty.contains("take") { c.take = take }
        if dirty.contains("note") { c.note = note }
        if dirty.contains("circled") { c.circled = circled }
        if dirty.contains("date"), !date.trimmingCharacters(in: .whitespaces).isEmpty {
            let p = date.split(separator: "/").map { Int($0.trimmingCharacters(in: .whitespaces)) }
            guard p.count == 3, let m = p[0], let d = p[1], let y = p[2], (1...12).contains(m), (1...31).contains(d), (0...99).contains(y) else {
                problem = "Dates are MM/DD/YY."; return
            }
            c.date = (m, d, y)
        }
        c.swapMonthDay = swap && c.date == nil
        for k in trackNumbers where dirty.contains("trk\(k)") { c.trackNames[k] = trackNames[k] ?? "" }
        if let err = model.editInfo(ids, c) { problem = err; return }
        dismiss()
    }
}
