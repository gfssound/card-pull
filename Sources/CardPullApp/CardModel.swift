import Foundation
import Combine
import CardPullCore

/// One card opened from disk. Owns the C handle.
final class LoadedCard: Identifiable {
    let id = UUID()
    let url: URL
    let handle: OpaquePointer
    let label: String
    let capacity: UInt64

    init(url: URL, handle: OpaquePointer) {
        self.url = url
        self.handle = handle
        self.label = String(cString: cp_card_label(handle))
        self.capacity = cp_card_capacity_bytes(handle)
    }
    deinit { cp_card_close(handle) }

    var displayName: String {
        let vol = url.pathComponents.count > 2 && url.path.hasPrefix("/Volumes/") ? url.pathComponents[2] : url.lastPathComponent
        return label.isEmpty ? vol : "\(vol) (\(label))"
    }
}

/// A take row shown in the table (copied out of the C struct).
struct TakeRow: Identifiable, Hashable {
    let id: String            // card id + index
    let cardID: UUID
    let index: Int32
    let card: String
    let folder: String
    let folderIndex: Int
    let slot: Int
    let scene: String
    let take: String
    let note: String
    let timecode: String
    let fps: String
    let rate: Int
    let tracks: Int
    let trackMask: UInt32
    let trackNames: String
    let seconds: Double
    let sizeBytes: UInt64

    var duration: String {
        let s = Int(seconds)
        return s >= 3600 ? String(format: "%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60)
                         : String(format: "%d:%02d", s / 60, s % 60)
    }
    var slotText: String { String(format: "%03d", slot) }
    var folderKey: String { "\(cardID.uuidString)|\(folder)" }
}

/// A recorder folder shown in the sidebar.
struct FolderItem: Identifiable, Hashable {
    let id: String          // TakeRow.folderKey
    let name: String
    let cardID: UUID
    let takeIDs: [TakeRow.ID]
}

enum OutputType: String, CaseIterable, Identifiable {
    case bwfPoly = "BWF Poly", bwfMono = "BWF Mono", rf64 = "RF64 Poly (large)"
    var id: String { rawValue }
}
enum BitDepth: Int, CaseIterable, Identifiable {
    case b16 = 16, b24 = 24, b32 = 32
    var id: Int { rawValue }
    var label: String { self == .b32 ? "32-bit float" : "\(rawValue)-bit" }
}
enum OutputRate: Int, CaseIterable, Identifiable {
    case keep = 0, r32000 = 32000, r44100 = 44100, r48000 = 48000, r48048 = 48048
    var id: Int { rawValue }
    var label: String {
        switch self {
        case .keep: return "No conversion"
        case .r48048: return "48.048 kHz"
        default: return String(format: "%g kHz", Double(rawValue) / 1000)
        }
    }
}
enum MaxFileSize: UInt64, CaseIterable, Identifiable {
    case none = 0, gb4 = 0xFF00_0000, gb2 = 0x7F00_0000, gb1 = 0x3F00_0000, mb660 = 600_000_000
    var id: UInt64 { rawValue }
    var label: String {
        switch self {
        case .none: return "No limit (4 GB for WAV)"
        case .gb4: return "4 GB"
        case .gb2: return "2 GB"
        case .gb1: return "1 GB"
        case .mb660: return "660 MB"
        }
    }
}
enum TimecodeMode: String, CaseIterable, Identifiable {
    case pullup = "TC Pullup", normal = "Normal", pulldown = "TC Pulldown"
    var id: String { rawValue }
}

@MainActor
final class CardModel: ObservableObject {
    @Published var cards: [LoadedCard] = []
    @Published var takes: [TakeRow] = []
    @Published var selection = Set<TakeRow.ID>()
    @Published var log: [String] = []
    @Published var isConverting = false
    @Published var progress: Double = 0
    @Published var progressText = ""
    @Published var outputFolder: URL? {
        didSet { UserDefaults.standard.set(outputFolder?.path, forKey: "outputFolder") }
    }

    // Options (persisted in UserDefaults)
    @Published var outputType: OutputType = .bwfPoly { didSet { save(outputType.rawValue, "outputType") } }
    @Published var bitDepth: BitDepth = .b24 { didSet { save(bitDepth.rawValue, "bitDepth") } }
    @Published var trackSelect: Int = 0xFFFFFF { didSet { save(trackSelect, "trackSelect") } }
    @Published var sceneTakeNames = false { didSet { save(sceneTakeNames, "sceneTakeNames") } }
    @Published var timecodeMode: TimecodeMode = .normal { didSet { save(timecodeMode.rawValue, "timecodeMode") } }
    @Published var tcOffsetMs: Int = 0 { didSet { save(tcOffsetMs, "tcOffsetMs") } }
    @Published var force48k = false { didSet { save(force48k, "force48k") } }
    @Published var skipExisting = false { didSet { save(skipExisting, "skipExisting") } }
    @Published var soundReport = true { didSet { save(soundReport, "soundReport") } }
    @Published var outputRate: OutputRate = .keep { didSet { save(outputRate.rawValue, "outputRate") } }
    @Published var maxFileSize: MaxFileSize = .none { didSet { save(NSNumber(value: maxFileSize.rawValue), "maxFileSize") } }
    @Published var tcFrom = "" { didSet { save(tcFrom, "tcFrom") } }
    @Published var tcTo = "" { didSet { save(tcTo, "tcTo") } }

