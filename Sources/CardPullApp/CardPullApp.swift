import SwiftUI
import AppKit

@main
struct CardPullApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) var appDelegate
    @StateObject private var model = CardModel()

    var body: some Scene {
        WindowGroup("Card Pull") {
            ContentView().environmentObject(model)
                .tint(Color(red: 0.85, green: 0.23, blue: 0.2))   // checkboxes, progress bar
        }
        .defaultSize(width: 1320, height: 840)
        .windowStyle(.hiddenTitleBar)
        .commands {
            CommandGroup(replacing: .appInfo) {
                Button("About Card Pull") { Updater.showAbout() }
                Button("Check for Updates…") { Updater.checkForUpdates() }
            }
            CommandGroup(replacing: .newItem) {
                Button("Add Cards") { model.chooseCard() }.keyboardShortcut("o", modifiers: .command)
                Button("Import Audio") { model.chooseAudio() }.keyboardShortcut("i", modifiers: [.command, .shift])
                Button("Remove Selected Files") { model.removeSelected() }
                    .keyboardShortcut(.delete, modifiers: .command)
                    .disabled(model.isBusy || model.selection.isEmpty)
                Button("Remove Imported Audio") { model.removeImportedAudio() }
                Button("Find Cards") { model.findCards() }.keyboardShortcut("f", modifiers: [.command, .shift])
                Divider()
                Button("Choose Output Folder…") { model.chooseOutput() }
                Button("Remove All Cards") { model.removeAllCards() }.disabled(model.isBusy)
                Button("Remove Everything") { model.removeEverything() }
                    .keyboardShortcut(.delete, modifiers: [.command, .shift])
                    .disabled(model.isBusy)
            }
            CommandGroup(after: .sidebar) {
                Picker("Appearance", selection: $model.appearance) {
                    Text("System").tag(AppAppearance.system)
                    Text("Dark").tag(AppAppearance.dark)
                    Text("Daylight").tag(AppAppearance.light)
                }
            }
        }
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
    func applicationDidFinishLaunching(_ notification: Notification) {
        // Needed when launched as a bare SwiftPM executable (swift run).
        NSApp.setActivationPolicy(.regular)
        NSApp.activate(ignoringOtherApps: true)
        CardModel.clearPlaybackFiles()        // takes converted for Playback last time
    }
    func applicationWillTerminate(_ notification: Notification) { CardModel.clearPlaybackFiles() }
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
}

/// Check for Updates asks GitHub (the repository is public, so no sign-in) whether
/// a newer build exists. A copy built from source updates with "Update Card Pull.command"
/// in that source folder (recorded in Info.plist by build_app.sh); a copy downloaded
/// from Releases is pointed at the latest download.
enum Updater {
    static let repo = "gfssound/card-pull"
    static var commit: String { Bundle.main.object(forInfoDictionaryKey: "CardPullCommit") as? String ?? "unknown" }
    static var build: String { Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "?" }
    static var sourceDir: String? { Bundle.main.object(forInfoDictionaryKey: "CardPullSourceDir") as? String }

    static func showAbout() {
        NSApp.orderFrontStandardAboutPanel(options: [
            .applicationVersion: "0.1.1",
            .version: "build \(build) (\(commit))",
            .credits: NSAttributedString(string: "Converts Zaxcom recorder and transmitter cards to Broadcast WAV, MP3 or AAC, and conforms transmitter audio to recorder files.\n\nMP3 encoding uses LAME 3.100 (LGPL v2, lame.sourceforge.io); its source and license are in Sources/LAME."),
        ])
    }

    /// The updater script in the source folder this copy was built from, if it's still there.
    static var updaterScript: URL? {
        guard let dir = sourceDir else { return nil }
        let base = URL(fileURLWithPath: dir)
        for name in ["Update Card Pull.command", "Update CardPull.command"] {
            let u = base.appendingPathComponent(name)
            if FileManager.default.fileExists(atPath: u.path) { return u }
        }
        return nil
    }

    static func checkForUpdates() {
        let script = updaterScript
        let mine = commit
        // Source builds follow the main branch; downloaded copies follow the "latest" release.
        let ref = script != nil ? "commits/main" : "releases/tags/latest"
        fetchJSON("https://api.github.com/repos/\(repo)/\(ref)") { obj in
            guard let obj = obj, let latest = (obj["sha"] as? String) ?? (obj["target_commitish"] as? String) else {
                alert("Couldn't check for updates.", "Card Pull couldn't reach GitHub. Check your internet connection and try again.")
                return
            }
            let known = mine != "unknown" && mine != "local"
            if known && latest.hasPrefix(mine) {
                alert("Card Pull is up to date.", "You have the latest build (\(mine)).")
                return
            }
            let offer = { (news: [String]) in
                var text = known ? "This copy was built from \(mine); the latest is \(latest.prefix(7))." : "The latest build is \(latest.prefix(7))."
                if !news.isEmpty {
                    text += "\n\nWhat's new:\n" + news.prefix(12).map { "• " + $0 }.joined(separator: "\n")
                    if news.count > 12 { text += "\n…and \(news.count - 12) more" }
                }
                text += script != nil
                    ? "\n\nUpdate downloads the new code, rebuilds Card Pull in a Terminal window and reopens it."
                    : "\n\nDownload the new version, unzip it, and drag Card Pull to Applications to replace this one. Your settings are kept."
                let a = NSAlert()
                a.messageText = "A newer Card Pull is available."
                a.informativeText = text
                a.addButton(withTitle: script != nil ? "Update" : "Download")
                a.addButton(withTitle: "Later")
                guard a.runModal() == .alertFirstButtonReturn else { return }
                if let script = script {
                    NSWorkspace.shared.open(script)   // Terminal runs it; it reopens Card Pull when done
                } else if let u = URL(string: "https://github.com/\(repo)/releases/download/latest/Card-Pull-macOS.zip") {
                    NSWorkspace.shared.open(u)
                }
            }
            guard known else { offer([]); return }
            fetchJSON("https://api.github.com/repos/\(repo)/compare/\(mine)...\(latest)") { c in
                let commits = (c?["commits"] as? [[String: Any]]) ?? []
                let news: [String] = commits.compactMap { k in
                    guard let m = (k["commit"] as? [String: Any])?["message"] as? String else { return nil }
                    return m.components(separatedBy: "\n").first
                }
                offer(Array(news.reversed()))
            }
        }
    }

    /// GET a GitHub API URL; calls back on the main thread with the JSON object, or nil.
    private static func fetchJSON(_ url: String, _ done: @escaping ([String: Any]?) -> Void) {
        guard let u = URL(string: url) else { done(nil); return }
        var req = URLRequest(url: u, timeoutInterval: 15)
        req.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        URLSession.shared.dataTask(with: req) { data, resp, _ in
            var obj: [String: Any]? = nil
            if (resp as? HTTPURLResponse)?.statusCode == 200, let data = data {
                obj = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
            }
            DispatchQueue.main.async { done(obj) }
        }.resume()
    }

    private static func alert(_ title: String, _ text: String) {
        let a = NSAlert()
        a.messageText = title
        a.informativeText = text
        a.runModal()
    }
}
