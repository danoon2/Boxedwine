// Copyright (C) 2026 The Boxedwine Team
// SPDX-License-Identifier: GPL-2.0-or-later

import SwiftUI
import AppKit
import UniformTypeIdentifiers

struct LibraryView: View {
    @ObservedObject var store: LibraryStore
    @State private var logApp: LibraryApp?
    @State private var appDropTargeted = false
    @FocusState private var searchFocused: Bool

    private var menuActions: NativeLibraryActions? {
        guard !store.presentingLibrarySheet, logApp == nil else { return nil }
        var context = NativeLibraryActions()
        context.actions = [
            .find: { searchFocused = true },
            .allApps: { store.showLibrary() }, .recent: { store.showLibrary(recent: true) }
        ]
        if store.sidebarCollectionNames.contains("Demos") { context.actions[.demos] = { store.showDemos() } }
        context.removeTitle = store.removalActionTitle
        if store.showsRemovedApps { context.actions[.removed] = { store.showRemoved() } }
        if store.hasUnfinishedWork { context.actions[.recovery] = { store.showRecovery() } }
        if store.canEdit && !store.importing {
            context.actions[.add] = { store.showAddApp = true }
            context.actions[.restore] = { store.chooseBackup() }
            if store.canTryBuiltIn(.minesweeper) { context.actions[.minesweeper] = { store.addBuiltIn(.minesweeper) } }
            if store.canTryBuiltIn(.notepad) { context.actions[.notepad] = { store.addBuiltIn(.notepad) } }
        }
        if let app = store.selectedApp {
            let needsProgram = app.executable == nil && !app.isBuiltIn
            context.openTitle = needsProgram ? "Choose Program…" : "Open App"
            if needsProgram ? store.canModify(app) : store.canLaunch(app) {
                context.actions[.open] = { store.openApp(app) }
            }
            if store.canEdit && store.isRunning(app) {
                context.stopTitle = store.isStopping(app) ? "Force Stop" : "Stop App"
                context.actions[.stop] = { store.stop(app) }
            }
            if store.canModify(app) {
                context.actions[.settings] = { store.editingApp = app }
                context.actions[.remove] = { store.requestRemoval(app) }
                if !app.isBuiltIn { context.actions[.chooseProgram] = { store.chooseProgram(app) } }
                if !app.isBuiltIn && store.canLaunch(app) { context.actions[.runAnotherProgram] = { store.chooseAnotherProgram(app) } }
                if store.hasRuntime(app) { context.actions[.backup] = { store.exportBackup(app) } }
            }
            context.actions[.troubleshooting] = { store.troubleshootingApp = app }
            context.actions[.log] = { store.showingLaunchLog = true; logApp = app }
        }
        return context
    }

