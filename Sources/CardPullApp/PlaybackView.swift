import SwiftUI
import AppKit
import AVFoundation
import UniformTypeIdentifiers
import CardPullCore

/// What's loaded in Playback.
struct PlayInfo {
    let path: String
    let rate: Int
    let channels: Int
    let frames: Int64
    let names: [String]
    let tcSamples: UInt64
    let fpsIndex: Int32           // -1: the file doesn't say
}

/// Plays a WAV with each track on its own player node, so tracks can be soloed and
/// muted instantly while it plays. Audio is read half a second at a time and queued
/// a couple of seconds ahead; all nodes start on the same host time, so they stay in sync.
@MainActor
final class PlaybackEngine: ObservableObject {
    @Published var key = ""                 // the take's id, or "file|<path>"
    @Published var info: PlayInfo? = nil
    @Published var status = ""
    @Published var playing = false
    @Published var position: Double = 0     // frames
    @Published var solo = Set<Int>()
    @Published var mute = Set<Int>()
    @Published var levels: [Float] = []     // 0...1 per track, for the meters
    @Published var peaks: [[Float]] = []    // the waveform: per track, 0...1 on a -60 dB…0 dB scale

    static let maxTracks = 32
    private let engine = AVAudioEngine()
    private var nodes: [AVAudioPlayerNode] = []
    private var nodeRate = 0
    private var reader: OpaquePointer? = nil
    private var startFrame: Int64 = 0
    private var nextFrame: Int64 = 0
    private var gen = 0
    private var blockPeaks: [Int64: [Float]] = [:]   // meters: per 1024-frame block, per track
    private var timer: Timer? = nil
    private(set) var loadGen = 0

    deinit { if let r = reader { cp_wav_reader_close(r) } }

    private var openPath = ""
    private var ejectObserver: NSObjectProtocol? = nil

    init() {
        // A card about to be ejected: let go of its file.
        ejectObserver = NotificationCenter.default.addObserver(forName: .cardPullWillEject, object: nil, queue: .main) { [weak self] n in
            guard let vol = n.object as? String else { return }
            MainActor.assumeIsolated { self?.release(onVolume: vol) }
        }
    }

    private func release(onVolume vol: String) {
        let root = vol.hasSuffix("/") ? vol : vol + "/"
        guard !openPath.isEmpty, openPath == vol || openPath.hasPrefix(root) else { return }
        stop(rewind: true)
        if let r = reader { cp_wav_reader_close(r); reader = nil }
        openPath = ""; key = ""; info = nil; levels = []; peaks = []
        status = "The card was ejected."
    }

    // MARK: loading

    func load(key: String, model: CardModel) async {
        stop(rewind: true)
        loadGen += 1
        let g = loadGen
        self.key = key
        info = nil; status = ""; solo = []; mute = []; levels = []; peaks = []
        var path = ""
        if key.hasPrefix("file|") {
            path = String(key.dropFirst(5))
        } else if let row = model.takes.first(where: { $0.id == key }) {
            if !row.isImported { status = "Preparing the take for playback…" }
            switch await model.playbackFile(for: row) {
            case .success(let p): path = p
            case .failure(let e): if g == loadGen { status = e.message }; return
            }
        } else {
            status = "That take is no longer loaded."; return
        }
        guard g == loadGen else { return }
        if let r = reader { cp_wav_reader_close(r); reader = nil }
        var w = cp_wav_info()
        var err = [CChar](repeating: 0, count: 256)
        guard let r = cp_wav_reader_open(path, &w, &err, 256) else {
            status = String(cString: err); return
        }
        reader = r
        openPath = path
        let nch = Int(w.channels)
        let names: [String] = withUnsafeBytes(of: &w.names) { raw in
            (0..<min(nch, Int(CP_MAX_TRACKS))).map { c in
                String(cString: raw.baseAddress!.advanced(by: c * 48).assumingMemoryBound(to: CChar.self))
            }
        }
        info = PlayInfo(path: path, rate: Int(w.rate), channels: nch, frames: Int64(w.frames), names: names,
                        tcSamples: w.tc_samples, fpsIndex: w.fps_index)
        status = ""
        position = 0
        levels = Array(repeating: 0, count: min(nch, Self.maxTracks))
        loadPeaks(path: path, channels: min(nch, Self.maxTracks), gen: g)
    }

