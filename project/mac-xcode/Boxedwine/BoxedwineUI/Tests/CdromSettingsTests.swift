// Copyright (C) 2026 The Boxedwine Team
// SPDX-License-Identifier: GPL-2.0-or-later
import Foundation
import Testing
@testable import BoxedwineLibrary

struct CdromSettingsTests {
    @Test func discSelectionKeepsOrderAndRequestsOneGrantPerTrackFolder() throws {
        let base = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true).resolvingSymlinksInPath()
        defer { try? FileManager.default.removeItem(at: base) }
        try FileManager.default.createDirectory(at: base.appendingPathComponent("Tracks"), withIntermediateDirectories: true)
        let first = base.appendingPathComponent("Install 日本語.ISO")
        let cue = base.appendingPathComponent("Disc 2.CUE")
        let other = base.appendingPathComponent("Disc 3.cue")
        let track = base.appendingPathComponent("Tracks/Track 1.bin")
        try Data("disc".utf8).write(to: first)
        try Data("track".utf8).write(to: track)
        try Data("  file \"Tracks\\Track 1.bin\" BINARY\r\n TRACK 01 MODE1/2352\r\n".utf8).write(to: cue)
        try Data("FILE \"Tracks/Track 1.bin\" MOTOROLA\n".utf8).write(to: other)
        var prompted: [String] = []
        let selection = try CdromImages.select([cue, first, cue, other]) { folder in
            prompted.append(folder.path)
            return folder
        }
        #expect(prompted == [base.path])
        #expect(selection.paths == [cue.path, first.path, other.path])
        #expect(selection.bookmarks.count == 3)
        let app = LibraryApp(name: "Test", cdromImages: selection.paths, cdromBookmarks: selection.bookmarks)
        try CdromImages.validateImport(app)
        #expect(try CdromImageAccess(app: app).runtimeBookmarks.count == 3)

