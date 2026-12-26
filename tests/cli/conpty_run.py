"""Run a command under a pseudo-console (ConPTY) and print what it wrote.

usage: python conpty_run.py <command> [args...]

The child's standard output is a real console handle, so a program takes the
WriteConsoleW branch it would take in a window, without any window appearing
on the desktop. Scratch harness for checking tg_noforwards_patch's console
output; also imported by tests/cli_scenarios.py through run_conpty().

run_conpty(args, env=None) -> (collected bytes, child exit code). Both of the
child's output streams land on the pseudo-console, so they arrive merged.
env, when given, replaces the child environment (os.environ plus the keys
of the dict is the caller's job); NO_COLOR tests pass a full block.
"""

import ctypes
import msvcrt
import os
import subprocess
import sys
import threading
from ctypes import wintypes as w
from typing import Dict, List, Optional, Tuple

k = ctypes.WinDLL("kernel32", use_last_error=True)
PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE = 0x00020016
EXTENDED_STARTUPINFO_PRESENT = 0x00080000


class COORD(ctypes.Structure):
    _fields_ = [("X", w.SHORT), ("Y", w.SHORT)]


class STARTUPINFOW(ctypes.Structure):
    _fields_ = [("cb", w.DWORD), ("lpReserved", w.LPWSTR), ("lpDesktop", w.LPWSTR), ("lpTitle", w.LPWSTR),
                ("dwX", w.DWORD), ("dwY", w.DWORD), ("dwXSize", w.DWORD), ("dwYSize", w.DWORD),
                ("dwXCountChars", w.DWORD), ("dwYCountChars", w.DWORD), ("dwFillAttribute", w.DWORD),
                ("dwFlags", w.DWORD), ("wShowWindow", w.WORD), ("cbReserved2", w.WORD),
                ("lpReserved2", ctypes.POINTER(ctypes.c_byte)), ("hStdInput", w.HANDLE),
                ("hStdOutput", w.HANDLE), ("hStdError", w.HANDLE)]


class STARTUPINFOEXW(ctypes.Structure):
    _fields_ = [("StartupInfo", STARTUPINFOW), ("lpAttributeList", w.LPVOID)]


class PROCESS_INFORMATION(ctypes.Structure):
    _fields_ = [("hProcess", w.HANDLE), ("hThread", w.HANDLE), ("dwProcessId", w.DWORD),
                ("dwThreadId", w.DWORD)]


def _env_block(env: Dict[str, str]) -> ctypes.Array:
    text = "".join("%s=%s\0" % (key, value) for key, value in env.items()) + "\0"
    return ctypes.create_unicode_buffer(text)


def run_conpty(args: List[str], env: Optional[Dict[str, str]] = None,
               timeout: float = 120) -> Tuple[bytes, int]:
    in_read, in_write = os.pipe()
    out_read, out_write = os.pipe()

    conpty = w.HANDLE()
    k.CreatePseudoConsole.argtypes = [COORD, w.HANDLE, w.HANDLE, w.DWORD, ctypes.POINTER(w.HANDLE)]
    if k.CreatePseudoConsole(COORD(160, 50), msvcrt.get_osfhandle(in_read),
                             msvcrt.get_osfhandle(out_write), 0, ctypes.byref(conpty)):
        raise OSError("CreatePseudoConsole failed")
    os.close(in_read)                        # the child holds its own copies now
    os.close(out_write)

    k.InitializeProcThreadAttributeList.argtypes = [w.LPVOID, w.DWORD, w.DWORD, ctypes.POINTER(ctypes.c_size_t)]
    size = ctypes.c_size_t()
    k.InitializeProcThreadAttributeList(None, 1, 0, ctypes.byref(size))
    attributes = ctypes.create_string_buffer(size.value)
    k.UpdateProcThreadAttribute.argtypes = [w.LPVOID, w.DWORD, ctypes.c_size_t, w.LPVOID,
                                            ctypes.c_size_t, w.LPVOID, w.LPVOID]
    k.InitializeProcThreadAttributeList(attributes, 1, 0, ctypes.byref(size))
    k.UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, conpty,
                                ctypes.sizeof(conpty), None, None)

    info = STARTUPINFOEXW()
    info.StartupInfo.cb = ctypes.sizeof(info)
    info.lpAttributeList = ctypes.cast(attributes, w.LPVOID)
    # STARTF_USESTDHANDLES with the std handles left NULL stops the child from
    # inheriting this process's (possibly redirected) handles and wires them to
    # the pseudoconsole instead; without it the child's output bypasses ConPTY.
    info.StartupInfo.dwFlags |= 0x100  # STARTF_USESTDHANDLES
    process = PROCESS_INFORMATION()
    command = ctypes.create_unicode_buffer(subprocess.list2cmdline(args))
    block = _env_block(env) if env is not None else None
    flags = EXTENDED_STARTUPINFO_PRESENT
    if block is not None:
        flags |= 0x400  # CREATE_UNICODE_ENVIRONMENT: the block is wchar_t
    ok = k.CreateProcessW(None, command, None, None, False, flags,
                          block, None, ctypes.byref(info), ctypes.byref(process))
    if not ok:
        raise OSError("CreateProcessW failed: error %d" % ctypes.get_last_error())

    collected = bytearray()
    finished = threading.Event()

    def pump() -> None:
        while True:
            chunk = os.read(out_read, 65536)
            if not chunk:
                break
            collected.extend(chunk)
        finished.set()

    threading.Thread(target=pump, daemon=True).start()
    # wait for the child, then close the pseudoconsole (which flushes and closes
    # its output end), then drain: waiting for EOF first would deadlock because
    # EOF only arrives once the pseudoconsole is closed.
    k.WaitForSingleObject(process.hProcess, int(timeout * 1000))
    code = w.DWORD()
    k.GetExitCodeProcess(process.hProcess, ctypes.byref(code))
    k.ClosePseudoConsole(conpty)
    finished.wait(10)
    k.CloseHandle(process.hProcess)
    k.CloseHandle(process.hThread)
    os.close(in_write)
    os.close(out_read)
    return bytes(collected), code.value


def main() -> int:
    collected, code = run_conpty(sys.argv[1:])
    sys.stdout.buffer.write(collected)
    print("\n[child exit code %d, %d bytes from the pseudo-console]" % (code, len(collected)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