    /// Works out the waveform in the background (the whole file is read once).
    private func loadPeaks(path: String, channels: Int, gen: Int) {
        let bins = 1200
        Task.detached(priority: .utility) { [weak self] in
            var raw = [Float](repeating: 0, count: bins * channels)
            var err = [CChar](repeating: 0, count: 256)
            guard cp_wav_peaks(path, Int32(bins), Int32(channels), &raw, nil, nil, &err, 256) == 0 else { return }
            let tracks: [[Float]] = (0..<channels).map { c in
                raw[(c * bins)..<((c + 1) * bins)].map { v in v > 0.001 ? min(1, (20 * log10(v) + 60) / 60) : 0 }
            }
            await MainActor.run {
                guard let self = self, gen == self.loadGen else { return }
                self.peaks = tracks
            }
        }
    }

    func name(_ c: Int, row: TakeRow?) -> String {
        if let i = info, c < i.names.count, !i.names[c].isEmpty { return i.names[c] }
        if let r = row { return r.trackLabel(c + 1) }
        return "Track \(c + 1)"
    }

    // MARK: transport

    func toggle() { playing ? pause() : play() }

    func play() {
        guard let i = info, reader != nil, i.rate > 0 else { return }
        setUpNodes(channels: min(i.channels, Self.maxTracks), rate: i.rate)
        if position >= Double(i.frames - 1) { position = 0 }
        gen += 1
        let g = gen
        startFrame = Int64(position)
        nextFrame = startFrame
        blockPeaks = [:]
        for _ in 0..<5 { scheduleNext(g) }
        applyGains()
        let start = AVAudioTime(hostTime: mach_absolute_time() + AVAudioTime.hostTime(forSeconds: 0.1))
        for n in nodes { n.play(at: start) }
        playing = true
        timer?.invalidate()
        timer = Timer.scheduledTimer(withTimeInterval: 1.0 / 20, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.tick() }
        }
    }

    func pause() {
        position = currentFrame()
        stopNodes()
    }

    func stop(rewind: Bool) {
        stopNodes()
        if rewind { position = 0 }
    }

    func seek(seconds: Double) {
        guard let i = info else { return }
        let was = playing
        stopNodes()
        position = max(0, min(Double(i.frames - 1), seconds * Double(i.rate)))
        if was { play() }
    }

    func toggleSolo(_ c: Int) { if solo.contains(c) { solo.remove(c) } else { solo.insert(c) }; applyGains() }
    func toggleMute(_ c: Int) { if mute.contains(c) { mute.remove(c) } else { mute.insert(c) }; applyGains() }
    func resetTracks() { solo = []; mute = []; applyGains() }
    func audible(_ c: Int) -> Bool { !mute.contains(c) && (solo.isEmpty || solo.contains(c)) }

    /// Timecode at a frame of the file.
    func timecode(atFrame f: Double) -> String {
        guard let i = info, i.fpsIndex >= 0, i.rate > 0 else { return "" }
        let pull = (i.fpsIndex == 0 || i.fpsIndex == 3) ? 1.001 : 1.0
        let day = UInt64(i.rate) * 86400
        var tc = [CChar](repeating: 0, count: 16)
        cp_timecode_string(&tc, (i.tcSamples + UInt64(max(0, f) / pull)) % day, UInt32(i.rate), i.fpsIndex, 58)
        return String(cString: tc)
    }

    // MARK: engine

    private func setUpNodes(channels: Int, rate: Int) {
        if nodes.count == channels && nodeRate == rate && engine.isRunning { return }
        engine.stop()
        for n in nodes { engine.detach(n) }
        nodes = []
        guard let fmt = AVAudioFormat(standardFormatWithSampleRate: Double(rate), channels: 1) else { return }
        for _ in 0..<channels {
            let n = AVAudioPlayerNode()
            engine.attach(n)
            engine.connect(n, to: engine.mainMixerNode, format: fmt)   // mono: heard in both ears
            nodes.append(n)
        }
        nodeRate = rate
        engine.prepare()
        do { try engine.start() } catch { status = "Couldn't start audio: \(error.localizedDescription)" }
    }

    private func applyGains() {
        let n = max(1, (0..<nodes.count).filter { audible($0) }.count)
        let g = Float(1 / Double(n).squareRoot())
        for (c, node) in nodes.enumerated() { node.volume = audible(c) ? g : 0 }
    }

    private func stopNodes() {
        gen += 1
        timer?.invalidate(); timer = nil
        for n in nodes { n.stop() }
        playing = false
        levels = levels.map { _ in 0 }
    }

    /// Reads the next half second and queues it on every node.
    private func scheduleNext(_ g: Int) {
        guard g == gen, let i = info, let r = reader, nextFrame < i.frames,
              let fmt = AVAudioFormat(standardFormatWithSampleRate: Double(i.rate), channels: 1) else { return }
        let n = Int(min(Int64(i.rate / 2), i.frames - nextFrame))
        let ch = i.channels
        var inter = [Float](repeating: 0, count: n * ch)
        guard cp_wav_reader_read(r, UInt64(nextFrame), n, &inter) >= 0 else { status = "Couldn't read the file."; return }
        let used = min(ch, nodes.count)
        // Peaks for the meters, per 1024-frame block.
        var b = 0
        while b < n {
            let e = min(n, b + 1024)
            var pk = [Float](repeating: 0, count: used)
            for k in b..<e { for c in 0..<used { pk[c] = max(pk[c], abs(inter[k * ch + c])) } }
            blockPeaks[(nextFrame + Int64(b)) / 1024] = pk
            b = e
        }
        for c in 0..<used {
            guard let buf = AVAudioPCMBuffer(pcmFormat: fmt, frameCapacity: AVAudioFrameCount(n)), let d = buf.floatChannelData else { continue }
            buf.frameLength = AVAudioFrameCount(n)
            for k in 0..<n { d[0][k] = inter[k * ch + c] }
            if c == 0 {
                nodes[c].scheduleBuffer(buf) { [weak self] in
                    Task { @MainActor in self?.scheduleNext(g) }
                }
            } else {
                nodes[c].scheduleBuffer(buf, completionHandler: nil)
            }
        }
        nextFrame += Int64(n)
    }

    private func currentFrame() -> Double {
        guard playing, let n = nodes.first, let nt = n.lastRenderTime, let pt = n.playerTime(forNodeTime: nt) else { return position }
        return Double(startFrame) + Double(max(0, pt.sampleTime))
    }

    private func tick() {
        guard playing, let i = info else { return }
        let f = currentFrame()
        position = f
        if f >= Double(i.frames) { stop(rewind: false); position = Double(i.frames); return }
        let pk = blockPeaks[Int64(f) / 1024] ?? []
        levels = (0..<levels.count).map { c in
            let v = c < pk.count ? pk[c] : 0
            return v > 0 ? Float(max(0, (20 * log10(Double(v)) + 60) / 60)) : 0
        }
        // Forget blocks already played.
        let done = Int64(f) / 1024 - 8
        if done > 0 { blockPeaks = blockPeaks.filter { $0.key >= done } }
    }
}