    private var emptyLibrary: some View {
        VStack(spacing: 15) {
            Image(systemName: "macwindow.on.rectangle").font(.system(size: 42)).foregroundStyle(.secondary)
            Text(store.query.isEmpty ? "Bring your favorite app along." : "No matching apps").font(.title3.weight(.medium))
            Text(store.query.isEmpty ? "Drop a Windows installer, app folder, or disc image (ISO or CUE) here." : "Try a different name.")
                .multilineTextAlignment(.center).foregroundStyle(.secondary)
            Button("Add to Library…") { store.showAddApp = true }.buttonStyle(.borderedProminent)
                .disabled(!store.canEdit || store.importing)
            if store.apps.isEmpty && store.query.isEmpty {
                Button("Play Minesweeper") { store.addBuiltIn(.minesweeper) }.disabled(!store.canTryBuiltIn(.minesweeper))
                if store.sidebarCollectionNames.contains("Demos") { Button("Try a Demo") { store.showDemos() } }
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }

    var body: some View {
        NavigationSplitView {
            List {
                Section("Library") {
                    Button { store.showLibrary() } label: { Label("All Apps", systemImage: "square.grid.2x2") }
                        .listRowBackground(store.recentOnly || store.showingRemoved || store.showingRecovery || store.showingDemos ? Color.clear : Color.accentColor.opacity(0.16))
                        .accessibilityAddTraits(store.recentOnly || store.showingRemoved || store.showingRecovery || store.showingDemos ? [] : .isSelected)
                    Button { store.showLibrary(recent: true) } label: { Label("Recently Opened", systemImage: "clock") }
                        .listRowBackground(store.recentOnly && !store.showingRemoved && !store.showingRecovery ? Color.accentColor.opacity(0.16) : Color.clear)
                        .accessibilityAddTraits(store.recentOnly && !store.showingRemoved && !store.showingRecovery && !store.showingDemos ? .isSelected : [])
                }
                if store.showsRemovedApps || store.hasUnfinishedWork {
                    Section("Manage") {
                        if store.showsRemovedApps {
                            Button { store.showRemoved() } label: {
                                Label("Removed Apps", systemImage: "archivebox")
                            }
                            .listRowBackground(store.showingRemoved ? Color.accentColor.opacity(0.16) : Color.clear)
                            .accessibilityAddTraits(store.showingRemoved ? .isSelected : [])
                        }
                        if store.hasUnfinishedWork {
                            Button { store.showRecovery() } label: { Label("Unfinished Work", systemImage: "arrow.clockwise.circle") }
                                .listRowBackground(store.showingRecovery ? Color.accentColor.opacity(0.16) : Color.clear)
                                .accessibilityAddTraits(store.showingRecovery ? .isSelected : [])
                        }
                    }
                }
                Section("Get Started") {
                    ForEach(store.sidebarCollectionNames, id: \.self) { name in
                        Button { store.showCollection(name) } label: { Label(name, systemImage: "folder") }
                            .listRowBackground(store.showingDemos && store.collectionName == name ? Color.accentColor.opacity(0.16) : Color.clear)
                            .contextMenu {
                                if store.refreshableCollections.contains(name) {
                                    Button("Refresh Collection") { store.refreshCollection(name) }.disabled(store.importing || !store.canEdit)
                                }
                                if name != "Demos" || store.canResetDemos {
                                    Button(name == "Demos" ? "Reset Demos…" : "Delete Collection…") { store.removeCollection(name) }.disabled(store.importing || !store.canEdit)
                                }
                            }
                    }
                    Button { store.addBuiltIn(.minesweeper) } label: { Label("Play Minesweeper", systemImage: "gamecontroller") }
                        .disabled(!store.canTryBuiltIn(.minesweeper))
                    Button { store.addBuiltIn(.notepad) } label: { Label("Try Notepad", systemImage: "note.text") }
                        .disabled(!store.canTryBuiltIn(.notepad))
                }
            }
            .buttonStyle(.plain)
            .navigationSplitViewColumnWidth(min: 155, ideal: 175, max: 220)
        } detail: {
            if store.showingDemos { DemosView(store: store) }
            if !store.showingDemos {
                if store.showingRecovery { OperationRecoveryView(store: store) }
                else if store.showingRemoved { RemovedAppsView(store: store) } else {
                    HStack(spacing: 0) {
                        VStack(alignment: .leading, spacing: 20) {
                            VStack(alignment: .leading, spacing: 6) {
                                Text(store.recentOnly ? "Recently opened" : "Your Windows apps")
                                    .font(.largeTitle.weight(.semibold))
                                Text("A new home for old favorites.")
                                    .foregroundStyle(.secondary)
                            }
                            if !store.runtimeAvailable && !(store.importing && store.transfer == .organizingWine) {
                                HStack(spacing: 12) {
                                    Image(systemName: "shippingbox").font(.title2)
                                    VStack(alignment: .leading, spacing: 3) {
                                        Text(store.runtimeChecking ? "Checking Windows support…" : "Windows support needs attention").fontWeight(.medium)
                                        Text(store.runtimeChecking ? "Apps using the library default will be ready after this check." : (store.runtimeProblem ?? LibraryError.missingRuntime.localizedDescription)).font(.caption).foregroundStyle(.secondary).lineLimit(3)
                                    }
                                    Spacer()
                                    #if !BOXEDWINE_APP_STORE
                                    Button("Choose…") { store.chooseRuntime() }.disabled(!store.canEdit || store.importing || store.runtimeChecking || store.hasRunningApps)
                                    #endif
                                }
                                .padding(14).background(.quaternary, in: RoundedRectangle(cornerRadius: 10))
                            }
                            if !store.importing && store.hasUnfinishedWork {
                                HStack {
                                    Label("Unfinished file operations need review.", systemImage: "arrow.clockwise.circle")
                                    Spacer()
                                    Button("Review") { store.showRecovery() }
                                }.font(.callout).padding(14).background(.quaternary, in: RoundedRectangle(cornerRadius: 10))
                            }
                            if store.hasUnfinishedDeletions {
                                HStack {
                                    Label("An app deletion needs attention.", systemImage: "exclamationmark.triangle")
                                    Spacer()
                                    Button("Review") { store.showRemoved() }
                                }.font(.callout).padding(14).background(.quaternary, in: RoundedRectangle(cornerRadius: 10))
                            }
                            if store.importing { ImportProgressView(store: store) }
                            if store.visibleApps.isEmpty {
                                emptyLibrary
                            } else {
                                LibraryAppsGrid(store: store)
                            }
                            HStack {
                                Text("\(store.apps.count) \(store.apps.count == 1 ? "app" : "apps")")
                                Spacer()
                                Text("Drop files here to add an app")
                            }.font(.caption).foregroundStyle(.secondary)
                        }
                        .padding(26).frame(minWidth: 350, maxWidth: .infinity, maxHeight: .infinity)
                        .contentShape(Rectangle())
                        .overlay {
                            if appDropTargeted && store.canDropApp && store.sharedDropAppID == nil {
                                RoundedRectangle(cornerRadius: 12)
                                    .fill(Color.accentColor.opacity(0.08))
                                    .overlay(RoundedRectangle(cornerRadius: 12).strokeBorder(Color.accentColor, lineWidth: 2))
                                    .overlay {
                                        Label("Drop to Add App", systemImage: "plus.circle.fill")
                                            .font(.title3.weight(.semibold)).padding(20)
                                            .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 12))
                                    }
                                    .padding(12).allowsHitTesting(false)
                            }
                        }
                        .dropDestination(for: URL.self) { urls, _ in
                            appDropTargeted = false
                            return store.receiveAppDrop(urls)
                        } isTargeted: { appDropTargeted = $0 }

                        if let app = store.selectedApp {
                            Divider()
                            ScrollView {
                                VStack(alignment: .leading, spacing: 18) {
                                    AppIcon(app: app, repository: store.repository, demoImage: store.defaultIconURL(for: app))
                                        .id("\(app.id)-\(app.executable ?? "")-\(store.activity[app.id] ?? "")")
                                    Text(app.name).font(.title2.weight(.semibold))
                                    Text(app.isBuiltIn ? "Windows utility" : "Windows app").foregroundStyle(.secondary)
                                    Button {
                                        if store.isRunning(app) { store.stop(app) } else { store.openApp(app) }
                                    } label: {
                                        Label(store.isStopping(app) ? "Force Stop" : store.isRunning(app) ? "Stop App" : app.executable == nil && !app.isBuiltIn ? "Choose Program…" : "Open App",
                                              systemImage: store.isRunning(app) ? "stop.fill" : "play.fill")
                                            .frame(maxWidth: .infinity)
                                    }
                                    .buttonStyle(.borderedProminent).controlSize(.large)
                                    .disabled(!store.canEdit || (!store.isRunning(app) && (store.importingRuntime || store.backingUpID == app.id || ((app.executable != nil || app.isBuiltIn) && !store.hasRuntime(app)))))
                                    if let activity = store.activity[app.id] { Text(activity).font(.callout).foregroundStyle(.secondary) }
                                    if let problem = store.launchProblems[app.id] {
                                        VStack(alignment: .leading, spacing: 8) {
                                            Label("Launch needs attention", systemImage: "exclamationmark.triangle").font(.callout.weight(.medium))
                                            Text(problem).font(.caption)
                                            Button("Review Launch Log…") { store.showingLaunchLog = true; logApp = app }
                                        }.padding(12).background(.quaternary, in: RoundedRectangle(cornerRadius: 8))
                                    }
                                    Divider()
                                    LabeledContent("Display mode:", value: app.fullScreen ? "Full screen" : "Windowed")
                                    LabeledContent("Resolution:", value: app.resolution)
                                    Text(store.wineDescription(for: app)).font(.caption).foregroundStyle(.secondary)
                                        .accessibilityLabel("Windows support, \(store.wineDescription(for: app))")
                                    Text("Your settings and files stay with this app.").font(.caption).foregroundStyle(.secondary)
                                    if !app.isBuiltIn {
                                        Button("Run Another Program…") { store.chooseAnotherProgram(app) }
                                            .disabled(!store.canModify(app) || !store.canLaunch(app))
                                            .help("Run a configuration tool or another program for this app.")
                                    }
                                    Button("Shared Files…") { store.showSharedFiles(app) }.disabled(!store.canShareFiles(app))
                                    Button("App Settings…") { store.editingApp = app }.disabled(!store.canModify(app))
                                    Button("Troubleshooting…") { store.troubleshootingApp = app }
                                    Divider()
                                    AppStorageView(app: app, repository: store.repository, running: store.isRunning(app),
                                                   revision: "\(store.storageRevision)-\(store.activity[app.id] ?? "")")
                                    Button(store.removalActionTitle) { store.requestRemoval(app) }
                                        .disabled(!store.canModify(app))
                                        .help(store.removalActionHelp)
                                    Text("Compatibility varies between Windows apps. Opening an app does not mean all of its features will work.")
                                        .font(.caption).foregroundStyle(.secondary)
                                }
                                .padding(24).frame(maxWidth: .infinity, alignment: .topLeading)
                            }
                            .frame(width: 260).frame(maxHeight: .infinity)
                            .background(.quaternary.opacity(0.35))
                        }
                    }
                }
            }
        }
        .frame(minWidth: 820, minHeight: 540)
        .searchable(text: $store.query, prompt: store.showingDemos ? "Search collection" : "Search your apps")
        .searchFocused($searchFocused)
        .focusedSceneValue(\.nativeLibraryActions, menuActions)
        .toolbar { ToolbarItem { Button { store.showAddApp = true } label: { Label("Add to Library", systemImage: "plus") }
            .disabled(!store.canEdit || store.importing) } }
        .sheet(isPresented: $store.showAddApp, onDismiss: store.addAppSheetDismissed) {
            if let disc = store.discSource { DiscInstallView(store: store, app: disc) }
            else { AddAppView(store: store) }
        }
        #if !BOXEDWINE_APP_STORE
        .sheet(item: $store.builtInWineDownload, onDismiss: store.presentNextProgramChoice) { download in
            BuiltInDownloadView(store: store, download: download)
        }
        #endif
        .sheet(item: $store.editingApp, onDismiss: store.settingsSheetDismissed) { app in AppSettingsView(store: store, app: app) }
        .sheet(item: $store.troubleshootingApp, onDismiss: store.troubleshootingSheetDismissed) { app in
            AppTroubleshootingView(store: store, app: app)
        }
        .sheet(item: $store.choosingProgram, onDismiss: store.presentNextProgramChoice) { app in
            if let repository = store.repository {
                ProgramChooserView(repository: repository, app: app, notice: store.programChoiceNotice(for: app), onSave: store.save)
            }
        }
        .sheet(item: $store.choosingAnotherProgram, onDismiss: store.presentNextProgramChoice) { app in
            if let repository = store.repository {
                ProgramChooserView(repository: repository, app: app, runOnce: true, onSave: store.runAnotherProgram, onChooseFile: store.chooseExternalProgram, onWineTool: store.runWineTool)
            }
        }
        .sheet(item: $store.recoveryCleanupCandidate, onDismiss: store.presentNextProgramChoice) { item in
            RecoveryCleanupView(store: store, item: item)
        }
        #if !BOXEDWINE_APP_STORE
        .sheet(item: $store.wineTrialCandidate, onDismiss: store.wineTrialSheetDismissed) { app in
            WineTrialView(store: store, app: app)
        }
        #endif
        .sheet(item: $store.deletionCandidate, onDismiss: store.deletionSheetDismissed) { candidate in
            DeleteAppView(store: store, candidate: candidate)
        }
        .sheet(item: $store.removedAppsDeletion, onDismiss: store.presentNextProgramChoice) { candidate in
            DeleteRemovedAppsView(store: store, candidate: candidate)
        }
        .sheet(item: $logApp, onDismiss: { store.showingLaunchLog = false; store.presentNextProgramChoice() }) { app in LaunchLogView(store: store, app: app) }
        .confirmationDialog("Remove \(store.removalCandidate?.name ?? "this app") from the library?",
                            isPresented: Binding(get: { store.removalCandidate != nil }, set: { if !$0 { store.removalCandidate = nil } }),
                            titleVisibility: .visible, presenting: store.removalCandidate) { app in
            Button("Remove from Library") { store.remove(app) }
            Button("Cancel", role: .cancel) { store.removalCandidate = nil }
        } message: { _ in
            Text("Your installed files, settings, and saves will be kept. You can restore the app from Removed Apps. This does not free disk space.")
        }
        .onChange(of: store.removalCandidate?.id) { store.presentNextProgramChoice() }
        .onChange(of: store.showsRemovedApps) { _, visible in
            if !visible && store.showingRemoved { store.showLibrary() }
        }
        .onChange(of: store.errorMessage) { store.presentNextProgramChoice() }
        .alert("Boxedwine needs your attention", isPresented: Binding(get: { store.errorMessage != nil }, set: { if !$0 { store.errorMessage = nil } })) {
            Button("OK") { store.errorMessage = nil }
        } message: { Text(store.errorMessage ?? "") }
    }
}