        try FileManager.default.removeItem(at: track)
        #expect(throws: CdromImageError.self) { try CdromImages.validateImport(app) }
        let grant = try #require(selection.bookmarks[cue.path])
        let single = LibraryApp(name: "CUE", cdromImages: [cue.path], cdromBookmarks: [cue.path: grant])
        for invalid in ["", "TRACK 01 MODE1/2352", "FILE \"Install 日本語.ISO\" MP3", "FILE broken",
                        "FILE \"Install 日本語.ISO\" BINARY\n" + String(repeating: " ", count: 1024 * 1024)] {
            try Data(invalid.utf8).write(to: cue)
            #expect(throws: CdromImageError.self) { try CdromImages.validateImport(single) }
        }
        #expect(throws: CancellationError.self) { try CdromImages.select([cue]) { _ in throw CancellationError() } }
        #expect(throws: CdromImageError.self) { try CdromImages.select([cue]) { $0.deletingLastPathComponent() } }
        let link = base.appendingPathComponent("link.iso")
        try FileManager.default.createSymbolicLink(at: link, withDestinationURL: first)
        for urls in [[], [link], [first, track], [base.appendingPathComponent("missing.iso")], [URL(string: "https://example.com/test.iso")!]] {
            #expect(throws: CdromImageError.self) { try CdromImages.select(urls) { $0 } }
        }
        #expect(try Data(contentsOf: first) == Data("disc".utf8))
    }

    @Test func discImportInstallsOrBrowsesOnceAndRetainsMediaForReinstall() throws {
        let base = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString).resolvingSymlinksInPath()
        defer { try? FileManager.default.removeItem(at: base) }
        let repository = LibraryRepository(directory: base.appendingPathComponent("Library"))
        try repository.save([])
        let wine = base.appendingPathComponent("Wine.zip")
        try ZipFixture.package(version: "11.0").write(to: wine)
        let selection = WineImportSelection(package: try RuntimePackage.validate(wine))
        let first = base.appendingPathComponent("Install disc.iso")
        let second = base.appendingPathComponent("Play disc.iso")
        for file in [first, second] { try Data("disc".utf8).write(to: file) }
        let images = try CdromImages.select([first, second]) { _ in throw CancellationError() }
        let pending = try repository.importDiscs(images.paths, bookmarks: images.bookmarks, name: "Disc game", wine: selection)
        var app = try repository.recoverApp(pending.id, control: ImportControl())
        #expect(app.hasInstaller && app.installFromDisc == true && app.installer == nil)
        #expect(app.cdromImages == [first.path, second.path] && app.cdromBookmarks == images.bookmarks)
        #expect(app.savedWineVersion == "11.0")
        let zip = try repository.savedRuntimeURL(for: app)
        let install = try LaunchRequest(app: app, repository: repository, wineZip: zip, installing: true).arguments()
        #expect(Array(install.suffix(7)) == ["-cdrom", first.path, "e", "-cdrom", second.path, "e", "-cdromInstall"])
        #expect(!install.contains("/bin/wine"))
        let devices = repository.root(for: app).appendingPathComponent("home/username/.wine/dosdevices")
        try FileManager.default.createDirectory(at: devices, withIntermediateDirectories: true)
        try Data().write(to: devices.appendingPathComponent("e(_colon_).link"))
        let browse = try LaunchRequest(app: app, repository: repository, wineZip: zip, installing: true, browseDisc: true).arguments()
        #expect(Array(browse.suffix(6)) == ["-cdrom", second.path, "f", "/bin/wine", "explorer", "f:\\"])
        #expect(!browse.contains("-cdromInstall"))
        let executable = LibraryRepository.driveC + "/game.exe"
        app.executable = executable
        let exe = repository.root(for: app).appendingPathComponent(executable)
        try FileManager.default.createDirectory(at: exe.deletingLastPathComponent(), withIntermediateDirectories: true)
        try Data("MZ".utf8).write(to: exe)
        try repository.save([app])
        let normal = try LaunchRequest(app: app, repository: repository, wineZip: zip).arguments()
        #expect(normal.contains(first.path) && !normal.contains("-cdromInstall"))
        #expect(throws: LibraryError.self) { try LaunchRequest(app: app, repository: repository, wineZip: zip, browseDisc: true).arguments() }
        let backup = base.appendingPathComponent("Game.boxedwinebackup")
        try AppBackup.export(app, repository: repository, runtime: zip, to: backup)
        let restored = try AppBackup.restore(backup, repository: repository)
        #expect(restored.installFromDisc == true && restored.cdromImages == images.paths && restored.cdromBookmarks == images.bookmarks)
        #expect(try LaunchRequest(app: restored, repository: repository, wineZip: repository.savedRuntimeURL(for: restored), installing: true).arguments().last == "-cdromInstall")
        app.cdromImages = []
        #expect(throws: CdromImageError.self) { try LaunchRequest(app: app, repository: repository, wineZip: zip, installing: true).arguments() }
        try FileManager.default.removeItem(at: first)
        #expect(throws: (any Error).self) { try repository.importDiscs(images.paths, bookmarks: images.bookmarks, name: "Missing", wine: selection) }
        #expect(try repository.load().count == 1)
    }

    @Test func portableMetadataAndMissingImagesRemainEditable() throws {
        let base = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: base) }
        let repository = LibraryRepository(directory: base)
        var app = LibraryApp(name: "Discs", isNotepad: true)
        app.cdromImages = ["C:\\Games\\Disc 1.iso", "/missing/Disc 2.cue", "\\\\server\\share\\disc.iso"]
        try repository.save([app])
        #expect(try repository.load().first?.cdromImages == app.cdromImages)
        #expect(throws: CdromImageError.self) { try LaunchRequest(app: app, repository: repository, wineZip: base).arguments() }
        for paths in [["relative.iso"], ["/bad\n.iso"], Array(repeating: "/disc.iso", count: 257)] {
            #expect(throws: CdromImageError.self) { try CdromImages.validate(paths) }
        }
        app.cdromImages = nil
        #expect(!(try LaunchRequest(app: app, repository: repository, wineZip: base).arguments()).contains("-cdrom"))
    }

    @Test func everyLaunchPathUsesOneFreeDriveAndOrderedDiscs() throws {
        let base = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: base) }
        let repository = LibraryRepository(directory: base)
        var app = LibraryApp(name: "Discs", isNotepad: true)
        app.executable = LibraryRepository.driveC + "/app.exe"
        app.installer = "Installer/setup.exe"
        let root = repository.root(for: app)
        let devices = root.appendingPathComponent("home/username/.wine/dosdevices")
        try FileManager.default.createDirectory(at: devices, withIntermediateDirectories: true)
        try FileManager.default.createSymbolicLink(atPath: devices.appendingPathComponent("e:").path, withDestinationPath: "/missing")
        try Data().write(to: devices.appendingPathComponent("f(_colon_)(_colon_).link"))
        let discs = [base.appendingPathComponent("Disc 日本語.iso"), base.appendingPathComponent("Disc 2.cue")]
        for file in discs + [root.appendingPathComponent(app.executable!), repository.appDirectory(app).appendingPathComponent(app.installer!)] {
            try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
            try Data().write(to: file)
        }
        app.cdromImages = discs.map(\.path)
        let external = try ExternalProgram(file: root.appendingPathComponent(app.executable!), folder: root.appendingPathComponent(LibraryRepository.driveC))
        let requests = [LaunchRequest(app: app, repository: repository, wineZip: base),
                        LaunchRequest(app: app, repository: repository, wineZip: base, installing: true),
                        LaunchRequest(app: app, repository: repository, wineZip: base, alternateExecutable: app.executable),
                        LaunchRequest(app: app, repository: repository, wineZip: base, externalProgram: external),
                        LaunchRequest(app: app, repository: repository, wineZip: base, tool: .winecfg)]
        for request in requests {
            let arguments = try request.arguments()
            let index = try #require(arguments.firstIndex(of: "-cdrom"))
            #expect(Array(arguments[index..<index + 6]) == ["-cdrom", discs[0].path, "g", "-cdrom", discs[1].path, "g"])
            let wineIndex = try #require(arguments.firstIndex(of: "/bin/wine"))
            #expect(index + 6 <= wineIndex)
        }
        for letter in "ghijklmnopqrstuvwxyz" { try Data().write(to: devices.appendingPathComponent("\(letter):")) }
        #expect(throws: CdromImageError.self) { try CdromImages.launchArguments(app.cdromImages!, root: root) }
    }

    @Test func sensitivityTransfersOnlyCompletePairsAndPreservesTextAndCaret() throws {
        let text = "-nosound\n\n-rel_mouse_sensitivity\n200\n-env\nNAME=日本語 with spaces\n-rel_mouse_sensitivity\n750\n"
        let transfer = MouseSensitivity.transfer(text)
        #expect(transfer.value == 750)
        #expect(transfer.text == "-nosound\n\n-env\nNAME=日本語 with spaces\n")
        let originalCaret = (text as NSString).range(of: "with spaces").location
        #expect(transfer.selection(afterRemovingFrom: NSRange(location: originalCaret, length: 0)).location ==
                (transfer.text as NSString).range(of: "with spaces").location)
        #expect(try MouseSensitivity.arguments(text: text, value: 100) == ["-nosound", "-env", "NAME=日本語 with spaces", "-rel_mouse_sensitivity", "750"])
        #expect(try MouseSensitivity.arguments(text: "-rel_mouse_sensitivity\n0", value: 200) == [])
        #expect(try MouseSensitivity.arguments(text: "-nosound", value: 1) == ["-nosound", "-rel_mouse_sensitivity", "1"])
        for invalid in ["-rel_mouse_sensitivity", "-rel_mouse_sensitivity\n1001", "-rel_mouse_sensitivity\nabc", "-rel_mouse_sensitivity\n-1"] {
            #expect(MouseSensitivity.transfer(invalid).text == invalid)
            #expect(throws: BoxedwineArgumentError.self) { try MouseSensitivity.arguments(text: invalid, value: 100) }
        }
    }
}