/// The Playback tab: the takes shown in Files (plus any WAV opened) on the left,
/// the transport and a strip per track on the right.
struct PlaybackView: View {
    @EnvironmentObject var model: CardModel
    @ObservedObject var player: PlaybackEngine
    @Environment(\.theme) var t
    let rows: [TakeRow]
    let groupTitle: String
    @State private var dragging = false
    @State private var dragValue: Double = 0

    private var row: TakeRow? { model.takes.first { $0.id == player.key } }

    var body: some View {
        HStack(spacing: 0) {
            fileList.frame(width: 240).background(t.side)
            Rectangle().fill(t.barLine).frame(width: 1)
            detail.frame(maxWidth: .infinity, maxHeight: .infinity)
        }
    }

    private var fileList: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(rows.isEmpty ? "FILES" : "FILES · \(groupTitle)")
                .font(.system(size: 11, weight: .semibold)).tracking(0.6).foregroundColor(t.sub).lineLimit(1)
                .padding(.horizontal, 18).padding(.top, 14).padding(.bottom, 8)
            ScrollView {
                LazyVStack(spacing: 2) {
                    if player.key.hasPrefix("file|") {
                        listButton(key: player.key, badge: Badge(isTX: false, imported: true),
                                   name: URL(fileURLWithPath: String(player.key.dropFirst(5))).lastPathComponent, tc: "", warn: false)
                    }
                    ForEach(rows) { r in
                        listButton(key: r.id, badge: Badge(isTX: r.isTX, imported: r.isImported), name: Self.title(r), tc: r.timecode,
                                   warn: !(model.drops[r.filePath] ?? []).isEmpty && r.isImported)
                    }
                }
                .padding(.horizontal, 10)
            }
            VStack(alignment: .leading, spacing: 8) {
                Button("Open File…") { openFile() }.buttonStyle(ThemedButtonStyle(height: 30))
                Text("The takes shown in Files, plus any WAV you open.").font(.system(size: 12)).foregroundColor(t.sub)
            }
            .padding(.horizontal, 18).padding(.vertical, 12)
        }
    }

    static func title(_ r: TakeRow) -> String {
        if r.isTX { return "\(r.unit) / \(r.slot)" }
        if !r.scene.isEmpty || !r.take.isEmpty { return "\(r.scene.isEmpty ? "—" : r.scene) / \(r.take.isEmpty ? "—" : r.take)" }
        return "\(r.folder) / \(r.slot)"
    }

    private func listButton(key: String, badge: Badge, name: String, tc: String, warn: Bool) -> some View {
        let on = player.key == key
        return Button { Task { await player.load(key: key, model: model) } } label: {
            HStack(spacing: 6) {
                badge
                Text(name).lineLimit(1).foregroundColor(on ? .white : t.text)
                if warn { Image(systemName: "exclamationmark.triangle.fill").foregroundColor(.red).font(.system(size: 10)) }
                Spacer(minLength: 4)
                Text(tc).font(.system(size: 11, design: .monospaced)).foregroundColor(on ? .white : t.sub)
            }
            .font(.system(size: 13))
            .padding(.horizontal, 8).frame(height: 30)
            .background(RoundedRectangle(cornerRadius: 7).fill(on ? t.accent : Color.clear))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
    }

    @ViewBuilder private var detail: some View {
        if player.key.isEmpty {
            empty("Choose a file to play", "Solo or mute any of its tracks while it plays.")
        } else if let i = player.info {
            loaded(i)
        } else {
            empty(player.status.isEmpty ? "Loading…" : player.status, "")
        }
    }

    private func empty(_ a: String, _ b: String) -> some View {
        VStack(spacing: 6) {
            Text(a).font(.system(size: 14, weight: .semibold))
            if !b.isEmpty { Text(b).font(.system(size: 12)).foregroundColor(t.sub) }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }

    private func loaded(_ i: PlayInfo) -> some View {
        let secs = Double(i.frames) / Double(max(i.rate, 1))
        let pos = dragging ? dragValue : player.position / Double(max(i.rate, 1))
        return ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                VStack(alignment: .leading, spacing: 3) {
                    Text(row.map(Self.title) ?? URL(fileURLWithPath: i.path).lastPathComponent).font(.system(size: 18, weight: .semibold))
                    Text([player.timecode(atFrame: 0), Self.time(secs), "\(i.channels) track\(i.channels == 1 ? "" : "s")",
                          String(format: i.rate % 1000 == 0 ? "%.0f kHz" : "%.3f kHz", Double(i.rate) / 1000), i.path]
                            .filter { !$0.isEmpty }.joined(separator: " · "))
                        .font(.system(size: 12)).foregroundColor(t.sub).lineLimit(1).truncationMode(.middle)
                }
                HStack(spacing: 10) {
                    Button(player.playing ? "Pause" : "Play") { player.toggle() }
                        .buttonStyle(ThemedButtonStyle(prominent: true))
                        .keyboardShortcut(.space, modifiers: [])
                        .frame(width: 92)
                    Button("Stop") { player.stop(rewind: true) }.buttonStyle(ThemedButtonStyle())
                    Slider(value: Binding(get: { pos }, set: { dragValue = $0 }), in: 0...max(secs, 0.01),
                           onEditingChanged: { editing in
                               if editing { dragValue = pos; dragging = true } else { dragging = false; player.seek(seconds: dragValue) }
                           })
                    Text(player.timecode(atFrame: pos * Double(i.rate))).font(.system(size: 13, design: .monospaced)).frame(minWidth: 92, alignment: .leading)
                    Text("\(Self.time(pos)) / \(Self.time(secs))").font(.system(size: 12, design: .monospaced)).foregroundColor(t.sub)
                }
                HStack {
                    Text("Tracks").font(.system(size: 13, weight: .semibold))
                    Spacer()
                    Text("S solos a track, M mutes it. Several tracks can be soloed.").font(.system(size: 12)).foregroundColor(t.sub)
                    Button("Reset") { player.resetTracks() }.buttonStyle(ThemedButtonStyle(height: 28, small: true))
                }
                VStack(spacing: 0) {
                    ForEach(0..<min(i.channels, PlaybackEngine.maxTracks), id: \.self) { c in trackRow(c) }
                }
                .overlay(alignment: .bottom) { Rectangle().fill(t.rowLine).frame(height: 1) }
                if i.channels > PlaybackEngine.maxTracks {
                    Text("Only the first \(PlaybackEngine.maxTracks) tracks can be played.").font(.system(size: 12)).foregroundColor(t.sub)
                }
            }
            .padding(.horizontal, 20).padding(.vertical, 16)
        }
    }

    private func trackRow(_ c: Int) -> some View {
        let on = player.audible(c)
        let d = row.flatMap { r in r.isImported ? model.drops[r.filePath]?.first { $0.track == c + 1 } : nil }
        let level = c < player.levels.count ? CGFloat(player.levels[c]) : 0
        return HStack(spacing: 10) {
            Text("\(c + 1)").font(.system(size: 12, design: .monospaced)).foregroundColor(t.sub).frame(width: 24, alignment: .leading)
            VStack(alignment: .leading, spacing: 2) {
                Text(player.name(c, row: row)).foregroundColor(on ? t.text : t.sub).lineLimit(1)
                if let d = d {
                    HStack(spacing: 4) {
                        Text("⚠ \(d.count) dropout\(d.count == 1 ? "" : "s"):").foregroundColor(.red)
                        ForEach(Array(d.at.prefix(6).enumerated()), id: \.offset) { _, sec in
                            Button(Self.time(sec)) { player.seek(seconds: max(0, sec - 1)) }
                                .buttonStyle(.plain).foregroundColor(.red).underline()
                        }
                        if d.count > 6 { Text("…").foregroundColor(.red) }
                    }
                    .font(.system(size: 12))
                }
            }
            .frame(width: 170, alignment: .leading)
            waveLane(c, on: on, drops: d)
            GeometryReader { g in
                ZStack(alignment: .leading) {
                    RoundedRectangle(cornerRadius: 4).fill(t.field)
                    RoundedRectangle(cornerRadius: 4).fill(on ? t.ok : t.sub).frame(width: g.size.width * min(1, level))
                }
            }
            .frame(width: 56, height: 8)
            soloMute("S", active: player.solo.contains(c), color: Color(red: 0.85, green: 0.64, blue: 0)) { player.toggleSolo(c) }
            soloMute("M", active: player.mute.contains(c), color: t.accent) { player.toggleMute(c) }
        }
        .font(.system(size: 13))
        .padding(.horizontal, 10).padding(.vertical, 7)
        .overlay(alignment: .top) { Rectangle().fill(t.rowLine).frame(height: 1) }
    }

    /// One track's waveform across the whole file, with its dropouts in red and the playhead.
    /// Click to play from there.
    private func waveLane(_ c: Int, on: Bool, drops: DropTrack?) -> some View {
        let pk = c < player.peaks.count ? player.peaks[c] : []
        let frames = Double(max(player.info?.frames ?? 1, 1))
        let rate = Double(max(player.info?.rate ?? 48000, 1))
        let frac = CGFloat(min(1, max(0, player.position / frames)))
        let ink = on ? t.text.opacity(0.75) : t.sub.opacity(0.35)
        return GeometryReader { g in
            ZStack(alignment: .leading) {
                RoundedRectangle(cornerRadius: 6).fill(t.field)
                Canvas { ctx, size in
                    let w = Int(size.width), h = size.height
                    if pk.isEmpty {
                        ctx.fill(Path(CGRect(x: 0, y: h / 2 - 0.5, width: size.width, height: 1)), with: .color(t.sub.opacity(0.5)))
                    } else {
                        var path = Path()
                        let nb = pk.count
                        for x in 0..<max(w, 1) {
                            let a = x * nb / max(w, 1), b = max(a + 1, (x + 1) * nb / max(w, 1))
                            var m: Float = 0
                            for k in a..<min(b, nb) { m = max(m, pk[k]) }
                            let y = max(0.5, CGFloat(m) * (h / 2 - 2))
                            path.addRect(CGRect(x: CGFloat(x), y: h / 2 - y, width: 1, height: y * 2))
                        }
                        ctx.fill(path, with: .color(ink))
                    }
                    if let d = drops {
                        for sec in d.at {
                            let x = CGFloat(sec * rate / frames) * size.width
                            ctx.fill(Path(CGRect(x: x - 1, y: 0, width: 3, height: h)), with: .color(Color(red: 1, green: 0.3, blue: 0.3)))
                        }
                    }
                }
                Rectangle().fill(Color.white).frame(width: 2).offset(x: g.size.width * frac - 1)
            }
            .clipShape(RoundedRectangle(cornerRadius: 6))
            .overlay(RoundedRectangle(cornerRadius: 6).stroke(t.line))
            .contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 0).onEnded { v in
                player.seek(seconds: Double(max(0, min(1, v.location.x / max(g.size.width, 1)))) * frames / rate)
            })
            .help("Click to play from here")
        }
        .frame(height: 40)
    }

    private func soloMute(_ label: String, active: Bool, color: Color, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(label).font(.system(size: 12, weight: .semibold))
                .foregroundColor(active ? (label == "S" ? .black : .white) : t.sub)
                .frame(width: 32, height: 26)
                .background(RoundedRectangle(cornerRadius: 6).fill(active ? color : t.button))
                .overlay(RoundedRectangle(cornerRadius: 6).stroke(active ? color : t.buttonLine))
        }
        .buttonStyle(.plain)
        .help(label == "S" ? "Solo" : "Mute")
    }

    static func time(_ sec: Double) -> String {
        let s = max(0, sec)
        let m = Int(s) / 60
        let rest = s - Double(m * 60)
        let r = String(format: "%04.1f", rest)
        return m >= 60 ? String(format: "%d:%02d:", m / 60, m % 60) + r : "\(m):" + r
    }

    private func openFile() {
        let p = NSOpenPanel()
        p.canChooseFiles = true
        p.canChooseDirectories = false
        p.allowedContentTypes = [.wav]
        p.prompt = "Open"
        if p.runModal() == .OK, let u = p.url { Task { await player.load(key: "file|" + u.path, model: model) } }
    }
}