    private func save(_ v: Any, _ key: String) { UserDefaults.standard.set(v, forKey: key) }

    private var cancelFlag = CancelFlag()

    init() {
        let d = UserDefaults.standard
        if let p = d.string(forKey: "outputFolder") { outputFolder = URL(fileURLWithPath: p) }
        if let v = d.string(forKey: "outputType"), let t = OutputType(rawValue: v) { outputType = t }
        if d.object(forKey: "bitDepth") != nil, let b = BitDepth(rawValue: d.integer(forKey: "bitDepth")) { bitDepth = b }
        if d.object(forKey: "trackSelect") != nil { trackSelect = d.integer(forKey: "trackSelect") }
        sceneTakeNames = d.bool(forKey: "sceneTakeNames")
        if let v = d.string(forKey: "timecodeMode"), let m = TimecodeMode(rawValue: v) { timecodeMode = m }
        tcOffsetMs = d.integer(forKey: "tcOffsetMs")
        force48k = d.bool(forKey: "force48k")
        skipExisting = d.bool(forKey: "skipExisting")
        if d.object(forKey: "soundReport") != nil { soundReport = d.bool(forKey: "soundReport") }
        if let r = OutputRate(rawValue: d.integer(forKey: "outputRate")) { outputRate = r }
        if let n = d.object(forKey: "maxFileSize") as? NSNumber, let m = MaxFileSize(rawValue: n.uint64Value) { maxFileSize = m }
        tcFrom = d.string(forKey: "tcFrom") ?? ""
        tcTo = d.string(forKey: "tcTo") ?? ""
    }

    // MARK: cards

    func addCard(_ url: URL) {
        if cards.contains(where: { $0.url.standardizedFileURL == url.standardizedFileURL }) { return }
        var err = [CChar](repeating: 0, count: 512)
        guard let h = cp_card_open(url.path, &err, 512) else {
            append("Could not open \(url.path): \(String(cString: err))")
            return
        }
        let card = LoadedCard(url: url, handle: h)
        cards.append(card)
        let n = cp_card_take_count(h)
        append("Loaded \(card.displayName): \(n) takes")
        rebuildTakes()
    }

    func removeAllCards() {
        cards.removeAll(); takes.removeAll(); selection.removeAll(); folders.removeAll()
    }

    /// Scan mounted volumes for Zaxcom media: recorder cards (ZFILES/ZDIR.ZZZ) and
    /// transmitter cards (<unit>/ZDIR.ZZZ).
    func findCards() {
        let fm = FileManager.default
        let vols = (try? fm.contentsOfDirectory(atPath: "/Volumes")) ?? []
        var found = 0
        for v in vols {
            let root = URL(fileURLWithPath: "/Volumes").appendingPathComponent(v)
            if fm.fileExists(atPath: root.appendingPathComponent("ZFILES/ZDIR.ZZZ").path)
                || fm.fileExists(atPath: root.appendingPathComponent("ZDIR.ZZZ").path) {
                addCard(root); found += 1
                continue
            }
            // Transmitter cards keep ZDIR.ZZZ in a folder named after the unit (e.g. BOOM01).
            let subs = (try? fm.contentsOfDirectory(atPath: root.path)) ?? []
            for sub in subs.sorted() where !sub.hasPrefix(".") {
                let d = root.appendingPathComponent(sub)
                if fm.fileExists(atPath: d.appendingPathComponent("ZDIR.ZZZ").path) { addCard(d); found += 1 }
            }
        }
        if found == 0 { append("No Zaxcom cards found in /Volumes") }
    }