private struct LibraryAppsGrid: View {
    @ObservedObject var store: LibraryStore
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    var body: some View {
        ScrollViewReader { proxy in
            ScrollView {
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 160), alignment: .top)], alignment: .leading, spacing: 14) {
                    ForEach(store.visibleApps) { app in
                        LibraryAppCard(store: store, app: app).id(app.id)
                    }
                }
            }
            .task(id: store.appIDToReveal) {
                guard let id = store.appIDToReveal else { return }
                // Let the new card and detail panel join the layout, including
                // when an install switches from Demos or clears a search.
                await Task.yield()
                guard !Task.isCancelled, store.appIDToReveal == id else { return }
                if store.selectedID == id, store.visibleApps.contains(where: { $0.id == id }) {
                    withAnimation(reduceMotion ? nil : .easeInOut(duration: 0.2)) {
                        proxy.scrollTo(id, anchor: .center)
                    }
                }
                store.didRevealApp(id)
            }
        }
    }
}

private struct LibraryAppCard: View {
    @ObservedObject var store: LibraryStore
    let app: LibraryApp
    @State private var sharedDropTarget = false
    private var status: String { store.activity[app.id] ?? (app.executable != nil || app.isBuiltIn ? "Ready to open" : "Choose a program") }
    var body: some View {
        Button { store.selectedID = app.id } label: {
            VStack(alignment: .leading, spacing: 12) {
                AppIcon(app: app, repository: store.repository, demoImage: store.defaultIconURL(for: app))
                    .id("\(app.id)-\(app.executable ?? "")-\(store.activity[app.id] ?? "")")
                VStack(alignment: .leading, spacing: 4) {
                    Text(app.name).fontWeight(.medium).lineLimit(2)
                    Text(sharedDropTarget ? "Copy to Shared Files (Y:)" : status)
                        .font(.caption).foregroundStyle(.secondary).lineLimit(2)
                }
                Spacer(minLength: 0)
            }
            .frame(maxWidth: .infinity, minHeight: 116, alignment: .topLeading).padding(14)
            .background(sharedDropTarget || store.selectedID == app.id ? Color.accentColor.opacity(0.13) : Color.clear,
                        in: RoundedRectangle(cornerRadius: 10))
            .overlay(RoundedRectangle(cornerRadius: 10).stroke(store.selectedID == app.id ? Color.accentColor.opacity(0.6) : .clear))
            .overlay(alignment: .bottom) {
                if store.isLaunching(app) {
                    ProgressView().progressViewStyle(.linear)
                        .padding(.horizontal, 14).padding(.bottom, 6)
                        .accessibilityLabel("Launching \(app.name)")
                        .allowsHitTesting(false)
                }
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .dropDestination(for: URL.self) { urls, _ in
            store.sharedDropAppID = nil
            store.addSharedFiles(urls, to: app)
            return true
        } isTargeted: {
            sharedDropTarget = $0 && store.canShareFiles(app)
            if $0 { store.sharedDropAppID = app.id }
            else if store.sharedDropAppID == app.id { store.sharedDropAppID = nil }
        }
        .simultaneousGesture(TapGesture(count: 2).onEnded {
            store.selectedID = app.id
            let needsProgram = app.executable == nil && !app.isBuiltIn
            guard !store.presentingLibrarySheet,
                  needsProgram ? store.canModify(app) : store.canLaunch(app) else { return }
            store.openApp(app)
        })
        .accessibilityLabel(app.name)
        .accessibilityValue(status)
        .accessibilityAddTraits(store.selectedID == app.id ? .isSelected : [])
        .accessibilityHint("Select to see app actions. Double-click to open. Command O opens the selected app.")
        .contextMenu {
            Button("Open App") { store.openApp(app) }.disabled(!store.canLaunch(app))
            if !app.isBuiltIn {
                Button("Run Another Program…") { store.chooseAnotherProgram(app) }
                    .disabled(!store.canModify(app) || !store.canLaunch(app))
            }
            Button("Shared Files…") { store.showSharedFiles(app) }.disabled(!store.canShareFiles(app))
            Button("App Settings…") { store.editingApp = app }.disabled(!store.canModify(app))
            Button("Troubleshooting…") { store.troubleshootingApp = app }
            Button("Back Up App…") { store.exportBackup(app) }
                .disabled(!store.canModify(app) || !store.hasRuntime(app))
            Divider()
            AppStorageView(app: app, repository: store.repository, running: store.isRunning(app),
               revision: "\(store.storageRevision)-\(store.activity[app.id] ?? "")")
            Button(store.removalActionTitle) { store.requestRemoval(app) }
                .disabled(!store.canModify(app))
                .help(store.removalActionHelp)
        }
        // Keep this outside the card button and its double-click gesture.
        // Neither overlay changes the card's layout when launch state changes.
        .overlay(alignment: .topTrailing) {
            if store.isLaunching(app) {
                Button("Stop") { store.stop(app) }
                    .controlSize(.small).disabled(!store.canEdit)
                    .accessibilityLabel("Stop launching \(app.name)")
                    .padding(14)
            }
        }
    }
}

struct AppIcon: View {
    let app: LibraryApp
    let repository: LibraryRepository?
    var demoImage: URL? = nil
    private var executableURL: URL? {
        guard let repository, let path = app.executable else { return nil }
        return try? repository.confinedURL(path, beneath: repository.root(for: app))
    }
    var body: some View {
        ExecutableIcon(url: executableURL, symbol: app.wineProgram?.symbol ?? "macwindow", customPNG: app.customIconPNG, demoImage: demoImage)
    }
}

#if !BOXEDWINE_APP_STORE
private struct BuiltInDownloadView: View {
    @ObservedObject var store: LibraryStore
    let download: LibraryStore.BuiltInDownload
    private var wine: CatalogWine { download.wine }
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        VStack(alignment: .leading, spacing: 18) {
            Text("Download Wine to try \(download.program.name)").font(.title2.weight(.semibold))
            Text("\(download.program.name) needs \(wine.wineName). The download is \(ByteCountFormatter.string(fromByteCount: wine.bytes, countStyle: .file)).")
                .fixedSize(horizontal: false, vertical: true)
            Text("\(download.program.name) will open when setup finishes. Other apps using this Wine package can share the download.")
                .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            Divider()
            HStack {
                Button("Cancel", role: .cancel) { dismiss() }.keyboardShortcut(.cancelAction)
                Spacer()
                Button("Download & Open") { store.downloadWineForBuiltIn(download) }
                    .keyboardShortcut(.defaultAction)
                    .disabled(!store.canEdit || store.importing || store.runtimeChecking)
            }
        }.padding(28).frame(width: 440)
    }
}

#endif

struct CatalogWinePicker: View {
    @ObservedObject var store: LibraryStore
    @Binding var selectedID: String?
    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            #if BOXEDWINE_APP_STORE
            if let wine = store.defaultCatalogWine {
                Text("Wine \(wine.wineVersion) is included with Boxedwine.")
                    .font(.caption).foregroundStyle(.secondary)
                if store.wineDownloadStatus(wine) == .required {
                    Text(WineCatalogError.downloadsUnavailable.localizedDescription).font(.caption).foregroundStyle(.red)
                }
            }
            #else
            if store.hasWineChoices {
                Picker("Wine version", selection: $selectedID) {
                    ForEach(store.wineVersions) { Text($0.wineName).tag(Optional($0.id)) }
                }.accessibilityLabel("Wine version")
            } else if let wine = store.defaultCatalogWine {
                Text(wine.wineName).font(.callout)
            } else {
                Text("Wine list unavailable").foregroundStyle(.secondary)
            }
            if let wine = store.wineVersions.first(where: { $0.id == selectedID }) {
                Text(store.wineDownloadStatus(wine).message(for: wine))
                    .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                Text("This app stays pinned to this Wine package. Identical packages share storage.").font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            #endif
            if let problem = store.wineCatalogProblem {
                Text(problem).font(.caption).foregroundStyle(.red).fixedSize(horizontal: false, vertical: true)
            }
        }
        .onAppear {
            if selectedID == nil { selectedID = store.defaultCatalogWine?.id }
            store.refreshWineDownloads()
        }
    }
}