/// The RF dropout check's findings for the imported files.
struct DropReportView: View {
    @EnvironmentObject var model: CardModel
    @Environment(\.theme) var t
    @Environment(\.dismiss) private var dismiss
    let play: (TakeRow.ID, Double) -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text("RF Dropout Check").font(.system(size: 14, weight: .semibold)).padding(16)
            ScrollView {
                VStack(alignment: .leading, spacing: 12) {
                    if model.dropRows.isEmpty { Text("No dropouts found in the imported files.") }
                    ForEach(model.dropRows) { r in fileBlock(r) }
                    if !model.dropChecking.isEmpty {
                        Text("Still checking \(model.dropChecking.count) file\(model.dropChecking.count == 1 ? "" : "s")…").foregroundColor(t.sub)
                    }
                    Text("A dropout is a stretch where a track's audio stops dead (usually digital silence) in the middle of sound. Click a time to hear it in Playback.")
                        .font(.system(size: 12)).foregroundColor(t.sub)
                }
                .font(.system(size: 13))
                .padding(.horizontal, 16)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            Rectangle().fill(t.line).frame(height: 1)
            HStack {
                if !model.dropRows.isEmpty {
                    Button("Select These Files") { model.selectDropoutFiles(); dismiss() }.buttonStyle(ThemedButtonStyle())
                }
                Spacer()
                Button("Done") { dismiss() }.buttonStyle(ThemedButtonStyle(prominent: true)).keyboardShortcut(.defaultAction)
            }
                .padding(12)
        }
        .frame(width: 600, height: 460)
        .background(t.panel)
        .foregroundColor(t.text)
    }

    private func fileBlock(_ r: TakeRow) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack(spacing: 6) {
                Text(URL(fileURLWithPath: r.filePath).lastPathComponent).fontWeight(.semibold)
                Text([r.scene, r.take].filter { !$0.isEmpty }.joined(separator: " / ") + " · " + r.timecode).foregroundColor(t.sub).font(.system(size: 12))
            }
            ForEach(model.drops[r.filePath] ?? [], id: \.self) { d in
                VStack(alignment: .leading, spacing: 3) {
                    HStack(spacing: 4) {
                        Text("• \(r.trackLabel(d.track)) (track \(d.track)): \(d.count) dropout\(d.count == 1 ? "" : "s"), \(Int((d.seconds * 1000).rounded())) ms in all, at")
                        ForEach(Array(d.at.prefix(5).enumerated()), id: \.offset) { _, sec in
                            Button(PlaybackView.time(sec)) { dismiss(); play(r.id, sec) }
                                .buttonStyle(.plain).foregroundColor(.red).underline()
                        }
                        if d.count > 5 { Text("…") }
                    }
                    Text(r.coverage.isEmpty
                         ? "Import the transmitter card for this track: no transmitter audio is loaded for this time."
                         : "Replace from \(r.coverage): Conform → Replace a Track (Matching Track).")
                        .foregroundColor(t.sub).padding(.leading, 10)
                }
            }
        }
    }
}
