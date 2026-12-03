# Win16 busy message queues

`win16-message-yield.c` exercises Wine's actual `USER.108` (`GetMessage16`)
and `USER.109` (`PeekMessage16`) through `K32WOWCallback16Ex`. It holds the
Win16 lock recursively and waits until a second thread is confirmed to be
waiting for that lock. The message queue then remains busy throughout the
check. The test does not unlock or sleep to help the waiter during that loop.

The timer and paint cases must allow the waiter to run. Application messages,
`PM_NOYIELD`, and `WM_QUIT` are controls. Every call also checks the message
contents, return value, lock owner, and restored recursion depth. A yield may
schedule a different runnable thread, so progress is bounded by 128 message
calls and two seconds, rather than requiring one particular waiter to run
after the first call. Worker startup and completion also have deadlines.

The default is three rounds (27 cases); an optional integer from 1 to 100
selects more rounds. This is a Wine-specific test of its Win16 compatibility
layer, not a test to run directly on 64-bit Windows.

```sh
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Werror -Wno-cast-function-type \
  tools/buildWine/probes/win16-message-yield.c -luser32 \
  -o win16-message-yield.exe
wine win16-message-yield.exe 100
```

Use a fresh Boxedwine root with the candidate Wine filesystem. Preserve the
`WIN16_YIELD_RESULT failures=N cases=N` line and guest process exit status;
an automation recorder's success exit alone does not validate the probe.
Browser engine diagnostics can interleave with guest console output, so retain
the raw log when parsing a summary. An infrastructure error returns 2, failed
checks return 1, and all checks passing returns 0.

Microsoft's [Windows 3.0 Programmer's Reference, GetMessage and PeekMessage](https://www.bitsavers.org/pdf/microsoft/windows_3.0/Windows_Programmers_Reference_1990.pdf#page=357)
documents cooperative yielding for paint and timer work and `PM_NOYIELD`.
[Microsoft KB Q78155](https://ftp.zx.net.nz/pub/Patches/ftp.microsoft.com/MISC/KB/en-us/78/155.HTM)
describes why a continuous timer stream must still let other tasks run.

The motivating case is Monkey Island's original InstallShield cleanup helper.
On ARM Linux's multithreaded browser interpreter, its timer repeatedly scans
files while retaining the Win16 lock. Another installer task cannot regain
that lock to process messages. The original helper and installer are unchanged.
`wine11_win16_message_yield.patch` releases the full recursive lock, offers a
scheduler handoff, and restores the original depth before returning a timer
or paint message. It preserves `PM_NOYIELD` and does not affect Win32 message
retrieval.

Initial private-module testing reproduced 400 failures in 600 native checks
on the v50 baseline, and 12 failures in 18 browser MT checks. The candidate
passed 600 checks on each native Windows engine (Win32 and x64) and 18 checks
in each of the four browser targets. Those initial checks preceded the extra
quit/application-message controls in the reusable probe. Final filesystem and
demo qualification must use the packaged release, not a loose DLL override.

The final patch and expanded probe passed 900 checks on each native engine.
The full and web filesystem52 candidates each passed all four browser targets,
27 checks per run, with no loose overrides. The initial patched module also
completed the previously failing ARM MT Monkey Island installation and gameplay
in one attempt (679.39 and 325.29 seconds).

The final packaged filesystem52 passed Monkey Island installation and gameplay
on all four browser targets on Windows, Linux x64, Mac and Linux ARM64, without
retries. The previously failing ARM MT case took 632.50 seconds to install and
341.50 seconds to play. Native Win32/x64 Monkey Island also passed. Unchanged
SimTower and WinTrek recordings passed both native engines and all four browser
targets. Full Jenkins application qualification follows the release pins;
these targeted checks do not claim a complete Jenkins matrix pass.
