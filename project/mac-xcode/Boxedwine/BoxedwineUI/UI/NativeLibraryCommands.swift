// Copyright (C) 2026 The Boxedwine Team
// SPDX-License-Identifier: GPL-2.0-or-later

import SwiftUI
import AppKit

@MainActor
enum NativeSupport {
    static let issuesURL = URL(string: "https://github.com/danoon2/Boxedwine/issues")!
    static let privacyURL = URL(string: "https://www.boxedwine.org/privacy.html")!
    private static var aboutWindow: NSWindow?
    private static var licensesWindow: NSWindow?

    static func showAbout() {
        if aboutWindow == nil {
            let window = NSWindow(contentViewController: NSHostingController(rootView: NativeAboutView()))
            window.title = "About Boxedwine"
            window.styleMask = [.titled, .closable]
            window.isReleasedWhenClosed = false
            window.center()
            aboutWindow = window
        }
        aboutWindow?.makeKeyAndOrderFront(nil)
    }

    static func showLicenses() {
        if licensesWindow == nil {
            do {
                guard let url = Bundle.main.url(forResource: "notices", withExtension: "json", subdirectory: "Licenses") else {
                    throw CocoaError(.fileNoSuchFile)
                }
                let document = try JSONDecoder().decode(NativeLicenseDocument.self, from: Data(contentsOf: url))
                guard document.schemaVersion == 1, !document.components.isEmpty else {
                    throw CocoaError(.fileReadCorruptFile)
                }
                let window = NSWindow(contentViewController: NSHostingController(rootView: NativeLicensesView(components: document.components)))
                window.title = "Third-Party Licenses"
                window.styleMask = [.titled, .closable, .miniaturizable, .resizable]
                window.isReleasedWhenClosed = false
                window.setContentSize(NSSize(width: 820, height: 580))
                window.center()
                licensesWindow = window
            } catch {
                NSLog("Unable to load bundled third-party licenses: %@", error.localizedDescription)
                let alert = NSAlert()
                alert.messageText = "Couldn’t open third-party licenses"
                alert.informativeText = "The license resources are missing or unreadable. Reinstall Boxedwine, or report this issue on GitHub."
                alert.runModal()
                return
            }
        }
        licensesWindow?.makeKeyAndOrderFront(nil)
    }
}

private struct NativeAboutView: View {
    private let info = Bundle.main.infoDictionary ?? [:]

    var body: some View {
        VStack(spacing: 12) {
            Image(nsImage: NSApplication.shared.applicationIconImage).resizable().frame(width: 80, height: 80)
                .accessibilityHidden(true)
            Text("Boxedwine").font(.title.bold())
            Text("Version \(info["BoxedwineVersion"] as? String ?? "")")
                .foregroundStyle(.secondary)
            if let copyright = info["NSHumanReadableCopyright"] as? String {
                Text(copyright).font(.footnote).foregroundStyle(.secondary)
            }
            VStack(spacing: 6) {
                Text("Having trouble with an app or game?")
                Link("Report an Issue on GitHub", destination: NativeSupport.issuesURL)
            }.padding(.top, 8)
            Button("Third-Party Licenses…") { NativeSupport.showLicenses() }
            Link("Privacy Policy", destination: NativeSupport.privacyURL)
        }.multilineTextAlignment(.center).textSelection(.enabled).padding(28).frame(width: 390)
    }
}

private struct NativeLicenseDocument: Decodable {
    let schemaVersion: Int
    let components: [Component]

    struct Component: Decodable, Identifiable {
        let id, name, license, sourceDescription, text: String
        let sourceURL: URL
        let sourceLinkTitle: String?
    }
}

private struct NativeLicensesView: View {
    let components: [NativeLicenseDocument.Component]
    @State private var selection: String? = "boxedwine"

