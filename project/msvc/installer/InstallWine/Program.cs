// Copyright (C) 2026 The Boxedwine Team
// SPDX-License-Identifier: GPL-2.0-or-later
using System.Runtime.InteropServices;
using Boxedwine.Library;

// Running this framework-dependent helper also checks that the native host
// can actually resolve the Desktop Runtime, including its .NET Core dependency.
if (args is ["--probe", var architecture])
    return RuntimeInformation.ProcessArchitecture.ToString().Equals(architecture, StringComparison.OrdinalIgnoreCase) ? 0 : 1;

try
{
    var wine = Packages.Catalog(AppContext.BaseDirectory).Single();
    var directory = Environment.GetEnvironmentVariable("BOXEDWINE_LIBRARY_DIRECTORY")
        ?? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Boxedwine");
    using var library = new LibraryRepository(directory);
    var path = library.PackagePath(wine.Reference);
    if (!File.Exists(path) || new FileInfo(path).Length != wine.Bytes || await SafeFiles.Hash(path) != wine.Sha256)
    {
        var source = Path.Combine(AppContext.BaseDirectory, "wine.zip");
        await Packages.VerifyWineChecksum(source, wine.Reference, CancellationToken.None);
        var imported = await Packages.Import(library, source, CancellationToken.None, null);
        if (imported != wine.Reference) throw new InvalidDataException("The packaged Wine version differs from the catalog.");
    }
    if (library.DefaultWine == null) library.SetDefaultWine(wine.Reference);
    return 0;
}
catch (Exception error)
{
    Console.Error.WriteLine(error.Message);
    return 1;
}
