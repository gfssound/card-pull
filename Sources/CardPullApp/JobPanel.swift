import SwiftUI
import AppKit

/// The progress window shown over Card Pull while converting or conforming: the stage, a
/// progress bar, time left, takes done, the latest take, and Stop. Hide puts it away (the
/// status bar keeps the progress; clicking it there opens this again). When the job ends it
/// shows the result until closed.
struct JobPanelView: View {
    @EnvironmentObject var model: CardModel
    @Environment(\.theme) var t

    var body: some View {
        ZStack {
            Color.black.opacity(0.35)
                .contentShape(Rectangle())
                .onTapGesture {}                     // the window behind waits until Hide or Close
            TimelineView(.periodic(from: .now, by: 1)) { ctx in
                panel(now: ctx.date)
            }
            .frame(width: 460)
            .background(RoundedRectangle(cornerRadius: 12).fill(t.panel))
            .overlay(RoundedRectangle(cornerRadius: 12).stroke(t.line))
            .shadow(color: .black.opacity(0.35), radius: 24, y: 8)
        }
    }

    private var finished: Bool { model.jobResult != nil }

    private var latest: String {
        guard let line = model.log.last else { return "" }
        let text = String(line.drop { $0 != " " }).trimmingCharacters(in: .whitespaces)
        // Not the job's own first line ("Converting 89 take(s) to …").
        return ["Converting ", "Conforming ", "Merging "].contains(where: text.hasPrefix) ? "" : text
    }

    /// "Step 1 of 2" while conform converts recorder takes first.
    private var step: String? {
        guard model.phaseShare < 1 else { return nil }
        return model.phaseBase < 0.01 ? "Step 1 of 2" : "Step 2 of 2"
    }

    @ViewBuilder
    private func panel(now: Date) -> some View {
        VStack(alignment: .leading, spacing: 16) {
            HStack(alignment: .center, spacing: 10) {
                if finished {
                    Image(systemName: model.jobProblem ? "exclamationmark.triangle.fill" : "checkmark.circle.fill")
                        .font(.system(size: 20))
                        .foregroundColor(model.jobProblem ? t.orange : t.ok)
                } else {
                    ProgressView().controlSize(.small)
                }
                VStack(alignment: .leading, spacing: 2) {
                    Text(finished ? (model.jobNotStarted ? "Couldn't Start" : (model.jobResult ?? "").hasPrefix("Stopped") ? "Stopped" : "Finished") : model.jobTitle)
                        .font(.system(size: 15, weight: .semibold))
                    if finished {
                        Text(model.jobTitle).font(.system(size: 12)).foregroundColor(t.sub)
                    } else if let step {
                        Text(step).font(.system(size: 12)).foregroundColor(t.sub)
                    }
                }
                Spacer()
            }

            if finished {
                Text(model.jobResult ?? "").font(.system(size: 13)).fixedSize(horizontal: false, vertical: true)
            } else {
                VStack(alignment: .leading, spacing: 6) {
                    HStack {
                        Text(model.progressPercent).font(.system(size: 13, weight: .medium)).monospacedDigit()
                        Spacer()
                        Text(model.stopping ? "Stopping…" : model.timeRemaining)
                            .font(.system(size: 12)).monospacedDigit().foregroundColor(t.sub)
                    }
                    ProgressView(value: min(max(model.progress, 0), 1))
                        .tint(t.accent)
                }
            }

            Grid(alignment: .leading, horizontalSpacing: 14, verticalSpacing: 6) {
                if !finished && !model.progressText.isEmpty {
                    row("Takes", model.progressText.replacingOccurrences(of: " takes", with: " done"))
                }
                if !model.jobNotStarted { row("Elapsed", CardModel.durationText(now.timeIntervalSince(model.jobStarted))) }
                if !finished && !latest.isEmpty { row("Latest", latest) }
                if !model.jobOutput.isEmpty { row("Saving to", model.jobOutput) }
            }
            .font(.system(size: 12))

            HStack(spacing: 8) {
                Spacer()
                if finished {
                    if !model.jobNotStarted {
                        Button("Show in Finder") {
                            NSWorkspace.shared.open(URL(fileURLWithPath: model.jobOutput, isDirectory: true))
                        }
                        .buttonStyle(ThemedButtonStyle())
                    }
                    Button("Close") { model.jobPanelShown = false; model.jobHidden = false }
                        .buttonStyle(ThemedButtonStyle(prominent: true))
                        .keyboardShortcut(.defaultAction)
                } else {
                    Button("Hide") { model.jobPanelShown = false; model.jobHidden = true }
                        .buttonStyle(ThemedButtonStyle())
                        .keyboardShortcut(.cancelAction)
                        .help("Keep working; the Show Progress button opens this again.")
                    Button(model.stopping ? "Stopping…" : "Stop") { model.stop() }
                        .buttonStyle(ThemedButtonStyle(prominent: true))
                        .disabled(model.stopping)
                        .help("Stop converting. Files already written are kept.")
                }
            }
        }
        .padding(20)
    }

    private func row(_ label: String, _ value: String) -> some View {
        GridRow {
            Text(label).foregroundColor(t.sub).gridColumnAlignment(.trailing)
            Text(value).lineLimit(1).truncationMode(.middle).textSelection(.enabled)
        }
    }
}
