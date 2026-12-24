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
                .onAppear { let m = model; Updater.isBusy = { m.isBusy } }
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
                Button("Find Cards") { model.findCards() }.keyboardShortcut("f", modifiers: [.command, .shift])
                Divider()
                Button("Choose Output Folder…") { model.chooseOutput() }
                // Removing selected files or imported audio is in the window's Remove ▾ menu.
                Button("Remove All Cards") { model.removeEverything() }      // and any imported audio
                    .keyboardShortcut(.delete, modifiers: [.command, .shift])
                    .disabled(model.isBusy)
                Button("Eject All Cards") { model.eject(model.ejectableVolumes) }
                    .keyboardShortcut("e", modifiers: .command)
                    .disabled(model.isBusy || model.ejecting || model.ejectableVolumes.isEmpty)
            }
            CommandGroup(after: .pasteboard) {
                Divider()
                Button("Select Files with Dropouts") { model.selectDropoutFiles() }
                    .keyboardShortcut("d", modifiers: [.command, .shift])
                Button("Edit Info…") { model.showEditInfo = true }
                    .keyboardShortcut("i", modifiers: [.command])
                    .disabled(model.selection.isEmpty)
                    .disabled(model.dropRows.isEmpty)
            }
            // Menu items Card Pull has no use for: printing, and a toolbar it doesn't have.
            CommandGroup(replacing: .printItem) {}
            CommandGroup(replacing: .toolbar) {}
            CommandGroup(after: .sidebar) {
                Picker("Appearance", selection: $model.appearance) {
                    Text("System").tag(AppAppearance.system)
                    Text("Dark").tag(AppAppearance.dark)
                    Text("Daylight").tag(AppAppearance.light)
                }
            }
            // Help opens the manual (the default item only says help isn't available).
            CommandGroup(replacing: .help) {
                Button("Card Pull Manual") {
                    NSWorkspace.shared.open(URL(string: "https://github.com/\(Updater.repo)/blob/main/docs/manual/README.md")!)
                }
            }
        }
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
    func applicationWillFinishLaunching(_ notification: Notification) {
        // One window, no tabs: drops View > Show Tab Bar / Show All Tabs and the Window menu's tab items.
        NSWindow.allowsAutomaticWindowTabbing = false
        // Edit > Start Dictation… and Emoji & Symbols, which macOS adds to every app.
        UserDefaults.standard.set(true, forKey: "NSDisabledDictationMenuItem")
        UserDefaults.standard.set(true, forKey: "NSDisabledCharacterPaletteMenuItem")
    }
    func applicationDidFinishLaunching(_ notification: Notification) {
        // Needed when launched as a bare SwiftPM executable (swift run).
        NSApp.setActivationPolicy(.regular)
        NSApp.activate(ignoringOtherApps: true)
        CardModel.clearPlaybackFiles()        // takes converted for Playback last time
        // Look for a newer version once Card Pull is up; say nothing unless there is one.
        DispatchQueue.main.asyncAfter(deadline: .now() + 2) { Updater.checkForUpdates(quiet: true) }
    }
    func applicationWillTerminate(_ notification: Notification) { CardModel.clearPlaybackFiles() }
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
}