struct AddAppView: View {
    @ObservedObject var store: LibraryStore
    @State private var purpose = ""
    @State private var link = ""
    @State private var name = ""
    @State private var action = ""
    @State private var program = ""
    @State private var destination = ""
    @State private var windowsVersion = WindowsVersion.wineDefault
    @State private var wineID: String?
    @Environment(\.dismiss) private var dismiss
    private var collection: CollectionSnapshot? { store.preparedSource?.collection }
    private var choices: [String] { (store.preparedSource?.programs ?? []).filter { action != "app" || $0.lowercased().hasSuffix(".exe") } }
    private var canDownloadSource: Bool {
        #if BOXEDWINE_APP_STORE
        purpose == "collection"
        #else
        true
        #endif
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text(store.preparedSource == nil ? "Add to Library" : collection == nil ? "Review App" : "Review Collection").font(.title2.weight(.semibold))
            if store.importing {
                ImportProgressView(store: store)
            } else if let prepared = store.preparedSource {
                Text(prepared.original.isFileURL ? prepared.original.lastPathComponent : prepared.original.absoluteString)
                    .font(.callout).foregroundStyle(.secondary).textSelection(.enabled).lineLimit(3)
                if let collection {
                    TextField("Folder name", text: $destination)
                    Menu("Use Existing Folder") {
                        Button("Demos") { destination = "Demos" }
                        ForEach(store.collectionNames, id: \.self) { name in Button(name) { destination = name } }
                    }
                    if let changes = try? store.collectionStore?.preview(collection, destination: destination) {
                        Text(changes.description).font(.callout)
                    }
                    Text("Existing entries are updated by ID. Listings absent from this import are kept. Apps download when you choose to install them.").font(.callout).foregroundStyle(.secondary)
                    Text(collection.apps.prefix(8).compactMap { $0["Name"] }.joined(separator: ", ")).font(.callout).lineLimit(4)
                } else {
                    TextField("App name", text: $name)
                    Picker("Add as", selection: $action) {
                        Text("Choose how to add these files").tag("")
                        Text("Ready-to-run app").tag("app")
                        Text("Run an installer").tag("installer")
                    }
                    if !action.isEmpty {
                        Picker(action == "installer" ? "Installer" : "Program to open", selection: $program) {
                            Text("Choose a program").tag("")
                            ForEach(choices, id: \.self) { Text($0).tag($0) }
                        }
                    }
                    if action == "app" && !prepared.isDirectory {
                        Text("Choose the app’s containing folder so its supporting files are included.").font(.callout).foregroundStyle(.secondary)
                    } else if action == "installer" && !prepared.requiresCopy {
                        Text("Mount the installer folder without copying: \(prepared.isDirectory ? prepared.source.path : prepared.source.deletingLastPathComponent().path)\nKeep it available to run setup again. Backups include the installed app, not these source files.").font(.callout).foregroundStyle(.secondary)
                    } else {
                        Text(action == "installer" ? "Copy the setup files into your library, then open the selected installer." : "Copy the app and supporting files into your library.").font(.callout).foregroundStyle(.secondary)
                    }
                    DisclosureGroup("Compatibility options") {
                        CatalogWinePicker(store: store, selectedID: $wineID)
                        WindowsVersionPicker(selection: $windowsVersion)
                    }
                }
            } else if purpose.isEmpty {
                Text("What would you like to add?").foregroundStyle(.secondary)
                choice("App or installer", "Install an app or add one that is ready to run.", "app.badge") { purpose = "app" }
                choice("Collection", "Add a folder of games and apps to browse and install later.", "folder.badge.plus") { purpose = "collection" }
                choice("Restore a backup", "Restore an app with its files, settings, and Wine version.", "arrow.counterclockwise") { store.chooseBackup() }
            } else {
                Text(purpose == "collection" ? "A collection is a list of apps you can browse; apps are downloaded only when you choose to install them. To add the extended Boxedwine demo collection, enter https://boxedwine.org/demos.json below." : "Choose where your app or installer files are.")
                    .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true).textSelection(.enabled)
                choice("Choose file…", purpose == "collection" ? "Collection JSON" : "ZIP, EXE, MSI, ISO, or CUE", "doc") { store.chooseAddSource(folder: false, collectionOnly: purpose == "collection") }
                if purpose == "app" {
                    choice("Choose folder…", "An app or setup with supporting files.", "folder") { store.chooseAddSource(folder: true, collectionOnly: false) }
                }
                if canDownloadSource {
                    TextField("File download URL", text: $link)
                    Button("Download & Continue") {
                        guard let url = URL(string: link.trimmingCharacters(in: .whitespacesAndNewlines)), PreparedAppSource.validURL(url) else { store.reportAddAppError("Enter a complete HTTP or HTTPS file link."); return }
                        store.prepareAddSource(url, collectionOnly: purpose == "collection")
                    }.disabled(link.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                }
            }
            if let error = store.addAppError, !store.importing {
                Label(error, systemImage: "exclamationmark.triangle.fill")
                    .font(.callout).foregroundStyle(.red)
                    .fixedSize(horizontal: false, vertical: true).textSelection(.enabled)
                    .padding(12).frame(maxWidth: .infinity, alignment: .leading)
                    .background(.red.opacity(0.08), in: RoundedRectangle(cornerRadius: 8))
                    .accessibilityIdentifier("add-app-error")
            }
            Divider()
            HStack {
                if !purpose.isEmpty || store.preparedSource != nil {
                    Button("Back") { store.addAppError = nil; if store.preparedSource != nil { store.preparedSource = nil; if purpose.isEmpty { purpose = "app" } } else { purpose = "" } }.disabled(store.importing)
                }
                Spacer()
                Button("Cancel") { dismiss() }.keyboardShortcut(.cancelAction).disabled(store.importing)
                if let prepared = store.preparedSource, !store.importing {
                    if let collection {
                        Button("Add Collection") { store.addCollection(collection, destination: destination) }
                            .buttonStyle(.borderedProminent).disabled((try? CollectionSnapshot.folderName(destination)) == nil)
                    } else {
                        Button(action == "installer" ? "Run Installer" : action == "app" && !prepared.isDirectory ? "Choose App Folder…" : "Add App") {
                            guard let wine = store.wineVersions.first(where: { $0.id == wineID }) else { return }
                            store.importPrepared(prepared, action: action, program: program, name: name, windows: windowsVersion, wine: wine)
                        }.buttonStyle(.borderedProminent)
                            .disabled(action.isEmpty || program.isEmpty || name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty || !store.canSelectWine(wineID))
                    }
                }
            }
        }.padding(28).frame(width: 500)
            .interactiveDismissDisabled(store.importing)
            .onAppear {
                wineID = store.defaultCatalogWine?.id
                if let dropped = store.droppedAppSource {
                    purpose = "app"
                    if dropped.isDisc { store.prepareDiscs(dropped.urls) }
                    else { store.prepareAddSource(dropped.url) }
                }
            }
            .onChange(of: store.preparedSource?.source) { _, _ in
                guard let prepared = store.preparedSource else { return }
                name = prepared.name; action = prepared.suggestedAction; destination = prepared.collection?.folder ?? ""
                chooseProgram()
            }
            .onChange(of: action) { _, _ in chooseProgram() }
            .onChange(of: link) { _, _ in store.addAppError = nil }
    }
    private func chooseProgram() {
        let setups = choices.filter { ($0 as NSString).pathExtension.lowercased() == "msi" || ($0 as NSString).lastPathComponent.range(of: "^(setup|install)", options: [.regularExpression, .caseInsensitive]) != nil }
        let apps = choices.filter { !ProgramCandidate(path: $0).isMaintenanceTool }
        program = action == "installer" && setups.count == 1 ? setups[0] : action == "app" && apps.count == 1 ? apps[0] : choices.count == 1 ? choices[0] : ""
    }
    private func choice(_ title: String, _ detail: String, _ icon: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            VStack(alignment: .leading, spacing: 5) {
                Label(title, systemImage: icon)
                Text(detail).font(.caption).foregroundStyle(.secondary)
            }.frame(maxWidth: .infinity, alignment: .leading).padding(10)
        }
    }
}

