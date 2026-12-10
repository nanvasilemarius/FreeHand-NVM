"""User-operated PTYs (POSIX openpty + native Windows ConPTY via stdlib ctypes).

Integrated terminals never send commands or output to the agent.
"""
from __future__ import annotations

import codecs
import os
import select
import shutil
import signal
import struct
import subprocess
import sys
import threading
import time
import uuid
from pathlib import Path
from typing import Any

_OUTPUT_CAP = 1_000_000


def _pick_windows_shell() -> str:
    env_shell = os.environ.get("FREEHAND_TERMINAL_SHELL")
    if env_shell and os.path.isfile(env_shell):
        return env_shell
    for candidate in ("pwsh.exe", "powershell.exe", "cmd.exe"):
        found = shutil.which(candidate)
        if found:
            return found
    return os.environ.get("COMSPEC") or "cmd.exe"


def _pack_coord(rows: int, cols: int) -> int:
    r = max(2, min(rows, 200))
    c = max(10, min(cols, 500))
    return ((r & 0xFFFF) << 16) | (c & 0xFFFF)


class _WinConPty:
    """Native Windows ConPTY process backed by kernel32 CreatePseudoConsole + dedicated reader thread."""

    def __init__(self, cwd: Path, rows: int = 30, cols: int = 100) -> None:
        import ctypes
        from ctypes import wintypes

        self._ctypes = ctypes
        self._k32 = ctypes.WinDLL("kernel32", use_last_error=True)
        k32 = self._k32
        self._closed = False
        self._exit_code: int | None = None
        self._hpc = ctypes.c_void_p(0)
        self._h_in_write = ctypes.c_void_p(0)
        self._h_out_read = ctypes.c_void_p(0)
        self._h_process = ctypes.c_void_p(0)
        self._h_thread = ctypes.c_void_p(0)
        self._attr_buf: Any = None
        self._attr_initialized = False

        if not hasattr(k32, "CreatePseudoConsole"):
            raise OSError("CreatePseudoConsole is unavailable on this Windows version.")

        class _StartupInfoW(ctypes.Structure):
            _fields_ = [
                ("cb", wintypes.DWORD), ("lpReserved", wintypes.LPWSTR), ("lpDesktop", wintypes.LPWSTR),
                ("lpTitle", wintypes.LPWSTR), ("dwX", wintypes.DWORD), ("dwY", wintypes.DWORD),
                ("dwXSize", wintypes.DWORD), ("dwYSize", wintypes.DWORD), ("dwXCountChars", wintypes.DWORD),
                ("dwYCountChars", wintypes.DWORD), ("dwFillAttribute", wintypes.DWORD),
                ("dwFlags", wintypes.DWORD), ("wShowWindow", wintypes.WORD), ("cbReserved2", wintypes.WORD),
                ("lpReserved2", ctypes.POINTER(ctypes.c_byte)), ("hStdInput", ctypes.c_void_p),
                ("hStdOutput", ctypes.c_void_p), ("hStdError", ctypes.c_void_p),
            ]

        class _StartupInfoExW(ctypes.Structure):
            _fields_ = [("StartupInfo", _StartupInfoW), ("lpAttributeList", ctypes.c_void_p)]

        class _ProcessInformation(ctypes.Structure):
            _fields_ = [
                ("hProcess", ctypes.c_void_p), ("hThread", ctypes.c_void_p),
                ("dwProcessId", wintypes.DWORD), ("dwThreadId", wintypes.DWORD),
            ]

        k32.CreatePipe.argtypes = [ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(ctypes.c_void_p),
                                   ctypes.c_void_p, wintypes.DWORD]
        k32.CreatePipe.restype = wintypes.BOOL
        k32.CreatePseudoConsole.argtypes = [wintypes.DWORD, ctypes.c_void_p, ctypes.c_void_p,
                                            wintypes.DWORD, ctypes.POINTER(ctypes.c_void_p)]
        k32.CreatePseudoConsole.restype = ctypes.c_long
        k32.ResizePseudoConsole.argtypes = [ctypes.c_void_p, wintypes.DWORD]
        k32.ResizePseudoConsole.restype = ctypes.c_long
        k32.ClosePseudoConsole.argtypes = [ctypes.c_void_p]
        k32.ClosePseudoConsole.restype = None
        k32.InitializeProcThreadAttributeList.argtypes = [ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD,
                                                          ctypes.POINTER(ctypes.c_size_t)]
        k32.InitializeProcThreadAttributeList.restype = wintypes.BOOL
        k32.UpdateProcThreadAttribute.argtypes = [ctypes.c_void_p, wintypes.DWORD, ctypes.c_size_t,
                                                  ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p]
        k32.UpdateProcThreadAttribute.restype = wintypes.BOOL
        k32.DeleteProcThreadAttributeList.argtypes = [ctypes.c_void_p]
        k32.DeleteProcThreadAttributeList.restype = None
        k32.CreateProcessW.argtypes = [wintypes.LPCWSTR, wintypes.LPWSTR, ctypes.c_void_p, ctypes.c_void_p,
                                       wintypes.BOOL, wintypes.DWORD, ctypes.c_void_p, wintypes.LPCWSTR,
                                       ctypes.c_void_p, ctypes.POINTER(_ProcessInformation)]
        k32.CreateProcessW.restype = wintypes.BOOL
        k32.ReadFile.argtypes = [ctypes.c_void_p, ctypes.c_void_p, wintypes.DWORD,
                                 ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p]
        k32.ReadFile.restype = wintypes.BOOL
        k32.WriteFile.argtypes = [ctypes.c_void_p, ctypes.c_void_p, wintypes.DWORD,
                                  ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p]
        k32.WriteFile.restype = wintypes.BOOL
        k32.GetExitCodeProcess.argtypes = [ctypes.c_void_p, ctypes.POINTER(wintypes.DWORD)]
        k32.GetExitCodeProcess.restype = wintypes.BOOL
        k32.WaitForSingleObject.argtypes = [ctypes.c_void_p, wintypes.DWORD]
        k32.WaitForSingleObject.restype = wintypes.DWORD
        k32.TerminateProcess.argtypes = [ctypes.c_void_p, wintypes.UINT]
        k32.TerminateProcess.restype = wintypes.BOOL
        k32.CloseHandle.argtypes = [ctypes.c_void_p]
        k32.CloseHandle.restype = wintypes.BOOL

        h_in_read = ctypes.c_void_p(0)
        h_out_write = ctypes.c_void_p(0)
        try:
            if not k32.CreatePipe(ctypes.byref(h_in_read), ctypes.byref(self._h_in_write), None, 0):
                raise ctypes.WinError(ctypes.get_last_error())
            if not k32.CreatePipe(ctypes.byref(self._h_out_read), ctypes.byref(h_out_write), None, 0):
                raise ctypes.WinError(ctypes.get_last_error())
            hr = k32.CreatePseudoConsole(_pack_coord(rows, cols), h_in_read, h_out_write, 0, ctypes.byref(self._hpc))
            if hr != 0:
                raise OSError(f"CreatePseudoConsole failed with HRESULT 0x{hr & 0xFFFFFFFF:08X}")
            k32.CloseHandle(h_in_read)
            h_in_read = ctypes.c_void_p(0)
            k32.CloseHandle(h_out_write)
            h_out_write = ctypes.c_void_p(0)

            attr_size = ctypes.c_size_t(0)
            k32.InitializeProcThreadAttributeList(None, 1, 0, ctypes.byref(attr_size))
            self._attr_buf = ctypes.create_string_buffer(attr_size.value)
            if not k32.InitializeProcThreadAttributeList(self._attr_buf, 1, 0, ctypes.byref(attr_size)):
                raise ctypes.WinError(ctypes.get_last_error())
            self._attr_initialized = True
            proc_attr_pc = 0x00020016
            if not k32.UpdateProcThreadAttribute(self._attr_buf, 0, proc_attr_pc, self._hpc,
                                                 ctypes.sizeof(ctypes.c_void_p), None, None):
                raise ctypes.WinError(ctypes.get_last_error())

            si_ex = _StartupInfoExW()
            si_ex.StartupInfo.cb = ctypes.sizeof(_StartupInfoExW)
            # Clear inherited stdio handles when parent stdio is redirected so child binds solely to ConPTY.
            si_ex.StartupInfo.dwFlags = 0x00000100  # STARTF_USESTDHANDLES
            si_ex.lpAttributeList = ctypes.cast(self._attr_buf, ctypes.c_void_p)
            pi = _ProcessInformation()
            shell = _pick_windows_shell()
            cmdline = ctypes.create_unicode_buffer(f'"{shell}"')
            extended_flag = 0x00080000
            if not k32.CreateProcessW(None, cmdline, None, None, False, extended_flag, None, str(cwd),
                                      ctypes.byref(si_ex), ctypes.byref(pi)):
                raise ctypes.WinError(ctypes.get_last_error())
            self._h_process = ctypes.c_void_p(pi.hProcess)
            self._h_thread = ctypes.c_void_p(pi.hThread)
        except BaseException:
            if h_in_read.value:
                k32.CloseHandle(h_in_read)
            if h_out_write.value:
                k32.CloseHandle(h_out_write)
            self.close()
            raise

    def read_chunk(self) -> bytes:
        if not self._h_out_read.value:
            return b""
        buf = self._ctypes.create_string_buffer(16384)
        nread = self._ctypes.c_ulong(0)
        ok = self._k32.ReadFile(self._h_out_read, buf, 16384, self._ctypes.byref(nread), None)
        if not ok or nread.value == 0:
            return b""
        return buf.raw[:nread.value]

    def write_bytes(self, data: bytes) -> None:
        if not self._h_in_write.value or self.poll() is not None:
            raise ValueError("This terminal has closed.")
        written = self._ctypes.c_ulong(0)
        mv = memoryview(data)
        pos = 0
        while pos < len(data):
            chunk = bytes(mv[pos:])
            ok = self._k32.WriteFile(self._h_in_write, chunk, len(chunk), self._ctypes.byref(written), None)
            if not ok or written.value == 0:
                raise ValueError("This terminal has closed.")
            pos += written.value

    def resize(self, rows: int, cols: int) -> None:
        if self._hpc.value and self.poll() is None:
            self._k32.ResizePseudoConsole(self._hpc, _pack_coord(rows, cols))

    def poll(self) -> int | None:
        if self._exit_code is not None:
            return self._exit_code
        if not self._h_process.value:
            return 0
        code = self._ctypes.c_ulong(0)
        if not self._k32.GetExitCodeProcess(self._h_process, self._ctypes.byref(code)):
            return 0
        if code.value == 259:  # STILL_ACTIVE
            return None
        self._exit_code = int(code.value)
        return self._exit_code

    def wait(self, timeout_ms: int = 2000) -> int:
        if self._h_process.value:
            self._k32.WaitForSingleObject(self._h_process, timeout_ms)
        return self.poll() or 0

    def close(self) -> None:
        if self._closed:
            return
        self._closed = True
        k32 = self._k32
        if self._h_process.value and self.poll() is None:
            k32.TerminateProcess(self._h_process, 1)
            k32.WaitForSingleObject(self._h_process, 1500)
        if self._hpc.value:
            k32.ClosePseudoConsole(self._hpc)
            self._hpc = self._ctypes.c_void_p(0)
        for attr in ("_h_in_write", "_h_out_read", "_h_thread", "_h_process"):
            handle = getattr(self, attr)
            if handle and handle.value:
                k32.CloseHandle(handle)
                setattr(self, attr, self._ctypes.c_void_p(0))
        if self._attr_initialized and self._attr_buf is not None:
            k32.DeleteProcThreadAttributeList(self._attr_buf)
            self._attr_initialized = False


