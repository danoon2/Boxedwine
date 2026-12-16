// Copyright (C) 2026 The Boxedwine Team
// SPDX-License-Identifier: GPL-2.0-or-later
using System.IO.Compression;
using System.Text;
using System.Text.RegularExpressions;
using System.Xml;
using System.Xml.Linq;

namespace Boxedwine.Library;

public sealed record DemoRecipe(DemoOrigin Origin, string Name, string Summary, string Help, string Icon, string Url, long Bytes, string InstallType,
    string? InstallExe, string? WineVersion, DemoSettings Settings, string? Glide, string? CncRenderer, bool CncUncapped, string? CncMode, string? WineDllOverrides = null, bool CustomSource = false)
{
    public List<string> AppArguments { get; init; } = [];
    public List<string> DiscImages { get; init; } = [];
    public bool LegacyJavaFonts { get; init; }
    public CatalogWine? SelectWine(IEnumerable<CatalogWine> wines) => wines.Where(w => WineVersion == null || w.WineVersion == WineVersion)
        .OrderByDescending(w => Version.Parse(w.WineVersion)).FirstOrDefault();
    public string WineDescription(IEnumerable<CatalogWine> wines) => SelectWine(wines) is CatalogWine selected
        ? $"Wine {selected.WineVersion}" + (WineVersion == null ? " (latest available)" : "")
        : WineVersion == null ? "Wine unavailable" : $"Wine {WineVersion} unavailable";
}
public static class Demos
{
    public const long MaximumPackageBytes = 4L * 1024 * 1024 * 1024;