struct AppSettingsView: View {
    @ObservedObject var store: LibraryStore
    @State private var wineChange: AppWineChange = .keep
    private var wineUpdate: CatalogWine? { app.wineUpdate(in: store.wineVersions) }
    @State var app: LibraryApp
    @State private var showProgramChooser = false
    @State private var argumentText = ""
    @State private var boxedwineArgumentText = ""
    @State private var selectedTab = 0
    @State private var sensitivity = 100
    @State private var sensitivityMinimum = 25
    @State private var sensitivityMaximum = 400
    @State private var sensitivityNotice = false
    @State private var openingHeight: CGFloat = 650
    @State private var showBoxedwineHelp = false
    @State private var importingIcon = false
    @State private var iconProblem: String?
    @Environment(\.dismiss) private var dismiss
    private var demoArguments: [String] {
        guard !app.isBuiltIn, let settings = app.demoSettings else { return [] }
        let directory = app.executable.map { (("/" + $0) as NSString).deletingLastPathComponent } ?? "(program folder)"
        return settings.launchArguments(workingDirectory: directory)
    }
    private var boxedwineProblem: String? {
        do { _ = try MouseSensitivity.arguments(text: boxedwineArgumentText, value: sensitivity); return nil }
        catch { return error.localizedDescription }
    }
    private var settingsToSave: LibraryApp? {
        guard let parsed = try? MouseSensitivity.arguments(text: boxedwineArgumentText, value: sensitivity) else { return nil }
        var updated = app
        updated.boxedwineArguments = parsed.isEmpty ? nil : parsed
        updated.arguments = argumentText.isEmpty ? [] : argumentText.split(separator: "\n", omittingEmptySubsequences: false).map(String.init)
        return updated
    }
    private var canSave: Bool {
        (wineChange != .update || store.canSelectWine(wineUpdate?.id)) &&
        !importingIcon && store.canModify(app) && !app.name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty && boxedwineProblem == nil
    }
    private var hasSettingsChanges: Bool { settingsToSave != store.apps.first { $0.id == app.id } }
    private func setSensitivity(_ value: Int) {
        sensitivity = value
        sensitivityMinimum = min(sensitivityMinimum, value)
        sensitivityMaximum = max(sensitivityMaximum, value)
    }
    private func transferSensitivity() {
        let transfer = MouseSensitivity.transfer(boxedwineArgumentText)
        if let value = transfer.value {
            setSensitivity(value)
            boxedwineArgumentText = transfer.text
            sensitivityNotice = true
        }
    }
    private func chooseIcon() {
        let panel = NSOpenPanel()
        panel.title = "Choose App Icon"
        panel.prompt = "Use Image"
        panel.allowedContentTypes = [.image]
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        panel.allowsMultipleSelection = false
        guard panel.runModal() == .OK, let url = panel.url else { return }
        importingIcon = true
        iconProblem = nil
        Task {
            do { app.customIconPNG = try await WindowsIconCache.shared.importCustomIcon(from: url) }
            catch { iconProblem = error.localizedDescription }
            importingIcon = false
        }
    }

    private var general: some View {
        VStack(alignment: .leading, spacing: 18) {
            LabeledContent("Name") { TextField("Name", text: $app.name).labelsHidden().textFieldStyle(.roundedBorder) }
            if !app.isBuiltIn {
                LabeledContent("Program") {
                    HStack {
                        if let path = app.executable {
                            Text(ProgramCandidate(path: path).windowsPath).lineLimit(2).truncationMode(.middle)
                                .help(ProgramCandidate(path: path).windowsPath)
                        } else { Text("No program selected").foregroundStyle(.secondary) }
                        Spacer(minLength: 8)
                        Button("Choose Program…") { showProgramChooser = true }.fixedSize()
                    }
                }
            }
            HStack {
                Text("Window size")
                TextField("1024x768", text: $app.resolution).frame(width: 105).textFieldStyle(.roundedBorder)
                    .accessibilityLabel("Window size")
                Menu {
                    ForEach(["640x480", "800x600", "1024x768", "1280x720", "1920x1080"], id: \.self) { size in
                        Button(size) { app.resolution = size }
                    }
                } label: { Image(systemName: "chevron.down") }
                    .menuStyle(.borderlessButton).frame(width: 20).help("Window size presets")
                Spacer(minLength: 8)
                Toggle("Open in full screen", isOn: $app.fullScreen).toggleStyle(.checkbox)
            }
            VStack(alignment: .leading, spacing: 6) {
                HStack {
                    Text("Mouse sensitivity")
                    Text("100% is normal · Captured mouse only").font(.caption).foregroundStyle(.secondary)
                }
                HStack {
                    Slider(value: Binding(get: { Double(sensitivity) }, set: { sensitivity = Int($0.rounded()) }),
                           in: Double(sensitivityMinimum)...Double(sensitivityMaximum))
                        .accessibilityLabel("Mouse sensitivity").accessibilityValue("\(sensitivity)%")
                    Text("\(sensitivity)%").monospacedDigit().frame(width: 48, alignment: .trailing)
                    Button("Reset") { sensitivity = 100 }
                }
            }
            VStack(alignment: .leading, spacing: 5) {
                WindowsVersionPicker(selection: Binding(get: { app.preferredWindowsVersion }, set: { app.chooseWindowsVersion($0) }))
                Text("Applies on the next launch.").font(.caption).foregroundStyle(.secondary)
            }
            CdromImagesEditor(app: $app)
        }
    }