    private func rebuildTakes() {
        var rows: [TakeRow] = []
        for card in cards {
            let n = cp_card_take_count(card.handle)
            for i in 0..<n {
                guard let t = cp_card_take(card.handle, i) else { continue }
                let p = t.pointee
                var tc = [CChar](repeating: 0, count: 16)
                cp_timecode_string(&tc, p.tc_samples, p.sample_rate, Int32(p.fps_index), 58 /* ':' */)
                var names: [String] = []
                for s in 0..<Int32(CP_MAX_TRACKS) where (p.track_mask >> UInt32(s)) & 1 == 1 {
                    let nm = String(cString: cp_take_track_name(t, s))
                    names.append(nm.isEmpty ? "\(s + 1)" : "\(s + 1):\(nm)")
                }
                rows.append(TakeRow(
                    id: "\(card.id.uuidString)-\(i)", cardID: card.id, index: i,
                    card: card.displayName,
                    folder: String(cString: cp_take_folder_name(t)),
                    folderIndex: Int(p.folder),
                    slot: Int(p.slot),
                    scene: String(cString: cp_take_scene(t)),
                    take: String(cString: cp_take_take(t)),
                    note: String(cString: cp_take_note(t)),
                    timecode: String(cString: tc),
                    fps: String(cString: cp_fps_label(Int32(p.fps_index))),
                    rate: Int(p.sample_rate),
                    tracks: Int(p.ntracks),
                    trackMask: p.track_mask,
                    trackNames: names.joined(separator: "  "),
                    seconds: p.sample_rate > 0 ? Double(p.samples) / Double(p.sample_rate) : 0,
                    sizeBytes: p.size_lba * 512))
            }
        }
        takes = rows
        rebuildFolders()
    }

    /// Folders in card order, then recorder order.
    @Published private(set) var folders: [FolderItem] = []

    private func rebuildFolders() {
        let cardOrder = Dictionary(uniqueKeysWithValues: cards.enumerated().map { ($1.id, $0) })
        var groups: [String: (name: String, card: UUID, findex: Int, ids: [TakeRow.ID])] = [:]
        for r in takes {
            groups[r.folderKey, default: (name: r.folder, card: r.cardID, findex: r.folderIndex, ids: [])].ids.append(r.id)
        }
        folders = groups.map { FolderItem(id: $0.key, name: $0.value.name, cardID: $0.value.card, takeIDs: $0.value.ids) }
            .sorted {
                let a = (cardOrder[$0.cardID] ?? 0, groups[$0.id]?.findex ?? 0)
                let b = (cardOrder[$1.cardID] ?? 0, groups[$1.id]?.findex ?? 0)
                return a < b
            }
    }

    func select(_ ids: [TakeRow.ID]) { selection.formUnion(ids) }
    func deselect(_ ids: [TakeRow.ID]) { selection.subtract(ids) }
    func clearSelection() { selection.removeAll() }

    var selectedBytes: UInt64 { takes.filter { selection.contains($0.id) }.reduce(0) { $0 + $1.sizeBytes } }

    // MARK: conversion

    func stop() { cancelFlag.cancelled = true }

    func convertSelected() {
        guard let out = outputFolder else { append("Choose an output folder first."); return }
        let rows = takes.filter { selection.contains($0.id) }
            .sorted { ($0.card, $0.folder, $0.slot) < ($1.card, $1.folder, $1.slot) }
        guard !rows.isEmpty else { append("Select at least one take to convert."); return }
        for (name, tc) in [("From", tcFrom), ("To", tcTo)] where !tc.isEmpty && !Self.isValidTimecode(tc) {
            append("\(name) timecode '\(tc)' isn't valid. Use HH:MM:SS:FF, or leave it empty."); return
        }

        let opts = OptionsSnapshot(outDir: out.path, type: outputType, bits: bitDepth.rawValue,
                                   tracks: UInt32(truncatingIfNeeded: trackSelect) & 0xFFFFFF,
                                   sceneNames: sceneTakeNames, tc: timecodeMode, tcOffset: tcOffsetMs,
                                   force48k: force48k, skipExisting: skipExisting, report: soundReport,
                                   outRate: UInt32(outputRate.rawValue), maxBytes: maxFileSize.rawValue,
                                   tcFrom: tcFrom.trimmingCharacters(in: .whitespaces),
                                   tcTo: tcTo.trimmingCharacters(in: .whitespaces))
        let cardsByID = Dictionary(uniqueKeysWithValues: cards.map { ($0.id, $0) })
        let flag = CancelFlag(); cancelFlag = flag
        isConverting = true; progress = 0
        append("Converting \(rows.count) take(s) to \(out.path)")

        Task.detached(priority: .userInitiated) {
            let total = rows.reduce(UInt64(0)) { $0 + max($1.sizeBytes, 1) }
            var doneBytes: UInt64 = 0
            var files = 0, failed = 0
            var converted: [UUID: [Int32]] = [:]
            for row in rows {
                if flag.cancelled { break }
                guard let card = cardsByID[row.cardID], let t = cp_card_take(card.handle, row.index) else { continue }
                let label = "\(row.folder)/\(row.slotText)"
                let box = ProgressBox(flag: flag) { done, all in
                    let frac = all > 0 ? Double(done) / Double(all) : 1
                    let overall = (Double(doneBytes) + frac * Double(max(row.sizeBytes, 1))) / Double(total)
                    Task { @MainActor in self.progress = overall; self.progressText = label }
                }
                var err = [CChar](repeating: 0, count: 512)
                let r: Int32 = withExtendedLifetime(box) {
                    opts.withCOptions { o -> Int32 in
                        let ctx = Unmanaged.passUnretained(box).toOpaque()
                        return cp_convert_take(card.handle, t, o, progressTrampoline, ctx, &err, 512)
                    }
                }
                let msg: String
                if r < 0 { failed += 1; msg = "\(label): \(String(cString: err))" }
                else if r == 0 { msg = "\(label): skipped (outside timecode range, no tracks selected, or files exist)" }
                else { files += Int(r); msg = "\(label): \(r) file(s)"; converted[row.cardID, default: []].append(row.index) }
                doneBytes += max(row.sizeBytes, 1)
                await MainActor.run { self.append(msg) }
            }
            if opts.report {
                for (cardID, idxs) in converted {
                    guard let card = cardsByID[cardID] else { continue }
                    var byFolder: [Int32: [Int32]] = [:]
                    for i in idxs { if let t = cp_card_take(card.handle, i) { byFolder[t.pointee.folder, default: []].append(i) } }
                    for (folder, list) in byFolder {
                        var l = list
                        let count = Int32(l.count)
                        _ = opts.withCOptions { o in cp_write_sound_report(card.handle, folder, &l, count, o, "CardPull V1.0") }
                    }
                }
            }
            let cancelled = flag.cancelled
            await MainActor.run {
                self.isConverting = false
                self.progress = 1
                self.progressText = ""
                self.append(cancelled ? "Stopped. \(files) file(s) written." :
                                        "Done: \(files) file(s) written, \(failed) failed.")
            }
        }
    }

