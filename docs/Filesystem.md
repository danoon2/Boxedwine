# Filesystem and Wine Packages

Boxedwine presents a Linux-style filesystem to guest programs. A Wine package
provides the Linux userspace, Wine binaries and libraries, and the Windows
environment Wine needs. The current packages are based on Tiny Core Linux 15.
The guest sees Linux paths even when Boxedwine runs on Windows, macOS or in a
browser.

## Base and complete filesystems

The **base filesystem** supplies Linux userspace files and libraries used to
build a complete Wine package. It does not itself contain Wine or a Wine prefix.
The Wine builder adds a particular Wine version and Boxedwine-specific
configuration. The complete package and the compact web package can have
different contents, so an application that needs a missing component may need
the complete package.

Package revision and Wine version are separate identifiers: multiple filesystem
revisions can contain Wine 11. A fix in a filesystem may also require a matching
Boxedwine engine. Native launcher catalogs pin specific package URLs, sizes and
hashes; changing the catalog does not automatically change the package pinned
by an existing app.

See [filesystem downloads](How-To-Build-Boxedwine.md#filesystem-downloads),
[wine_builds.json](../tools/buildWine/wine_builds.json) and the
[Wine filesystem builder](../tools/buildWine/README.md).

## Update an installed app’s filesystem

In the Windows, macOS and Linux launchers, close the app and open **App Settings
→ Advanced → Windows support**. Choose **Update to filesystem** and click
**Save**. The launcher offers the newest higher revision for the same Wine
version in its bundled catalog. The package is verified before switching.
The library default and other apps stay unchanged.

To undo the switch, choose **Roll back to filesystem** in the same place and
click **Save**. The launcher keeps one previous ZIP locally, including while
the app is in Removed Apps. A later update replaces that rollback point.
Rollback works offline. Both actions reuse the app’s writable root, so changes
to saves or registry files made while playing persist. For a snapshot of those
files, back up the app before updating. A backup includes only the active ZIP.

A library with rollback references uses format 15. Open it with a launcher
that supports this format.

## ZIP and writable root

A typical standalone launch combines a filesystem ZIP with a writable root:

```text
boxedwine -root /path/to/writable-root -zip /path/to/wine.zip /bin/wine notepad
```

Boxedwine can read files from the mounted ZIP without extracting the entire
archive first. Files that need to be modified can be materialized into writable
storage, so the original ZIP is not changed. The root holds changes such as
installed programs, Wine registry files and saves. Exact storage and lifetime
depend on the launcher and platform.

The filesystem tree contains virtual nodes as well as host-backed and
archive-backed files. Path lookup, directory entries, links, open handles,
permissions and file mappings must behave as guest software expects. The
implementation is in [source/io](../source/io), including
[fs.cpp](../source/io/fs.cpp), [fszip.cpp](../source/io/fszip.cpp), and
[fszipnode.cpp](../source/io/fszipnode.cpp).

## Windows files and mounts

Wine maps its Windows drives into the guest filesystem. The Windows `C:` drive
and registry belong to the app's Wine environment; they are not the host's
Windows installation or host registry. A native launcher normally gives each
app its own writable environment and can share a pinned Wine package.

Boxedwine can also mount host directories or ZIPs into the guest, and the
launchers can expose selected files and installer media. A writable host mount
is different from a file stored in the app root: changes to the mount can affect
the corresponding host files. The standalone options are documented in
[commandLine.txt](../commandLine.txt).

### Shared Files for an installed app

Each native app has its own **Shared Files** folder, mounted as writable **Y:**
when the app, an installer, or a Wine tool starts. Drop files or folders onto
an installed app's library card to copy them there. Duplicate names get a
numbered copy; dropping files does not run them. Dropping onto empty library
space still adds a new app.

Use **Shared Files… → Show Folder** to open the host folder, or browse **Y:**
in Wine Explorer. Completed copies become visible while an app is running.
When the app is stopped, **Shared Files… → Run…** can run an EXE or MSI in
that app's existing Windows environment without replacing its usual program.

Shared files live under `home/username/Shared` in the app's writable root and
are included in its backups and Wine trial copies. Each app has a separate
folder; keep **Y:** available for this mapping.

### Collection recipes

The native launchers accept a collection JSON through **Add to Library →
Collection**, from a local file or URL. The [example collection](../resources/examples/collection.json)
shows the format: `schemaVersion` is `1`, `folder` names the proposed library
folder, and `apps` contains recipes with string-valued fields. Replace the
example's placeholder URL, size, and checksum before installing anything.

Recipes require a stable `ID`, `Name`, `FileURL`, `FileSizeBytes`, `FileSHA256`,
`InstallType`, and `ShortcutExe`. `WineVersion` is optional; without it, a new
installation chooses the highest Wine version in the launcher's catalog.
Installed apps retain their selected package. Reimporting a collection merges
listings by ID without changing an installed app's files or settings.

Optional `AppArguments` supplies one literal Windows argument per line. Spaces
are preserved; do not add shell quotes. See the [shared recipe format](../resources/DEMO_CATALOG.md)
for argument limits and supported compatibility fields.

## Disc images

Boxedwine can present an ISO or BIN/CUE disc image as a guest CD-ROM drive.
Disc-image code supplies filesystem access and drive behavior Wine can query;
the launchers can keep an ordered list and switch images while an application
is running. CUE sheets can describe audio tracks as well as data tracks. Keep
the referenced BIN or audio files available alongside the CUE as required by
the image. Supported formats and behavior can differ by image and platform.

The relevant implementation includes [discimage.cpp](../source/io/discimage.cpp)
and [fsiso.cpp](../source/io/fsiso.cpp). The `-cdrom` option and disc-switch
shortcut are described in [commandLine.txt](../commandLine.txt).

## Browser storage

The browser build uses an Emscripten filesystem and browser-provided storage.
The shell supports IndexedDB-backed persistence, memory-only storage and, where
available, a user-selected host folder mode. Browser permissions and lifetime
are different from a native filesystem. App and overlay ZIPs can be mounted or,
with the appropriate option, extracted into browser storage.

See [browser build instructions](../project/emscripten/buildInstructions.md)
and the browser options in [buildFlags.txt](../buildFlags.txt). The shell's
implementation is in [boxedwine-shell.js](../project/emscripten/boxedwine-shell.js).
