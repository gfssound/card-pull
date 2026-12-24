import Foundation
import Combine
import AppKit
import UniformTypeIdentifiers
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
        // A transmitter card goes by its unit's name (LAV02), not the card's volume (ZAXCOMSD).
        if cp_card_is_transmitter(handle) != 0 && !label.isEmpty { return label }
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
    /// Timecode at the end of the take.
    let endTimecode: String
    let fps: String
    let rate: Int
    let tracks: Int
    let trackMask: UInt32
    let trackNames: String
    let seconds: Double
    let sizeBytes: UInt64
    /// Transmitter (TRX/ZFR) take rather than a recorder take.
    let isTX: Bool
    /// Transmitter unit name (card label) for transmitter takes.
    let unit: String
    /// Recording day as yyyymmdd (from user bits, else a MMDDYY folder name); -1 if unknown.
    let dayKey: Int
    /// User-bits date as MMDDYY ("111226"), used to filter transmitter takes; "" if unknown.
    let dayCode: String
    /// Start in real seconds since midnight.
    let startSec: Double
    /// Transmitter units that recorded during this (recorder) take.
    var coverage: String = ""
    /// WAV/BWF file imported from outside a card (listed only; not converted or conformed).
    var isImported = false
    var filePath = ""
    /// The folder (or mirror card) an imported file was imported from: its row in the sidebar.
    var importRoot = ""
    /// The take's user bits as pairs, like timecode ("11:12:26:00"); "" if it has none.
    var userBits = ""
    /// Edit Info: circled, the key its edits are kept under, the fields edited, and what the card says.
    var circled = false
    var editKey = ""
    var edited: Set<String> = []
    var origScene = "", origTake = "", origNote = "", origUserBits = ""
    /// Track names by track number (on a card) or position (in a file).
    var trackNameByNumber: [Int: String] {
        var m: [Int: String] = [:]
        for part in trackNames.split(separator: " ") where !part.isEmpty {
            let kv = part.split(separator: ":", maxSplits: 1)
            if let n = Int(kv[0]) { m[n] = kv.count > 1 ? String(kv[1]) : "" }
        }
        return m
    }
    /// User bits as 8 hex digits ("11122600"), "" if none.
    var userBitsHex: String { userBits.replacingOccurrences(of: ":", with: "") }

    static func userBitsText(_ ub: UInt32) -> String {
        let h = String(format: "%08X", ub)
        return stride(from: 0, to: 8, by: 2).map { i in String(h[h.index(h.startIndex, offsetBy: i)..<h.index(h.startIndex, offsetBy: i + 2)]) }.joined(separator: ":")
    }

    var source: String { isImported ? "WAV" : (isTX ? "TX" : "REC") }
    var takeLabel: String {
        if isTX { return "\(unit) · take \(slot)" }
        if scene.isEmpty && take.isEmpty { return "Take \(slot)" }
        return take.isEmpty ? scene : "\(scene) / \(take)"
    }
    var endSec: Double { startSec + seconds }
    /// List columns. Transmitter takes show the unit as the scene and the card's take number as the take.
    var sceneColumn: String { isTX ? unit : (scene.isEmpty ? "—" : scene) }
    var takeColumn: String { isTX ? "\(slot)" : (take.isEmpty ? "—" : take) }

    var duration: String {
        let s = Int(seconds)
        return s >= 3600 ? String(format: "%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60)
                         : String(format: "%d:%02d", s / 60, s % 60)
    }
    var slotText: String { String(format: "%03d", slot) }
    /// Imported files group by their folder's full path, so two imports with a same-named folder stay apart.
    var folderKey: String { isImported ? "\(cardID.uuidString)|" + (filePath as NSString).deletingLastPathComponent : "\(cardID.uuidString)|\(folder)" }
}

/// A recorder folder shown in the sidebar.
struct FolderItem: Identifiable, Hashable {
    let id: String          // TakeRow.folderKey
    let name: String
    let cardID: UUID
    let takeIDs: [TakeRow.ID]
}

/// Recording dates for the date sidebar.
enum RecDate {
    /// BCD user bits MMDDYY.. -> (yyyymmdd, "MMDDYY")
    static func fromUserBits(_ ub: UInt32) -> (Int, String)? {
        let d = (0..<6).map { Int((ub >> UInt32(28 - 4 * $0)) & 0xF) }
        guard d.allSatisfy({ $0 <= 9 }) else { return nil }
        return make(mm: d[0] * 10 + d[1], dd: d[2] * 10 + d[3], yy: d[4] * 10 + d[5])
    }
    /// Folder names that start with MMDDYY ("111226_RELIANT").
    static func fromFolder(_ name: String) -> (Int, String)? {
        let c = Array(name.prefix(6))
        guard c.count == 6, c.allSatisfy({ $0.isASCII && $0.isNumber }) else { return nil }
        let n = c.compactMap { Int(String($0)) }
        return make(mm: n[0] * 10 + n[1], dd: n[2] * 10 + n[3], yy: n[4] * 10 + n[5])
    }
    private static func make(mm: Int, dd: Int, yy: Int) -> (Int, String)? {
        guard (1...12).contains(mm), (1...31).contains(dd) else { return nil }
        return ((2000 + yy) * 10000 + mm * 100 + dd, String(format: "%02d%02d%02d", mm, dd, yy))
    }
    static func date(_ key: Int) -> Date? {
        var c = DateComponents(); c.year = key / 10000; c.month = key / 100 % 100; c.day = key % 100
        return Calendar.current.date(from: c)
    }
    static func short(_ key: Int) -> String {
        guard key > 0, let d = date(key) else { return "No date" }
        let f = DateFormatter(); f.setLocalizedDateFormatFromTemplate("MMM d"); return f.string(from: d)
    }
    static func long(_ key: Int) -> String {
        guard key > 0, let d = date(key) else { return "No date" }
        let f = DateFormatter(); f.setLocalizedDateFormatFromTemplate("EEEE MMM d"); return f.string(from: d)
    }
    static func month(_ key: Int) -> String {
        guard key > 0, let d = date(key) else { return "Undated" }
        let f = DateFormatter(); f.setLocalizedDateFormatFromTemplate("MMMM yyyy"); return f.string(from: d)
    }
}

enum AppAppearance: String, CaseIterable, Identifiable {
    case system = "System", dark = "Dark", light = "Light"
    var id: String { rawValue }
}

enum ConformMode: Int, CaseIterable, Identifiable {
    case add = 1, txOnly = 0, replace = 2, merge = 3
    var id: Int { rawValue }
    var title: String {
        switch self {
        case .add: return "Add as New Tracks"
        case .txOnly: return "Transmitters Only"
        case .replace: return "Replace a Track"
        case .merge: return "Merge Transmitters"
        }
    }
    var detail: String {
        switch self {
        case .add: return "Recorder file plus a TX track per transmitter"
        case .txOnly: return "New polywav matching each recorder file"
        case .replace: return "Swap the matching recorder track for its transmitter"
        case .merge: return "No recorder: one polywav per stretch of timecode"
        }
    }
}

enum OutputFormat: Int, CaseIterable, Identifiable {
    case wav = 0, mp3 = 1, aac = 2
    var id: Int { rawValue }
    var label: String { self == .wav ? "WAV" : self == .mp3 ? "MP3" : "AAC" }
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
        case .keep: return "No Conversion"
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
        case .none: return "No Limit (4 GB for WAV)"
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
    /// Audio imported from outside a card, listed with the takes.
    @Published private(set) var importedRows: [TakeRow] = []
    static let importedCardID = UUID(uuidString: "00000000-0000-0000-0000-00000000A0D1")!
    static let importedPrefix = "imp|"
    @Published var selection = Set<TakeRow.ID>()
    @Published var log: [String] = []
    @Published var isConverting = false
    @Published var progress: Double = 0
    @Published var progressText = ""
    /// Current stage ("Converting", "Conforming", "Merging") and the part of `progress` it covers.
    @Published var phase = ""
    var phaseBase: Double = 0
    var phaseShare: Double = 1
    /// When the current stage started, for the time-remaining estimate.
    @Published var progressStarted = Date()

    // The progress window shown while converting or conforming.
    /// Whether the window is open (Hide closes it; the Show Progress button opens it again).
    @Published var jobPanelShown = false
    /// Hide was clicked (not Close): the job's messages show on the status bar instead.
    @Published var jobHidden = false
    /// "Converting 89 takes", "Conforming with LAV02, PLANT01"
    @Published var jobTitle = ""
    /// Where the files go.
    @Published var jobOutput = ""
    @Published var jobStarted = Date()
    /// Set when the job ends: "Done: 89 file(s) written, 0 failed."
    @Published var jobResult: String? = nil
    @Published var jobProblem = false
    /// Stop was clicked; the current take finishes first.
    @Published var stopping = false

    /// The job window shows why a Convert / Conform didn't start (no files written, nothing to show in Finder).
    @Published var jobNotStarted = false

    /// Convert / Conform can't start: say why in the job window, not just in the Log.
    func refuseJob(_ title: String, _ why: String) {
        append(why)
        openJobPanel(title: title, output: outputFolder?.path ?? "")
        jobNotStarted = true
        finishJobPanel(why, problem: true)
    }

    func openJobPanel(title: String, output: String) {
        jobTitle = title; jobOutput = output; jobStarted = Date(); jobNotStarted = false
        jobResult = nil; jobProblem = false; stopping = false
        jobPanelShown = true; jobHidden = false
    }

    func finishJobPanel(_ result: String, problem: Bool) {
        jobResult = result; jobProblem = problem; stopping = false
        lastLogFromJob = true          // the result line just logged
    }

    func beginPhase(_ name: String, base: Double, share: Double) {
        phase = name; phaseBase = base; phaseShare = share; progressStarted = Date()
    }

    /// Progress through the current stage, 0…1.
    var phaseFraction: Double {
        guard phaseShare > 0 else { return progress }
        return min(max((progress - phaseBase) / phaseShare, 0), 1)
    }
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
    @Published var outputFormat: OutputFormat = .wav { didSet { save(outputFormat.rawValue, "outputFormat") } }
    @Published var bitrate: Int = 256 { didSet { save(bitrate, "bitrate") } }

    @Published var appearance: AppAppearance = .dark { didSet { save(appearance.rawValue, "appearance") } }

