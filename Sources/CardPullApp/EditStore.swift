import Foundation
import CardPullCore

/// The user's corrections to take info (Edit Info). Kept in
/// ~/Library/Application Support/Card Pull/edits.json, never written to cards. The keys and the
/// file's shape are the same as the Windows/Linux app's:
///   take on a card  t:<card label>|<folder>|<slot>|<start tc samples>|<samples>
///   WAV file        w:<file name>|<size>|<BWF time reference>
struct TakeEdit: Codable, Equatable {
    var scene: String?
    var take: String?
    var note: String?
    var circled: Bool?
    var ub: String?                 // 8 hex digits
    var trk: [String: String]?      // track number (on a card) or position (in a file) -> name

    var isEmpty: Bool { scene == nil && take == nil && note == nil && circled == nil && ub == nil && (trk ?? [:]).isEmpty }

    /// Fields this edit sets, as the list shows them ("scene", "take", "note", "circled", "ub", "names").
    var fields: Set<String> {
        var f = Set<String>()
        if scene != nil { f.insert("scene") }
        if take != nil { f.insert("take") }
        if note != nil { f.insert("note") }
        if circled != nil { f.insert("circled") }
        if ub != nil { f.insert("ub") }
        if !(trk ?? [:]).isEmpty { f.insert("names") }
        return f
    }

    /// The fields `other` sets replace this one's.
    mutating func merge(_ other: TakeEdit) {
        if let v = other.scene { scene = v }
        if let v = other.take { take = v }
        if let v = other.note { note = v }
        if let v = other.circled { circled = v }
        if let v = other.ub { ub = v }
        if let t = other.trk { var m = trk ?? [:]; for (k, v) in t { m[k] = v }; trk = m }
    }

    var cEdit: cp_take_edit {
        var e = cp_take_edit()
        func put<T>(_ s: String, _ field: inout T, _ size: Int) {
            withUnsafeMutableBytes(of: &field) { raw in
                let b = Array(s.utf8.prefix(size - 1))
                raw.copyBytes(from: b + [0])
            }
        }
        if let v = scene { e.set |= UInt32(CP_EDIT_SCENE); put(v, &e.scene, 17) }
        if let v = take { e.set |= UInt32(CP_EDIT_TAKE); put(v, &e.take, 9) }
        if let v = note { e.set |= UInt32(CP_EDIT_NOTE); put(v, &e.note, 33) }
        if let v = circled { e.set |= UInt32(CP_EDIT_CIRCLED); e.circled = v ? 1 : 0 }
        if let v = ub, let u = UInt32(v, radix: 16) { e.set |= UInt32(CP_EDIT_UB); e.userbits = u }
        for (k, v) in trk ?? [:] {
            guard let n = Int(k), n >= 1, n <= Int(CP_MAX_TRACKS) else { continue }
            e.names_set |= UInt32(1) << UInt32(n - 1)
            withUnsafeMutableBytes(of: &e.track_names) { raw in
                let b = Array(v.utf8.prefix(32)) + [0]
                for (i, x) in b.enumerated() { raw[(n - 1) * 33 + i] = x }
            }
        }
        return e
    }
}

/// A change made in the Edit Info sheet: only the fields set are applied.
struct TakeChange {
    var scene: String?
    var take: String?
    var note: String?
    var circled: Bool?
    var date: (month: Int, day: Int, year: Int)?    // each take keeps the rest of its user bits
    var swapMonthDay = false
    var trackNames: [Int: String] = [:]
}

final class EditStore {
    private(set) var edits: [String: TakeEdit] = [:]
    private let url: URL

    init() {
        let dir = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("Card Pull", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        url = dir.appendingPathComponent("edits.json")
        load()
    }

    private struct File: Codable { var version = 1; var takes: [String: TakeEdit] }

    private func load() {
        guard let d = try? Data(contentsOf: url), let f = try? JSONDecoder().decode(File.self, from: d) else { return }
        edits = f.takes.filter { !$0.value.isEmpty }
    }

    private func save() {
        let enc = JSONEncoder(); enc.outputFormatting = [.sortedKeys]
        if let d = try? enc.encode(File(takes: edits)) { try? d.write(to: url, options: .atomic) }
    }

    func edit(_ key: String) -> TakeEdit? { edits[key] }

    func set(_ key: String, _ e: TakeEdit) {
        var cur = edits[key] ?? TakeEdit()
        cur.merge(e)
        edits[key] = cur.isEmpty ? nil : cur
        save()
    }

    func remove(_ keys: [String]) {
        for k in keys { edits[k] = nil }
        save()
    }

    static func takeKey(_ card: LoadedCard, _ index: Int32) -> String {
        guard let t = cp_card_take_original(card.handle, index) else { return "" }
        return "t:\(card.label)|\(String(cString: cp_take_folder_name(t)))|\(t.pointee.slot)|\(t.pointee.tc_samples)|\(t.pointee.samples)"
    }

    static func wavKey(path: String, size: UInt64, tref: UInt64) -> String {
        "w:\((path as NSString).lastPathComponent)|\(size)|\(tref)"
    }

    /// A card's takes as read, with their edits.
    func apply(to card: LoadedCard) {
        let n = cp_card_take_count(card.handle)
        for i in 0..<n {
            cp_card_revert_take(card.handle, i)
            if let e = edits[Self.takeKey(card, i)] { var c = e.cEdit; cp_card_edit_take(card.handle, i, &c) }
        }
    }

    /// The WAV-file edits, as Conform takes them.
    var wavEdits: [(name: String, size: UInt64, tref: UInt64, edit: cp_take_edit)] {
        edits.compactMap { k, e in
            guard k.hasPrefix("w:") else { return nil }
            let parts = k.dropFirst(2).split(separator: "|", omittingEmptySubsequences: false)
            guard parts.count >= 3, let size = UInt64(parts[parts.count - 2]), let tref = UInt64(parts[parts.count - 1]) else { return nil }
            return (parts.dropLast(2).joined(separator: "|"), size, tref, e.cEdit)
        }
    }
}