/// Check for Updates asks GitHub (the repository is public, so no sign-in) for the newest
/// numbered release (every push to main publishes one) and compares its version with this
/// copy's. Update then downloads that release's Mac app and swaps it in, inside Card Pull
/// (UpdateInstaller): no Terminal window, and no Xcode or rebuild needed.
enum Updater {
    static let repo = "gfssound/card-pull"
    static var commit: String { Bundle.main.object(forInfoDictionaryKey: "CardPullCommit") as? String ?? "unknown" }
    static var build: String { Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "?" }
    /// This copy's version, e.g. "0.1.5" (tools/set_version.sh puts it in Info.plist).
    static var version: String { Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0" }

    /// Compares dotted version numbers: 0.1.10 is newer than 0.1.9.
    static func isNewer(_ a: String, than b: String) -> Bool {
        let x = a.split(separator: ".").map { Int($0) ?? 0 }, y = b.split(separator: ".").map { Int($0) ?? 0 }
        for i in 0..<max(x.count, y.count) {
            let p = i < x.count ? x[i] : 0, q = i < y.count ? y[i] : 0
            if p != q { return p > q }
        }
        return false
    }

    static func showAbout() {
        NSApp.orderFrontStandardAboutPanel(options: [
            .applicationVersion: version,
            .version: "build \(build) (\(commit))",
            .credits: NSAttributedString(string: "Converts Zaxcom recorder and transmitter cards to Broadcast WAV, MP3 or AAC, and conforms transmitter audio to recorder files.\n\nMP3 encoding uses LAME 3.100 (LGPL v2, lame.sourceforge.io); its source and license are in Sources/LAME."),
        ])
    }

    /// Whether a convert, conform or playback preparation is running (set by the app).
    static var isBusy: () -> Bool = { false }
    private static var offering = false

    /// quiet: the check at launch, which only speaks up when there's a newer version.
    static func checkForUpdates(quiet: Bool = false) {
        let mine = version
        if quiet && (commit == "unknown" || commit == "local") { return }   // a copy built by hand: don't nag
        // The newest numbered release (GitHub's "latest" leaves out the rolling "latest build" prerelease).
        fetchJSON("https://api.github.com/repos/\(repo)/releases/latest") { obj in
            guard let obj = obj, let tag = obj["tag_name"] as? String, tag.hasPrefix("v") else {
                if !quiet { alert("Couldn't check for updates.", "Card Pull couldn't reach GitHub. Check your internet connection and try again.") }
                return
            }
            let latest = String(tag.dropFirst())
            if !isNewer(latest, than: mine) {
                if !quiet { alert("Card Pull is up to date.", "You have the latest version (\(mine)).") }
                return
            }
            guard !offering else { return }
            let offer = { (news: [String]) in
                offering = true
                defer { offering = false }
                let a = NSAlert()
                a.messageText = "Card Pull \(latest) is available."
                a.informativeText = "You have version \(mine)."
                    + " Update Now downloads \(latest) from GitHub, replaces this copy and reopens Card Pull; your settings are kept."
                if !news.isEmpty {                       // what changed, newest first, in a scrolling box
                    let notes = NSTextView(frame: NSRect(x: 0, y: 0, width: 400, height: 170))
                    notes.isEditable = false
                    notes.drawsBackground = false
                    notes.textContainerInset = NSSize(width: 4, height: 6)
                    notes.font = NSFont.systemFont(ofSize: 12)
                    notes.string = "What's new:\n" + news.prefix(40).map { "• " + $0 }.joined(separator: "\n")
                        + (news.count > 40 ? "\n…and \(news.count - 40) more" : "")
                    let scroll = NSScrollView(frame: NSRect(x: 0, y: 0, width: 400, height: 170))
                    scroll.hasVerticalScroller = true
                    scroll.borderType = .bezelBorder
                    scroll.documentView = notes
                    a.accessoryView = scroll
                }
                a.addButton(withTitle: "Update Now")
                a.addButton(withTitle: "Later")
                guard a.runModal() == .alertFirstButtonReturn else { return }
                if isBusy() {
                    alert("Card Pull is busy.", "Updating restarts Card Pull. Let the current job finish, then choose Card Pull ▸ Check for Updates…")
                    return
                }
                Task { @MainActor in UpdateInstaller.shared.run(version: latest) }
            }
            // What's new: the commits between this version's tag and the new one (none for a
            // copy whose version GitHub has no tag for).
            fetchJSON("https://api.github.com/repos/\(repo)/compare/v\(mine)...\(tag)") { c in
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

    static func alert(_ title: String, _ text: String) {
        let a = NSAlert()
        a.messageText = title
        a.informativeText = text
        a.runModal()
    }
}

/// Downloads the latest Mac build, checks it, and swaps it in for this copy: a small
/// window shows the progress; once the new app is unpacked, Card Pull quits, a short
/// helper script moves the new app into place (putting the old one back if that fails)
/// and opens it.
@MainActor
final class UpdateInstaller {
    static let shared = UpdateInstaller()
    private var window: NSWindow?
    private let label = NSTextField(labelWithString: "")
    private let bar = NSProgressIndicator()
    private var task: URLSessionDownloadTask?
    private var timer: Timer?
    private var work: URL?

    func run(version: String) {
        if let w = window { w.makeKeyAndOrderFront(nil); return }
        let dest = Bundle.main.bundleURL
        // That release's own download: Card-Pull-<version>-macOS.zip
        let zipURL = URL(string: "https://github.com/\(Updater.repo)/releases/download/v\(version)/Card-Pull-\(version)-macOS.zip")!
        if dest.path.contains("/AppTranslocation/") {
            Updater.alert("Move Card Pull to Applications first.",
                          "macOS is running this copy from a temporary place, so it can't be replaced. Drag Card Pull into your Applications folder, open it from there, and check for updates again.")
            return
        }
        let parent = dest.deletingLastPathComponent()
        guard FileManager.default.isWritableFile(atPath: parent.path), FileManager.default.isWritableFile(atPath: dest.path) else {
            Updater.alert("Card Pull can't replace itself here.",
                          "You don't have permission to change \(parent.path). The new version will download in your browser instead: unzip it and drag Card Pull over this one.")
            NSWorkspace.shared.open(zipURL)
            return
        }
        let work = FileManager.default.temporaryDirectory.appendingPathComponent("CardPullUpdate-\(UUID().uuidString)", isDirectory: true)
        try? FileManager.default.createDirectory(at: work, withIntermediateDirectories: true)
        self.work = work
        showWindow()
        let zip = work.appendingPathComponent("Card-Pull-macOS.zip")
        let t = URLSession.shared.downloadTask(with: zipURL) { loc, resp, err in
            var problem: String? = nil
            if let err = err { problem = err.localizedDescription }
            else if let code = (resp as? HTTPURLResponse)?.statusCode, code != 200 { problem = "GitHub answered \(code)." }
            else if let loc = loc {
                do { try FileManager.default.moveItem(at: loc, to: zip) } catch { problem = error.localizedDescription }
            } else { problem = "Nothing was downloaded." }
            Task { @MainActor in
                if let p = problem { UpdateInstaller.shared.fail("Couldn't download the update: \(p)") }
                else { UpdateInstaller.shared.unpack(zip: zip, work: work) }
            }
        }
        task = t
        t.resume()
        timer = Timer.scheduledTimer(withTimeInterval: 0.1, repeats: true) { _ in
            Task { @MainActor in UpdateInstaller.shared.tick() }
        }
    }

    private func showWindow() {
        let w = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 420, height: 120), styleMask: [.titled], backing: .buffered, defer: false)
        w.title = "Updating Card Pull"
        label.stringValue = "Downloading the new Card Pull…"
        bar.style = .bar
        bar.minValue = 0; bar.maxValue = 100
        bar.isIndeterminate = false
        bar.translatesAutoresizingMaskIntoConstraints = false
        let cancel = NSButton(title: "Cancel", target: nil, action: nil)
        cancel.target = self
        cancel.action = #selector(cancelPressed)
        let stack = NSStackView(views: [label, bar, cancel])
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 10
        stack.edgeInsets = NSEdgeInsets(top: 18, left: 20, bottom: 16, right: 20)
        bar.widthAnchor.constraint(equalToConstant: 380).isActive = true
        w.contentView = stack
        w.center()
        w.isReleasedWhenClosed = false
        w.makeKeyAndOrderFront(nil)
        window = w
    }

    @objc private func cancelPressed() {
        task?.cancel()
        close()
    }

    private func tick() {
        guard let t = task else { return }
        let f = t.progress.fractionCompleted
        if t.countOfBytesExpectedToReceive > 0 {
            bar.isIndeterminate = false
            bar.doubleValue = f * 100
            let mb = Double(t.countOfBytesReceived) / 1_048_576, total = Double(t.countOfBytesExpectedToReceive) / 1_048_576
            label.stringValue = String(format: "Downloading the latest Card Pull… %.1f of %.1f MB", mb, total)
        } else {
            bar.isIndeterminate = true
            bar.startAnimation(nil)
        }
    }

    private func unpack(zip: URL, work: URL) {
        timer?.invalidate(); timer = nil
        task = nil
        label.stringValue = "Installing…"
        bar.isIndeterminate = true
        bar.startAnimation(nil)
        let myID = Bundle.main.bundleIdentifier
        Task.detached(priority: .userInitiated) {
            let out = work.appendingPathComponent("new", isDirectory: true)
            var problem: String? = nil
            if !UpdateInstaller.runTool("/usr/bin/ditto", ["-x", "-k", zip.path, out.path]) {
                problem = "The download couldn't be unpacked."
            }
            let app = out.appendingPathComponent("Card Pull.app")
            if problem == nil {
                if !FileManager.default.fileExists(atPath: app.path) { problem = "The download didn't contain Card Pull." }
                else if let id = Bundle(url: app)?.bundleIdentifier, let mine = myID, id != mine { problem = "The download isn't this app (\(id))." }
            }
            if problem == nil { _ = UpdateInstaller.runTool("/usr/bin/xattr", ["-dr", "com.apple.quarantine", app.path]) }
            let p = problem
            await MainActor.run {
                if let p = p { UpdateInstaller.shared.fail(p) } else { UpdateInstaller.shared.finish(newApp: app, work: work) }
            }
        }
    }

    /// Hands over to a helper script that waits for Card Pull to quit, swaps the apps and reopens it.
    private func finish(newApp: URL, work: URL) {
        let dest = Bundle.main.bundleURL
        let script = work.appendingPathComponent("install.sh")
        let text = """
        #!/bin/bash
        # Card Pull update: once this copy has quit, put the new app in its place and open it.
        PID="$1"; NEW="$2"; DEST="$3"; WORK="$4"
        for i in $(seq 1 150); do kill -0 "$PID" 2>/dev/null || break; sleep 0.2; done
        OLD="$WORK/old.app"
        if mv "$DEST" "$OLD"; then
          if mv "$NEW" "$DEST"; then rm -rf "$WORK"; else mv "$OLD" "$DEST"; fi
        fi
        open "$DEST"

        """
        do {
            try text.write(to: script, atomically: true, encoding: .utf8)
            let p = Process()
            p.executableURL = URL(fileURLWithPath: "/bin/bash")
            p.arguments = [script.path, String(ProcessInfo.processInfo.processIdentifier), newApp.path, dest.path, work.path]
            try p.run()
        } catch {
            fail("Couldn't finish the update: \(error.localizedDescription)")
            return
        }
        label.stringValue = "Restarting Card Pull…"
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.6) { NSApp.terminate(nil) }
    }

    private func fail(_ message: String) {
        close()
        Updater.alert("The update didn't finish.", message + "\n\nThis copy of Card Pull hasn't changed. You can also download the new version from the Releases page on GitHub.")
    }

    private func close() {
        timer?.invalidate(); timer = nil
        task = nil
        window?.orderOut(nil)
        window = nil
        if let w = work { try? FileManager.default.removeItem(at: w); work = nil }
    }

    nonisolated static func runTool(_ path: String, _ args: [String]) -> Bool {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: path)
        p.arguments = args
        p.standardOutput = FileHandle.nullDevice
        p.standardError = FileHandle.nullDevice
        do { try p.run() } catch { return false }
        p.waitUntilExit()
        return p.terminationStatus == 0
    }
}