    // Conform
    @Published var conformMode: ConformMode = .add { didSet { save(conformMode.rawValue, "conformMode") } }
    @Published var conformAlign = true { didSet { save(conformAlign, "conformAlign") } }
    @Published var conformOffsetMs: Double = 0 { didSet { save(conformOffsetMs, "conformOffsetMs") } }
    @Published var conformReplaceTrack = "" { didSet { save(conformReplaceTrack, "conformReplaceTrack") } }
    @Published var conformMatchLevel = true { didSet { save(conformMatchLevel, "conformMatchLevel") } }
    @Published var conformReport: URL? = nil
    /// Folder of recorder BWF files (e.g. the recorder's mirror card) to conform as they are.
    @Published var conformRecorderFolder: URL? = nil
    /// Other recorders' poly WAV folders (or their cards), jammed to the same timecode: every
    /// track of a file that overlaps a recorder file is added to it, placed by timecode.
    @Published var conformOtherFolders: [URL] = []
    /// Conform writes one file per track (NAME_1.WAV, NAME_2.WAV...).
    @Published var conformMono = false {
        didSet { UserDefaults.standard.set(conformMono, forKey: "conformMono") }
    }
    /// Edit Info: the user's corrections to take info (never written to cards).
    let editStore = EditStore()
    @Published var showEditInfo = false
    /// The originals of imported files' info, by row id (rows show them with their edits).
    private var importedInfo: [String: cp_wav_info] = [:]
    /// Conformed files listed in the Sync tab, from this session's conform runs or opened reports.
    @Published var syncRows: [SyncRow] = []
    @Published var conformResults: [String] = []
    @Published var conformMeasured: [MeasuredRow] = []
    @Published var isConforming = false
    /// The post report written after each Conform (and which other reports are kept).
    @Published var postReport = PostReportSettings.load() { didSet { if postReport != oldValue { postReport.save() } } }