    private var advanced: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text(store.wineDescription(for: app)).font(.caption).foregroundStyle(.secondary)
            if wineUpdate != nil || app.previousWinePackage != nil {
                VStack(alignment: .leading, spacing: 5) {
                    Picker("Windows support", selection: $wineChange) {
                        Text("Keep current filesystem").tag(AppWineChange.keep)
                        if let update = wineUpdate {
                            Text("Update to filesystem \(update.filesystemVersion)").tag(AppWineChange.update)
                        }
                        if let previous = app.previousWinePackage {
                            Text("Roll back to filesystem \(previous.filesystemVersion)").tag(AppWineChange.rollback)
                        }
                    }
                    if wineChange == .update, let update = wineUpdate {
                        Text(store.wineDownloadStatus(update).message(for: update)).font(.caption)
                    }
                    Text("Save to switch this app only. Updates keep one previous filesystem. Rolling back leaves your game files and saves as they are.")
                        .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                }
            }
            VStack(alignment: .leading, spacing: 6) {
                HStack(spacing: 12) {
                    AppIcon(app: app, repository: store.repository, demoImage: store.defaultIconURL(for: app))
                    VStack(alignment: .leading, spacing: 6) {
                        Text("App icon")
                        HStack {
                            Button("Choose Image…") { chooseIcon() }.disabled(importingIcon)
                            Button("Use Automatic") { app.customIconPNG = nil; iconProblem = nil }
                                .disabled(importingIcon || app.customIconPNG == nil)
                            if importingIcon { ProgressView().controlSize(.small) }
                        }
                    }
                }
                Text(app.customIconPNG == nil ? "Automatic program icon or demo artwork." : "Custom image saved with this app.")
                    .font(.caption).foregroundStyle(.secondary)
                if let iconProblem { Text(iconProblem).font(.caption).foregroundStyle(.red) }
            }
            VStack(alignment: .leading, spacing: 5) {
                Picker("Wine renderer", selection: Binding(get: { app.preferredWineRenderer }, set: { app.chooseWineRenderer($0) })) {
                    ForEach(WineRenderer.allCases) { Text($0.title).tag($0) }
                }
                Text("GDI supports older 2D apps; disables Direct3D acceleration.").font(.caption).foregroundStyle(.secondary)
            }
            VStack(alignment: .leading, spacing: 5) {
                Picker("Wine OpenGL interface", selection: Binding(get: { app.preferredOpenGLBackend }, set: { app.chooseOpenGLBackend($0) })) {
                    ForEach(WineOpenGLBackend.allCases) { Text($0.title).tag($0) }
                }
                Text("Try GLX or EGL if graphics fail to start or render correctly.").font(.caption).foregroundStyle(.secondary)
            }
            if !demoArguments.isEmpty {
                VStack(alignment: .leading, spacing: 5) {
                    Text("Demo launch arguments").font(.caption)
                    Text(demoArguments.joined(separator: "\n")).font(.system(.caption, design: .monospaced)).textSelection(.enabled)
                    Text("Boxedwine arguments below can override matching demo options.").font(.caption).foregroundStyle(.secondary)
                }
            }
            VStack(alignment: .leading, spacing: 6) {
                HStack {
                    Text("Boxedwine arguments")
                    Text("One option or value per line").font(.caption).foregroundStyle(.secondary)
                    Spacer()
                    Button("Supported Options") { showBoxedwineHelp = true }.font(.caption)
                        .popover(isPresented: $showBoxedwineHelp) {
                            ScrollView { Text(BoxedwineArguments.help).font(.system(.caption, design: .monospaced)).textSelection(.enabled).padding() }
                                .frame(width: 410, height: 400)
                        }
                }
                SensitivityArgumentEditor(text: $boxedwineArgumentText) { value in
                    setSensitivity(value)
                    sensitivityNotice = true
                }.frame(height: 82)
                if sensitivityNotice {
                    Text("Mouse sensitivity moved to General.").font(.caption).foregroundStyle(.secondary)
                }
                if let problem = boxedwineProblem {
                    Text(problem).font(.caption).foregroundStyle(.red).fixedSize(horizontal: false, vertical: true)
                }
            }
            VStack(alignment: .leading, spacing: 6) {
                HStack {
                    Text("App arguments")
                    Text("One argument per line").font(.caption).foregroundStyle(.secondary)
                }
                ArgumentTextEditor(text: $argumentText, label: "App arguments", height: 75)
                Text("Spaces are preserved; omit surrounding quotes.").font(.caption).foregroundStyle(.secondary)
            }
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text("App settings").font(.title2.weight(.semibold))
            Picker("Settings tab", selection: $selectedTab) {
                Text("General").tag(0)
                Text("Advanced").tag(1)
            }.pickerStyle(.segmented).labelsHidden().frame(width: 240).frame(maxWidth: .infinity)
            ScrollView {
                Group {
                    if selectedTab == 0 { general } else { advanced }
                }.padding(12).frame(maxWidth: .infinity, alignment: .leading)
            }.background {
                RoundedRectangle(cornerRadius: 6).strokeBorder(Color(nsColor: .separatorColor), lineWidth: 1)
            }
            HStack {
                Button(hasSettingsChanges ? "Save and Back Up…" : "Back Up App…") {
                    if let updated = settingsToSave { store.saveAndBackUp(updated) }
                }
                .disabled(!canSave || !store.hasRuntime(app) || wineChange != .keep)
                .help("Save these settings, then back up this app’s Windows files, settings, and Wine package.")
                Spacer()
                Button("Cancel") { dismiss() }.keyboardShortcut(.cancelAction)
                Button("Save") {
                    if let updated = settingsToSave { store.save(updated, wineChange: wineChange) }
                }.keyboardShortcut(.defaultAction).disabled(!canSave)
            }
        }.padding(24).frame(width: 660, height: openingHeight)
        .onAppear {
            argumentText = app.arguments.joined(separator: "\n")
            let transfer = MouseSensitivity.transfer((app.boxedwineArguments ?? []).joined(separator: "\n"))
            boxedwineArgumentText = transfer.text
            setSensitivity(transfer.value ?? 100)
            let available = (NSApp.keyWindow?.screen ?? NSScreen.main)?.visibleFrame.height ?? 900
            openingHeight = min(available * 0.9, CGFloat(650 + min(3, (app.cdromImages ?? []).count) * 30))
        }
        .onChange(of: selectedTab) { transferSensitivity() }
        .sheet(isPresented: $showProgramChooser) {
            if let repository = store.repository {
                ProgramChooserView(repository: repository, app: app, saveTitle: "Use This Program", onSave: { chosen in
                    app.name = chosen.name
                    app.executable = chosen.executable
                    showProgramChooser = false
                })
            }
        }
    }
}

struct AppTroubleshootingView: View {
    private struct Tip: Decodable, Identifiable {
        let id: String
        let title: String
        let advice: String
        let knownGames: [String]
    }
    private static let tips: [Tip] = {
        guard let url = Bundle.main.url(forResource: "troubleshooting", withExtension: "json"),
              let data = try? Data(contentsOf: url),
              let tips = try? JSONDecoder().decode([Tip].self, from: data) else {
            return [Tip(id: "unavailable", title: "Compatibility tips unavailable", advice: "Reinstall Boxedwine to restore its help files.", knownGames: [])]
        }
        return tips
    }()
    @ObservedObject var store: LibraryStore
    let app: LibraryApp
    @State private var showLaunchLog = false
    @Environment(\.dismiss) private var dismiss

