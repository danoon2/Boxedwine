"""Keep an automation runner and its children in an owned Windows job.

Closing the last job handle, including when Jenkins forcibly stops Python,
kills remaining child processes. The handle is deliberately kept for the
runner's lifetime and is not inherited by Chrome. No process-name cleanup.
"""
import ctypes
import os
import time

_job = None


def contain_process_tree():
    global _job
    if os.name != 'nt' or _job is not None:
        return
    from ctypes import wintypes

    class BasicLimits(ctypes.Structure):
        _fields_ = [('process_time', ctypes.c_int64), ('job_time', ctypes.c_int64),
                    ('flags', wintypes.DWORD), ('minimum_working_set', ctypes.c_size_t),
                    ('maximum_working_set', ctypes.c_size_t), ('active_process_limit', wintypes.DWORD),
                    ('affinity', ctypes.c_size_t), ('priority_class', wintypes.DWORD),
                    ('scheduling_class', wintypes.DWORD)]

    class IoCounters(ctypes.Structure):
        _fields_ = [(name, ctypes.c_uint64) for name in
                    ('reads', 'writes', 'other', 'read_bytes', 'write_bytes', 'other_bytes')]

    class ExtendedLimits(ctypes.Structure):
        _fields_ = [('basic', BasicLimits), ('io', IoCounters),
                    ('process_memory', ctypes.c_size_t), ('job_memory', ctypes.c_size_t),
                    ('peak_process_memory', ctypes.c_size_t), ('peak_job_memory', ctypes.c_size_t)]

    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateJobObjectW.argtypes = [ctypes.c_void_p, wintypes.LPCWSTR]
    kernel.CreateJobObjectW.restype = wintypes.HANDLE
    kernel.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
    kernel.SetInformationJobObject.restype = wintypes.BOOL
    kernel.GetCurrentProcess.restype = wintypes.HANDLE
    kernel.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
    kernel.AssignProcessToJobObject.restype = wintypes.BOOL
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel.CloseHandle.restype = wintypes.BOOL
    job = kernel.CreateJobObjectW(None, None)
    if not job:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        limits = ExtendedLimits()
        limits.basic.flags = 0x2000  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
        if not kernel.SetInformationJobObject(job, 9, ctypes.byref(limits), ctypes.sizeof(limits)):
            raise ctypes.WinError(ctypes.get_last_error())
        if not kernel.AssignProcessToJobObject(job, kernel.GetCurrentProcess()):
            raise ctypes.WinError(ctypes.get_last_error())
        _job = job
    finally:
        if _job is None:
            kernel.CloseHandle(job)


def terminate_children():
    """Stop all owned descendants, even if Chrome's original launcher exited.

    A PID-tree walk from that dead launcher can miss live profile owners. Job
    membership survives reparenting; checking it again on the opened handle also
    prevents a recycled PID from targeting an unrelated process.
    """
    if os.name != 'nt' or _job is None:
        return
    from ctypes import wintypes
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.QueryInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD, ctypes.c_void_p]
    kernel.QueryInformationJobObject.restype = wintypes.BOOL
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.IsProcessInJob.argtypes = [wintypes.HANDLE, wintypes.HANDLE, ctypes.POINTER(wintypes.BOOL)]
    kernel.IsProcessInJob.restype = wintypes.BOOL
    kernel.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]
    kernel.TerminateProcess.restype = wintypes.BOOL
    kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel.WaitForSingleObject.restype = wintypes.DWORD
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    capacity = 64
    # TerminateProcess is asynchronous. Under concurrent browser load Windows
    # can take tens of seconds to cancel pending I/O and release profile files.
    deadline = time.monotonic() + 120
    quiet = False
    while True:
        class ProcessIds(ctypes.Structure):
            _fields_ = [('assigned', wintypes.DWORD), ('count', wintypes.DWORD),
                        ('ids', ctypes.c_size_t * capacity)]
        processes = ProcessIds()
        if not kernel.QueryInformationJobObject(_job, 3, ctypes.byref(processes), ctypes.sizeof(processes), None):
            error = ctypes.get_last_error()
            if error == 234:  # ERROR_MORE_DATA
                capacity = max(capacity * 2, processes.assigned)
                continue
            raise ctypes.WinError(error)
        pids = [processes.ids[i] for i in range(processes.count) if processes.ids[i] != os.getpid()]
        if not pids:
            return
        if time.monotonic() >= deadline:
            raise TimeoutError('Owned browser processes did not terminate')
        handles = []
        live = []
        try:
            for pid in pids:
                handle = kernel.OpenProcess(0x101001, False, pid)  # SYNCHRONIZE | TERMINATE | QUERY_LIMITED_INFORMATION
                if not handle:
                    if ctypes.get_last_error() == 87:  # Already exited
                        continue
                    raise ctypes.WinError(ctypes.get_last_error())
                handles.append(handle)
                owned = wintypes.BOOL()
                if not kernel.IsProcessInJob(handle, _job, ctypes.byref(owned)):
                    raise ctypes.WinError(ctypes.get_last_error())
                if owned.value:
                    state = kernel.WaitForSingleObject(handle, 0)
                    if state == 0:
                        continue  # A terminated process can still be listed.
                    if state == 0xffffffff:
                        raise ctypes.WinError(ctypes.get_last_error())
                    live.append(handle)
                    # Signal every child before waiting, so late-listed Chrome
                    # services cannot keep earlier processes' I/O alive.
                    if not kernel.TerminateProcess(handle, 1) and ctypes.get_last_error() != 5:
                        # ERROR_ACCESS_DENIED also means already terminating.
                        raise ctypes.WinError(ctypes.get_last_error())
            if not live:
                # Re-query once: a parent could have spawned a final child
                # between the PID snapshot and its termination.
                if quiet:
                    return
                quiet = True
            else:
                quiet = False
            for handle in live:
                if kernel.WaitForSingleObject(handle, 100) == 0xffffffff:
                    raise ctypes.WinError(ctypes.get_last_error())
        finally:
            for handle in handles:
                kernel.CloseHandle(handle)
