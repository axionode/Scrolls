"""Turns the "Scrolls.exe+0x..." lines of crash.log into function names.

Usage: python tools/crash_symbols.py [crash.log] [symbols folder]
Defaults: dist/Scrolls Data/logs/crash.log and build/syms/dist (tools/build_zig.py writes Scrolls.syms.exe and its .pdb
there for every build that goes to dist/; build/syms/last holds the build before it). Symbols fit only the build that
crashed. Uses dbghelp.dll from Windows through ctypes, nothing to install.
"""
import ctypes
import ctypes.wintypes as wt
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
BASE = 0x10000000


class SYMBOL_INFOW(ctypes.Structure):
    _fields_ = [("SizeOfStruct", wt.ULONG), ("TypeIndex", wt.ULONG), ("Reserved", ctypes.c_ulonglong * 2),
                ("Index", wt.ULONG), ("Size", wt.ULONG), ("ModBase", ctypes.c_ulonglong), ("Flags", wt.ULONG),
                ("Value", ctypes.c_ulonglong), ("Address", ctypes.c_ulonglong), ("Register", wt.ULONG),
                ("Scope", wt.ULONG), ("Tag", wt.ULONG), ("NameLen", wt.ULONG), ("MaxNameLen", wt.ULONG),
                ("Name", wt.WCHAR * 1024)]


def main():
    log = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "dist/Scrolls Data/logs/crash.log"
    folder = pathlib.Path(sys.argv[2]) if len(sys.argv) > 2 else ROOT / "build/syms/dist"
    exe = folder / "Scrolls.syms.exe"
    if not exe.exists():
        sys.exit(f"no {exe}: build with tools/build_zig.py first")
    dh = ctypes.WinDLL("dbghelp.dll")
    proc = ctypes.c_void_p(0x5C5C)   # any unique handle value works for offline lookups
    dh.SymSetOptions(0x2)             # undecorated names
    if not dh.SymInitializeW(proc, ctypes.c_wchar_p(str(folder)), False):
        sys.exit("SymInitialize failed")
    dh.SymLoadModuleExW.restype = ctypes.c_ulonglong
    dh.SymLoadModuleExW.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_wchar_p,
                                    ctypes.c_ulonglong, wt.DWORD, ctypes.c_void_p, wt.DWORD]
    if not dh.SymLoadModuleExW(proc, None, str(exe), None, BASE, 0, None, 0):
        sys.exit("SymLoadModuleEx failed")
    dh.SymFromAddrW.argtypes = [ctypes.c_void_p, ctypes.c_ulonglong, ctypes.POINTER(ctypes.c_ulonglong), ctypes.POINTER(SYMBOL_INFOW)]
    for line in log.read_text(encoding="utf-8", errors="replace").splitlines():
        m = re.search(r"Scrolls\.exe\+0x([0-9a-fA-F]+)", line)
        if not m:
            print(line)
            continue
        info = SYMBOL_INFOW()
        info.SizeOfStruct = 88   # sizeof(SYMBOL_INFOW) in the Windows headers
        info.MaxNameLen = 1024
        disp = ctypes.c_ulonglong(0)
        if dh.SymFromAddrW(proc, BASE + int(m.group(1), 16), ctypes.byref(disp), ctypes.byref(info)):
            print(f"{line}   {info.Name}+0x{disp.value:x}")
        else:
            print(f"{line}   ?")
    dh.SymCleanup(proc)


if __name__ == "__main__":
    main()
