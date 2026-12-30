// Copyright (C) 2026 The Boxedwine Team
// SPDX-License-Identifier: GPL-2.0-or-later
import SwiftUI
import AppKit
import UniformTypeIdentifiers

struct CdromImagesEditor: View {
    @Binding var app: LibraryApp
    @State private var problem: String?
    private var paths: [String] { app.cdromImages ?? [] }

    static func select(_ urls: [URL]) throws -> (paths: [String], bookmarks: [String: Data]) {
        try CdromImages.select(urls) { parent in
            let folder = NSOpenPanel()
            folder.title = "Allow Access to Disc Tracks"
            folder.message = "Choose “\(parent.lastPathComponent)” so Boxedwine can read the CUE sheet and its track files."
            folder.prompt = "Use Folder"
            folder.canChooseFiles = false
            folder.canChooseDirectories = true
            folder.canCreateDirectories = false
            folder.directoryURL = parent
            guard folder.runModal() == .OK, let selected = folder.url else { throw CancellationError() }
            return selected
        }
    }

    private func chooseImages(replacing index: Int? = nil) {
        let panel = NSOpenPanel()
        panel.title = "Choose CD-ROM Images"
        panel.allowedContentTypes = ["iso", "cue"].compactMap { UTType(filenameExtension: $0) }
        panel.allowsOtherFileTypes = false
        panel.canChooseDirectories = false
        panel.allowsMultipleSelection = index == nil
        guard panel.runModal() == .OK else { return }
        do {
            let selected = try Self.select(panel.urls)
            var updated = paths
            var bookmarks = app.cdromBookmarks ?? [:]
            bookmarks.merge(selected.bookmarks) { _, new in new }
            for path in selected.paths {
                if let index {
                    updated.remove(at: index)
                    if !updated.contains(path) { updated.insert(path, at: min(index, updated.count)) }
                } else if !updated.contains(path) { updated.append(path) }
            }
            try CdromImages.validate(updated)
            app.cdromImages = updated.isEmpty ? nil : updated
            app.cdromBookmarks = bookmarks.filter { updated.contains($0.key) }
            problem = nil
        } catch is CancellationError { }
        catch { problem = error.localizedDescription }
    }

    private func remove(_ index: Int) {
        var updated = paths
        let removed = updated.remove(at: index)
        app.cdromImages = updated.isEmpty ? nil : updated
        app.cdromBookmarks?.removeValue(forKey: removed)
    }
    private func move(_ index: Int, by offset: Int) {
        var updated = paths
        updated.swapAt(index, index + offset)
        app.cdromImages = updated
    }
    private func filename(_ path: String) -> String {
        path.replacingOccurrences(of: "\\", with: "/").components(separatedBy: "/").last ?? path
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text("CD-ROM images")
                Spacer()
                Button("Add CD-ROM Image…") { chooseImages() }.disabled(paths.count >= 256)
            }
            if paths.isEmpty {
                Text("The drive starts empty. Choose an image from the status bar while the app is running.")
                    .font(.callout).foregroundStyle(.secondary).padding(12)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .background(.quaternary, in: RoundedRectangle(cornerRadius: 6))
            } else {
                VStack(spacing: 6) {
                    ForEach(Array(paths.enumerated()), id: \.offset) { index, path in
                        HStack(spacing: 8) {
                            Image(systemName: "line.3.horizontal").foregroundStyle(.tertiary).help("Drag to reorder")
                            VStack(alignment: .leading, spacing: 3) {
                                HStack {
                                    Text("\(index + 1). \(filename(path))").lineLimit(1).truncationMode(.middle)
                                    if index == 0 { Text("Inserted at launch").font(.caption).foregroundStyle(.secondary) }
                                }
                                Text(path).font(.caption).foregroundStyle(.secondary).lineLimit(1).truncationMode(.middle)
                            }.frame(maxWidth: .infinity, alignment: .leading)
                            Button { move(index, by: -1) } label: { Image(systemName: "arrow.up") }
                                .disabled(index == 0).help("Move up").accessibilityLabel("Move \(filename(path)) up")
                            Button { move(index, by: 1) } label: { Image(systemName: "arrow.down") }
                                .disabled(index == paths.count - 1).help("Move down").accessibilityLabel("Move \(filename(path)) down")
                            Button { remove(index) } label: { Image(systemName: "minus.circle") }
                                .help("Remove image from list").accessibilityLabel("Remove \(filename(path))")
                        }.padding(9).background(.quaternary, in: RoundedRectangle(cornerRadius: 6))
                            .help(path)
                            .contextMenu {
                                Button("Choose Replacement…") { chooseImages(replacing: index) }
                                Button("Move Up") { move(index, by: -1) }.disabled(index == 0)
                                Button("Move Down") { move(index, by: 1) }.disabled(index == paths.count - 1)
                                Button("Remove") { remove(index) }
                            }
                            .draggable(path)
                            .dropDestination(for: String.self) { items, _ in
                                guard items.count == 1, let draggedPath = items.first,
                                      let source = paths.firstIndex(of: draggedPath), source != index else { return false }
                                var updated = paths
                                updated.insert(updated.remove(at: source), at: index)
                                app.cdromImages = updated
                                return true
                            }
                    }
                }
            }
            Text("First disc is inserted at launch. Drag to reorder.\nSwitch with Ctrl+Shift+F12, or choose a new image from the status bar.")
                .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            if let problem { Text(problem).font(.caption).foregroundStyle(.red) }
        }
    }
}

