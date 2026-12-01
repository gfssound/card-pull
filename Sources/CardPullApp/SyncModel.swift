import Foundation
import AVFoundation
import CardPullCore

/// One recorder file / transmitter take pairing from a ConformReport.csv.
struct SyncRow: Identifiable, Hashable {
    let id: String
    let report: String        // path of the ConformReport.csv
    let recorderFile: String  // as listed in the report
    let recorderPath: String
    let outputPath: String
    let unit: String
    let take: Int
    let track: String
    let corr: Double
    let lat0: Double
    let lat1: Double
    let drift: Double
    let note: String
    let method: String        // "GCC-PHAT", "cross-correlation", "set by hand", or "" (older reports)

    var fileName: String { (recorderFile as NSString).lastPathComponent }

    /// "101D_T3_111226_RELIANT019.WAV" → "101D / 3"; "101_TR1_…" → "101 / R1".
    var label: String {
        let name = fileName
        let plain = (name as NSString).deletingPathExtension
        guard let r = name.range(of: "_T") else { return plain }
        let scene = String(name[..<r.lowerBound])
        let take = String(name[r.upperBound...].prefix { $0 != "_" })
        return scene.isEmpty || take.isEmpty ? plain : "\(scene) / \(take)"
    }
}

enum ConformReportReader {
    /// Split one CSV line, honouring quotes.
    static func fields(_ line: Substring) -> [String] {
        var out: [String] = []
        var cur = ""
        var inQuotes = false
        let chars = Array(line)
        var i = 0
        while i < chars.count {
            let c = chars[i]
            if inQuotes {
                if c == "\"" {
                    if i + 1 < chars.count && chars[i + 1] == "\"" { cur.append("\""); i += 1 } else { inQuotes = false }
                } else {
                    cur.append(c)
                }
            } else if c == "\"" {
                inQuotes = true
            } else if c == "," {
                out.append(cur); cur = ""
            } else {
                cur.append(c)
            }
            i += 1
        }
        out.append(cur)
        return out
    }

    /// Recorder files that were conformed, one row per transmitter take used.
    static func read(_ url: URL) -> [SyncRow] {
        guard let text = try? String(contentsOf: url, encoding: .utf8) else { return [] }
        let lines = text.split(whereSeparator: { $0.isNewline })
        guard let head = lines.first else { return [] }
        let h = fields(head)
        func col(_ name: String) -> Int? { h.firstIndex(of: name) }
        guard let cRec = col("RecorderFile"), let cOut = col("OutputFile"),
              let cUnit = col("Transmitter"), let cTake = col("TransmitterTake") else { return [] }
        let cTrack = col("MatchedTrack"), cCorr = col("Correlation"), cLat0 = col("LatencyStartMs"),
            cLat1 = col("LatencyEndMs"), cDrift = col("DriftPpm"), cNotes = col("Notes"), cPath = col("RecorderPath"),
            cMethod = col("Method")
        let dir = url.deletingLastPathComponent().path
        // Older reports have no RecorderPath: conform wrote <recorder folder>_Conformed.
        let fallbackDir = dir.hasSuffix("_Conformed") ? String(dir.dropLast("_Conformed".count)) : dir
        var rows: [SyncRow] = []
        for (i, line) in lines.dropFirst().enumerated() {
            let f = fields(line)
            func v(_ c: Int?) -> String {
                guard let c = c, c < f.count else { return "" }
                return f[c]
            }
            let rec = v(cRec), out = v(cOut), take = Int(v(cTake)) ?? 0, note = v(cNotes)
            guard !rec.isEmpty, !out.isEmpty, take > 0, note != "merged by timecode" else { continue }
            var recPath = v(cPath)
            if recPath.isEmpty { recPath = fallbackDir + "/" + rec }
            rows.append(SyncRow(id: url.path + "#\(i)", report: url.path, recorderFile: rec, recorderPath: recPath,
                                outputPath: dir + "/" + out, unit: v(cUnit), take: take, track: v(cTrack),
                                corr: Double(v(cCorr)) ?? 0, lat0: Double(v(cLat0)) ?? 0, lat1: Double(v(cLat1)) ?? 0,
                                drift: Double(v(cDrift)) ?? 0, note: note, method: v(cMethod)))
        }
        return rows
    }
}