    var body: some View {
        HSplitView {
            List(components, selection: $selection) { component in
                Text(component.name).tag(component.id)
            }.listStyle(.sidebar).frame(minWidth: 190, idealWidth: 220, maxWidth: 280)
                .accessibilityLabel("Software components")
            if let component = components.first(where: { $0.id == selection }) {
                ScrollView {
                    VStack(alignment: .leading, spacing: 16) {
                        Text(component.name).font(.title2.bold()).accessibilityAddTraits(.isHeader)
                        Text(component.license).foregroundStyle(.secondary)
                        Text(component.sourceDescription)
                        Link(component.sourceLinkTitle ?? "View Source", destination: component.sourceURL)
                        Divider()
                        Text(component.text).font(.system(size: 12, design: .monospaced))
                            .frame(maxWidth: .infinity, alignment: .leading)
                    }.textSelection(.enabled).padding(24)
                }.id(component.id).frame(minWidth: 380, maxWidth: .infinity, maxHeight: .infinity)
            } else {
                Text("Select a component to read its license.")
                    .foregroundStyle(.secondary)
                    .frame(minWidth: 380, maxWidth: .infinity, maxHeight: .infinity)
            }
        }.frame(minWidth: 650, minHeight: 420)
    }
}

enum NativeLibraryCommand: Hashable {
    case add, restore, open, stop, settings, troubleshooting, chooseProgram, runAnotherProgram, backup, remove, log
    case find, allApps, recent, demos, removed, recovery, notepad, minesweeper
}

/// Only the focused library scene supplies these actions. A sheet suppresses
/// them, and Settings/Help never inherit actions for a background selection.
struct NativeLibraryActions {
    var actions: [NativeLibraryCommand: () -> Void] = [:]
    var openTitle = "Open App"
    var stopTitle = "Stop App"
    var removeTitle = "Remove from Library…"
}

private struct NativeLibraryActionsKey: FocusedValueKey {
    typealias Value = NativeLibraryActions
}

extension FocusedValues {
    var nativeLibraryActions: NativeLibraryActions? {
        get { self[NativeLibraryActionsKey.self] }
        set { self[NativeLibraryActionsKey.self] = newValue }
    }
}

struct NativeLibraryCommands: Commands {
    @ObservedObject var store: LibraryStore
    @FocusedValue(\.nativeLibraryActions) private var context
    @Environment(\.openWindow) private var openWindow

    private func action(_ title: String, _ command: NativeLibraryCommand) -> some View {
        Button(title) { context?.actions[command]?() }
            .disabled(context?.actions[command] == nil)
    }

    var body: some Commands {
        CommandGroup(replacing: .appInfo) {
            Button("About Boxedwine") { NativeSupport.showAbout() }
#if BOXEDWINE_APP_STORE
            Button("Support Boxedwine…") { openWindow(id: "support-boxedwine") }
#endif
        }
        CommandGroup(replacing: .newItem) {
            action("Add to Library…", .add).keyboardShortcut("n")
            action("Restore App Backup…", .restore)
            Divider()
            action(context?.openTitle ?? "Open App", .open).keyboardShortcut("o")
            action(context?.stopTitle ?? "Stop App", .stop).keyboardShortcut(".")
            Divider()
            action("App Settings…", .settings).keyboardShortcut("i")
            action("Choose Program…", .chooseProgram)
            action("Run Another Program…", .runAnotherProgram)
            action("Back Up App…", .backup).keyboardShortcut("s", modifiers: [.command, .shift])
            action("Troubleshooting…", .troubleshooting)
            action("View Launch Log…", .log).keyboardShortcut("l", modifiers: [.command, .shift])
            Divider()
            // Removal and immediate deletion both require confirmation. There is no
            // Delete-key shortcut, so text editing cannot accidentally remove apps.
            action(context?.removeTitle ?? store.removalActionTitle, .remove)
        }
        CommandGroup(after: .textEditing) {
            action("Find in Library", .find).keyboardShortcut("f")
        }
        CommandGroup(before: .sidebar) {
            action("All Apps", .allApps).keyboardShortcut("1")
            action("Recently Opened", .recent).keyboardShortcut("2")
            if store.sidebarCollectionNames.contains("Demos") { action("Demos", .demos).keyboardShortcut("3") }
            if store.showsRemovedApps {
                action("Removed Apps", .removed).keyboardShortcut("4")
            }
            if store.hasUnfinishedWork {
                action("Unfinished Work", .recovery).keyboardShortcut("5")
            }
            Divider()
        }
        CommandGroup(replacing: .help) {
            Button("Boxedwine Help") { openWindow(id: "native-help") }
            Button("Third-Party Licenses…") { NativeSupport.showLicenses() }
            Link("Privacy Policy…", destination: NativeSupport.privacyURL)
            Link("Report an Issue on GitHub…", destination: NativeSupport.issuesURL)
            Divider()
            action("Play Minesweeper", .minesweeper)
            action("Try Windows Notepad", .notepad)
        }
    }
}

