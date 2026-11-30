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
                Button("Remove Imported Audio") { model.removeImportedAudio() }
                Button("Find Cards") { model.findCards() }.keyboardShortcut("f", modifiers: [.command, .shift])
                Divider()
                Button("Choose Output Folder…") { model.chooseOutput() }
                Button("Remove All Cards") { model.removeAllCards() }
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
    }
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
}

/// Updates are done by "Update Card Pull.command" in the source folder the app
/// was built from (recorded in Info.plist by build_app.sh).
enum Updater {
    static var commit: String { Bundle.main.object(forInfoDictionaryKey: "CardPullCommit") as? String ?? "unknown" }
    static var build: String { Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "?" }
    static var sourceDir: String? { Bundle.main.object(forInfoDictionaryKey: "CardPullSourceDir") as? String }

    static func showAbout() {
        NSApp.orderFrontStandardAboutPanel(options: [
            .applicationVersion: "0.1.0",
            .version: "build \(build) (\(commit))",
            .credits: NSAttributedString(string: "Converts Zaxcom recorder and transmitter cards to Broadcast WAV, MP3 or AAC, and conforms transmitter audio to recorder files.\n\nMP3 encoding uses LAME 3.100 (LGPL v2, lame.sourceforge.io); its source and license are in Sources/LAME."),
        ])
    }

    static func checkForUpdates() {
        guard let dir = sourceDir else {
            alert("This copy of Card Pull doesn't know where its source folder is.",
                  "Double-click “Update Card Pull.command” in your CardPull folder instead.")
            return
        }
        let base = URL(fileURLWithPath: dir)
        let named = base.appendingPathComponent("Update Card Pull.command")
        let script = FileManager.default.fileExists(atPath: named.path) ? named : base.appendingPathComponent("Update CardPull.command")
        guard FileManager.default.fileExists(atPath: script.path) else {
            alert("Couldn't find the updater.",
                  "Expected “Update Card Pull.command” in \(dir). If you moved the CardPull folder, double-click the updater there instead.")
            return
        }
        // Opens Terminal and runs the updater; it quits and relaunches CardPull when done.
        NSWorkspace.shared.open(script)
    }

    private static func alert(_ title: String, _ text: String) {
        let a = NSAlert()
        a.messageText = title
        a.informativeText = text
        a.runModal()
    }
}
