"""
File:        src/freehand/filelock.py
Created:     2026-12-10
Modified:    2026-12-10
License:     MIT (FreeHand contributors)

Summary:
  Cross-platform advisory file locking uniting POSIX fcntl.flock and Windows LockFileEx
  via Python standard-library ctypes.

Why:
  Windows lacks fcntl.flock, which previously prevented FreeHand sessions, settings,
  snapshots, and workbench locks from running safely on Windows 11.

Role:        cross-platform-storage-lock
Invariants:  standard library only | identical BlockingIOError semantics across OSes
Connects:    session.py, snapshots.py, workbench.py, control.py, acp_mcp.py -> this
Depends:
  - fcntl (POSIX) or ctypes & msvcrt (Windows kernel32 LockFileEx/UnlockFileEx).
Expected:    Shared/exclusive blocking and non-blocking file locks with safe unlock cleanup.
Importance:  High — prevents concurrent session or settings corruption on Windows and POSIX.
VerifiedBy:  tests/test_perf_memory_windows.py
"""
from __future__ import annotations

import os
from typing import Any

try:
    import fcntl
except ImportError:
    fcntl = None  # type: ignore[assignment]

if os.name == "nt":
    import ctypes
    import msvcrt

    _LOCKFILE_FAIL_IMMEDIATELY = 0x00000001
    _LOCKFILE_EXCLUSIVE_LOCK = 0x00000002
    _ERROR_LOCK_VIOLATION = 33
    _ERROR_IO_PENDING = 997

    class _Overlapped(ctypes.Structure):
        _fields_ = [
            ("Internal", ctypes.c_void_p),
            ("InternalHigh", ctypes.c_void_p),
            ("Offset", ctypes.c_uint32),
            ("OffsetHigh", ctypes.c_uint32),
            ("hEvent", ctypes.c_void_p),
        ]

    _kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    _kernel32.LockFileEx.argtypes = [
        ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32,
        ctypes.c_uint32, ctypes.c_uint32, ctypes.POINTER(_Overlapped),
    ]
    _kernel32.LockFileEx.restype = ctypes.c_int
    _kernel32.UnlockFileEx.argtypes = [
        ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32,
        ctypes.c_uint32, ctypes.POINTER(_Overlapped),
    ]
    _kernel32.UnlockFileEx.restype = ctypes.c_int


def _fd_of(file_or_fd: Any) -> int:
    return file_or_fd if isinstance(file_or_fd, int) else file_or_fd.fileno()


def lock_file(file_or_fd: Any, *, exclusive: bool = True, blocking: bool = True) -> bool:
    """Acquire an advisory lock on *file_or_fd*. Raises BlockingIOError when non-blocking lock is held."""
    if fcntl is not None:
        flags = fcntl.LOCK_EX if exclusive else fcntl.LOCK_SH
        if not blocking:
            flags |= fcntl.LOCK_NB
        fcntl.flock(file_or_fd, flags)
        return True
    if os.name == "nt":
        handle = msvcrt.get_osfhandle(_fd_of(file_or_fd))
        flags = _LOCKFILE_EXCLUSIVE_LOCK if exclusive else 0
        if not blocking:
            flags |= _LOCKFILE_FAIL_IMMEDIATELY
        overlapped = _Overlapped()
        ok = _kernel32.LockFileEx(ctypes.c_void_p(handle), flags, 0, 1, 0, ctypes.byref(overlapped))
        if not ok:
            err = ctypes.get_last_error()
            if err in (_ERROR_LOCK_VIOLATION, _ERROR_IO_PENDING):
                raise BlockingIOError("File is locked by another process.")
            raise ctypes.WinError(err)
        return True
    return False


def unlock_file(file_or_fd: Any) -> None:
    """Release an advisory lock previously acquired with lock_file()."""
    if fcntl is not None:
        fcntl.flock(file_or_fd, fcntl.LOCK_UN)
        return
    if os.name == "nt":
        handle = msvcrt.get_osfhandle(_fd_of(file_or_fd))
        overlapped = _Overlapped()
        _kernel32.UnlockFileEx(ctypes.c_void_p(handle), 0, 1, 0, ctypes.byref(overlapped))
