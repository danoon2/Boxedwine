# Open-file lifetime regression

`open_unlink_race_probe.c` races four readers opening and closing a file against
20,000 create/unlink cycles. Only the main thread creates names, separating
open-handle lifetime from concurrent pathname creation. Build a dynamically
linked i386 ELF under Linux or WSL:

```sh
gcc -m32 -O2 -Wall -Wextra -Werror -std=gnu11 -pthread \
    open_unlink_race_probe.c -o open_unlink_race_probe
./open_unlink_race_probe 20000
```

Copy the same ELF to `/files/probe` in a fresh Boxedwine root. Use the Wine
filesystem to provide glibc, but launch the ELF directly, without Wine:

```sh
boxedwine -root /path/to/fresh-root -zip /path/to/TinyCore15Wine11.0.zip \
    -w /files -nosound -novideo /files/probe 20000
```

Apply an external timeout and require `OPEN_UNLINK PASS`, a nonzero opened
count, `removed=20000 expected=20000 errors=0`, and normal emulator shutdown.
The command-line recorder normally returns 1 without a playback script, so
its exit status alone does not establish success.

The Windows x64 control aborted in under a second. The matching Fire Fight
Jenkins ARM64 dump showed unlink calling `reopen()` through an object already
in `FsOpenNode::~FsOpenNode`, reaching `_purecall`. Removing the handle from
the registry in the base destructor was too late. Handles are now published
after construction and detached before virtual destruction, under the same
lock used by unlink and rename.

The probe also found delayed opens using an unlinked node after its old path
was reused. Such opens now return ENOENT instead of registering a handle to
the replacement under the retired node. Existing open handles retain their
usual lifetime. The native test suite covers both publication/destruction and
opening a stale resolved node after pathname replacement.

Win32, x64, and Linux each completed all 20,000 unlink cycles without errors. A separate
stress case with multiple simultaneous creators still reports pathname errors;
that case is not covered by this fix and must not be counted as passing.