    var transmitterCards: [LoadedCard] { cards.filter { cp_card_is_transmitter($0.handle) != 0 } }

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
        if let v = d.string(forKey: "appearance"), let a = AppAppearance(rawValue: v) { appearance = a }
        if let f = OutputFormat(rawValue: d.integer(forKey: "outputFormat")) { outputFormat = f }
        if d.object(forKey: "bitrate") != nil { bitrate = d.integer(forKey: "bitrate") }
        if d.object(forKey: "conformMode") != nil, let m = ConformMode(rawValue: d.integer(forKey: "conformMode")) { conformMode = m }
        conformMono = d.bool(forKey: "conformMono")
        if d.object(forKey: "conformAlign") != nil { conformAlign = d.bool(forKey: "conformAlign") }
        conformOffsetMs = d.double(forKey: "conformOffsetMs")
        conformReplaceTrack = d.string(forKey: "conformReplaceTrack") ?? ""
        if d.object(forKey: "conformMatchLevel") != nil { conformMatchLevel = d.bool(forKey: "conformMatchLevel") }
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
        editStore.apply(to: card)
        cards.append(card)
        let n = cp_card_take_count(h)
        append("Loaded \(card.displayName): \(n) takes")
        rebuildTakes()
    }

    func chooseCard() {
        let p = NSOpenPanel()
        p.canChooseDirectories = true
        p.canChooseFiles = true
        p.allowsMultipleSelection = true
        p.message = "Choose a Zaxcom recorder or transmitter card, its ZFILES folder, or ZDIR.ZZZ"
        p.prompt = "Add"
        if p.runModal() == .OK { p.urls.forEach { addCard($0) } }
    }

    /// Import Audio: WAV/BWF files, or folders of them (a few levels deep).
    func chooseAudio() {
        let p = NSOpenPanel()
        p.canChooseDirectories = true
        p.canChooseFiles = true
        p.allowsMultipleSelection = true
        p.allowedContentTypes = [.wav]
        p.message = "Choose WAV / BWF files, or folders of them, to list with your takes"
        p.prompt = "Import"
        if p.runModal() == .OK { importAudio(p.urls) }
    }

    func importAudio(_ urls: [URL]) {
        let fm = FileManager.default
        var files: [(url: URL, root: String)] = []
        func scan(_ u: URL, depth: Int, root: String) {
            var isDir: ObjCBool = false
            guard fm.fileExists(atPath: u.path, isDirectory: &isDir) else { return }
            if isDir.boolValue {
                guard depth < 4, let names = try? fm.contentsOfDirectory(atPath: u.path) else { return }
                for n in names.sorted() where !n.hasPrefix(".") { scan(u.appendingPathComponent(n), depth: depth + 1, root: root) }
            } else if u.pathExtension.lowercased() == "wav" {
                files.append((u, root))
            }
        }
        // Each folder imported (or mirror card) is a row in the sidebar; a file on its own goes under its folder.
        for u in urls {
            var isDir: ObjCBool = false
            let dir = fm.fileExists(atPath: u.path, isDirectory: &isDir) && isDir.boolValue
            scan(u, depth: 0, root: dir ? u.path : u.deletingLastPathComponent().path)
        }
        var added = 0, failed = 0
        var newPaths: [String] = []
        var rows = importedRows
        for (u, root) in files {
            let id = Self.importedPrefix + u.path
            if rows.contains(where: { $0.id == id }) { continue }
            var info = cp_wav_info()
            var err = [CChar](repeating: 0, count: 256)
            guard cp_wav_info_read(u.path, &info, &err, 256) == 0 else { failed += 1; continue }
            importedInfo[id] = info
            var row = Self.importedRow(u, info, index: rows.count)
            row.importRoot = root
            rows.append(row)
            added += 1
            newPaths.append(u.path)
        }
        importedRows = rows
        append(added == 0 && failed == 0 ? "No new WAV files to import"
               : "Imported \(added) WAV file\(added == 1 ? "" : "s")" + (failed > 0 ? " (\(failed) couldn't be read)" : ""))
        rebuildTakes()
        checkDropouts(newPaths)
    }

    // MARK: RF dropout check

    /// Dropouts found per imported file (by path), once it has been checked.
    @Published private(set) var drops: [String: [DropTrack]] = [:]
    @Published private(set) var dropChecking = Set<String>()
    // Progress of the current dropout check (files queued while one runs join it).
    @Published private(set) var dropFraction: Double = 0
    @Published private(set) var dropFilesTotal = 0
    @Published private(set) var dropFilesDone = 0
    @Published private(set) var dropStarted = Date()
    /// Set when a check finishes; the status bar says so until the next one.
    @Published private(set) var dropFinished: DropFinished? = nil
    private var dropWeight: [String: Double] = [:]     // file size, so big files count for more
    private var dropPartial: [String: Double] = [:]    // how far through each file
    private var dropFlags: [String: CancelFlag] = [:]  // stops a file's scan when it's removed

    /// Imported files with dropouts, in list order.
    var dropRows: [TakeRow] { takes.filter { $0.isImported && !(drops[$0.filePath] ?? []).isEmpty } }

    /// Scans imported files for RF dropouts in the background (see cp_dropouts_scan).
    /// "Conform Complete · 5 Files" (kind 0, green), "Convert Failed · 2 Files" (1, red) or
    /// "Convert Stopped" (2).
    nonisolated static func jobOutcome(title: String, result: String) -> (text: String, kind: Int) {
        let what = title.hasPrefix("Merg") ? "Merge" : title.hasPrefix("Conform") ? "Conform" : "Convert"
        func num(_ pattern: String) -> Int {
            guard let r = result.range(of: pattern, options: .regularExpression) else { return 0 }
            return Int(result[r].prefix { $0.isNumber }) ?? 0
        }
        let n = num("[0-9]+ file"), bad = num("[0-9]+ failed")
        func files(_ k: Int) -> String { " · \(k) File\(k == 1 ? "" : "s")" }
        if result.hasPrefix("Stopped") { return ("\(what) Stopped" + (n > 0 ? files(n) : ""), 2) }
        if bad > 0 || result.hasPrefix("Nothing") || result.hasPrefix("Couldn't") || result.hasPrefix("Conform failed") {
            return ("\(what) Failed" + (bad > 0 ? files(bad) : ""), 1)
        }
        return ("\(what) Complete" + (n > 0 ? files(n) : ""), 0)
    }

    /// A status message from the dropout check itself (its result is shown instead).
    nonisolated static func isDropoutMessage(_ s: String) -> Bool {
        s.hasPrefix("Dropout check") || s.hasPrefix("Checking ") || (s.hasPrefix("Imported ") && s.contains(" WAV"))
    }

    /// Imported files whose dropout check is done.
    var dropCheckedCount: Int { takes.filter { $0.isImported && drops[$0.filePath] != nil }.count }

    /// Re-Scan: check every imported file for RF dropouts again.
    func rescanDropouts() {
        guard dropChecking.isEmpty else { return }
        let paths = takes.filter { $0.isImported }.map { $0.filePath }
        guard !paths.isEmpty else { return }
        for p in paths { drops[p] = nil }
        append("Checking all \(paths.count) imported file\(paths.count == 1 ? "" : "s") for RF dropouts again…")
        checkDropouts(paths, announce: false)
    }

    func checkDropouts(_ paths: [String], announce: Bool = true) {
        let todo = paths.filter { drops[$0] == nil && !dropChecking.contains($0) }
        guard !todo.isEmpty else { return }
        if dropChecking.isEmpty {                       // a new check
            dropWeight = [:]; dropPartial = [:]; dropFilesTotal = 0; dropFilesDone = 0; dropFraction = 0
            dropStarted = Date()
        }
        dropFinished = nil
        for p in todo {
            let size = (try? FileManager.default.attributesOfItem(atPath: p)[.size] as? NSNumber)?.doubleValue ?? 1
            dropWeight[p] = max(size, 1); dropPartial[p] = 0
        }
        dropFilesTotal += todo.count
        updateDropFraction()
        dropChecking.formUnion(todo)
        // one stop flag per file: removing the file from the list stops its scan
        let flags = todo.map { p -> CancelFlag in let f = CancelFlag(); dropFlags[p] = f; return f }
        if announce { append("Checking the imported files for RF dropouts…") }
        // Several files at once (one per CPU core, up to 6); results arrive as each one finishes.
        let workers = max(1, min(6, ProcessInfo.processInfo.activeProcessorCount, todo.count))
        Task.detached(priority: .userInitiated) { [weak self] in
            await withTaskGroup(of: (String, CancelFlag, [DropTrack]?).self) { group in
                var next = 0
                while next < todo.count {           // up to `workers` at once
                    if next >= workers, let (path, flag, found) = await group.next() {
                        await self?.dropScanned(path, flag, found)
                    }
                    let p = todo[next], flag = flags[next]; next += 1
                    let box = self?.dropProgressBox(p, flag: flag)
                    group.addTask(priority: .userInitiated) {
                        (p, flag, flag.cancelled ? nil : CardModel.scanDropouts(p, progress: box))
                    }
                }
                while let (path, flag, found) = await group.next() {
                    await self?.dropScanned(path, flag, found)
                }
            }
        }
    }

    /// Stops the dropout check of files no longer in the list.
    private func stopRemovedDropChecks() {
        let live = Set(importedRows.map { $0.filePath })
        let gone = dropChecking.filter { !live.contains($0) }
        guard !gone.isEmpty else { return }
        for p in gone {
            dropFlags[p]?.cancelled = true; dropFlags[p] = nil
            dropChecking.remove(p); dropWeight[p] = nil; dropPartial[p] = nil
        }
        dropFilesTotal = max(0, dropFilesTotal - gone.count)
        updateDropFraction()
        if dropChecking.isEmpty { finishDropCheck() }
    }

    /// The check is over: say so in the Log, and on the status bar.
    private func finishDropCheck() {
        let files = dropFilesDone
        if files == 0 {
            append("Dropout check stopped: its files were removed.")
        } else {
            let withDrops = dropWeight.keys.filter { !(drops[$0] ?? []).isEmpty }.count
            let took = Self.durationText(Date().timeIntervalSince(dropStarted))
            append("Dropout check finished: \(files) file\(files == 1 ? "" : "s") in \(took), " + (withDrops > 0 ? "dropouts in \(withDrops)." : "no dropouts."))
        }
        dropFinished = DropFinished(files: files, at: Date())     // stays on the status bar
    }

    /// Progress through one file, reported to the status bar.
    nonisolated private func dropProgressBox(_ path: String, flag: CancelFlag) -> ProgressBox {
        ProgressBox(flag: flag) { [weak self] done, all in
            let f = all > 0 ? Double(done) / Double(all) : 1
            Task { @MainActor in
                guard let self, (self.dropPartial[path] ?? 1) < 1 else { return }   // not after it has finished
                self.dropPartial[path] = f; self.updateDropFraction()
            }
        }
    }

    private func updateDropFraction() {
        var tot = 0.0, done = 0.0
        for (p, w) in dropWeight { tot += w; done += w * (dropPartial[p] ?? 0) }
        dropFraction = tot > 0 ? min(1, done / tot) : 0
    }

    /// "12 s left" for the dropout check.
    var dropTimeLeft: String {
        let el = Date().timeIntervalSince(dropStarted), f = dropFraction
        guard f > 0.02, f < 1, el > 0.5 else { return "estimating…" }
        return Self.durationText(el * (1 - f) / f) + " left"
    }

    /// One file's dropout check finished.
    @MainActor private func dropScanned(_ path: String, _ flag: CancelFlag, _ found: [DropTrack]?) {
        guard dropFlags[path] === flag, !flag.cancelled else { return }   // removed from the list meanwhile
        dropFlags[path] = nil
        dropChecking.remove(path)
        dropPartial[path] = 1; dropFilesDone += 1
        updateDropFraction()
        defer { if dropChecking.isEmpty { finishDropCheck() } }
        let name = URL(fileURLWithPath: path).lastPathComponent
        if let tracks = found {
            drops[path] = tracks
            let n = tracks.reduce(0) { $0 + $1.count }
            if n > 0 { append("Dropout check: \(name) has \(n) dropout\(n == 1 ? "" : "s") on \(tracks.count) track\(tracks.count == 1 ? "" : "s")") }
        } else {
            append("Dropout check: couldn't read \(name)")
        }
    }

    nonisolated static func scanDropouts(_ path: String, progress: ProgressBox? = nil) -> [DropTrack]? {
        var rep = cp_dropout_report()
        var err = [CChar](repeating: 0, count: 256)
        let rc: Int32 = withExtendedLifetime(progress) {
            if let box = progress {
                return cp_dropouts_scan(path, 0, &rep, progressTrampoline, Unmanaged.passUnretained(box).toOpaque(), &err, 256)
            }
            return cp_dropouts_scan(path, 0, &rep, nil, nil, &err, 256)
        }
        guard rc == 0 else { return nil }
        let rate = Double(max(rep.rate, 1))
        let nch = Int(rep.channels)
        var out: [DropTrack] = []
        withUnsafeBytes(of: &rep.track) { raw in
            let tracks = raw.bindMemory(to: cp_dropout_track.self)
            for c in 0..<min(nch, tracks.count) {
                var t = tracks[c]
                guard t.checked != 0, t.count > 0 else { continue }
                var at: [Double] = []
                withUnsafeBytes(of: &t.ev) { er in
                    let evs = er.bindMemory(to: cp_dropout.self)
                    for k in 0..<min(Int(t.count), evs.count) { at.append(Double(evs[k].start) / rate) }
                }
                out.append(DropTrack(track: c + 1, count: Int(t.count), seconds: t.seconds, at: at))
            }
        }
        return out
    }

    // MARK: playback

    @Published var isPreparingPlayback = false
    private var playbackCache: [TakeRow.ID: String] = [:]
    nonisolated static let playbackDir = FileManager.default.temporaryDirectory.appendingPathComponent("CardPullPlayback", isDirectory: true)

    /// A card take as a WAV file for Playback: converted once into a temporary folder.
    func playbackFile(for row: TakeRow) async -> Result<String, PlaybackError> {
        if row.isImported { return .success(row.filePath) }
        if let p = playbackCache[row.id], FileManager.default.fileExists(atPath: p) { return .success(p) }
        guard !isConverting && !isConforming else { return .failure(PlaybackError("Wait for the current job to finish, then play this take.")) }
        guard !isPreparingPlayback else { return .failure(PlaybackError("Another take is being prepared. Try again in a moment.")) }
        guard let card = cards.first(where: { $0.id == row.cardID }) else { return .failure(PlaybackError("That take is no longer loaded.")) }
        let dir = Self.playbackDir.appendingPathComponent("\(row.cardID.uuidString)-\(row.index)", isDirectory: true)
        isPreparingPlayback = true
        defer { isPreparingPlayback = false }
        let index = row.index
        let result: Result<String, PlaybackError> = await Task.detached(priority: .userInitiated) {
            try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            guard let t = cp_card_take(card.handle, index) else { return .failure(PlaybackError("That take is no longer loaded.")) }
            var o = cp_options()
            cp_options_default(&o)
            o.layout = CP_POLY; o.rf64 = 1; o.bits = 24
            var err = [CChar](repeating: 0, count: 512)
            let r: Int32 = dir.path.withCString { d in
                o.out_dir = d
                return withUnsafePointer(to: &o) { cp_convert_take(card.handle, t, $0, nil, nil, &err, 512) }
            }
            guard r > 0 else { return .failure(PlaybackError(r < 0 ? String(cString: err) : "Nothing to play in that take.")) }
            let e = FileManager.default.enumerator(at: dir, includingPropertiesForKeys: nil)
            while let u = e?.nextObject() as? URL {
                if u.pathExtension.lowercased() == "wav" { return .success(u.path) }
            }
            return .failure(PlaybackError("Couldn't prepare that take for playback."))
        }.value
        if case .success(let p) = result { playbackCache[row.id] = p }
        return result
    }

    nonisolated static func clearPlaybackFiles() { try? FileManager.default.removeItem(at: playbackDir) }

    func removeImportedAudio() {
        selection = selection.filter { !$0.hasPrefix(Self.importedPrefix) }
        let n = importedRows.count
        importedRows.removeAll()
        if n > 0 { append("Removed \(n) imported file\(n == 1 ? "" : "s")") }
        rebuildTakes()
    }

    private static func importedRow(_ u: URL, _ w: cp_wav_info, index: Int) -> TakeRow {
        var info = w
        let fps = info.fps_index < 0 ? 0 : info.fps_index
        var tc = [CChar](repeating: 0, count: 16), endTC = [CChar](repeating: 0, count: 16)
        cp_timecode_string(&tc, info.tc_samples, info.rate, fps, 58)
        let pull = (fps == 0 || fps == 3) ? 1.001 : 1.0
        let day = UInt64(info.rate) * 86400
        if day > 0 {
            cp_timecode_string(&endTC, (info.tc_samples + UInt64((Double(info.frames) / pull).rounded())) % day, info.rate, fps, 58)
        }
        let nch = Int(info.channels)
        let names: [String] = withUnsafeBytes(of: &info.names) { raw in
            (0..<nch).compactMap { c -> String? in
                guard c < Int(CP_MAX_TRACKS) else { return nil }
                let p = raw.baseAddress!.advanced(by: c * 48).assumingMemoryBound(to: CChar.self)
                let n = String(cString: p)
                return n.isEmpty ? "\(c + 1)" : "\(c + 1):\(n)"
            }
        }
        func str<T>(_ v: inout T) -> String { withUnsafeBytes(of: &v) { String(cString: $0.baseAddress!.assumingMemoryBound(to: CChar.self)) } }
        let folder = u.deletingLastPathComponent().lastPathComponent
        let dateStr = str(&info.date)          // "YYYY-MM-DD"
        var dayInfo = info.has_ub != 0 ? RecDate.fromUserBits(info.userbits) : nil
        if dayInfo == nil { dayInfo = RecDate.fromFolder(folder) }
        if dayInfo == nil, dateStr.count == 10 {
            let p = Array(dateStr)
            dayInfo = RecDate.fromFolder(String(p[5...6]) + String(p[8...9]) + String(p[2...3]))
        }
        let size = (try? FileManager.default.attributesOfItem(atPath: u.path)[.size] as? NSNumber)?.uint64Value ?? 0
        return TakeRow(
            id: importedPrefix + u.path, cardID: importedCardID, index: Int32(index),
            card: "Imported Audio", folder: folder, folderIndex: 0, slot: index + 1,
            scene: str(&info.scene), take: str(&info.take), note: str(&info.note),
            timecode: String(cString: tc), endTimecode: String(cString: endTC),
            fps: info.fps_index < 0 ? "" : String(cString: cp_fps_label(info.fps_index)),
            rate: Int(info.rate), tracks: Int(info.channels),
            trackMask: info.channels >= 32 ? UInt32.max : (UInt32(1) << UInt32(info.channels)) - 1,
            trackNames: names.joined(separator: "  "),
            seconds: info.rate > 0 ? Double(info.frames) / Double(info.rate) : 0,
            sizeBytes: size, isTX: false, unit: "",
            dayKey: dayInfo?.0 ?? -1, dayCode: dayInfo?.1 ?? "",
            startSec: info.rate > 0 ? Double(info.tref) / Double(info.rate) : 0,
            isImported: true, filePath: u.path,
            userBits: info.has_ub != 0 ? TakeRow.userBitsText(info.userbits) : "")
    }

    func chooseOutput() {
        let p = NSOpenPanel()
        p.canChooseDirectories = true
        p.canChooseFiles = false
        p.canCreateDirectories = true
        p.prompt = "Choose"
        if p.runModal() == .OK, let u = p.url { outputFolder = u }
    }

    /// A convert or conform is reading the cards right now.
    /// (Also blocks ejecting.)
    var isBusy: Bool { isConverting || isConforming || isPreparingPlayback }

    /// Takes a card out of Card Pull (nothing on the card is touched).
    func removeCard(_ card: LoadedCard) {
        guard !isBusy else { append("Wait for the current job to finish before removing cards."); return }
        let prefix = card.id.uuidString + "-"
        selection = selection.filter { !$0.hasPrefix(prefix) }
        hiddenTakes = hiddenTakes.filter { !$0.hasPrefix(prefix) }
        cards.removeAll { $0 === card }
        append("Removed \(card.displayName)")
        rebuildTakes()
    }

    /// Card takes removed from the list by Remove (the card itself stays loaded).
    private var hiddenTakes = Set<TakeRow.ID>()

    /// Remove: takes the selected files out of Card Pull. Imported files are dropped;
    /// card takes are hidden, and a card with no takes left is removed. Nothing on disk is touched.
    func removeSelected() { removeTakes(selection) }

    func removeTakes(_ ids: Set<TakeRow.ID>) {
        guard !isBusy else { append("Wait for the current job to finish before removing files."); return }
        guard !ids.isEmpty else { return }
        importedRows.removeAll { ids.contains($0.id) }
        hiddenTakes.formUnion(ids.filter { !$0.hasPrefix(Self.importedPrefix) })
        var emptied: [LoadedCard] = []
        for card in cards {
            let n = Int(cp_card_take_count(card.handle))
            let prefix = card.id.uuidString + "-"
            if n > 0 && hiddenTakes.filter({ $0.hasPrefix(prefix) }).count >= n { emptied.append(card) }
        }
        for card in emptied {
            let prefix = card.id.uuidString + "-"
            hiddenTakes = hiddenTakes.filter { !$0.hasPrefix(prefix) }
            cards.removeAll { $0 === card }
            append("Removed \(card.displayName)")
        }
        selection.subtract(ids)
        append("Removed \(ids.count) file\(ids.count == 1 ? "" : "s") from the list")
        rebuildTakes()
    }

    func removeAllCards() {
        guard !isBusy else { append("Wait for the current job to finish before removing cards."); return }
        selection = selection.filter { $0.hasPrefix(Self.importedPrefix) }
        cards.removeAll()
        hiddenTakes.removeAll()
        rebuildTakes()
    }

    /// Selects every file the dropout check found dropouts in (and nothing else).
    func selectDropoutFiles() {
        let ids = dropRows.map(\.id)
        guard !ids.isEmpty else { return }
        selection = Set(ids)
        append("Selected the \(ids.count) file\(ids.count == 1 ? "" : "s") with dropouts")
    }

    // MARK: eject

    /// What happened when cards were ejected, for the alert.
    struct EjectResult: Identifiable { let id = UUID(); let title: String; let message: String }
    @Published var ejectResult: EjectResult? = nil
    @Published private(set) var ejecting = false

    /// The volume a card or file is on, if Card Pull may eject it: a removable or external disk,
    /// never the startup disk.
    nonisolated static func ejectableVolume(of url: URL) -> URL? {
        guard let vol = (try? url.resourceValues(forKeys: [.volumeURLKey]))?.volume else { return nil }
        let r = try? vol.resourceValues(forKeys: [.volumeIsEjectableKey, .volumeIsRemovableKey, .volumeIsInternalKey, .volumeIsRootFileSystemKey])
        if r?.volumeIsRootFileSystem == true { return nil }
        if r?.volumeIsEjectable == true || r?.volumeIsRemovable == true || r?.volumeIsInternal == false { return vol }
        return nil
    }

    /// Every volume Card Pull has cards or imported files from that can be ejected.
    var ejectableVolumes: [URL] {
        var vols: [URL] = []
        let urls = cards.map(\.url) + importedRows.map { URL(fileURLWithPath: $0.importRoot.isEmpty ? $0.filePath : $0.importRoot) }
        for u in urls { if let v = Self.ejectableVolume(of: u), !vols.contains(v) { vols.append(v) } }
        return vols
    }

    /// Ejects the cards these files or folders are on. Everything Card Pull has from each card
    /// is taken out of the list first (and playback and the dropout check let go of it).
    func eject(_ urls: [URL]) {
        guard !isBusy else {
            ejectResult = EjectResult(title: "Wait for the job to finish", message: "Cards can be ejected once the current Convert or Conform is done."); return
        }
        var vols: [URL] = [], refused: [String] = []
        for u in urls {
            if let v = Self.ejectableVolume(of: u) { if !vols.contains(v) { vols.append(v) } }
            else { refused.append(u.lastPathComponent) }
        }
        guard !vols.isEmpty else {
            ejectResult = EjectResult(title: "Can't eject \(refused.first ?? "that")", message: "It isn't on a removable card or drive."); return
        }
        for vol in vols {
            let root = vol.path.hasSuffix("/") ? vol.path : vol.path + "/"
            let on = { (p: String) in p == vol.path || p.hasPrefix(root) }
            NotificationCenter.default.post(name: .cardPullWillEject, object: vol.path)
            let gone = cards.filter { on($0.url.path) }
            for card in gone {
                let prefix = card.id.uuidString + "-"
                selection = selection.filter { !$0.hasPrefix(prefix) }
                hiddenTakes = hiddenTakes.filter { !$0.hasPrefix(prefix) }
            }
            cards.removeAll { c in gone.contains { $0 === c } }
            let files = importedRows.filter { on($0.filePath) }.map(\.id)
            importedRows.removeAll { on($0.filePath) }
            selection.subtract(files)
            if let f = conformRecorderFolder, on(f.path) { conformRecorderFolder = nil }
            if let r = conformReport, on(r.path) { conformReport = nil }
            conformOtherFolders.removeAll { on($0.path) }
        }
        rebuildTakes()
        ejecting = true
        Task.detached(priority: .userInitiated) {
            var done: [String] = [], failed: [String] = []
            for vol in vols {
                let name = (try? vol.resourceValues(forKeys: [.volumeNameKey]))?.volumeName ?? vol.lastPathComponent
                var lastError = ""
                var ok = false
                for _ in 0..<12 {           // a file just closed (playback, the dropout check) can keep it busy a moment
                    do { try NSWorkspace.shared.unmountAndEjectDevice(at: vol); ok = true; break }
                    catch { lastError = error.localizedDescription; try? await Task.sleep(nanoseconds: 250_000_000) }
                }
                if ok { done.append(name) } else { failed.append("\(name): \(lastError)") }
            }
            await MainActor.run {
                self.ejecting = false
                for n in done { self.append("Ejected \(n): it's safe to remove") }
                for f in failed { self.append("Couldn't eject \(f)") }
                if !failed.isEmpty {
                    self.ejectResult = EjectResult(
                        title: done.isEmpty ? "Couldn't eject \(failed[0].components(separatedBy: ":").first ?? "the card")" : "Some cards couldn't be ejected",
                        message: (done.isEmpty ? "" : "Safe to remove: \(done.joined(separator: ", ")).\n\n") + failed.joined(separator: "\n")
                            + "\n\nIts files are out of Card Pull. Close any other window or app using the card, then eject it again (or eject it in Finder).")
                } else if !done.isEmpty {
                    self.ejectResult = EjectResult(title: done.count == 1 ? "\(done[0]) is ejected" : "\(done.count) cards are ejected",
                                                   message: done.count == 1 ? "It's safe to remove the card." : "It's safe to remove them: \(done.joined(separator: ", ")).")
                }
            }
        }
    }

    /// Removes every card, imported file, the mirror card / sound report chosen for Conform,
    /// and the Sync list, so Card Pull is back to empty. Files on disk are not touched.
    func removeEverything() {
        guard !isBusy else { append("Wait for the current job to finish before removing audio."); return }
        selection.removeAll()
        cards.removeAll()
        hiddenTakes.removeAll()
        importedRows.removeAll()
        conformRecorderFolder = nil
        conformReport = nil
        syncRows.removeAll()
        conformResults = []
        conformMeasured = []
        rebuildTakes()
        append("Removed all cards and audio")
    }

    /// Scan mounted volumes for Zaxcom media: recorder cards (ZFILES/ZDIR.ZZZ), transmitter
    /// cards (<unit>/ZDIR.ZZZ) and mirror cards (the recorder's Broadcast WAV copies, which are
    /// listed in the sidebar under their own names and used as the recorder files for Conform).
    func findCards() {
        let fm = FileManager.default
        let vols = (try? fm.contentsOfDirectory(atPath: "/Volumes")) ?? []
        var found = 0
        var mirrors: [URL] = []
        for v in vols {
            let root = URL(fileURLWithPath: "/Volumes").appendingPathComponent(v)
            if fm.fileExists(atPath: root.appendingPathComponent("ZFILES/ZDIR.ZZZ").path)
                || fm.fileExists(atPath: root.appendingPathComponent("ZDIR.ZZZ").path) {
                addCard(root); found += 1
                continue
            }
            // Transmitter cards keep ZDIR.ZZZ in a folder named after the unit (e.g. BOOM01).
            let subs = (try? fm.contentsOfDirectory(atPath: root.path)) ?? []
            var here = 0
            for sub in subs.sorted() where !sub.hasPrefix(".") {
                let d = root.appendingPathComponent(sub)
                if fm.fileExists(atPath: d.appendingPathComponent("ZDIR.ZZZ").path) { addCard(d); found += 1; here += 1 }
            }
            // A recorder's mirror card holds Broadcast WAV files instead. A Nova's is always named
            // Nova_<size> (e.g. Nova_128): no need to look inside, and Conform takes its recorder
            // files from that one first.
            let nova = v.lowercased().hasPrefix("nova_")
            if here == 0 && (try? fm.destinationOfSymbolicLink(atPath: root.path)) == nil && (nova || Self.isMirrorCard(root)) {
                if nova { mirrors.insert(root, at: mirrors.firstIndex { !$0.lastPathComponent.lowercased().hasPrefix("nova_") } ?? mirrors.count) }
                else { mirrors.append(root) }
            }
        }
        if !mirrors.isEmpty {
            found += 1
            // Its files are listed like recorder takes: select them to conform them (Recorder Files
            // stays on Selected Recorder Takes rather than switching to the whole card).
            if let f = conformRecorderFolder, mirrors.contains(f) { conformRecorderFolder = nil }
            for m in mirrors {
                append("Mirror card \(m.lastPathComponent): its files are listed under \(m.lastPathComponent); select them to conform")
            }
            // List the mirror cards' files too, each card a row of its own in the sidebar.
            importAudio(mirrors)
        }
        if found == 0 { append("No Zaxcom cards found in /Volumes") }
    }

    /// Card Pull's master output folder (Save To) holds Converted/ and Conformed/ and a marker
    /// file that tells Find Cards it isn't a card.
    nonisolated static let masterMark = ".cardpull-output"
    nonisolated static func isMasterFolder(_ u: URL) -> Bool {
        FileManager.default.fileExists(atPath: u.appendingPathComponent(masterMark).path)
    }
    nonisolated static func prepareMaster(_ out: URL) {
        let fm = FileManager.default
        try? fm.createDirectory(at: out, withIntermediateDirectories: true)
        let m = out.appendingPathComponent(masterMark)
        if !fm.fileExists(atPath: m.path) { try? Data("Card Pull output folder (Converted, Conformed)\n".utf8).write(to: m) }
    }

    /// True if the folder holds Broadcast WAV files written by a Zaxcom recorder (its mirror
    /// card), a couple of folders deep. Looks at no more than 20 WAV headers.
    nonisolated static func isMirrorCard(_ root: URL) -> Bool {
        let fm = FileManager.default
        var checked = 0
        if isMasterFolder(root) { return false }
        func looksZaxcom(_ u: URL) -> Bool {
            guard let h = try? FileHandle(forReadingFrom: u) else { return false }
            defer { try? h.close() }
            let d = h.readData(ofLength: 65536)
            return d.range(of: Data("dUBITS=".utf8)) != nil || d.range(of: Data("Zaxcom".utf8)) != nil
        }
        func scan(_ dir: URL, depth: Int) -> Bool {
            guard let names = try? fm.contentsOfDirectory(atPath: dir.path) else { return false }
            for n in names.sorted() where !n.hasPrefix(".") {
                if checked >= 20 { return false }
                let u = dir.appendingPathComponent(n)
                var isDir: ObjCBool = false
                guard fm.fileExists(atPath: u.path, isDirectory: &isDir) else { continue }
                if isDir.boolValue {
                    if depth < 2 && !n.hasSuffix("_Conformed") && !isMasterFolder(u) && scan(u, depth: depth + 1) { return true }
                } else if n.lowercased().hasSuffix(".wav") {
                    checked += 1
                    if looksZaxcom(u) { return true }
                }
            }
            return false
        }
        return scan(root, depth: 0)
    }

    private func rebuildTakes() {
        stopRemovedDropChecks()          // files taken out of the list stop being checked
        var rows: [TakeRow] = []
        for card in cards {
            let n = cp_card_take_count(card.handle)
            for i in 0..<n {
                guard let t = cp_card_take(card.handle, i) else { continue }
                let p = t.pointee
                var tc = [CChar](repeating: 0, count: 16)
                cp_timecode_string(&tc, p.tc_samples, p.sample_rate, Int32(p.fps_index), 58 /* ':' */)
                // Timecode runs 0.1% slow at 23.976/29.97, so a take spans samples/1.001 of timecode.
                let tcPull = (p.fps_index == 0 || p.fps_index == 3) ? 1.001 : 1.0
                let samplesPerDay = UInt64(p.sample_rate) * 86400
                var endTC = [CChar](repeating: 0, count: 16)
                if samplesPerDay > 0 {
                    let endSamples = (p.tc_samples + UInt64((Double(p.samples) / tcPull).rounded())) % samplesPerDay
                    cp_timecode_string(&endTC, endSamples, p.sample_rate, Int32(p.fps_index), 58)
                }
                var names: [String] = []
                for s in 0..<Int32(CP_MAX_TRACKS) where (p.track_mask >> UInt32(s)) & 1 == 1 {
                    let nm = String(cString: cp_take_track_name(t, s))
                    names.append(nm.isEmpty ? "\(s + 1)" : "\(s + 1):\(nm)")
                }
                let isTX = p.source == 1
                let folderName = String(cString: cp_take_folder_name(t))
                let day = RecDate.fromUserBits(p.userbits) ?? (isTX ? nil : RecDate.fromFolder(folderName))
                let pull = (p.fps_index == 0 || p.fps_index == 3) ? 1.001 : 1.0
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
                    endTimecode: String(cString: endTC),
                    fps: String(cString: cp_fps_label(Int32(p.fps_index))),
                    rate: Int(p.sample_rate),
                    tracks: Int(p.ntracks),
                    trackMask: p.track_mask,
                    trackNames: names.joined(separator: "  "),
                    seconds: p.sample_rate > 0 ? Double(p.samples) / Double(p.sample_rate) : 0,
                    sizeBytes: p.size_lba * 512,
                    isTX: isTX,
                    unit: isTX ? card.label : "",
                    dayKey: day?.0 ?? -1,
                    dayCode: day?.1 ?? "",
                    startSec: p.sample_rate > 0 ? Double(p.tc_samples) / Double(p.sample_rate) * pull : 0,
                    userBits: TakeRow.userBitsText(p.userbits)))
                rows[rows.count - 1].circled = p.circled != 0
                let key = EditStore.takeKey(card, i)
                rows[rows.count - 1].editKey = key
                if let e = editStore.edit(key), let o = cp_card_take_original(card.handle, i) {
                    rows[rows.count - 1].edited = e.fields
                    rows[rows.count - 1].origScene = String(cString: cp_take_scene(o))
                    rows[rows.count - 1].origTake = String(cString: cp_take_take(o))
                    rows[rows.count - 1].origNote = String(cString: cp_take_note(o))
                    rows[rows.count - 1].origUserBits = TakeRow.userBitsText(o.pointee.userbits)
                }
            }
        }
        if !hiddenTakes.isEmpty { rows.removeAll { hiddenTakes.contains($0.id) } }
        rows.append(contentsOf: importedRows.map { editedImportedRow($0) })
        // Which transmitters were recording during each recorder take (and imported file).
        let tx = rows.filter { $0.isTX && $0.dayKey > 0 }
        for i in rows.indices where !rows[i].isTX && rows[i].dayKey > 0 {
            let r = rows[i]
            var units: [String] = []
            for t in tx where t.dayKey == r.dayKey && min(t.endSec, r.endSec) - max(t.startSec, r.startSec) > 1 {
                if !units.contains(t.unit) { units.append(t.unit) }
            }
            rows[i].coverage = units.joined(separator: ", ")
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

    /// Imported files are listed only, so they're never selected.
    func select(_ ids: [TakeRow.ID]) { selection.formUnion(ids) }
    /// Selected card takes (imported files can be selected, e.g. to remove them, but are not converted or conformed).
    var selectedCardTakeCount: Int { selection.filter { !$0.hasPrefix(Self.importedPrefix) }.count }
    func deselect(_ ids: [TakeRow.ID]) { selection.subtract(ids) }
    func clearSelection() { selection.removeAll() }

    var selectedBytes: UInt64 { takes.filter { selection.contains($0.id) }.reduce(0) { $0 + $1.sizeBytes } }

    // MARK: conversion

    func stop() { cancelFlag.cancelled = true; stopping = true }

    private func currentOptions(outDir: String, forcePolyReport: Bool = false) -> OptionsSnapshot {
        OptionsSnapshot(outDir: outDir, type: forcePolyReport && outputType == .bwfMono ? .bwfPoly : outputType,
                        bits: bitDepth.rawValue,
                        tracks: UInt32(truncatingIfNeeded: trackSelect) & 0xFFFFFF,
                        sceneNames: sceneTakeNames, tc: timecodeMode, tcOffset: tcOffsetMs,
                        force48k: force48k, skipExisting: skipExisting, report: forcePolyReport || soundReport,
                        outRate: UInt32(outputRate.rawValue), maxBytes: maxFileSize.rawValue,
                        tcFrom: tcFrom.trimmingCharacters(in: .whitespaces),
                        tcTo: tcTo.trimmingCharacters(in: .whitespaces),
                        // conform needs WAV recorder files
                        format: forcePolyReport ? .wav : outputFormat, bitrate: bitrate)
    }

    private func validRanges(_ job: String) -> Bool {
        for (name, tc) in [("From", tcFrom), ("To", tcTo)] where !tc.isEmpty && !Self.isValidTimecode(tc) {
            refuseJob(job, "\(name) timecode '\(tc)' isn't valid. Use HH:MM:SS:FF, or leave it empty."); return false
        }
        return true
    }

    func convertSelected() {
        guard !isPreparingPlayback else { refuseJob("Convert", "Wait a moment: a take is being prepared for Playback."); return }
        guard let out = outputFolder else { refuseJob("Convert", "Choose an output folder first."); return }
        let rows = takes.filter { selection.contains($0.id) && !$0.isImported }
            .sorted { ($0.card, $0.folder, $0.slot) < ($1.card, $1.folder, $1.slot) }
        guard !rows.isEmpty else { refuseJob("Convert", "Select at least one take to convert."); return }
        guard validRanges("Convert") else { return }
        Self.prepareMaster(out)
        let opts = currentOptions(outDir: out.appendingPathComponent("Converted").path)
        let cardsByID = Dictionary(uniqueKeysWithValues: cards.map { ($0.id, $0) })
        let flag = CancelFlag(); cancelFlag = flag
        isConverting = true; progress = 0; beginPhase("Converting", base: 0, share: 1)
        append("Converting \(rows.count) take(s) to \(out.path)")
        openJobPanel(title: "Converting \(rows.count) take\(rows.count == 1 ? "" : "s")", output: out.path)
        Task.detached(priority: .userInitiated) {
            let r = Self.convert(rows: rows, cardsByID: cardsByID, opts: opts, flag: flag,
                                 progress: { v, label in Task { @MainActor in self.progress = v; self.progressText = label } },
                                 log: { msg in Task { @MainActor in self.append(msg) } })
            let cancelled = flag.cancelled
            await MainActor.run {
                self.isConverting = false
                self.progress = 1
                self.progressText = ""
                let msg = cancelled ? "Stopped. \(r.files) file(s) written." :
                                      "Done: \(r.files) file(s) written, \(r.failed) failed."
                self.append(msg)
                self.finishJobPanel(msg, problem: cancelled || r.failed > 0)
            }
        }
    }

    /// Converts takes (on a background thread). Returns files written, failures and the
    /// sound reports written, as (folder output path, CSV path).
    nonisolated static func convert(rows: [TakeRow], cardsByID: [UUID: LoadedCard], opts: OptionsSnapshot, flag: CancelFlag,
                                    progress: @escaping (Double, String) -> Void,
                                    log: @escaping (String) -> Void) -> (files: Int, failed: Int, reports: [String]) {
        // Several takes at once (one per CPU core, up to 8); the core keeps each file identical
        // to a one-at-a-time conversion.
        var items: [cp_batch_item] = []
        var live: [TakeRow] = []
        for row in rows {
            guard let card = cardsByID[row.cardID], cp_card_take(card.handle, row.index) != nil else { continue }
            items.append(cp_batch_item(card: card.handle, index: row.index))
            live.append(row)
        }
        let box = BatchBox(rows: live, flag: flag, progress: progress, log: log)
        withExtendedLifetime(box) {
            opts.withCOptions { o in
                let ctx = Unmanaged.passUnretained(box).toOpaque()
                _ = cp_convert_batch(items, Int32(items.count), o, 0, batchProgressTrampoline, batchItemDoneTrampoline, ctx)
            }
        }
        let files = box.files, failed = box.failed
        let converted = box.converted
        var reports: [String] = []
        if opts.report {
            for (cardID, idxs) in converted {
                guard let card = cardsByID[cardID] else { continue }
                var byFolder: [Int32: [Int32]] = [:]
                var names: [Int32: String] = [:]
                for i in idxs {
                    if let t = cp_card_take(card.handle, i) {
                        byFolder[t.pointee.folder, default: []].append(i)
                        names[t.pointee.folder] = String(cString: cp_take_folder_name(t))
                    }
                }
                for (folder, list) in byFolder {
                    var l = list
                    let count = Int32(l.count)
                    let ok = opts.withCOptions { o in cp_write_sound_report(card.handle, folder, &l, count, o, "Card Pull V\(Updater.version)") }
                    if ok == 0, let n = names[folder] {
                        reports.append("\(opts.outDir)/\(n)/SoundReport_\(n).csv")
                    }
                }
            }
        }
        return (files, failed, reports)
    }

    // MARK: conform

    /// Conform transmitter cards. Recorder files come from a chosen folder of BWF files (a mirror
    /// card), a chosen sound report, or else the selected recorder takes, converted first.
    /// `dayCode` limits merge mode to one day (MMDDYY).
    func conform(dayCode: String?) {
        guard !isPreparingPlayback else { refuseJob("Conform", "Wait a moment: a take is being prepared for Playback."); return }
        guard let out = outputFolder else { refuseJob("Conform", "Choose an output folder first."); return }
        let tx = transmitterCards
        let mode = conformMode
        let others = mode == .merge ? [] : conformOtherFolders.map(\.path)
        guard !tx.isEmpty || !others.isEmpty else {
            refuseJob("Conform", mode == .merge ? "Load a transmitter card to merge."
                                                : "Load a transmitter card, or add another recorder's files under Other Recorder, to conform."); return
        }
        var reportPaths: [String] = []
        var recRows: [TakeRow] = []
        var importedJobs: [(csv: String, rec: String, out: String)] = []
        let recFolder = mode == .merge ? nil : conformRecorderFolder
        if mode != .merge && recFolder == nil {
            if let r = conformReport { reportPaths = [r.path] }
            else {
                // Selected recorder-card takes are converted first; selected WAVs (from a mirror
                // card or an imported folder) are conformed as they are.
                recRows = takes.filter { selection.contains($0.id) && !$0.isTX && !$0.isImported }
                    .sorted { ($0.card, $0.folder, $0.slot) < ($1.card, $1.folder, $1.slot) }
                let wavs = takes.filter { selection.contains($0.id) && $0.isImported }
                guard !recRows.isEmpty || !wavs.isEmpty else {
                    refuseJob("Conform", "Select the recorder files to conform (recorder takes or imported WAVs), or choose a sound report or mirror card under Recorder Files."); return
                }
                if !recRows.isEmpty { guard validRanges("Conform") else { return } }
                importedJobs = Self.importedConformJobs(wavs, out: out)
                guard importedJobs.count == Set(wavs.map(\.importRoot)).count else {
                    refuseJob("Conform", "Couldn't write the list of selected WAV files to conform."); return
                }
            }
        }
        Self.prepareMaster(out)
        let convOpts = currentOptions(outDir: out.appendingPathComponent("Converted").path, forcePolyReport: true)
        let cardsByID = Dictionary(uniqueKeysWithValues: cards.map { ($0.id, $0) })
        let txHandles: [OpaquePointer?] = tx.map { $0.handle }
        let settings = ConformSnapshot(mode: mode, align: conformAlign, offsetMs: conformOffsetMs,
                                       replaceTrack: conformReplaceTrack.trimmingCharacters(in: .whitespaces),
                                       matchLevel: conformMatchLevel, outRate: outputRate == .keep ? 48000 : UInt32(outputRate.rawValue),
                                       bits: bitDepth.rawValue, dayCode: mode == .merge ? (dayCode ?? "") : "", others: others,
                                       wavEdits: wavEditRecords, mono: conformMono)
        let flag = CancelFlag(); cancelFlag = flag
        let givenReports = reportPaths, recTakes = recRows, wavJobs = importedJobs
        let post = postReport, postApp = "Card Pull \(Updater.version)"
        let postSource: String = {
            if mode == .merge { return "" }
            if let f = recFolder { return "every WAV file in \(f.lastPathComponent)" }
            if let r = reportPaths.first { return "the WAV files listed in the sound report \((r as NSString).lastPathComponent)" }
            var parts: [String] = []
            if !recRows.isEmpty {
                let names = Array(Set(recRows.compactMap { r in cards.first { $0.id == r.cardID }?.label })).sorted()
                parts.append("\(recRows.count) take\(recRows.count == 1 ? "" : "s") from the recorder card\(names.count == 1 ? "" : "s") \(names.joined(separator: ", ")), converted to poly WAV")
            }
            if !importedJobs.isEmpty {
                parts.append("WAV files from \(importedJobs.map { ($0.rec as NSString).lastPathComponent }.joined(separator: ", "))")
            }
            return parts.joined(separator: "; ")
        }()
        let postCards: [String] = tx.map { c in
            let comps = c.url.pathComponents
            let vol = comps.count > 2 && comps[1] == "Volumes" ? comps[2] : c.url.lastPathComponent
            let n = Int(cp_card_take_count(c.handle))
            return "\(c.label): \(n) take\(n == 1 ? "" : "s") on the card \(vol)"
        }
        isConforming = true; isConverting = true; progress = 0
        let conformPhase = mode == .merge ? "Merging" : "Conforming"
        if recRows.isEmpty { beginPhase(conformPhase, base: 0, share: 1) } else { beginPhase("Converting", base: 0, share: 0.5) }
        conformResults = []; conformMeasured = []
        let sources = (tx.map(\.label) + others.map { ($0 as NSString).lastPathComponent }).joined(separator: ", ")
        append("Conforming with \(sources)")
        openJobPanel(title: "\(conformPhase) with \(sources)", output: out.path)
        Task.detached(priority: .userInitiated) {
            var reports = givenReports
            if !recTakes.isEmpty {
                await MainActor.run { self.append("Converting \(recTakes.count) recorder take(s) first") }
                let r = Self.convert(rows: recTakes, cardsByID: cardsByID, opts: convOpts, flag: flag,
                                     progress: { v, label in Task { @MainActor in self.progress = v * 0.5; self.progressText = label } },
                                     log: { msg in Task { @MainActor in self.append(msg) } })
                reports = r.reports
            }
            var written = 0, failedRuns = 0
            var doneDirs: [String] = []
            let conformed = out.appendingPathComponent("Conformed")
            let mergeDir = conformed.appendingPathComponent(settings.dayCode.isEmpty ? "Merged" : "Merged_" + settings.dayCode).path
            let jobs: [(csv: String, rec: String, out: String)]
            if mode == .merge {
                jobs = [(csv: "", rec: "", out: mergeDir)]
            } else if let f = recFolder {
                // Written to the output folder, never onto the mirror card.
                jobs = [(csv: "", rec: f.path, out: conformed.appendingPathComponent(f.lastPathComponent).path)]
            } else {
                // Into the output folder (as Save To says), never next to a report on a card.
                jobs = reports.map { r in
                    let folder = URL(fileURLWithPath: r).deletingLastPathComponent().lastPathComponent
                    return (csv: r, rec: "", out: conformed.appendingPathComponent(folder).path)
                } + wavJobs
            }
            if !recTakes.isEmpty && !jobs.isEmpty {
                await MainActor.run { self.beginPhase(conformPhase, base: 0.5, share: 0.5) }
            }
            for (n, job) in jobs.enumerated() where !flag.cancelled {
                let base = recTakes.isEmpty ? 0.0 : 0.5
                let share = (1 - base) / Double(max(jobs.count, 1))
                let box = ProgressBox(flag: flag) { done, all in
                    let f = all > 0 ? Double(done) / Double(all) : 1
                    Task { @MainActor in self.progress = base + share * (Double(n) + f); self.progressText = "" }
                }
                let logBox = LogBox { line in Task { @MainActor in
                    self.conformResults.append(line); self.append(line)
                    if let m = MeasuredRow(line: line) { self.conformMeasured.append(m) }
                } }
                var err = [CChar](repeating: 0, count: 512)
                let r: Int32 = withExtendedLifetime((box, logBox)) {
                    settings.withCOptions(report: job.csv, recorderDir: job.rec, outDir: job.out, log: logBox) { o in
                        txHandles.withUnsafeBufferPointer { buf in
                            cp_conform(buf.baseAddress, Int32(buf.count), o, progressTrampoline,
                                       Unmanaged.passUnretained(box).toOpaque(), &err, 512)
                        }
                    }
                }
                let msg = r < 0 ? "Conform failed: \(String(cString: err))" : "\(r) file(s) written to \(job.out)"
                if r >= 0 && post.enabled {
                    cp_conform_tidy_reports(job.out, post.keepConformReport ? 1 : 0, post.keepSoundReports ? 1 : 0)
                }
                if r > 0 && mode != .merge {
                    let name = post.enabled && !post.keepConformReport ? ".ConformReport.csv" : "ConformReport.csv"
                    let report = URL(fileURLWithPath: job.out).appendingPathComponent(name)
                    await MainActor.run { self.addSyncReport(report) }
                }
                if r >= 0 { doneDirs.append(job.out) }
                if r < 0 { failedRuns += 1 } else { written += Int(r) }
                await MainActor.run { self.append(msg) }
            }
            let cancelled = flag.cancelled
            var postNote = ""
            if post.enabled && !cancelled && !doneDirs.isEmpty && (post.csv || post.pdf || post.workflowFile) {
                switch Self.writePostReport(post, out: out.appendingPathComponent("Conformed").path, dirs: doneDirs, mode: mode, align: settings.align, offsetMs: settings.offsetMs,
                                            replaceTrack: settings.replaceTrack, matchLevel: settings.matchLevel,
                                            recorderSource: postSource, txCards: postCards, app: postApp) {
                case .success(let files):
                    let names = files.map { ($0 as NSString).lastPathComponent }
                    postNote = names.isEmpty ? "" : " Post report: \(names.joined(separator: ", "))."
                    await MainActor.run { for f in files { self.append("Wrote \(f)") } }
                case .failure(let e):
                    postNote = " The post report wasn't written: \(e)."
                    await MainActor.run { self.append("Post report not written: \(e)") }
                }
            }
            let writtenTotal = written, failedTotal = failedRuns, postLine = postNote
            await MainActor.run {
                self.isConforming = false; self.isConverting = false
                self.progress = 1; self.progressText = ""
                if jobs.isEmpty { self.append("Nothing to conform: no sound report was written.") }
                let msg = cancelled ? "Stopped. \(writtenTotal) file(s) written."
                        : jobs.isEmpty ? "Nothing to conform: no sound report was written."
                        : "Done: \(writtenTotal) file(s) written\(failedTotal > 0 ? ", \(failedTotal) failed" : "").\(postLine.isEmpty ? " See ConformReport.csv." : postLine)"
                self.append(cancelled ? "Stopped." : "Conform done: \(writtenTotal) file(s), see ConformReport.csv")
                self.finishJobPanel(msg, problem: cancelled || failedTotal > 0 || jobs.isEmpty)
            }
        }
    }

    /// Selected imported WAVs as conform jobs, one per folder they were imported from: a list of
    /// the files (in sound report form, so only those are conformed), read from that folder,
    /// written to <output>/Conformed/<folder>.
    static func importedConformJobs(_ rows: [TakeRow], out: URL) -> [(csv: String, rec: String, out: String)] {
        var jobs: [(csv: String, rec: String, out: String)] = []
        var roots: [String] = []
        for r in rows where !roots.contains(r.importRoot) { roots.append(r.importRoot) }
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("CardPullConform", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        for root in roots {
            let prefix = root.hasSuffix("/") ? root : root + "/"
            let files = rows.filter { $0.importRoot == root }.map { r in
                r.filePath.hasPrefix(prefix) ? String(r.filePath.dropFirst(prefix.count)) : (r.filePath as NSString).lastPathComponent
            }
            var csv = "FileID,File\n"
            for (i, f) in files.enumerated() { csv += "\(i + 1),\"\(f)\"\n" }
            let list = dir.appendingPathComponent(UUID().uuidString + ".csv")
            guard (try? csv.write(to: list, atomically: true, encoding: .utf8)) != nil else { continue }
            let name = (root as NSString).lastPathComponent
            jobs.append((csv: list.path, rec: root, out: out.appendingPathComponent("Conformed").appendingPathComponent(name.isEmpty ? "Recorder" : name).path))
        }
        return jobs
    }

    nonisolated static func isValidTimecode(_ s: String) -> Bool {
        let parts = s.trimmingCharacters(in: .whitespaces).split(whereSeparator: { ":;.".contains($0) })
        guard parts.count == 4 else { return false }
        let v = parts.compactMap { Int($0) }
        return v.count == 4 && v[0] < 24 && v[1] < 60 && v[2] < 60 && v[3] < 31
    }

    /// "Converting: 42%" — the current stage and how far through it.
    var progressPercent: String {
        let pct = "\(Int((phaseFraction * 100).rounded(.down)))%"
        return phase.isEmpty ? pct : "\(phase): \(pct)"
    }

    /// Time left at the average rate so far, e.g. "3 min 10 s left".
    var timeRemaining: String {
        let elapsed = Date().timeIntervalSince(progressStarted)
        let f = phaseFraction
        guard f > 0.01, f < 1, elapsed > 3 else { return "estimating…" }
        return Self.durationText(elapsed * (1 - f) / f) + " left"
    }

    static func durationText(_ seconds: Double) -> String {
        let t = max(1, Int(seconds.rounded()))
        let h = t / 3600, m = (t % 3600) / 60, s = t % 60
        if h > 0 { return "\(h) h \(m) min" }
        if m > 0 { return m >= 10 ? "\(m) min" : "\(m) min \(s) s" }
        return "\(s) s"
    }

    // MARK: Edit Info

    /// An imported file's row with its edit applied (rows keep the file's own info).
    private func editedImportedRow(_ r: TakeRow) -> TakeRow {
        guard let orig = importedInfo[r.id] else { return r }
        let key = EditStore.wavKey(path: r.filePath, size: r.sizeBytes, tref: orig.tref)
        var info = orig
        let e = editStore.edit(key)
        if let e { var c = e.cEdit; cp_wav_info_apply_edit(&info, &c) }
        var n = Self.importedRow(URL(fileURLWithPath: r.filePath), info, index: Int(r.index))
        n.importRoot = r.importRoot; n.coverage = r.coverage
        n.editKey = key; n.circled = info.circled != 0
        if let e {
            n.edited = e.fields
            var o = orig
            func str<T>(_ v: inout T) -> String { withUnsafeBytes(of: &v) { String(cString: $0.baseAddress!.assumingMemoryBound(to: CChar.self)) } }
            n.origScene = str(&o.scene); n.origTake = str(&o.take); n.origNote = str(&o.note)
            n.origUserBits = o.has_ub != 0 ? TakeRow.userBitsText(o.userbits) : ""
        }
        return n
    }

    /// Apply an Edit Info change to takes. Returns an error message (nothing changed) or nil.
    @discardableResult
    func editInfo(_ ids: [TakeRow.ID], _ change: TakeChange) -> String? {
        guard !isBusy else { return "Wait for the current job to finish before editing take info." }
        let rows = takes.filter { ids.contains($0.id) && !$0.editKey.isEmpty }
        guard !rows.isEmpty else { return nil }
        if change.swapMonthDay && change.date == nil {
            for r in rows {
                var out: UInt32 = 0
                guard let ub = UInt32(r.userBitsHex, radix: 16), cp_ub_swap_month_day(ub, &out) == 0 else {
                    return "Month and day can't be swapped for \(r.takeLabel): user bits \(r.userBits) wouldn't be a date."
                }
            }
        }
        for r in rows {
            var e = TakeEdit()
            if !r.isTX {
                if let v = change.scene { e.scene = v }
                if let v = change.take { e.take = v }
                if let v = change.note { e.note = v }
            }
            if let v = change.circled { e.circled = v }
            let ub = UInt32(r.userBitsHex, radix: 16) ?? 0
            if let d = change.date { e.ub = String(format: "%08X", cp_ub_with_date(ub, Int32(d.month), Int32(d.day), Int32(d.year % 100))) }
            else if change.swapMonthDay { var out: UInt32 = 0; if cp_ub_swap_month_day(ub, &out) == 0 { e.ub = String(format: "%08X", out) } }
            if !change.trackNames.isEmpty { e.trk = Dictionary(uniqueKeysWithValues: change.trackNames.map { (String($0.key), $0.value) }) }
            editStore.set(r.editKey, e)
        }
        for c in cards where rows.contains(where: { $0.cardID == c.id }) { editStore.apply(to: c) }
        append("Edited the info of \(rows.count) take\(rows.count == 1 ? "" : "s") (the card\(rows.count == 1 ? " is" : "s are") unchanged)")
        rebuildTakes()
        return nil
    }

    /// Back to what the cards (files) say.
    func revertInfo(_ ids: [TakeRow.ID]) {
        guard !isBusy else { append("Wait for the current job to finish before editing take info."); return }
        let rows = takes.filter { ids.contains($0.id) && !$0.edited.isEmpty }
        guard !rows.isEmpty else { return }
        editStore.remove(rows.map(\.editKey))
        for c in cards where rows.contains(where: { $0.cardID == c.id }) { editStore.apply(to: c) }
        append("Back to the card's info for \(rows.count) take\(rows.count == 1 ? "" : "s")")
        rebuildTakes()
    }

    /// Edits of WAV files, for Conform (records the snapshot can carry across threads).
    var wavEditRecords: [WavEditRecord] {
        editStore.edits.compactMap { k, e in
            guard k.hasPrefix("w:") else { return nil }
            let parts = k.dropFirst(2).split(separator: "|", omittingEmptySubsequences: false)
            guard parts.count >= 3, let size = UInt64(parts[parts.count - 2]), let tref = UInt64(parts[parts.count - 1]) else { return nil }
            return WavEditRecord(name: parts.dropLast(2).joined(separator: "|"), size: size, tref: tref, edit: e)
        }
    }

    /// Sync tab: conform one recorder file again with a transmitter's latency set by hand,
    /// replacing the conformed file and its rows in the report.
    func applySyncShift(row: SyncRow, latencyMs: Double) {
        guard !isBusy else { return }
        let tx = transmitterCards
        guard tx.contains(where: { $0.label == row.unit }) else {
            append("Load the \(row.unit) card to conform \(row.fileName) again"); return
        }
        let txHandles: [OpaquePointer?] = tx.map { $0.handle }
        let extra = ConformSnapshot(mode: .add, align: true, offsetMs: 0, replaceTrack: "", matchLevel: true, outRate: 48000, bits: 24,
                                    dayCode: "", others: conformOtherFolders.map(\.path), wavEdits: wavEditRecords)
        let logBox = LogBox { msg in Task { @MainActor in self.append(msg) } }
        let flag = CancelFlag(); cancelFlag = flag
        isConforming = true; isConverting = true; progress = 0
        beginPhase("Conforming", base: 0, share: 1)
        let title = "Conforming \(row.label) again at " + String(format: "%+.2f ms", latencyMs)
        append(title)
        openJobPanel(title: title, output: (row.outputPath as NSString).deletingLastPathComponent)
        Task.detached(priority: .userInitiated) {
            let box = ProgressBox(flag: flag) { done, all in
                let f = all > 0 ? Double(done) / Double(all) : 1
                Task { @MainActor in self.progress = f; self.progressText = "" }
            }
            var err = [CChar](repeating: 0, count: 512)
            let r: Int32 = withExtendedLifetime((box, tx, logBox)) {
                extra.withCOptions(report: "", recorderDir: "", outDir: "", log: logBox) { eo in
                    txHandles.withUnsafeBufferPointer { buf in
                        cp_conform_redo_ex(buf.baseAddress, Int32(buf.count), row.report, row.recorderPath, row.unit, latencyMs, eo,
                                           progressTrampoline, Unmanaged.passUnretained(box).toOpaque(), &err, 512)
                    }
                }
            }
            let cancelled = flag.cancelled
            let problem = r < 0
            let msg = cancelled ? "Stopped. \(row.fileName) is unchanged."
                    : problem ? "Couldn't conform \(row.fileName) again: \(String(cString: err))"
                    : "Done: \(row.fileName) conformed again with \(row.unit) at " + String(format: "%+.2f ms", latencyMs) + "."
            await MainActor.run {
                self.isConforming = false; self.isConverting = false; self.progress = 1
                self.append(msg)
                self.finishJobPanel(msg, problem: cancelled || problem)
                if !problem { self.addSyncReport(URL(fileURLWithPath: row.report)) }
            }
        }
    }

    /// Add (or refresh) the conformed files of a ConformReport.csv in the Sync tab.
    func addSyncReport(_ url: URL) {
        let rows = ConformReportReader.read(url)
        syncRows.removeAll { $0.report == url.path }
        syncRows.append(contentsOf: rows)
        if rows.isEmpty { append("No conformed recorder files to compare in \(url.path)") }
    }

    func append(_ s: String) {
        let f = DateFormatter(); f.dateFormat = "HH:mm:ss"
        log.append("\(f.string(from: Date()))  \(s)")
        lastLogFromJob = isConverting
    }
    /// The newest Log line came from Convert / Conform (its progress window has it, so the
    /// status bar leaves it out).
    @Published private(set) var lastLogFromJob = false
}

// MARK: - C bridging helpers

final class CancelFlag: @unchecked Sendable { var cancelled = false }

/// Shared by the conversion threads of one batch. The core calls into it one thread at a time.
final class BatchBox: @unchecked Sendable {
    let rows: [TakeRow]
    let flag: CancelFlag
    let progress: (Double, String) -> Void
    let log: (String) -> Void
    var files = 0, failed = 0, finished = 0
    var converted: [UUID: [Int32]] = [:]
    private var last = -1
    init(rows: [TakeRow], flag: CancelFlag, progress: @escaping (Double, String) -> Void, log: @escaping (String) -> Void) {
        self.rows = rows; self.flag = flag; self.progress = progress; self.log = log
    }
    func tick(_ done: UInt64, _ total: UInt64) -> Int32 {
        let step = total > 0 ? Int(done * 400 / total) : 400
        if step != last { last = step; progress(total > 0 ? Double(done) / Double(total) : 1, "\(finished) of \(rows.count) takes") }
        return flag.cancelled ? 1 : 0
    }
    func done(_ i: Int, _ rc: Int32, _ err: String) {
        let row = rows[i], label = "\(row.folder)/\(row.slotText)"
        finished += 1
        if rc < 0 { failed += 1; log("\(label): \(err)") }
        else if rc == 0 { log("\(label): skipped (outside timecode range, no tracks selected, or files exist)"); converted[row.cardID, default: []].append(row.index) }
        else { files += Int(rc); log("\(label): \(rc) file(s)"); converted[row.cardID, default: []].append(row.index) }
    }
}

let batchProgressTrampoline: cp_progress_fn = { ctx, done, total, _ in
    guard let ctx else { return 0 }
    return Unmanaged<BatchBox>.fromOpaque(ctx).takeUnretainedValue().tick(done, total)
}

let batchItemDoneTrampoline: cp_item_done_fn = { ctx, i, rc, err in
    guard let ctx else { return }
    Unmanaged<BatchBox>.fromOpaque(ctx).takeUnretainedValue().done(Int(i), rc, err.map { String(cString: $0) } ?? "")
}

struct DropFinished: Equatable { let files: Int; let at: Date }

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

/// One line of conform results, for the "Measured" list.
struct MeasuredRow: Identifiable {
    let id = UUID()
    let file: String
    let track: String
    let ms: String

    /// Parses "<file> ← <unit> take N: matches TRACK, latency A → B ms, …"
    init?(line: String) {
        guard let arrow = line.range(of: " ← ") else { return nil }
        file = String(line[..<arrow.lowerBound])
        let rest = line[arrow.upperBound...]
        if let m = rest.range(of: "matches ") {
            let after = rest[m.upperBound...]
            track = String(after.prefix { $0 != "," })
        } else { track = "—" }
        if let l = rest.range(of: "latency ") {
            let after = rest[l.upperBound...]
            let num = after.prefix { $0 == "." || $0 == "-" || $0.isNumber }
            ms = num.isEmpty ? "—" : String(num)
        } else if let u = rest.range(of: "used ") {
            ms = String(rest[u.upperBound...].prefix { $0 == "." || $0 == "-" || $0.isNumber })
        } else { ms = "—" }
    }
}

final class LogBox {
    let f: (String) -> Void
    init(_ f: @escaping (String) -> Void) { self.f = f }
}

let logTrampoline: @convention(c) (UnsafeMutableRawPointer?, UnsafePointer<CChar>?) -> Void = { ctx, line in
    guard let ctx, let line else { return }
    Unmanaged<LogBox>.fromOpaque(ctx).takeUnretainedValue().f(String(cString: line))
}

struct ConformSnapshot: Sendable {
    let mode: ConformMode
    let align: Bool
    let offsetMs: Double
    let replaceTrack: String
    let matchLevel: Bool
    let outRate: UInt32
    let bits: Int
    let dayCode: String
    var others: [String] = []
    var wavEdits: [WavEditRecord] = []
    var mono = false

    func withCOptions<R>(report: String, recorderDir: String, outDir: String, log: LogBox, _ body: (UnsafePointer<cp_conform_options>) -> R) -> R {
        var o = cp_conform_options()
        cp_conform_options_default(&o)
        // Other recorders' folders, as C strings for the length of the call.
        let cOthers = others.map { strdup($0) }
        defer { cOthers.forEach { free($0) } }
        let otherPtrs: [UnsafePointer<CChar>?] = cOthers.map { UnsafePointer($0) }
        switch mode {
        case .add: o.mode = CP_CONFORM_ADD_TRACKS
        case .txOnly: o.mode = CP_CONFORM_TX_ONLY
        case .replace: o.mode = CP_CONFORM_REPLACE_TRACK
        case .merge: o.mode = CP_CONFORM_MERGE_TX
        }
        o.auto_align = align ? 1 : 0
        o.offset_ms = offsetMs
        o.match_level = matchLevel ? 1 : 0
        o.out_rate = outRate
        o.bits = Int32(bits)
        o.log = logTrampoline
        o.log_ctx = Unmanaged.passUnretained(log).toOpaque()
        return report.withCString { rp in
            recorderDir.withCString { rd in
                outDir.withCString { od in
                    replaceTrack.withCString { rt in
                        dayCode.withCString { dc in
                            o.report_csv = report.isEmpty ? nil : rp
                            o.recorder_dir = recorderDir.isEmpty ? nil : rd
                            o.out_dir = od
                            o.replace_track = replaceTrack.isEmpty ? nil : rt
                            o.only_date = dayCode.isEmpty ? nil : dc
                            return otherPtrs.withUnsafeBufferPointer { ob in
                                o.other_dirs = ob.isEmpty ? nil : ob.baseAddress
                                o.other_labels = nil
                                o.nother = Int32(ob.count)
                                o.layout = Int32(mono ? CP_MONO.rawValue : CP_POLY.rawValue)
                                return WavEditRecord.withC(wavEdits) { we, n in
                                    o.wav_edits = we; o.nwav_edits = n
                                    return withUnsafePointer(to: &o) { body($0) }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

/// An edit of a WAV file, as Conform matches it (file name, size, time reference).
struct WavEditRecord: Sendable {
    let name: String
    let size: UInt64
    let tref: UInt64
    let edit: TakeEdit

    /// The records as a C array for the length of the call (n = count).
    static func withC<R>(_ recs: [WavEditRecord], _ body: (UnsafePointer<cp_wav_edit>?, Int32) -> R) -> R {
        if recs.isEmpty { return body(nil, 0) }
        let names = recs.map { strdup($0.name) }
        defer { names.forEach { free($0) } }
        var arr: [cp_wav_edit] = recs.enumerated().map { i, r in
            var w = cp_wav_edit()
            w.name = UnsafePointer(names[i]); w.size = r.size; w.tref = r.tref; w.e = r.edit.cEdit
            return w
        }
        return arr.withUnsafeMutableBufferPointer { b in body(UnsafePointer(b.baseAddress), Int32(b.count)) }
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
    let format: OutputFormat
    let bitrate: Int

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
        o.format = Int32(format.rawValue)
        o.bitrate_kbps = Int32(bitrate)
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


/// Dropouts found on one track of an imported file.
struct DropTrack: Hashable {
    let track: Int          // 1-based
    let count: Int
    let seconds: Double
    let at: [Double]        // where the first ones start, in seconds into the file
}

struct PlaybackError: Error {
    let message: String
    init(_ m: String) { message = m }
}

extension TakeRow {
    /// A track's name ("BOOM"), or "Track 2" if it has none.
    func trackLabel(_ n: Int) -> String {
        for part in trackNames.components(separatedBy: "  ") {
            let bits = part.split(separator: ":", maxSplits: 1)
            if bits.count == 2, Int(bits[0]) == n { return String(bits[1]) }
        }
        return "Track \(n)"
    }
}

extension Notification.Name {
    /// Posted with the volume's path just before Card Pull ejects it: let go of its files.
    static let cardPullWillEject = Notification.Name("CardPullWillEject")
}
