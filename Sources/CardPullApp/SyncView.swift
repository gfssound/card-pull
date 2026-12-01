import SwiftUI
import AppKit
import UniformTypeIdentifiers

/// Sync tab: compare conformed recorder files with the transmitter take, before and after conform.
struct SyncView: View {
    @EnvironmentObject var model: CardModel
    @Environment(\.theme) var t
    @State private var selected: String? = nil
    @State private var centerSec: Double = -1          // -1 = loudest onset
    @State private var excerpt: SyncExcerpt? = nil
    @State private var loadedID = ""
    @State private var loadError = ""
    @State private var loading = false
    @State private var before = true
    @State private var stacked = false
    @State private var zoomMs: Double = 75
    @State private var nudgeMs: Double = 0
    @State private var dragFrom: Double? = nil         // shift when a drag on the waveform began
    @State private var cursorPushed = false
    @State private var player = SyncPlayer()

    private struct LoadKey: Equatable { let id: String; let center: Double; let busy: Bool; let cards: Int }

    private var row: SyncRow? {
        model.syncRows.first { $0.id == selected } ?? model.syncRows.first
    }

    var body: some View {
        HStack(spacing: 0) {
            fileList.frame(width: 240).background(t.side)
            Rectangle().fill(t.barLine).frame(width: 1)
            detail.frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .task(id: LoadKey(id: row?.id ?? "", center: centerSec, busy: model.isConverting, cards: model.cards.count)) {
            await load()
        }
    }

    // MARK: list

    private var fileList: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack {
                Text("CONFORMED FILES").font(.system(size: 11, weight: .semibold)).tracking(0.6)
                Spacer()
                Text("Latency").font(.system(size: 11, weight: .medium))
            }
            .foregroundColor(t.sub)
            .padding(.horizontal, 18).padding(.top, 14).padding(.bottom, 8)
            ScrollView {
                LazyVStack(spacing: 2) {
                    ForEach(model.syncRows) { r in listRow(r) }
                }
                .padding(.horizontal, 10)
            }
            VStack(alignment: .leading, spacing: 8) {
                Button("Open Conform Report…") { openReport() }.buttonStyle(ThemedButtonStyle(height: 30))
                Text(model.syncRows.isEmpty ? "Conform files, or open a ConformReport.csv from an earlier run."
                                            : "From \(reportFolders)")
                    .font(.system(size: 12)).foregroundColor(t.sub).lineLimit(3)
            }
            .padding(.horizontal, 18).padding(.vertical, 12)
        }
    }

    private var reportFolders: String {
        var seen: [String] = []
        for r in model.syncRows {
            let f = URL(fileURLWithPath: r.report).deletingLastPathComponent().lastPathComponent
            if !seen.contains(f) { seen.append(f) }
        }
        return seen.joined(separator: ", ")
    }

    private func listRow(_ r: SyncRow) -> some View {
        let on = r.id == row?.id
        return Button {
            if selected != r.id { selected = r.id; centerSec = -1; nudgeMs = 0; player.stop() }
        } label: {
            HStack(spacing: 8) {
                VStack(alignment: .leading, spacing: 2) {
                    Text(r.label).font(.system(size: 13, weight: .semibold)).lineLimit(1)
                    Text("\(r.unit) take \(r.take) · \(r.track.isEmpty ? "no match" : r.track)")
                        .font(.system(size: 11)).foregroundColor(t.sub).lineLimit(1)
                }
                Spacer(minLength: 4)
                Text(String(format: "%.1f ms", r.lat0)).font(.system(size: 12, design: .monospaced))
            }
            .padding(.horizontal, 10).padding(.vertical, 8)
            .background(RoundedRectangle(cornerRadius: 7).fill(on ? t.sel : Color.clear))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .foregroundColor(t.text)
        .help(r.recorderPath)
    }

    private func openReport() {
        let p = NSOpenPanel()
        p.canChooseFiles = true
        p.canChooseDirectories = false
        p.allowedContentTypes = [.commaSeparatedText]
        p.message = "Choose a ConformReport.csv"
        if p.runModal() == .OK, let u = p.url { model.addSyncReport(u) }
    }

    // MARK: loading

    @MainActor private func load() async {
        guard let r = row else { excerpt = nil; loadedID = ""; return }
        if model.isConverting {
            loadError = "Card Pull is busy; the waveforms load when the current job finishes."
            return
        }
        loading = true
        let card = model.transmitterCards.first { $0.label == r.unit }
        let handle = card?.handle
        let center = centerSec
        let result = await Task.detached(priority: .userInitiated) {
            CardModel.loadSync(row: r, card: handle, center: center)
        }.value
        withExtendedLifetime(card) {}
        excerpt = result.0
        loadedID = r.id
        loadError = result.1
        if result.0 != nil && card == nil { loadError = "Load the \(r.unit) card to compare before conform." }
        loading = false
    }

    // MARK: detail

    @ViewBuilder private var detail: some View {
        if let r = row {
            ScrollView {
                VStack(alignment: .leading, spacing: 14) {
                    HStack(alignment: .firstTextBaseline, spacing: 12) {
                        Text(r.label).font(.system(size: 20, weight: .bold)).lineLimit(1)
                        Text(subtitle(r)).font(.system(size: 13)).foregroundColor(t.sub).lineLimit(1)
                        Spacer()
                        if loading { ProgressView().controlSize(.small) }
                    }
                    stats(r)
                    if let ex = excerpt, loadedID == r.id {
                        overview(ex, r)
                        controls(ex)
                        waves(ex, r)
                        if before && ex.tx != nil { nudgeRow(r) }
                        bottom(ex, r)
                    }
                    if !loadError.isEmpty {
                        Text(loadError).font(.system(size: 12)).foregroundColor(t.sub)
                    }
                }
                .padding(.horizontal, 20).padding(.top, 16).padding(.bottom, 18)
            }
        } else {
            VStack(spacing: 10) {
                Image(systemName: "waveform").font(.system(size: 34)).foregroundColor(t.sub)
                Text("Nothing to compare yet").font(.system(size: 15, weight: .semibold))
                Text("Conformed files show up here, or open a ConformReport.csv.").font(.system(size: 13)).foregroundColor(t.sub)
                Button("Open Conform Report…") { openReport() }.buttonStyle(ThemedButtonStyle())
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
    }

    private func subtitle(_ r: SyncRow) -> String {
        guard let ex = excerpt, loadedID == r.id else { return r.fileName }
        return "\(r.fileName) · \(Self.mmss(ex.length))"
    }

    private static func mmss(_ s: Double) -> String {
        let m = Int(s) / 60
        return String(format: "%d:%04.1f", m, s - Double(m * 60))
    }

    private static func signedMs(_ v: Double) -> String {
        (v >= 0 ? "+" : "−") + String(format: "%.2f ms", abs(v))
    }

    private func stats(_ r: SyncRow) -> some View {
        let items: [(String, String)] = [
            ("Transmitter", "\(r.unit) take \(r.take)"),
            ("Matched track", r.track.isEmpty ? "—" : r.track),
            ("Latency (start → end)", String(format: "%.2f → %.2f ms", r.lat0, r.lat1)),
            ("Transmitter clock", (r.drift >= 0 ? "+" : "−") + String(format: "%.2f ppm", abs(r.drift))),
            ("Correlation", String(format: "%.3f", r.corr)),
        ] + (r.method.isEmpty ? [] : [("Measured by", r.method == "cross-correlation" ? "Cross-corr." : r.method.prefix(1).uppercased() + r.method.dropFirst())])
        return HStack(spacing: 10) {
            ForEach(items.indices, id: \.self) { i in
                VStack(alignment: .leading, spacing: 4) {
                    Text(items[i].0).font(.system(size: 11)).foregroundColor(t.sub).lineLimit(1)
                    Text(items[i].1).font(.system(size: 14, weight: .medium, design: .monospaced)).lineLimit(1)
                }
                .padding(.horizontal, 12).padding(.vertical, 10)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(RoundedRectangle(cornerRadius: 8).fill(t.panel))
                .overlay(RoundedRectangle(cornerRadius: 8).stroke(t.line))
            }
        }
    }

    private func overview(_ ex: SyncExcerpt, _ r: SyncRow) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack {
                Text("Whole file · \(r.track)  —  click to look somewhere else")
                Spacer()
                Text(centerSec < 0 ? "Loudest onset at \(Self.mmss(ex.onset))" : "At \(Self.mmss(ex.onset))")
                if centerSec >= 0 {
                    Button("Loudest Onset") { centerSec = -1 }.buttonStyle(.plain).foregroundColor(t.accent)
                }
            }
            .font(.system(size: 12)).foregroundColor(t.sub)
            GeometryReader { g in
                let recColor = t.recFg, accent = t.accent
                Canvas { ctx, size in
                    let n = ex.overview.count
                    guard n > 0 else { return }
                    var p = Path()
                    let mid = size.height / 2
                    for i in 0..<n {
                        let x = (CGFloat(i) + 0.5) / CGFloat(n) * size.width
                        let h = CGFloat(ex.overview[i]) * (mid - 2)
                        p.move(to: CGPoint(x: x, y: mid - h)); p.addLine(to: CGPoint(x: x, y: mid + h))
                    }
                    ctx.stroke(p, with: .color(recColor.opacity(0.7)), lineWidth: max(1, size.width / CGFloat(n) * 0.8))
                    let mx = ex.length > 0 ? CGFloat(ex.onset / ex.length) * size.width : 0
                    ctx.fill(Path(CGRect(x: mx - 2, y: 0, width: 4, height: size.height)), with: .color(accent))
                }
                .contentShape(Rectangle())
                .onTapGesture { loc in
                    guard g.size.width > 0 else { return }
                    centerSec = max(0, min(ex.length, Double(loc.x / g.size.width) * ex.length))
                    player.stop()
                }
            }
            .frame(height: 44)
            .background(RoundedRectangle(cornerRadius: 6).fill(t.panel))
            .overlay(RoundedRectangle(cornerRadius: 6).stroke(t.line))
        }
    }

    private func controls(_ ex: SyncExcerpt) -> some View {
        HStack(spacing: 10) {
            SegControl(items: [(true, "Before conform"), (false, "After conform")], selection: $before).frame(width: 250)
            SegControl(items: [(false, "Overlay"), (true, "Stacked")], selection: $stacked).frame(width: 160)
            SegControl(items: [(10.0, "±10 ms"), (25.0, "±25 ms"), (75.0, "±75 ms")], selection: $zoomMs).frame(width: 220)
            Spacer()
            let txv = ex.transmitter(before: before, shiftMs: nudgeMs)
            Button("▶ Recorder") { player.play(left: ex.rec, right: ex.rec, rate: ex.rate) }
                .buttonStyle(ThemedButtonStyle(height: 30))
            Button("▶ Transmitter") { if let v = txv { player.play(left: v, right: v, rate: ex.rate) } }
                .buttonStyle(ThemedButtonStyle(height: 30)).disabled(txv == nil)
            Button("▶ Both") { if let v = txv { player.play(left: ex.rec, right: v, rate: ex.rate) } }
                .buttonStyle(ThemedButtonStyle(height: 30)).disabled(txv == nil)
                .help("Recorder in the left ear, transmitter in the right")
        }
    }

    private func waves(_ ex: SyncExcerpt, _ r: SyncRow) -> some View {
        let txv = ex.transmitter(before: before, shiftMs: before ? nudgeMs : 0)
        let txColor = before ? t.text : t.accent
        let recColor = t.recFg, line = t.line, sub = t.sub
        let z = zoomMs, isStacked = stacked
        let txLabel = before ? "\(r.unit) card at its stamped timecode" + (nudgeMs != 0 ? ", shifted \(Self.signedMs(nudgeMs))" : "")
                             : "TX \(r.unit) track in the conformed file"
        return VStack(alignment: .leading, spacing: 6) {
            HStack(spacing: 16) {
                legend(recColor, "Recorder · \(r.track)")
                legend(txColor, txv == nil ? (before ? "Load the \(r.unit) card to see it before conform" : "No transmitter track in the conformed file") : txLabel)
                Spacer()
                Text("±\(Int(z)) ms around \(centerSec < 0 ? "the loudest onset" : "the chosen point")")
            }
            .font(.system(size: 12)).foregroundColor(t.sub)
            Canvas { ctx, size in
                let frames = z * ex.rate / 1000
                let x0 = Double(ex.half) - frames
                func wave(_ v: [Float], midY: CGFloat, amp: CGFloat) -> Path {
                    var p = Path()
                    let lo = max(0, Int(floor(x0))), hi = min(v.count - 1, Int(ceil(x0 + 2 * frames)))
                    guard hi > lo else { return p }
                    var peak: Float = 0
                    for i in lo...hi where abs(v[i]) > peak { peak = abs(v[i]) }
                    let k = peak > 1e-9 ? 1 / peak : 1
                    let sx = size.width / CGFloat(2 * frames)
                    for i in lo...hi {
                        let pt = CGPoint(x: CGFloat(Double(i) - x0) * sx, y: midY - CGFloat(v[i] * k) * amp)
                        if i == lo { p.move(to: pt) } else { p.addLine(to: pt) }
                    }
                    return p
                }
                // grid
                let step: Double = z <= 10 ? 5 : (z <= 25 ? 10 : 25)
                var grid = Path()
                var tick = -floor(z / step) * step
                while tick <= z {
                    let x = CGFloat((tick + z) / (2 * z)) * size.width
                    grid.move(to: CGPoint(x: x, y: 0)); grid.addLine(to: CGPoint(x: x, y: size.height - 16))
                    ctx.draw(Text((tick > 0 ? "+" : "") + "\(Int(tick)) ms").font(.system(size: 10, design: .monospaced)).foregroundColor(sub),
                             at: CGPoint(x: x, y: size.height - 2), anchor: .bottom)
                    tick += step
                }
                let plotH = size.height - 18
                if isStacked {
                    grid.move(to: CGPoint(x: 0, y: plotH / 2)); grid.addLine(to: CGPoint(x: size.width, y: plotH / 2))
                } else {
                    grid.move(to: CGPoint(x: 0, y: plotH / 2)); grid.addLine(to: CGPoint(x: size.width, y: plotH / 2))
                }
                ctx.stroke(grid, with: .color(line), lineWidth: 1)
                var centre = Path()
                centre.move(to: CGPoint(x: size.width / 2, y: 0)); centre.addLine(to: CGPoint(x: size.width / 2, y: plotH))
                ctx.stroke(centre, with: .color(sub), style: StrokeStyle(lineWidth: 1, dash: [3, 4]))
                if isStacked {
                    ctx.stroke(wave(ex.rec, midY: plotH * 0.25, amp: plotH * 0.22), with: .color(recColor), lineWidth: 1.3)
                    if let v = txv { ctx.stroke(wave(v, midY: plotH * 0.75, amp: plotH * 0.22), with: .color(txColor), lineWidth: 1.3) }
                } else {
                    ctx.stroke(wave(ex.rec, midY: plotH / 2, amp: plotH * 0.45), with: .color(recColor), lineWidth: 1.3)
                    if let v = txv { ctx.stroke(wave(v, midY: plotH / 2, amp: plotH * 0.45), with: .color(txColor.opacity(0.85)), lineWidth: 1.3) }
                }
            }
            .frame(height: stacked ? 278 : 238)
            .overlay(dragLayer(ex, r))
        }
        .padding(.horizontal, 12).padding(.top, 10).padding(.bottom, 6)
        .background(RoundedRectangle(cornerRadius: 8).fill(t.panel))
        .overlay(RoundedRectangle(cornerRadius: 8).stroke(t.line))
    }

    private func shiftRange(_ r: SyncRow) -> ClosedRange<Double> { -10...max(50, (max(r.lat0, r.lat1) + 10).rounded(.up)) }

    /// Before conform: drag the waveform left or right to shift the transmitter.
    private func dragLayer(_ ex: SyncExcerpt, _ r: SyncRow) -> some View {
        GeometryReader { geo in
            Color.clear
                .contentShape(Rectangle())
                .gesture(DragGesture(minimumDistance: 1)
                    .onChanged { g in
                        guard before, ex.tx != nil, geo.size.width > 0 else { return }
                        if dragFrom == nil { dragFrom = nudgeMs }
                        let ms = (dragFrom ?? 0) + Double(g.translation.width / geo.size.width) * 2 * zoomMs
                        let range = shiftRange(r)
                        nudgeMs = (min(range.upperBound, max(range.lowerBound, ms)) * 100).rounded() / 100
                    }
                    .onEnded { _ in dragFrom = nil })
                .onHover { inside in
                    if inside && before && ex.tx != nil && !cursorPushed { NSCursor.resizeLeftRight.push(); cursorPushed = true }
                    else if !inside && cursorPushed { NSCursor.pop(); cursorPushed = false }
                }
                .help(before && ex.tx != nil ? "Drag the transmitter left or right to line it up" : "")
        }
    }

    private func legend(_ c: Color, _ s: String) -> some View {
        HStack(spacing: 6) {
            Rectangle().fill(c).frame(width: 14, height: 2)
            Text(s).lineLimit(1)
        }
    }

    private func nudgeRow(_ r: SyncRow) -> some View {
        let canApply = nudgeMs != 0 && abs(nudgeMs - r.lat0) >= 0.005
        return HStack(spacing: 12) {
            Text("Shift transmitter").font(.system(size: 13))
            Slider(value: $nudgeMs, in: shiftRange(r)).tint(t.accent)
            Text(Self.signedMs(nudgeMs)).font(.system(size: 13, design: .monospaced)).frame(width: 90, alignment: .trailing)
            Button("Snap to Measured") { nudgeMs = r.lat0 }.buttonStyle(ThemedButtonStyle(height: 30))
            Button("Reset") { nudgeMs = 0 }.buttonStyle(ThemedButtonStyle(height: 30))
            if canApply {
                Button("Apply \(Self.signedMs(nudgeMs))") { model.applySyncShift(row: r, latencyMs: nudgeMs) }
                    .buttonStyle(ThemedButtonStyle(prominent: true, height: 30))
                    .disabled(model.isBusy)
                    .help("Conform this file again with the transmitter at this latency, replacing the conformed file")
            }
        }
    }

    private func bottom(_ ex: SyncExcerpt, _ r: SyncRow) -> some View {
        HStack(alignment: .top, spacing: 14) {
            VStack(alignment: .leading, spacing: 6) {
                HStack {
                    Text("Cross-correlation")
                    Spacer()
                    Text(ex.cc == nil ? "—" : "peak \(Self.signedMs(ex.peakMs))")
                }
                .font(.system(size: 12)).foregroundColor(t.sub)
                let text = t.text, accent = t.accent, recColor = t.recFg, line = t.line
                let showNudge = before
                let nudge = nudgeMs
                Canvas { ctx, size in
                    var axes = Path()
                    axes.move(to: CGPoint(x: 0, y: size.height / 2)); axes.addLine(to: CGPoint(x: size.width, y: size.height / 2))
                    axes.move(to: CGPoint(x: size.width / 2, y: 0)); axes.addLine(to: CGPoint(x: size.width / 2, y: size.height))
                    ctx.stroke(axes, with: .color(line), lineWidth: 1)
                    guard let cc = ex.cc, cc.count > 1 else { return }
                    let half = cc.count / 2
                    let toX: (Double) -> CGFloat = { ms in CGFloat((ms + 40) / 80) * size.width }
                    var p = Path()
                    for i in 0..<cc.count {
                        let ms = Double(i - half) * 1000 / ex.rate
                        let pt = CGPoint(x: toX(ms), y: size.height / 2 - CGFloat(cc[i]) * (size.height / 2 - 4))
                        if i == 0 { p.move(to: pt) } else { p.addLine(to: pt) }
                    }
                    ctx.stroke(p, with: .color(text.opacity(0.8)), lineWidth: 1)
                    ctx.fill(Path(CGRect(x: toX(ex.peakMs) - 1, y: 0, width: 2, height: size.height)), with: .color(accent))
                    if showNudge {
                        let n = max(-40, min(40, nudge))
                        ctx.fill(Path(CGRect(x: toX(n) - 1, y: 0, width: 2, height: size.height)), with: .color(recColor.opacity(0.9)))
                    }
                }
                .frame(height: 110)
                HStack {
                    Text("−40 ms"); Spacer(); Text("0"); Spacer(); Text("+40 ms")
                }
                .font(.system(size: 11, design: .monospaced)).foregroundColor(t.sub)
            }
            .padding(12)
            .frame(width: 360)
            .background(RoundedRectangle(cornerRadius: 8).fill(t.panel))
            .overlay(RoundedRectangle(cornerRadius: 8).stroke(t.line))
            VStack(alignment: .leading, spacing: 8) {
                Text(verdict(ex, r)).font(.system(size: 13, weight: .semibold)).fixedSize(horizontal: false, vertical: true)
                Text("Latency is how much later the recorder's copy of this mic (through the wireless receiver) arrives than the transmitter's own recording, placed at the timecode the transmitter stamped. Conform measures it per transmitter take and removes it.")
                    .font(.system(size: 13)).foregroundColor(t.sub).fixedSize(horizontal: false, vertical: true)
            }
            .padding(.horizontal, 14).padding(.vertical, 12)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(RoundedRectangle(cornerRadius: 8).fill(t.field))
        }
    }

    private func verdict(_ ex: SyncExcerpt, _ r: SyncRow) -> String {
        if !before {
            return ex.conf == nil ? "The conformed file has no transmitter track to compare."
                                  : "After conform the transmitter track should sit on the recorder track."
        }
        guard ex.tx != nil, ex.cc != nil else { return "Load the \(r.unit) card to see the transmitter before conform." }
        if abs(nudgeMs - ex.peakMs) < 0.05 { return "Lined up: shifting the transmitter \(Self.signedMs(nudgeMs)) matches the recorder." }
        return String(format: "The transmitter card is %.2f ms %@ at its stamped timecode here. Drag the transmitter or the slider, or snap to the measured latency.",
                      abs(ex.peakMs), ex.peakMs >= 0 ? "early" : "late")
    }
}