struct DiscInstallView: View {
    @ObservedObject var store: LibraryStore
    @State var app: LibraryApp
    @State private var windowsVersion = WindowsVersion.wineDefault
    @State private var wineID: String?
    @Environment(\.dismiss) private var dismiss

    private var wine: CatalogWine? { store.wineVersions.first { $0.id == wineID } }
    private var canInstall: Bool {
        #if BOXEDWINE_APP_STORE
        guard let wine, store.wineDownloadStatus(wine) == .available else { return false }
        #endif
        return store.canEdit && !store.importing && store.canSelectWine(wineID) &&
            app.cdromImages?.isEmpty == false && !app.name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    private func install(browse: Bool) {
        guard let wine else { return }
        store.importDiscs(app, windows: windowsVersion, wine: wine, browse: browse)
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text("Install from disc").font(.title2.weight(.semibold))
            Text("Install runs the first disc’s autorun program. If none is available, the disc opens in Wine Explorer.")
                .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            LabeledContent("App name") { TextField("App name", text: $app.name).labelsHidden() }
            ScrollView {
                CdromImagesEditor(app: $app).padding(2)
                Text("Images stay in their current location. Keep CUE sheets and their track files together.")
                    .font(.callout).foregroundStyle(.secondary).frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.top, 6)
                DisclosureGroup("Compatibility options") {
                    CatalogWinePicker(store: store, selectedID: $wineID)
                    WindowsVersionPicker(selection: $windowsVersion)
                }.padding(.top, 8)
            }
            if let wine, store.wineDownloadStatus(wine) == .required {
                #if BOXEDWINE_APP_STORE
                Text(WineCatalogError.downloadsUnavailable.localizedDescription).foregroundStyle(.red).font(.callout)
                #else
                Text(WineDownloadStatus.required.message(for: wine)).foregroundStyle(.secondary).font(.callout)
                #endif
            } else if let problem = store.wineCatalogProblem {
                Text(problem).foregroundStyle(.red).font(.callout)
            }
            Divider()
            HStack {
                Button("Cancel", role: .cancel) { dismiss() }.keyboardShortcut(.cancelAction)
                Spacer()
                Button("Browse disc") { install(browse: true) }.disabled(!canInstall)
                Button("Install") { install(browse: false) }.keyboardShortcut(.defaultAction).disabled(!canInstall)
            }
        }
        .padding(26).frame(width: 580, height: 510)
        .onAppear { wineID = store.defaultCatalogWine?.id }
    }
}

/// NSTextView exposes paste and end-editing without rewriting text on every
/// keystroke. Remove complete sensitivity pairs while retaining the caret.
struct SensitivityArgumentEditor: NSViewRepresentable {
    @Binding var text: String
    var onTransfer: (Int) -> Void

    final class TextView: NSTextView {
        var afterPaste: (() -> Void)?
        override func paste(_ sender: Any?) { super.paste(sender); afterPaste?() }
    }
    @MainActor final class Coordinator: NSObject, NSTextViewDelegate {
        var parent: SensitivityArgumentEditor
        init(_ parent: SensitivityArgumentEditor) { self.parent = parent }
        func textDidChange(_ notification: Notification) {
            guard let view = notification.object as? NSTextView else { return }
            parent.text = view.string
        }
        func textDidEndEditing(_ notification: Notification) {
            if let view = notification.object as? NSTextView { transfer(view) }
        }
        func transfer(_ view: NSTextView) {
            let transfer = MouseSensitivity.transfer(view.string)
            guard let value = transfer.value else { return }
            let selection = transfer.selection(afterRemovingFrom: view.selectedRange())
            view.string = transfer.text
            view.setSelectedRange(selection)
            parent.text = transfer.text
            parent.onTransfer(value)
            view.undoManager?.removeAllActions()
        }
    }
    func makeCoordinator() -> Coordinator { Coordinator(self) }
    func makeNSView(context: Context) -> NSScrollView {
        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.borderType = .bezelBorder
        let view = TextView()
        view.isRichText = false
        view.isAutomaticQuoteSubstitutionEnabled = false
        view.isAutomaticDashSubstitutionEnabled = false
        view.font = .monospacedSystemFont(ofSize: NSFont.systemFontSize, weight: .regular)
        view.textContainerInset = NSSize(width: 5, height: 6)
        view.isVerticallyResizable = true
        view.autoresizingMask = [.width]
        view.textContainer?.widthTracksTextView = true
        view.setAccessibilityLabel("Boxedwine arguments")
        view.delegate = context.coordinator
        view.afterPaste = { [weak view, weak coordinator = context.coordinator] in
            if let view { coordinator?.transfer(view) }
        }
        scroll.documentView = view
        return scroll
    }
    func updateNSView(_ scroll: NSScrollView, context: Context) {
        context.coordinator.parent = self
        guard let view = scroll.documentView as? NSTextView, view.string != text else { return }
        let transfer = MouseSensitivity.transfer(view.string)
        let selection = transfer.text == text ? transfer.selection(afterRemovingFrom: view.selectedRange()) : NSRange(location: 0, length: 0)
        view.string = text
        view.setSelectedRange(selection)
    }
}