    public static List<DemoRecipe> Load(string path)
    {
        SafeFiles.NoLinks(path);
        using var reader = XmlReader.Create(path, new XmlReaderSettings { DtdProcessing = DtdProcessing.Prohibit, XmlResolver = null, MaxCharactersInDocument = 1024 * 1024 });
        return Parse(XDocument.Load(reader, LoadOptions.PreserveWhitespace), Path.GetDirectoryName(path)!);
    }
    internal static List<DemoRecipe> Parse(XDocument xml, string directory, bool allowExternal = false)
    {
        var root = xml.Root ?? throw new InvalidDataException("The demo catalog is empty.");
        if (root.Name != "XML" || !int.TryParse((string?)root.Attribute("schemaVersion"), out int schema) || schema is < 1 or > 11 || string.IsNullOrEmpty((string?)root.Attribute("release"))) throw new InvalidDataException("Unsupported demo catalog version.");
        string release = (string)root.Attribute("release")!;
        var recipes = new List<DemoRecipe>(); var ids = new HashSet<string>();
        foreach (var item in root.Elements())
        {
            if (item.Name != "Demo" || recipes.Count >= 256 || item.Elements().Select(e => e.Name).Distinct().Count() != item.Elements().Count()) throw new InvalidDataException("Invalid or duplicate demo fields.");
            string Field(string key) => ((string?)item.Element(key) ?? "").Trim();
            string? Optional(string key) => item.Element(key) == null ? null : Field(key);
            bool? Boolean(string key) => Optional(key) is string value ? value switch { "true" => true, "false" => false, _ => throw new InvalidDataException("Invalid demo boolean: " + key) } : null;
            int? Number(string key) => Optional(key) is string value ? int.Parse(value) : null;
            string id = Field("ID"), name = Field("Name"), hash = Field("FileSHA256"), shortcut = Field("ShortcutExe"), url = Field("FileURL");
            if (!Regex.IsMatch(id, "^[a-z0-9][a-z0-9-]{0,63}$") || !ids.Add(id) || name.Length is 0 or > 256 || !Regex.IsMatch(hash, "^[a-f0-9]{64}$") ||
                shortcut.Contains('/') || !shortcut.EndsWith(".exe", StringComparison.OrdinalIgnoreCase) || !Uri.TryCreate(url, UriKind.Absolute, out var address) || !(allowExternal ? PreparedAppSource.ValidUrl(address) : Packages.TrustedUrl(address)) ||
                !long.TryParse(Field("FileSizeBytes"), out long bytes) || bytes is <= 0 or > MaximumPackageBytes || !(Field("InstallType") is "Zip" or "Installer" || (allowExternal || schema >= 10) && Field("InstallType") == "Disc")) throw new InvalidDataException("Invalid demo identity, package, or install recipe.");
            _ = SafeFiles.Beneath(directory, shortcut);
            if (Field("Icon").Length > 0 && !(allowExternal && CollectionIcons.IsRemote(Field("Icon")))) _ = SafeFiles.Beneath(directory, Field("Icon"));
            foreach (var unsupported in new[] { "Options", "InstallOptions", "Options_Mac", "InstallOptions_Mac" }) if (Field(unsupported).Length > 0) throw new InvalidDataException("Unsupported legacy options in demo " + name);
            string? wineVersion = Optional("WineVersion");
            if (wineVersion == null ? !allowExternal : wineVersion.Length == 0 || Encoding.UTF8.GetByteCount(wineVersion) > 128)
                throw new InvalidDataException("Invalid Wine version in demo " + name);
            string? dllOverrides = Optional("WineDllOverrides");
            if (item.Element("AppArguments") != null && schema < 9) throw new InvalidDataException("AppArguments requires schema 9.");
            if (item.Element("InstallWindowsVersion") != null && (schema < 11 || Field("InstallType") == "Zip")) throw new InvalidDataException("InstallWindowsVersion requires schema 11 and an installer.");
            // Arguments are literal: preserve whitespace and do not apply Help's escape expansion.
            var appArguments = CollectionSnapshot.ParseAppArguments((string?)item.Element("AppArguments"));
            bool disc = Field("InstallType") == "Disc";
            if (disc ? !(allowExternal || schema >= 10) || !address.LocalPath.EndsWith(".zip", StringComparison.OrdinalIgnoreCase) || Field("InstallExe").Length > 0
                     : item.Element("CDROMImages") != null)
                throw new InvalidDataException("CDROMImages requires a Disc ZIP without InstallExe.");
            var images = disc ? CdromImages.ArchivePaths((string?)item.Element("CDROMImages")) : [];
            if (item.Element("LegacyJavaFonts") != null && schema < 10) throw new InvalidDataException("LegacyJavaFonts requires schema 10.");
            bool legacyJavaFonts = Boolean("LegacyJavaFonts") == true;
            if (dllOverrides != null)
            {
                if (schema < 8 || dllOverrides.Length is 0 or > 1024 || dllOverrides.Any(char.IsControl)) throw new InvalidDataException("WineDllOverrides requires schema 8 and a nonempty single-line value of at most 1024 characters.");
                LaunchArguments.ValidateOverrides(["-env", "WINEDLLOVERRIDES=" + dllOverrides]);
            }
            var settings = new DemoSettings { WindowsVersion = Optional("WindowsVersion"), InstallWindowsVersion = Optional("InstallWindowsVersion"), Gdi = Boolean("GDIRenderer"), Resolution = Optional("Resolution"), InstallResolution = Optional("InstallResolution"), BitsPerPixel = Number("BitsPerPixel"), CpuCount = Number("CPUCount"), NativeOpenGL = Boolean("NativeOpenGL"), UseEGL = Boolean("UseEGL"), CncDDraw = Boolean("CNCDDraw"), DisableHideCursor = Boolean("DisableHideCursor"), ForceRelativeMouse = Boolean("ForceRelativeMouse") };
            if (settings.Resolution != null) LaunchArguments.ValidateResolution(settings.Resolution);
            if (settings.InstallResolution != null) LaunchArguments.ValidateResolution(settings.InstallResolution);
            if (settings.WindowsVersion is not (null or "win98" or "winxp") || settings.InstallWindowsVersion is not (null or "win98" or "winxp") || settings.NativeOpenGL == false || settings.BitsPerPixel is int b && b is not (8 or 16 or 32) || settings.CpuCount is int c && c is < 1 or > 64) throw new InvalidDataException("Unsupported demo display, Windows, or CPU setting.");
            if (Field("InstallType") == "Zip" && !address.LocalPath.EndsWith(".zip", StringComparison.OrdinalIgnoreCase)) throw new InvalidDataException("A portable demo requires a ZIP package.");
            if (Field("InstallType") == "Installer" && address.LocalPath.EndsWith(".zip", StringComparison.OrdinalIgnoreCase)) _ = SafeFiles.Beneath(directory, Field("InstallExe"));
            if (Optional("Glide") is string glide && glide != "psVoodoo") throw new InvalidDataException("Unsupported Glide provider.");
            if (Optional("CNCDDrawRenderer") is string renderer && renderer is not ("gdi" or "opengl" or "direct3d9")) throw new InvalidDataException("Unknown CNC DDraw renderer.");
            if (Optional("CNCDDrawFakeMode") is string mode && !Regex.IsMatch(mode, "^[1-9][0-9]{0,3}x[1-9][0-9]{0,3}x(8|16|32)$")) throw new InvalidDataException("Invalid CNC DDraw display mode.");
            recipes.Add(new(new(id, release, hash, shortcut), name, Field("Summary"), Field("Help").Replace("\\n", "\n").Replace("\\t", "    "), Field("Icon"), url, bytes,
                Field("InstallType"), Optional("InstallExe"), wineVersion, settings, Optional("Glide"), Optional("CNCDDrawRenderer"), Boolean("CNCDDrawUncapped") == true, Optional("CNCDDrawFakeMode"), dllOverrides, allowExternal)
            {
                AppArguments = appArguments, DiscImages = images, LegacyJavaFonts = legacyJavaFonts
            });
        }
        return recipes;
    }
    public static async Task<LibraryApp> Install(LibraryRepository repository, DemoRecipe demo, WineReference wine, CancellationToken cancellation, IProgress<OperationProgress>? progress)
    {
        var document = repository.Load();
        if (document.Apps.Concat(document.RemovedApps.Select(a => a.App)).Any(a => a.Demo?.Id == demo.Origin.Id)) throw new InvalidOperationException("This demo is already in the library or Removed Apps. Open or restore that copy.");
        if (demo.WineVersion != null && wine.WineVersion != demo.WineVersion) throw new InvalidOperationException("This demo requires Wine " + demo.WineVersion);
        // New demos inherit the global OpenGL choice even when the catalog recommends Native.
        var app = new LibraryApp { Name = demo.Name, Demo = demo.Origin, DemoSettings = demo.Settings, WinePackage = wine, SavedWineVersion = wine.WineVersion, Resolution = demo.Settings.Resolution ?? "1024x768", WindowsOpenGL = "default" };
        // Seed an editable per-app value only on first install.
        app.Arguments = [.. demo.AppArguments];
        if (demo.Origin.Id == "alice") app.BoxedwineArguments = LaunchArguments.WithMouseSensitivity([], 200);
        if (demo.WineDllOverrides != null) (app.BoxedwineArguments ??= []).AddRange(["-env", "WINEDLLOVERRIDES=" + demo.WineDllOverrides]);
        if (demo.Settings.WindowsVersion is string version) app.ChooseWindows(version);
        // Explicit pending flags are required: the preferred values already inherit the recipe.
        if (demo.Settings.Gdi != null) { app.WineRenderer = app.PreferredRenderer; app.WineRendererPending = true; }
        if (demo.Settings.UseEGL != null) { app.OpenGLBackend = app.PreferredBackend; app.OpenGLBackendPending = true; }
        if (demo.Settings.WindowsVersion != null) { app.WindowsVersion = app.PreferredWindows; app.WindowsVersionPending = true; }
        var operation = repository.Begin(app, "demo");
        try
        {
            var uri = new Uri(demo.Url);
            string download = SafeFiles.Beneath(repository.AppDirectory(app), "Download/" + Path.GetFileName(uri.LocalPath));
            await Packages.Download(demo.Url, demo.Bytes, demo.Origin.PackageSHA256, download, cancellation, progress, allowExternal: demo.CustomSource);
            string payload = demo.InstallType == "Disc" ? SafeFiles.Beneath(repository.AppDirectory(app), "Discs")
                : demo.InstallType == "Installer" ? SafeFiles.Beneath(repository.AppDirectory(app), "Installer") : SafeFiles.Beneath(repository.Root(app), LibraryRepository.DriveC + "/App");
            if (uri.LocalPath.EndsWith(".zip", StringComparison.OrdinalIgnoreCase))
            {
                await Packages.Extract(download, payload, cancellation, progress);
                if (demo.InstallType == "Installer") { LibraryRepository.CheckInstaller(SafeFiles.Beneath(payload, demo.InstallExe ?? "")); app.Installer = "Installer/" + demo.InstallExe; }
                if (demo.InstallType == "Disc")
                {
                    var images = CdromImages.ArchivePaths(string.Join('\n', demo.DiscImages));
                    CdromImages.PrepareImport(images.Select(path => SafeFiles.Beneath(payload, path)));
                    app.CdromImages = images.Select(path => "Discs/" + path).ToList();
                    app.InstallFromDisc = true;
                }
            }
            else
            {
                Directory.CreateDirectory(payload);
                app.Installer = "Installer/" + Path.GetFileName(uri.LocalPath);
                File.Move(download, SafeFiles.Beneath(repository.AppDirectory(app), app.Installer));
            }
            if (demo.InstallType == "Zip")
            {
                app.Executable = ProgramCandidate.CatalogPath(repository.Programs(app), demo.Origin.ShortcutExe)
                    ?? throw new InvalidDataException("The demo's program could not be identified uniquely.");
            }
            using (var zip = ZipFile.OpenRead(repository.PackagePath(wine)))
            {
                if (demo.LegacyJavaFonts) PrepareLegacyJavaFonts(zip, repository.Root(app));
                if (demo.Glide != null && (demo.Glide != "psVoodoo" || zip.GetEntry(LibraryRepository.DriveC + "/windows/system32/glide2x.dll") == null)) throw new InvalidDataException("This demo needs a Wine package with built-in Glide support.");
                if (demo.Settings.CncDDraw == true)
                {
                    string relative = LibraryRepository.DriveC + "/ddraw/ddraw.ini";
                    var entry = zip.GetEntry(relative) ?? throw new InvalidDataException("This Wine package is missing CNC DDraw settings.");
                    if (entry.Length > 65536) throw new InvalidDataException("Invalid CNC DDraw settings.");
                    using var input = new StreamReader(entry.Open()); string ini = await input.ReadToEndAsync(cancellation);
                    ini = ConfigureCnc(ini, demo);
                    string target = SafeFiles.Beneath(repository.Root(app), relative); Directory.CreateDirectory(Path.GetDirectoryName(target)!); await File.WriteAllTextAsync(target, ini, new UTF8Encoding(false), cancellation);
                }
            }
            SafeFiles.DeleteTree(Path.Combine(repository.AppDirectory(app), "Download"), repository.AppDirectory(app));
            cancellation.ThrowIfCancellationRequested(); repository.Commit(operation); return app;
        }
        catch { if (!operation.Ready) repository.Discard(operation); throw; }
    }
    // Java 1.3 opens these Windows filenames directly, bypassing Wine's font
    // substitution. Use Wine's own fonts; never copy fonts from the host OS.
    internal static void PrepareLegacyJavaFonts(ZipArchive wine, string root)
    {
        var fonts = new Dictionary<string, string>();
        foreach (var (family, stem) in new[] { ("Sans", "arial"), ("Mono", "cour"), ("Serif", "times") })
            foreach (var (style, suffix) in new[] { ("Regular", ""), ("Bold", "bd"), ("Italic", "i"), ("BoldItalic", "bi") })
                fonts.Add(stem + suffix + ".ttf", "usr/local/share/fonts/liberation/Liberation" + family + "-" + style + ".ttf");
        foreach (string name in new[] { "symbol.ttf", "wingding.ttf" }) fonts.Add(name, "opt/wine/share/wine/fonts/" + name);
        foreach (var (name, source) in fonts)
        {
            var entry = wine.GetEntry(source) ?? throw new InvalidDataException("Wine package is missing the font: " + source);
            if (entry.Length is <= 0 or > 2 * 1024 * 1024) throw new InvalidDataException("Invalid Wine font: " + source);
            string target = SafeFiles.Beneath(root, LibraryRepository.DriveC + "/windows/fonts/" + name);
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            using var output = new FileStream(target, FileMode.CreateNew); using var input = entry.Open(); input.CopyTo(output);
        }
    }
    public static string ConfigureCnc(string ini, DemoRecipe demo)
    {
        var lines = ini.Replace("\r\n", "\n").Split('\n').ToList();
        void Set(string section, string key, string value)
        {
            var sections = lines.Select((line, i) => (line, i)).Where(x => x.line.Trim().Equals("[" + section + "]", StringComparison.OrdinalIgnoreCase)).Select(x => x.i).ToList();
            if (sections.Count > 1) throw new InvalidDataException("Duplicate CNC DDraw sections.");
            if (sections.Count == 0) { lines.AddRange(["", "[" + section + "]", key + "=" + value]); return; }
            int start = sections[0], end = lines.FindIndex(start + 1, s => s.Trim().StartsWith('[')); if (end < 0) end = lines.Count;
            for (int i = end - 1; i > start; i--) if (lines[i].Split('=')[0].Trim().Equals(key, StringComparison.OrdinalIgnoreCase)) lines.RemoveAt(i);
            lines.Insert(start + 1, key + "=" + value);
        }
        if (demo.CncRenderer != null) Set("ddraw", "renderer", demo.CncRenderer);
        if (demo.CncUncapped) { Set("ddraw", "maxfps", "0"); Set("ddraw", "vsync", "false"); Set("ddraw", "maxgameticks", "-1"); }
        if (demo.CncMode != null) Set(Path.GetFileNameWithoutExtension(demo.Origin.ShortcutExe), "fake_mode", demo.CncMode);
        return string.Join(ini.Contains("\r\n") ? "\r\n" : "\n", lines);
    }
}
