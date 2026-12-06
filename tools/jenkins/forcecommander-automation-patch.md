# Force Commander automation fixture patch

This patch is authorized only for the Force Commander copy in the LAN automation
archive. It must not be used by the downloadable demo or public web-demo publishing
workflows. It changes `files/RES/Smush.dll`; `focom.exe`, recordings, image gates,
timeouts, and Boxedwine/Wine code are unchanged.

## What changes

The original SMUSH timer worker holds a mutex while dispatching callbacks, but
timer cancellation clears the callback without acquiring that mutex. A callback
can therefore still be using an audio buffer after cancellation returns. The
original final worker release also closes its thread handle without joining the
thread, and module shutdown releases the memory service before stopping the worker.

The patch makes three changes:

| Original DLL RVA | Entry point | New behavior |
| --- | --- | --- |
| `0x13620` | Cancel timer | Acquire the existing recursive worker mutex, clear the callback, release the mutex. |
| `0x13560` | Stop worker | Preserve reference counting; on the final release, join the thread before closing and clearing its handles. |
| `0x13410` | Release timer module | Stop/join the worker before releasing the memory service. |

The worker join does not acquire the worker mutex. Cancellation from within a
callback can reacquire the recursive mutex. Unexpected synchronization errors
terminate the guest with `0xE0530001`, so they remain automation failures.

The generator preserves the original cdecl return values and nonvolatile
registers. Its position-independent code occupies a new read/execute `.bwfix`
section at RVA `0x54000`. It removes two obsolete HIGHLOW relocations from the
overwritten instruction operands, updates PE sizes, and recalculates the checksum.
It does not add delays, retries, skipped checkpoints, or altered success conditions.

## Reproduce the fixture

Use [patch_forcecommander_automation.py](patch_forcecommander_automation.py) on
an extracted copy of the original automation DLL:

```text
python patch_forcecommander_automation.py --original original/Smush.dll --output automation/Smush.dll
```

The output must be a new path. The command also writes `Smush.dll.patch.json`.
It accepts only this exact input and verifies the exact output:

| File | Bytes | SHA-256 |
| --- | ---: | --- |
| Original | 147456 | `7487b5bf6fa4eb5f35854b370833ecbd36f8db6cbf0d56ae0fb43243e7abb491` |
| Patched | 151552 | `872da54a1a3a162d8e51ebef505579d066bc0fbea715b653b840793a44eccb1a` |

## Validation

[forcecommander_timer_lifecycle.c](probes/forcecommander_timer_lifecycle.c) is a
guest test fixture. Build it as a 32-bit executable with MSVC `/O2 /MT /W4 /WX`
and run it inside Boxedwine with the automation Wine filesystem. Its arguments
are the DLL path and one of `cancel`, `stop`, `release`, `selfcancel`, `immediate`,
or `refcount`.

The fixture uses the real DLL worker and real Win32 threads, deliberately blocks
an active callback, and tests the ordering of cancellation, worker completion,
and memory-service release. It also forces DLL rebasing, tests recursive
self-cancellation, performs 50 rapid start/stop cycles, and checks shared worker
reference counting. It suppresses unrelated coroutine dispatch only inside the
test fixture. Its watchdog bounds a failed test; the patch itself has no timeout.

The instruction-level validator uses Python with `unicorn==2.1.4`:

```text
python validate_forcecommander_automation_patch.py --original original/Smush.dll --report validation.json
```

It executes the original and patched x86 routines with controlled Win32 imports
at three load addresses. It verifies stack/register preservation, return values,
teardown ordering, reference counts, failed waits, and failed mutex releases.
It also checks rejected inputs and deliberately broken return instructions.
This is a fixture-driven validation command, separate from the ordinary CI tests.

All six candidate modes passed. The original DLL failed each of the three
blocked-callback controls, and all 50 original rapid stops returned with the worker
still live. Additional x86 instruction tests passed 42 ABI, relocation, ordering,
reference-count, and error cases at three load addresses. These focused tests
do not replace complete game runs.

The patched fixture passed 36 complete game cases without retries:

| Platform | Cases | Maximum simultaneous cases |
| --- | ---: | ---: |
| Linux native x64 | 17 | 15 |
| Windows native x86 and x64 | 11 | 9 |
| Mac browser ST, MT, JIT, and MT JIT | 8 | 6 |

Every case used the existing recordings, image gates, and timeouts. Native checks
captured the installed DLL and unchanged game executable hashes during play;
browser checks verified the patched overlay and unchanged runtime files. The
first Linux solo case has a supplemental live-file hash audit because the initial
audit used the wrong filename case. Its original audit remains preserved. An
earlier successful game run lacked an installed-file observation and is excluded
from the 36 qualified cases.

The LAN archive is checked against the qualified native and browser fixtures,
with every other game payload preserved. Full Jenkins qualification and the
three-build first-attempt clean streak remain separate requirements. These results
do not establish fixes for every Force Commander crash or for other games.