    private func topic<Content: View>(_ title: String, @ViewBuilder content: @escaping () -> Content) -> some View {
        DisclosureGroup {
            VStack(alignment: .leading, spacing: 10, content: content)
                .font(.callout).foregroundStyle(.secondary)
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.top, 8)
                .textSelection(.enabled)
        } label: {
            Text(title).font(.callout.weight(.medium))
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 18) {
            VStack(alignment: .leading, spacing: 4) {
                Text("Troubleshooting").font(.title2.weight(.semibold))
                Text(app.name).foregroundStyle(.secondary)
            }
            ScrollView {
                VStack(alignment: .leading, spacing: 18) {
                    Text("Close the game before changing its settings. Try one change at a time, save, and reopen the game. If it does not help, put that setting back before trying another change.")
                        .font(.callout).foregroundStyle(.secondary)
                    GroupBox("Things to try") {
                        VStack(alignment: .leading, spacing: 14) {
                            topic("The game or installer will not start") {
                                if !app.isBuiltIn {
                                    Text("In App Settings, use Choose Program to check that Program points to the game itself, rather than its installer or uninstaller.")
                                    Text("Use Run Another Program in the library to open the game’s own setup or graphics configuration tool.")
                                }
                                Text("Check the game’s Windows requirements. In App Settings → Windows version, try Windows 98 for older games designed for Windows 95 or 98, or Windows XP for games that require it.")
                                Text("The Windows version applies to both the game and its installer. If setup needs a particular version, choose it before running the installer again. When adding a new app, you can choose the Windows version before starting installation.")
                            }
                            Divider()
                            topic("A black screen or the wrong window size") {
                                Text("Some games start with a blank screen while loading. Give the game a little time before assuming it has stopped.")
                                Text("In App Settings → Window size, match the resolution selected in the game. Older games often start at 640×480 or 800×600. Try turning off Open in full screen while testing.")
                                Text("If menus appear but the game itself does not, check the graphics tips below and the game’s own graphics configuration tool.")
                            }
                            Divider()
                            topic("Missing 2D graphics, broken menus, or wrong colors") {
                                Text("In App Settings → Advanced → Wine renderer, try GDI (compatibility). It can help older 2D games that use DirectDraw when the normal renderer shows a black screen, draws menus incorrectly, or displays the wrong colors.")
                                Text("GDI disables Direct3D acceleration, so games that need Direct3D may stop working. Games with their own OpenGL renderer can still use it. If GDI does not help, restore the previous Wine renderer setting.")
                            }
                            Divider()
                            topic("OpenGL errors or missing 3D graphics") {
                                Text("In App Settings → Advanced → Wine OpenGL interface, try GLX. If GLX is already selected, try EGL. Save and reopen the game after each change.")
                                Text("This changes how Wine connects to OpenGL. It is separate from Wine renderer. For Direct3D games, set Wine renderer to Use Wine’s default or OpenGL; GDI disables Direct3D acceleration.")
                                if !app.isBuiltIn {
                                    Text("If the game has a graphics setup program, open it with Run Another Program. Try the game’s Direct3D or OpenGL option if its 3dfx/Glide mode does not work.")
                                }
                            }
                            Divider()
                            topic("Older games or black square shadows") {
                                Text("For games released before 2007, try Windows XP in App Settings. Wine packages with Boxedwine’s A8 compatibility patch disable A8 shadow render targets by default in XP and earlier, helping games such as The Sims 2 avoid black square shadows.")
                            }
                            Divider()
                            ForEach(Self.tips) { tip in
                                topic(tip.title) {
                                    Text(tip.advice)
                                    if !tip.knownGames.isEmpty {
                                        Text("Known games affected: " + tip.knownGames.joined(separator: ", "))
                                    }
                                }
                                Divider()
                            }
                            topic("Slow gameplay") {
                                Text("Lower the resolution and graphics detail in the game’s own settings. Match Boxedwine’s Window size to the game’s resolution. Close other demanding Mac apps while testing.")
                                Text("Boxedwine emulates an x86 PC, which adds work even on a fast Mac. Some games will remain too demanding or have compatibility problems; a different display setting cannot fix every issue.")
                            }
                            #if !BOXEDWINE_APP_STORE
                            if store.hasWineChoices {
                                Divider()
                                topic("Try a different Wine version") {
                                    Text("Create a separate test copy with another Wine package. Compatibility can change between Wine releases; a newer version is not always better for every game.")
                                    Text("Your original app and saves stay available. Changes in the test copy do not sync back. Wine’s version is separate from the Windows version the game sees.")
                                    Button("Try Another Wine Version…") { store.tryWineFromTroubleshooting(app) }
                                        .disabled(!store.canModify(app))
                                }
                            }
                            #endif
                        }.frame(maxWidth: .infinity, alignment: .leading).padding(8)
                    }
                    if app.hasInstaller {
                        GroupBox("Installation") {
                            VStack(alignment: .leading, spacing: 10) {
                                Text("If setup did not finish, run the saved installer again. It uses this app’s existing Windows files. You can back up the app first in App Settings.")
                                    .font(.callout).foregroundStyle(.secondary)
                                Button("Run Installer Again…") { store.runInstallerFromTroubleshooting(app) }
                                    .disabled(!store.canLaunch(app))
                                if store.isRunning(app) {
                                    Text("Close the app before running the installer again.").font(.caption).foregroundStyle(.secondary)
                                }
                            }.frame(maxWidth: .infinity, alignment: .leading).padding(8)
                        }
                    }
                    GroupBox("Launch logs") {
                        VStack(alignment: .leading, spacing: 10) {
                            Text("See output from the latest or previous launch, or save a log to share when asking for help. Warnings do not always mean that the app failed.")
                                .font(.callout).foregroundStyle(.secondary)
                            Button("View Launch Log…") { showLaunchLog = true }
                        }.frame(maxWidth: .infinity, alignment: .leading).padding(8)
                    }
                    GroupBox("More help") {
                        VStack(alignment: .leading, spacing: 10) {
                            Link("Look Up a Game in Wine AppDB", destination: URL(string: "https://appdb.winehq.org/")!)
                            Text("Look for reports for the same game version. Wine AppDB can suggest useful settings, but a game working in Wine does not guarantee it will work in Boxedwine.")
                                .font(.callout).foregroundStyle(.secondary)
                            Link("Get Help or Report an Issue on GitHub", destination: NativeSupport.issuesURL)
                            Text("Include the game’s name and version, your Mac model and macOS version, what happened, and the settings you tried. A screenshot and launch log can help. Review logs before sharing them; they may contain file paths or personal app output.")
                                .font(.callout).foregroundStyle(.secondary)
                        }.frame(maxWidth: .infinity, alignment: .leading).padding(8)
                    }
                }.padding(.trailing, 6)
            }.frame(height: 440)
            HStack {
                Spacer()
                Button("Done") { dismiss() }.keyboardShortcut(.defaultAction)
            }
        }
        .padding(24).frame(width: 600)
        .sheet(isPresented: $showLaunchLog) { LaunchLogView(store: store, app: app) }
    }
}

private struct ArgumentTextEditor: View {
    @Binding var text: String
    let label: String
    let height: CGFloat
    @FocusState private var isFocused: Bool

    var body: some View {
        TextEditor(text: $text)
            .font(.system(.body, design: .monospaced))
            .foregroundStyle(.primary)
            .scrollContentBackground(.hidden)
            .focused($isFocused)
            .padding(6)
            .frame(height: height)
            .modifier(SettingsTextInputAppearance(isFocused: isFocused))
            .contentShape(RoundedRectangle(cornerRadius: 5))
            .simultaneousGesture(TapGesture().onEnded { isFocused = true })
            .accessibilityLabel(label)
    }
}

