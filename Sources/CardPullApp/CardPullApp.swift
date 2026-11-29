import SwiftUI
import AppKit

@main
struct CardPullApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) var appDelegate
    @StateObject private var model = CardModel()

    var body: some Scene {
        WindowGroup("CardPull") {
            ContentView().environmentObject(model)
        }
        .commands {
            CommandGroup(replacing: .newItem) {
                Button("Find Cards") { model.findCards() }.keyboardShortcut("f", modifiers: [.command, .shift])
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