/// Audio around one point of a recorder file, copied out of cp_sync_view.
struct SyncExcerpt {
    let rate: Double
    let onset: Double         // seconds into the recorder file (centre of the excerpts)
    let length: Double        // recorder file, seconds
    let overview: [Float]     // 400 peaks across the file, 0…1
    let rec: [Float]          // recorder track; index n/2 is the centre
    let conf: [Float]?        // transmitter track in the conformed file, same frames as rec
    let tx: [Float]?          // transmitter take at its stamped timecode; tx[i + txMargin] lines up with rec[i]
    let txMargin: Int
    let cc: [Float]?          // cross-correlation, lags -(count/2)…+(count/2) frames
    let peakMs: Double        // positive: the transmitter card is early

    var half: Int { rec.count / 2 }

    /// Transmitter samples lined up with rec, delayed by `shiftMs` (before conform) or the conformed track.
    func transmitter(before: Bool, shiftMs: Double) -> [Float]? {
        if !before { return conf }
        guard let tx = tx else { return nil }
        let shift = Int((shiftMs * rate / 1000).rounded())
        var out = [Float](repeating: 0, count: rec.count)
        for i in 0..<rec.count {
            let j = i + txMargin - shift
            if j >= 0 && j < tx.count { out[i] = tx[j] }
        }
        return out
    }
}

extension CardModel {
    /// Read the excerpt on a background thread. `card` must stay open until this returns.
    nonisolated static func loadSync(row: SyncRow, card: OpaquePointer?, center: Double) -> (SyncExcerpt?, String) {
        var v = cp_sync_view()
        var err = [CChar](repeating: 0, count: 256)
        let r = cp_sync_load(row.recorderPath, row.track, row.outputPath, "TX " + row.unit, card,
                             Int32(row.take), center, 2.0, &v, &err, 256)
        guard r == 0 else { return (nil, String(cString: err)) }
        defer { cp_sync_free(&v) }
        let n = Int(v.n)
        let m = Int(v.tx_margin)
        var rec: [Float] = []
        if let p = v.rec { rec = Array(UnsafeBufferPointer(start: p, count: n)) }
        var conf: [Float]? = nil
        if let p = v.conf { conf = Array(UnsafeBufferPointer(start: p, count: n)) }
        var tx: [Float]? = nil
        if let p = v.tx { tx = Array(UnsafeBufferPointer(start: p, count: n + 2 * m)) }
        var cc: [Float]? = nil
        if let p = v.cc { cc = Array(UnsafeBufferPointer(start: p, count: Int(v.ncc))) }
        let ov: [Float] = withUnsafeBytes(of: v.overview) { Array($0.bindMemory(to: Float.self)) }
        let ex = SyncExcerpt(rate: Double(v.rate), onset: v.onset_sec, length: v.length_sec, overview: ov,
                             rec: rec, conf: conf, tx: tx, txMargin: m, cc: cc, peakMs: v.peak_ms)
        return (ex, "")
    }
}

/// Plays a few seconds of the excerpt: one signal in both ears, or recorder left / transmitter right.
final class SyncPlayer {
    private let engine = AVAudioEngine()
    private let node = AVAudioPlayerNode()
    private var attached = false

    func play(left: [Float], right: [Float], rate: Double) {
        let n = min(left.count, right.count)
        guard n > 0, rate > 0,
              let fmt = AVAudioFormat(standardFormatWithSampleRate: rate, channels: 2),
              let buf = AVAudioPCMBuffer(pcmFormat: fmt, frameCapacity: AVAudioFrameCount(n)),
              let ch = buf.floatChannelData else { return }
        buf.frameLength = AVAudioFrameCount(n)
        let gl = Self.gain(left), gr = Self.gain(right)
        for i in 0..<n { ch[0][i] = left[i] * gl; ch[1][i] = right[i] * gr }
        node.stop()
        engine.stop()
        if !attached { engine.attach(node); attached = true }
        engine.connect(node, to: engine.mainMixerNode, format: fmt)
        do { try engine.start() } catch { return }
        node.scheduleBuffer(buf, at: nil, options: .interrupts, completionHandler: nil)
        node.play()
    }

    func stop() { node.stop() }

    /// Bring quiet excerpts up so the two sides are comparable; peaks at about -6 dBFS.
    private static func gain(_ v: [Float]) -> Float {
        var peak: Float = 0
        for x in v where abs(x) > peak { peak = abs(x) }
        return peak > 1e-6 ? min(0.5 / peak, 100) : 1
    }
}