private struct SettingsTextInputAppearance: ViewModifier {
    let isFocused: Bool

    func body(content: Content) -> some View {
        content
            .background(Color(nsColor: .textBackgroundColor))
            .clipShape(RoundedRectangle(cornerRadius: 5))
            .overlay {
                RoundedRectangle(cornerRadius: 5)
                    .strokeBorder(isFocused ? Color(nsColor: .keyboardFocusIndicatorColor) : Color(nsColor: .separatorColor),
                                  lineWidth: isFocused ? 2 : 1)
                    .allowsHitTesting(false)
            }
    }
}

struct WindowsVersionPicker: View {
    @Binding var selection: WindowsVersion
    var body: some View {
        Picker("Windows version", selection: $selection) {
            ForEach(WindowsVersion.allCases) { Text($0.title).tag($0) }
        }.accessibilityLabel("Windows version")
    }
}

struct LaunchLogView: View {
    @ObservedObject var store: LibraryStore
    let app: LibraryApp
    @State private var selection: LaunchLog.Selection = .latest
    @State private var data: Data?
    @State private var problem: String?
    @State private var saveProblem: String?
    @Environment(\.dismiss) private var dismiss
    private var text: String {
        guard let data else { return problem ?? "No launch log is available yet." }
        let prefix = data.count > LaunchLog.previewBytes ? "Showing the last 128 KiB. Save Log includes the full retained log.\n\n" : ""
        return prefix + String(decoding: data.suffix(LaunchLog.previewBytes), as: UTF8.self)
    }
    private func refresh() {
        do { data = try store.readLog(app, selection: selection); problem = nil }
        catch {
            data = nil
            if (error as NSError).domain == NSCocoaErrorDomain && (error as NSError).code == CocoaError.fileReadNoSuchFile.rawValue {
                problem = selection == .latest ? "No launch log is available yet." : "No previous launch log is available yet."
            } else { problem = "This log could not be read.\n\n" + error.localizedDescription }
        }
    }
    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("Launch log — \(app.name)").font(.title2.weight(.semibold))
            HStack {
                Picker("Launch", selection: $selection) {
                    ForEach(LaunchLog.Selection.allCases) { Text($0.rawValue).tag($0) }
                }.pickerStyle(.segmented).frame(width: 220)
                Spacer()
                Text("Up to 2 MiB per log").font(.caption).foregroundStyle(.secondary)
            }
            DisclosureGroup("If your app isn’t working") {
                VStack(alignment: .leading, spacing: 6) {
                    Text("In App Settings, use Choose Program to check the selected .exe. You can also try a different window size there.")
#if !BOXEDWINE_APP_STORE
                    if store.hasWineChoices {
                        Text("In Troubleshooting, expand Try a different Wine version to make a separate test copy, preserving the original app and saves. Changes in the test copy do not sync back.")
                    }
#endif
                    Text("Warnings in a log do not always mean the app failed. An exit code describes the Boxedwine runtime; it does not confirm compatibility.")
                }.font(.callout).foregroundStyle(.secondary).padding(.top, 6)
            }
            ScrollView {
                Text(text).font(.system(.caption, design: .monospaced)).textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading).fixedSize(horizontal: false, vertical: true)
            }.id(selection)
                .padding(12).background(.quaternary, in: RoundedRectangle(cornerRadius: 8))
            Text("Logs may contain file paths and app output. Review them before sharing. Refresh to capture new output from a running app.")
                .font(.caption).foregroundStyle(.secondary)
            HStack {
                Button("Refresh") { refresh() }
                Button("Save Log…") {
                    guard let data else { return }
                    do { try store.saveLog(data, app: app, selection: selection) }
                    catch { saveProblem = error.localizedDescription }
                }.disabled(data == nil)
                Spacer()
                Button("Done") { dismiss() }.keyboardShortcut(.defaultAction)
            }
        }.padding(24).frame(width: 720, height: 500)
            .onAppear { refresh() }.onChange(of: selection) { refresh() }
            .alert("The log could not be saved", isPresented: Binding(get: { saveProblem != nil }, set: { if !$0 { saveProblem = nil } })) {
                Button("OK") { saveProblem = nil }
            } message: { Text(saveProblem ?? "") }
    }
}

struct NativeSettingsView: View {
    @ObservedObject var store: LibraryStore
    private var busy: Bool { !store.canEdit || store.importing || store.runtimeChecking || store.hasRunningApps }
    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text("Library").font(.title2.weight(.semibold))
            Toggle("Delete apps immediately", isOn: $store.deleteAppsImmediately)
                .toggleStyle(.checkbox)
                .disabled(store.importing || store.presentingLibrarySheet)
            Text("Skip Removed Apps and permanently delete an app’s files and saves after confirmation. Apps already in Removed Apps stay there until you restore or delete them.")
                .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            Divider()
            Text("Windows support").font(.title2.weight(.semibold))
            if store.importing && store.transfer == .organizingWine {
                Text("Windows support will be checked when sharing finishes.").foregroundStyle(.secondary)
            } else if store.runtimeChecking {
                HStack { ProgressView().controlSize(.small); Text("Checking Windows support…") }
            } else if let support = store.runtimeSupport, store.runtimeAvailable {
                VStack(alignment: .leading, spacing: 8) {
                    LabeledContent("Default Wine version", value: support.package.info.wineVersion)
                        .accessibilityElement(children: .ignore).accessibilityLabel("Default Wine version, \(support.package.info.wineVersion)")
                    LabeledContent("Filesystem version", value: support.package.info.filesystemVersion)
                        .accessibilityElement(children: .ignore).accessibilityLabel("Filesystem version, \(support.package.info.filesystemVersion)")
                    LabeledContent("Source", value: support.included ? "Included with Boxedwine" : "Saved on this Mac")
                        .accessibilityElement(children: .ignore).accessibilityLabel(support.included ? "Source, included with Boxedwine" : "Source, saved on this Mac")
                    Label("Package files checked successfully.", systemImage: "checkmark.circle")
                        .font(.caption).foregroundStyle(.secondary)
                }
                if let notice = support.notice {
                    Label(notice, systemImage: "exclamationmark.triangle")
                        .font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                }
            } else {
                Text(store.runtimeProblem ?? LibraryError.missingRuntime.localizedDescription)
                    .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            HStack {
#if !BOXEDWINE_APP_STORE
                if store.hasWineChoices {
                    Button("Choose Wine Version…") { store.chooseRuntime() }
                } else if store.hasWineUpdate {
                    Button("Update Windows Support…") { store.chooseRuntime() }
                } else if !store.runtimeAvailable, let wine = store.defaultCatalogWine {
                    Button("Set Up \(wine.name)") { store.chooseRuntime() }
                }
#endif
                Button("Check Again") { store.refreshRuntime() }
            }.disabled(busy)
            Text("Wine packages are shared and cleaned up automatically. Each app keeps its own Windows files, settings, and saves.")
                .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            #if !BOXEDWINE_APP_STORE
            if store.hasWineChoices || store.hasWineUpdate {
                Text("Changing Windows support applies to apps using the library default. Apps pinned to a Wine package keep it. Close running Windows apps first.")
                    .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            #endif
            if store.importing { ImportProgressView(store: store) }
            Text("Package checks do not guarantee compatibility with a Windows app.")
                .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            Divider()
            VStack(alignment: .leading, spacing: 6) {
                Text("About this preview").font(.headline)
                Text("The native library is stored separately from the existing Boxedwine library.")
                    .fixedSize(horizontal: false, vertical: true)
                Text("Boxedwine is free software under GPL version 2 or later.").font(.caption).foregroundStyle(.secondary)
            }
        }.padding(24).frame(width: 520)
    }
}