    nonisolated static func isValidTimecode(_ s: String) -> Bool {
        let parts = s.trimmingCharacters(in: .whitespaces).split(whereSeparator: { ":;.".contains($0) })
        guard parts.count == 4 else { return false }
        let v = parts.compactMap { Int($0) }
        return v.count == 4 && v[0] < 24 && v[1] < 60 && v[2] < 60 && v[3] < 31
    }

    func append(_ s: String) {
        let f = DateFormatter(); f.dateFormat = "HH:mm:ss"
        log.append("\(f.string(from: Date()))  \(s)")
    }
}

// MARK: - C bridging helpers

final class CancelFlag: @unchecked Sendable { var cancelled = false }

final class ProgressBox {
    let flag: CancelFlag
    let update: (UInt64, UInt64) -> Void
    private var last = -1
    init(flag: CancelFlag, update: @escaping (UInt64, UInt64) -> Void) { self.flag = flag; self.update = update }
    func tick(_ done: UInt64, _ total: UInt64) -> Int32 {
        let pct = total > 0 ? Int(done * 200 / total) : 200
        if pct != last { last = pct; update(done, total) }
        return flag.cancelled ? 1 : 0
    }
}

let progressTrampoline: cp_progress_fn = { ctx, done, total, _ in
    guard let ctx else { return 0 }
    return Unmanaged<ProgressBox>.fromOpaque(ctx).takeUnretainedValue().tick(done, total)
}

struct OptionsSnapshot: Sendable {
    let outDir: String
    let type: OutputType
    let bits: Int
    let tracks: UInt32
    let sceneNames: Bool
    let tc: TimecodeMode
    let tcOffset: Int
    let force48k: Bool
    let skipExisting: Bool
    let report: Bool
    let outRate: UInt32
    let maxBytes: UInt64
    let tcFrom: String
    let tcTo: String

    /// Calls `body` with a filled-in cp_options whose strings stay valid for the call.
    func withCOptions<R>(_ body: (UnsafePointer<cp_options>) -> R) -> R {
        var o = cp_options()
        cp_options_default(&o)
        o.layout = type == .bwfMono ? CP_MONO : CP_POLY
        o.rf64 = type == .rf64 ? 1 : 0
        o.bits = Int32(bits)
        o.track_select = tracks == 0xFFFFFF ? 0 : tracks
        o.scene_take_names = sceneNames ? 1 : 0
        o.pullup = tc == .pullup ? 1 : 0
        o.pulldown = tc == .pulldown ? 1 : 0
        o.tc_offset_ms = Int32(tcOffset)
        o.force48k = force48k ? 1 : 0
        o.skip_existing = skipExisting ? 1 : 0
        o.out_rate = outRate
        o.max_file_bytes = maxBytes
        return outDir.withCString { dir in
            tcFrom.withCString { from in
                tcTo.withCString { to in
                    o.out_dir = dir
                    o.tc_start = tcFrom.isEmpty ? nil : from
                    o.tc_end = tcTo.isEmpty ? nil : to
                    return withUnsafePointer(to: &o) { body($0) }
                }
            }
        }
    }
}
