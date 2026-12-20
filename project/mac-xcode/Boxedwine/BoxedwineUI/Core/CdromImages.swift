// Copyright (C) 2026 The Boxedwine Team
// SPDX-License-Identifier: GPL-2.0-or-later
import Foundation
import Darwin

enum CdromImageError: LocalizedError {
    case invalid, unavailable(String), noDrive, access
    case invalidImage(String), invalidCue(String), missingTrack(String)
    var errorDescription: String? {
        switch self {
        case .invalid: "Choose up to 256 CD-ROM images using full paths or app-owned Discs/ paths."
        case .unavailable(let path): "CD-ROM image is unavailable: \(path)\nChoose or remove it in App Settings → General."
        case .noDrive: "No free CD-ROM drive letter is available from E: to Z:."
        case .access: "Access to the CD-ROM image could not be saved. Choose the image again."
        case .invalidImage(let path): "Choose an available ISO or CUE file.\n\(path)"
        case .invalidCue(let name): "Check the FILE entries in \(name). Choose a CUE sheet up to 1 MB with BINARY, MOTOROLA, or WAVE tracks."
        case .missingTrack(let name): "Keep this track file in the CUE sheet’s folder or a subfolder.\n\(name)"
        }
    }
}

enum CdromImages {
    static func isImage(_ url: URL) -> Bool {
        url.isFileURL && !url.hasDirectoryPath && ["iso", "cue"].contains(url.pathExtension.lowercased())
    }

    /// Finder grants the selected file. CUE sheets also need a grant for their track directory.
    static func select(_ urls: [URL], trackFolder: (URL) throws -> URL) throws -> (paths: [String], bookmarks: [String: Data]) {
        var paths: [String] = []
        var bookmarks: [String: Data] = [:]
        var folders: [String: Data] = [:]
        for url in urls where bookmarks[url.path] == nil {
            guard paths.count < 256 else { throw CdromImageError.invalid }
            let scoped = url.startAccessingSecurityScopedResource()
            defer { if scoped { url.stopAccessingSecurityScopedResource() } }
            try checkImage(url)
            if url.pathExtension.lowercased() == "cue" {
                let parent = url.deletingLastPathComponent().standardizedFileURL
                if folders[parent.path] == nil {
                    let folder = try trackFolder(parent)
                    guard folder.standardizedFileURL.path == parent.path else { throw CdromImageError.access }
                    folders[parent.path] = try bookmark(for: folder)
                }
                bookmarks[url.path] = folders[parent.path]
            } else {
                bookmarks[url.path] = try bookmark(for: url)
            }
            paths.append(url.path)
        }
        guard !paths.isEmpty else { throw CdromImageError.invalid }
        try validate(paths)
        return (paths, bookmarks)
    }

    private static func checkImage(_ url: URL) throws {
        guard isImage(url), readableFile(url) else { throw CdromImageError.invalidImage(url.path) }
    }

    private static func readableFile(_ url: URL) -> Bool {
        guard let values = try? url.resourceValues(forKeys: [.isRegularFileKey, .isSymbolicLinkKey]) else { return false }
        return values.isRegularFile == true && values.isSymbolicLink != true && FileManager.default.isReadableFile(atPath: url.path)
    }

    /// Check external media with its saved grants active, without copying the images into the library.
    static func validateImport(_ app: LibraryApp) throws {
        guard let paths = app.cdromImages, !paths.isEmpty else { throw CdromImageError.invalid }
        let access = try CdromImageAccess(app: app)
        defer { withExtendedLifetime(access) {} }
        for path in paths {
            let url = URL(fileURLWithPath: path)
            try checkImage(url)
            if url.pathExtension.lowercased() == "cue" { try checkTracks(url) }
        }
    }

    private static func checkTracks(_ cue: URL) throws {
        let invalid = CdromImageError.invalidCue(cue.lastPathComponent)
        let file = try FileHandle(forReadingFrom: cue)
        defer { try? file.close() }
        let limit = 1024 * 1024
        guard let data = try file.read(upToCount: limit + 1), data.count <= limit else { throw invalid }
        let folder = cue.deletingLastPathComponent().resolvingSymlinksInPath()
        var found = false
        for line in String(decoding: data, as: UTF8.self).split(whereSeparator: \.isNewline) {
            guard line.prefixMatch(of: /\s*FILE(?:\s|$)/.ignoresCase()) != nil else { continue }
            guard let entry = line.wholeMatch(of: /\s*FILE\s+(?:"([^"]+)"|(\S+))\s+(?:BINARY|MOTOROLA|WAVE)\s*/.ignoresCase()),
                  let name = entry.1 ?? entry.2, !name.contains("\0") else { throw invalid }
            let path = name.replacingOccurrences(of: "\\", with: "/")
            let track = URL(fileURLWithPath: path, relativeTo: folder)
            guard track.resolvingSymlinksInPath().path.hasPrefix(folder.path + "/"), readableFile(track)
            else { throw CdromImageError.missingTrack(path) }
            found = true
        }
        guard found else { throw invalid }
    }

