// Copyright (C) 2026 The Boxedwine Team
// SPDX-License-Identifier: GPL-2.0-or-later
using Boxedwine.Library;

sealed partial class TestSuite
{
    private async Task InstallerWindowsVersionTests(string[] args)
    {
        await Test("Installer Windows versions require schema 11 and retain game arguments", async () =>
        {
            string path = Path.Combine(work, "installer-version.xml");
            string xml = $"<XML schemaVersion=\"11\" release=\"test\"><Demo><ID>sample</ID><Name>Test</Name><FileSHA256>{new string('a', 64)}</FileSHA256><ShortcutExe>game.exe</ShortcutExe><FileURL>https://boxedwine.org/demo.zip</FileURL><FileSizeBytes>5</FileSizeBytes><InstallType>Installer</InstallType><InstallExe>setup.exe</InstallExe><WineVersion>11.0</WineVersion><WindowsVersion>winxp</WindowsVersion><InstallWindowsVersion>win98</InstallWindowsVersion><AppArguments>+sfx_no_asynch\n+sfx_no_asynch_all\n+sfx_mixer_timeout\n-1</AppArguments></Demo></XML>";
            DemoRecipe Load(string value) { File.WriteAllText(path, value); return Demos.Load(path).Single(); }
            var recipe = Load(xml);
            Check(recipe.Settings.WindowsVersion == "winxp" && recipe.Settings.InstallWindowsVersion == "win98");
            Check(recipe.AppArguments.SequenceEqual(new[] { "+sfx_no_asynch", "+sfx_no_asynch_all", "+sfx_mixer_timeout", "-1" }));
            foreach (string invalid in new[] { xml.Replace("schemaVersion=\"11\"", "schemaVersion=\"10\""), xml.Replace("<InstallWindowsVersion>win98", "<InstallWindowsVersion>invalid"), xml.Replace("<InstallType>Installer", "<InstallType>Zip") })
                await Throws(() => { Load(invalid); return Task.CompletedTask; }, "unsupported installer version recipe");
            var app = new LibraryApp { DemoSettings = recipe.Settings, Arguments = recipe.AppArguments };
            Check(app.NeedsWineConfiguration(true) && app.NeedsWineConfiguration(false));
            app.ConfiguredWindowsVersion = "win98";
            Check(!app.NeedsWineConfiguration(true) && app.NeedsWineConfiguration(false) && app.PreferredWindows == "winxp");
            app.ConfiguredWindowsVersion = "winxp";
            Check(app.NeedsWineConfiguration(true) && !app.NeedsWineConfiguration(false));
            app.ChooseWindows("win7");
            Check(app.LaunchWindowsVersion(true) == "win98" && app.LaunchWindowsVersion(false) == "win7");
            Check(!new LibraryApp().NeedsWineConfiguration(false), "Existing apps keep their configuration behavior");
        });
        await Test("A failed installer version switch invalidates the previously verified version", async () =>
        {
            using var repository = Repository("failed-installer-version");
            var app = repository.AddBuiltIn("notepad", wine);
            app.WindowsVersion = "winxp"; app.WindowsVersionPending = null;
            app.DemoSettings = new() { WindowsVersion = "winxp", InstallWindowsVersion = "win98" };
            app.ConfiguredWindowsVersion = "winxp"; repository.Update(app);
            var configuration = new WineConfiguration(Path.Combine(work, "missing-engine.exe"));
            await Throws(() => configuration.Apply(repository, app, fixture, default, null, installing: true), "missing engine");
            var pending = repository.Load().Apps.Single();
            Check(pending.ConfiguredWindowsVersion == null && pending.PreferredWindows == "winxp");
            Check(pending.NeedsWineConfiguration(true) && pending.NeedsWineConfiguration(false));
            Check(repository.Load().Version == 14);
            await Throws(() => Task.FromResult(LaunchArguments.Build(repository, pending, fixture)), "unverified version cannot launch");
        });
        if (!args.Contains("--installer-version-check")) return;
        int engine = Array.IndexOf(args, "--emulator"), package = Array.IndexOf(args, "--wine");
        if (engine < 0 || package < 0) throw new ArgumentException("Supply --emulator and --wine for the installer version check.");
        await Test("Real Wine switches installer and gameplay versions and skips repeated launches", async () =>
        {
            using var repository = Repository("real-installer-version");
            var reference = await Packages.Import(repository, args[package + 1], default, null);
            var app = repository.AddBuiltIn("notepad", reference);
            app.WindowsVersion = "winxp"; app.WindowsVersionPending = true;
            app.DemoSettings = new() { WindowsVersion = "winxp", InstallWindowsVersion = "win98" };
            app.Arguments = ["+sfx_no_asynch", "+sfx_no_asynch_all", "+sfx_mixer_timeout", "-1"];
            app.Installer = "Installer/setup.exe";
            string installer = Path.Combine(repository.AppDirectory(app), "Installer", "setup.exe");
            Directory.CreateDirectory(Path.GetDirectoryName(installer)!); File.WriteAllText(installer, "MZfixture");
            repository.Update(app);
            var configuration = new WineConfiguration(args[engine + 1]);
            using var timeout = new CancellationTokenSource(TimeSpan.FromMinutes(6));
            foreach (bool installing in new[] { true, false, true, false })
            {
                app = await configuration.Apply(repository, app, repository.PackagePath(reference), timeout.Token, null, installing);
                string expected = installing ? "win98" : "winxp";
                Check(app.ConfiguredWindowsVersion == expected && app.PreferredWindows == "winxp" && !app.HasPendingSettings);
                Check(repository.Load().Apps.Single().ConfiguredWindowsVersion == expected);
                string readback = await configuration.Run(repository.Root(app), repository.PackagePath(reference), Path.Combine(repository.AppDirectory(app), "Logs/check.log"), "version", null, Path.Combine(repository.DirectoryPath, "ConfigurationJobs"), timeout.Token);
                Check(readback == expected, "Independent winecfg readback");
                var launch = LaunchArguments.Build(repository, app, repository.PackagePath(reference), installing);
                Check(app.Arguments.All(argument => launch.Contains(argument) == !installing), "Audio arguments apply only to gameplay");
                // A missing engine proves another launch of the same phase performs no configuration.
                var unchanged = await new WineConfiguration(Path.Combine(work, "missing-engine.exe")).Apply(repository, app, fixture, default, null, installing);
                Check(ReferenceEquals(unchanged, app));
                Console.WriteLine($"Verified {(installing ? "installer" : "gameplay")}: {readback}; repeated launch skips configuration.");
            }
        });
    }
}