struct NativeHelpView: View {
    @ObservedObject var store: LibraryStore
    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 24) {
                VStack(alignment: .leading, spacing: 8) {
                    Label("Welcome to Boxedwine", systemImage: "macwindow.on.rectangle")
                        .font(.largeTitle.weight(.semibold)).accessibilityAddTraits(.isHeader)
                    Text("Bring a familiar Windows app to your Mac. Compatibility varies, so try the features you care about before relying on an app.")
                        .foregroundStyle(.secondary)
                }
                topic("Play Minesweeper", symbol: "gamecontroller") {
                    Text("Choose Play Minesweeper in the sidebar or Help menu. Wine’s Minesweeper opens and is added to All Apps. Reveal the safe squares and mark suspected mines with a secondary click.")
                }
                #if !BOXEDWINE_APP_STORE
                topic("Start with a demo", symbol: "gamecontroller") {
                    Text("Choose Demos in the sidebar, then Download & Install. Pinball is ready to open after downloading; NetSurf walks you through a Windows installer. Installed demos appear in All Apps.")
                    Text("Each demo keeps its own Windows files and stays pinned to its Wine package. Identical Wine packages share storage.").foregroundStyle(.secondary)
                }
                #endif
                topic("Add an app you already have", symbol: "plus.app") {
                    Text("Choose File → Add to Library → App or installer. Select a file or folder, then review its contents. ZIP files are unpacked before review.")
#if !BOXEDWINE_APP_STORE
                    Text("You can also paste a direct download URL. Nothing runs until you confirm the action.")
#endif
#if BOXEDWINE_APP_STORE
                    Text("Wine is included with Boxedwine. Your app’s Wine package is saved when you add it; identical packages share storage.")
#else
                    if store.hasWineChoices {
                        Text("Choose a Wine version from the release list. Boxedwine downloads it if needed and saves it with this app before installation. Later changes to the library default won’t change this app’s Wine version.")
                    } else if let wine = store.defaultCatalogWine {
                        Text("New apps use \(wine.wineName). Boxedwine downloads it if needed and saves it with this app before installation.")
                    }
#endif
                    Text("Use Compatibility options during review if the app requires a particular Windows or Wine version. The choice takes effect before the installer or app first opens.")
                    explanation("Add App", "For an app that runs without installation. Choose its program and include its supporting files in the folder or ZIP.")
                    explanation("Run Installer", "For an .exe or .msi setup program. Choose a folder or ZIP when setup needs nearby data files.")
                    explanation("Install from disc", "Drop ISO or CUE images onto empty space in All Apps, or select them with Choose file. For a multi-disc app, add the images together and put the installation disc first. Install runs autorun when available. Browse disc opens Wine Explorer so you can choose setup yourself.")
                    Text("Keep the original images in place. For a CUE sheet, grant access to the folder containing its tracks. Backups save the disc list and leave the images on your Mac.")
                    Text("Local installers mount their source folder without copying. Keep it available to run setup again; backups do not include the original setup files. Apps, downloads and extracted ZIP contents are copied into your library. After an installer closes, choose the installed program you want to open. If setup did not finish, open Troubleshooting and use Run Installer Again.")
                }
                topic("Add or update a collection", symbol: "folder.badge.plus") {
                    Text("Choose Add to Library → Collection, then a JSON file or URL. Review the destination folder and the new, updated, and unchanged counts. Reimporting into the same folder matches stable app IDs, so it updates listings without duplicates. URL imports remember their sources: use Refresh to check for changes, then Apply Changes. Local files can be reimported.")
                    Text("Collections stay available after relaunch. Delete a custom collection or use Reset Demos to remove imported demo listings and restore any bundled listings. These actions keep installed apps and saves.")
                }
                topic("Shared Files and patches", symbol: "folder") {
                    Text("Drop files or folders onto an installed app’s card to copy them into its Shared Files drive, Y:. Use Shared Files → Show Folder to access the same files from your Mac. Copies appear while the app is running. When it is stopped, Shared Files → Run can launch a patch EXE or MSI in that app’s environment. Duplicate names get a numbered copy. Dropping onto empty library space adds a new app.")
                }
                topic("Keep your files and saves", symbol: "archivebox") {
                    Text("Back Up App in App Settings saves an app’s Windows files, settings and Wine package together. Close the app first. If you’ve edited its settings, Save and Back Up includes those changes. Restore App Backup creates a separate library entry.")
                    Text("By default, Remove from Library keeps files in Removed Apps so you can restore them. Enable Delete apps immediately in Settings to go straight to a permanent-deletion confirmation. This erases the app’s files and saves. Existing Removed Apps are kept, and the Manage section hides when it has nothing to show.")
                }
                topic("If an app does not work", symbol: "wrench.and.screwdriver") {
                    Text("Select an app, then Run Another Program → Wine Tools to open Wine Configuration, Registry Editor, Command Prompt, Wine Explorer, Add/Remove Programs, Wine Internet Explorer or Notepad using this app’s Windows files and Wine settings. You can also open another installed program. Your usual program stays selected and its saved command-line arguments are not passed to the tool. Choose File runs an .exe or .msi from your Mac. Allow access to its containing folder so the program can use nearby files. That folder is used directly, so changes to it affect the original files.")
                    Text("In App Settings, use Choose Program to make sure you selected the app rather than its setup or uninstaller. You can also try a different window size there.")
                    Text("To change the Windows version an app sees, close it and use App Settings. The change applies when you next open the app or run its installer. This setting is separate from the Wine package version.")
                    Text("In App Settings → Advanced, use Windows support to update this app’s filesystem or roll back to its previous one. Click Save to apply. This keeps the app’s current files and saves.")
#if !BOXEDWINE_APP_STORE
                    if store.hasWineChoices {
                        Text("In Troubleshooting, expand Try a different Wine version and choose Try Another Wine Version to make a separate test copy. Your original app is preserved. Changes and saves in the copy do not sync back.")
                    }
#endif
                    Text("Open Troubleshooting for help and View Launch Log, which shows output from the latest and previous attempts. Review a log before sharing it: it may contain paths or personal app output. A warning or a successful exit alone does not tell you whether every feature works.")
                    Text("If Windows support needs attention, open Boxedwine → Settings. A complete Boxedwine Wine filesystem package is required. Unfinished Work appears in the sidebar and View menu when an interrupted file operation needs review.")
                }
                topic("Keyboard shortcuts", symbol: "keyboard") {
                    shortcut("Add to Library", "⌘N")
                    shortcut("Find in the current library section", "⌘F")
                    shortcut("Open the selected app", "⌘O")
                    shortcut("Stop the selected running app", "⌘.")
                    shortcut("App Settings", "⌘I")
                    shortcut("Back Up App", "⇧⌘S")
                    shortcut("View Launch Log", "⇧⌘L")
#if BOXEDWINE_APP_STORE
                    shortcut("All Apps / Recently Opened", "⌘1 / ⌘2")
#else
                    shortcut("All Apps / Recently Opened / Demos", "⌘1 / ⌘2 / ⌘3")
#endif
                    shortcut("Removed Apps", "⌘4")
                    shortcut("Unfinished Work (when recovery needs attention)", "⌘5")
                    Text("App actions apply to the visible selection in the library window. Save your work inside a Windows app before stopping it. These shortcuts belong to the native launcher; Windows apps handle keys in their own windows.")
                        .font(.callout).foregroundStyle(.secondary)
                }
            }
            .textSelection(.enabled).padding(28).frame(maxWidth: .infinity, alignment: .leading)
        }
        .frame(minWidth: 570, idealWidth: 650, minHeight: 420, idealHeight: 650)
    }

    private func topic<Content: View>(_ title: String, symbol: String, @ViewBuilder content: () -> Content) -> some View {
        VStack(alignment: .leading, spacing: 10) {
            Label(title, systemImage: symbol).font(.title3.weight(.semibold)).accessibilityAddTraits(.isHeader)
            content()
        }.frame(maxWidth: .infinity, alignment: .leading)
    }
    private func explanation(_ title: String, _ detail: String) -> some View {
        VStack(alignment: .leading, spacing: 3) {
            Text(title).fontWeight(.medium)
            Text(detail).foregroundStyle(.secondary)
        }.padding(.leading, 24)
    }
    private func shortcut(_ title: String, _ keys: String) -> some View {
        HStack { Text(title); Spacer(minLength: 20); Text(keys).monospaced() }
            .accessibilityElement(children: .combine)
    }
}