    static func archivePaths(_ value: String?) throws -> [String] {
        let paths = (value ?? "").replacingOccurrences(of: "\r\n", with: "\n").components(separatedBy: "\n")
        guard (1...256).contains(paths.count), Set(paths.map { $0.lowercased() }).count == paths.count,
              paths.allSatisfy({ DemoCatalog.validRelativePath($0) && $0.lowercased().hasSuffix(".iso") })
        else { throw DemoError.catalog("CDROMImages needs 1–256 distinct ISO paths inside the ZIP, one per line.") }
        return paths
    }
    static func resolved(_ path: String, appDirectory: URL) throws -> String {
        guard path.hasPrefix("Discs/") else { return path }
        _ = try archivePaths(path)
        let url = appDirectory.appendingPathComponent(path).standardizedFileURL
        guard url.resolvingSymlinksInPath() == url else { throw CdromImageError.unavailable(path) }
        return url.path
    }
    static func validate(_ paths: [String]) throws {
        guard paths.count <= 256, paths.allSatisfy({ path in
            !path.isEmpty && path.unicodeScalars.count <= 8192 && !path.contains("\0") && !path.contains("\r") && !path.contains("\n") &&
            (path.hasPrefix("Discs/") || path.hasPrefix("/") || path.range(of: #"^\\\\[^\\/]+[\\/][^\\/]+([\\/].*)?$"#, options: .regularExpression) != nil ||
             path.range(of: "^[A-Za-z]:[\\\\/]", options: .regularExpression) != nil)
        }) else { throw CdromImageError.invalid }
        for path in paths where path.hasPrefix("Discs/") { _ = try archivePaths(path) }
    }

    static func validateBookmarks(_ bookmarks: [String: Data]) throws {
        try validate(Array(bookmarks.keys))
        guard bookmarks.values.allSatisfy({ !$0.isEmpty && $0.count <= 48 * 1024 }) else { throw CdromImageError.access }
    }

    static func launchArguments(_ paths: [String], root: URL) throws -> [String] {
        try validate(paths)
        let paths = try paths.map { try resolved($0, appDirectory: root.deletingLastPathComponent()) }
        guard !paths.isEmpty else { return [] }
        for path in paths {
            guard path.hasPrefix("/"), FileManager.default.isReadableFile(atPath: path),
                  (try? URL(fileURLWithPath: path).resourceValues(forKeys: [.isRegularFileKey]).isRegularFile) == true
            else { throw CdromImageError.unavailable(path) }
        }
        let devices = root.appendingPathComponent("home/username/.wine/dosdevices")
        for letter in "efghijklmnopqrstuvwxyz" {
            let names = [":", "::", "(_colon_)", "(_colon_)(_colon_)"].map { String(letter) + $0 }
            let occupied = (names + names.map { $0 + ".link" }).contains { name in
                var info = stat()
                return lstat(devices.appendingPathComponent(name).path, &info) == 0
            }
            if !occupied { return paths.flatMap { ["-cdrom", $0, String(letter)] } }
        }
        throw CdromImageError.noDrive
    }

    static func bookmark(for url: URL) throws -> Data {
        let scoped = url.startAccessingSecurityScopedResource()
        defer { if scoped { url.stopAccessingSecurityScopedResource() } }
        let data = try url.bookmarkData(options: [.withSecurityScope, .securityScopeAllowOnlyReadAccess],
                                       includingResourceValuesForKeys: nil, relativeTo: nil)
        guard data.count <= 48 * 1024 else { throw CdromImageError.access }
        return data
    }
}

/// Holds the launcher's grants until the child exits and transfers implicit
/// scope to the sandboxed engine through a private, short-lived manifest.
final class CdromImageAccess {
    private var scopedURLs: [URL] = []
    private(set) var runtimeBookmarks: [Data] = []

    init(app: LibraryApp, appDirectory: URL? = nil) throws {
        try CdromImages.validate(app.cdromImages ?? [])
        try CdromImages.validateBookmarks(app.cdromBookmarks ?? [:])
        do {
            for path in app.cdromImages ?? [] {
                if path.hasPrefix("Discs/") {
                    guard let appDirectory else { throw CdromImageError.access }
                    let url = URL(fileURLWithPath: try CdromImages.resolved(path, appDirectory: appDirectory))
                    let implicit = try url.bookmarkData(options: .minimalBookmark, includingResourceValuesForKeys: nil, relativeTo: nil)
                    guard implicit.count <= 48 * 1024 else { throw CdromImageError.access }
                    runtimeBookmarks.append(implicit)
                    continue
                }
                guard let data = app.cdromBookmarks?[path] else { continue }
                var stale = false
                let url = try URL(resolvingBookmarkData: data, options: [.withSecurityScope, .withoutUI],
                                  relativeTo: nil, bookmarkDataIsStale: &stale)
                let scoped = url.startAccessingSecurityScopedResource()
                if scoped { scopedURLs.append(url) }
                let resolved = url.standardizedFileURL.path
                guard resolved == path || URL(fileURLWithPath: path).deletingLastPathComponent().path == resolved
                else { throw CdromImageError.unavailable(path) }
                let implicit = try url.bookmarkData(options: .minimalBookmark, includingResourceValuesForKeys: nil, relativeTo: nil)
                guard implicit.count <= 48 * 1024 else { throw CdromImageError.access }
                runtimeBookmarks.append(implicit)
            }
        } catch {
            scopedURLs.forEach { $0.stopAccessingSecurityScopedResource() }
            scopedURLs = []
            throw error
        }
    }

    deinit { scopedURLs.forEach { $0.stopAccessingSecurityScopedResource() } }
}