class Terminal:
    def __init__(self, cwd: Path, owner: str) -> None:
        self.id, self.owner, self.cwd, self.name = uuid.uuid4().hex, owner, str(cwd), ""
        self.lock = threading.Lock()
        self.output, self.offset = "", 0
        self.started = time.time()
        self._win_pty: _WinConPty | None = None
        self.fd: int = -1
        self.process: Any = None

        if os.name == "nt":
            try:
                self._win_pty = _WinConPty(cwd, rows=30, cols=100)
                threading.Thread(target=self._read_win_pty, daemon=True, name="freehand-terminal").start()
                return
            except OSError:
                # Fallback to pipe-backed shell when ConPTY is unavailable on legacy Windows hosts.
                shell = _pick_windows_shell()
                flags = getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0) | getattr(subprocess, "CREATE_NO_WINDOW", 0)
                self.process = subprocess.Popen(
                    [shell], cwd=cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT, creationflags=flags,
                )
                threading.Thread(target=self._read_pipe, daemon=True, name="freehand-terminal").start()
                return

        import fcntl
        import termios
        self.fd, secondary = os.openpty()
        try:
            os.set_blocking(self.fd, False)
            fcntl.ioctl(secondary, termios.TIOCSWINSZ, struct.pack("HHHH", 30, 100, 0, 0))
            shell = os.environ.get("SHELL") or "/bin/bash"
            env = {**os.environ, "TERM": "xterm-256color", "COLORTERM": "truecolor"}
            command = ([sys.executable, "__terminal__", shell] if getattr(sys, "frozen", False)
                       else [sys.executable, "-m", "freehand.terminal_child", shell])
            self.process = subprocess.Popen(command, cwd=cwd, stdin=secondary, stdout=secondary, stderr=secondary,
                                            start_new_session=True, env=env)
        except BaseException:
            os.close(self.fd)
            raise
        finally:
            os.close(secondary)
        threading.Thread(target=self._read, daemon=True, name="freehand-terminal").start()

    def _append_output(self, text: str) -> None:
        if not text:
            return
        with self.lock:
            self.output += text
            cut = max(0, len(self.output) - _OUTPUT_CAP)
            if cut:
                self.output = self.output[cut:]
                self.offset += cut

    def _read_win_pty(self) -> None:
        decoder = codecs.getincrementaldecoder("utf-8")("replace")
        pty = self._win_pty
        if pty is None:
            return
        try:
            while True:
                data = pty.read_chunk()
                if not data:
                    break
                self._append_output(decoder.decode(data))
        except OSError:
            pass
        finally:
            pty.wait(2000)

    def _read_pipe(self) -> None:
        decoder = codecs.getincrementaldecoder("utf-8")("replace")
        stdout = self.process.stdout if self.process else None
        if stdout is None:
            return
        try:
            while True:
                data = stdout.read(4096)
                if not data:
                    break
                self._append_output(decoder.decode(data))
        except OSError:
            pass
        finally:
            if self.process:
                self.process.wait()

    def _read(self) -> None:
        decoder = codecs.getincrementaldecoder("utf-8")("replace")
        try:
            while True:
                select.select([self.fd], [], [])
                try:
                    data = os.read(self.fd, 16384)
                except BlockingIOError:
                    continue
                if not data:
                    break
                self._append_output(decoder.decode(data))
        except OSError:
            pass
        finally:
            self.process.wait()
            os.close(self.fd)

    def _exit_code(self) -> int | None:
        if self._win_pty is not None:
            return self._win_pty.poll()
        return self.process.poll() if self.process is not None else 0

    def read(self, after: int = 0) -> dict[str, Any]:
        with self.lock:
            return {"id": self.id, "cwd": self.cwd, "owner": self.owner, "started": self.started, "name": self.name,
                    "output": self.output[max(0, after - self.offset):], "reset": after < self.offset,
                    "cursor": self.offset + len(self.output), "exit": self._exit_code()}

    def write(self, text: str) -> None:
        if self._exit_code() is not None:
            raise ValueError("This terminal has exited. Start a new terminal.")
        data = text.encode()
        if len(data) > 65536:
            raise ValueError("Terminal input is limited to 64 KB.")
        if self._win_pty is not None:
            self._win_pty.write_bytes(data)
            return
        if os.name == "nt":
            try:
                assert self.process.stdin is not None
                self.process.stdin.write(data)
                self.process.stdin.flush()
            except OSError:
                raise ValueError("This terminal has closed.") from None
            return
        deadline = time.monotonic() + 2
        while data:
            if time.monotonic() >= deadline:
                raise ValueError("Terminal input is blocked; only part of the paste may have been accepted.")
            try:
                data = data[os.write(self.fd, data):]
            except BlockingIOError:
                select.select([], [self.fd], [], 0.1)
            except OSError:
                raise ValueError("This terminal has closed.") from None

    def resize(self, rows: int, cols: int) -> None:
        if self._win_pty is not None:
            self._win_pty.resize(rows, cols)
            return
        if os.name == "nt":
            return
        import fcntl
        import termios
        if self.process.poll() is None:
            fcntl.ioctl(self.fd, termios.TIOCSWINSZ,
                        struct.pack("HHHH", max(2, min(rows, 200)), max(10, min(cols, 500)), 0, 0))
            os.killpg(self.process.pid, signal.SIGWINCH)

    def close(self) -> None:
        if self._win_pty is not None:
            self._win_pty.close()
            return
        if self.process is None or self.process.poll() is not None:
            return
        if os.name == "nt":
            try:
                self.process.terminate()
                self.process.wait(timeout=2)
            except (OSError, subprocess.TimeoutExpired):
                self.process.kill()
                self.process.wait(timeout=2)
            return
        try:
            os.killpg(self.process.pid, signal.SIGHUP)
            self.process.wait(timeout=2)
        except subprocess.TimeoutExpired:
            os.killpg(self.process.pid, signal.SIGKILL)
            self.process.wait(timeout=2)
        except ProcessLookupError:
            pass
