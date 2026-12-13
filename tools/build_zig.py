#!/usr/bin/env python3
"""Builds Scrolls on Windows with the Zig toolchain (clang + MinGW-w64 headers), no CMake, no Visual Studio.
Needs Python 3 and the ziglang package (pip install ziglang) once; nothing else.

  python tools/build_zig.py            -> dist/Scrolls.exe (and the offline import check)
  python tools/build_zig.py tests      -> build/zig/scrolls_tests.exe, then runs it
  python tools/build_zig.py all        -> both
Objects are cached in build/zig/obj and rebuilt only when a source or one of its headers changes."""
import concurrent.futures as cf
import os, pathlib, shutil, subprocess, sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "build" / "zig"
OBJ = OUT / "obj"
ZIG = [sys.executable, "-m", "ziglang"]
TARGET = ["-target", "x86_64-windows-gnu"]
DEFS = ["-DUNICODE", "-D_UNICODE", "-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX", "-D_WIN32_WINNT=0x0a00", "-DWINVER=0x0a00"]
INC = ["-I" + str(ROOT / "src")] + ["-idirafter" + str(ROOT / p) for p in ("third_party/miniz", "third_party/pugixml", "third_party/md4c",
                                      "third_party/hunspell", "third_party/sqlite3mc")] + ["-I" + str(OUT / "assets")]
SQLITE = ["-DSQLITE_THREADSAFE=2", "-DSQLITE_DQS=0", "-DSQLITE_DEFAULT_FOREIGN_KEYS=1", "-DSQLITE_OMIT_LOAD_EXTENSION",
          "-DSQLITE_OMIT_DEPRECATED", "-DSQLITE_OMIT_SHARED_CACHE", "-DSQLITE_ENABLE_FTS5", "-DSQLITE_TEMP_STORE=3",
          "-DSQLITE_DEFAULT_MEMSTATUS=0", "-DSQLITE_LIKE_DOESNT_MATCH_BLOBS", "-DSQLITE_DEFAULT_WAL_SYNCHRONOUS=2"]
COMMON = TARGET + ["-O2", "-municode", "-DHUNSPELL_STATIC", "-DPUGIXML_NO_EXCEPTIONS"] + DEFS + INC
CXX = ["-std=c++20"]
STRICT = ["-fno-exceptions", "-fno-rtti"]
WARN = ["-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-missing-field-initializers", "-Wno-unknown-pragmas",
        "-Wno-cast-function-type-mismatch", "-Wno-unused-private-field", "-Wno-c99-designator", "-Wno-character-conversion", "-Wno-missing-braces", "-Wno-unused-const-variable", "-Wno-nullability-completeness"]
QUIET = ["-w"]
LIBS = ["d2d1", "dwrite", "d3d11", "dxgi", "dwmapi", "uxtheme", "shcore", "imm32", "ole32", "oleaut32", "shell32",
        "shlwapi", "comdlg32", "windowscodecs", "user32", "gdi32", "uuid", "prntvpt", "advapi32", "propsys"]


def rel(p):
    return str(pathlib.Path(p).relative_to(ROOT)).replace("\\", "/")


def sources():
    g = lambda pat: sorted(ROOT.glob(pat))
    units = []   # (source, flags)
    for f in ("third_party/miniz/miniz.c", "third_party/md4c/md4c.c"):
        units.append((ROOT / f, ["-std=c11"] + QUIET))
    units.append((ROOT / "third_party/pugixml/pugixml.cpp", CXX + STRICT + QUIET))
    for f in g("third_party/hunspell/*.cxx"):
        units.append((f, CXX + QUIET))
    core = [f for d in ("src/core", "src/doc", "src/formats") for f in g(d + "/*.cpp")]
    for f in core:
        units.append((f, CXX + STRICT + WARN))
    return units, core


def app_sources():
    g = lambda pat: sorted(ROOT.glob(pat))
    units = [(ROOT / "third_party/sqlite3mc/sqlite3mc_amalgamation.c", ["-std=c11"] + SQLITE + QUIET)]
    for d in ("src/storage", "src/services", "src/ui", "src/app", "src/editor"):
        for f in g(d + "/*.cpp"):
            units.append((f, CXX + STRICT + WARN))
    return units


def obj_of(src):
    return OBJ / (rel(src).replace("/", "_") + ".o")


def stale(src, obj):
    if not obj.exists():
        return True
    t = obj.stat().st_mtime
    dep = obj.with_suffix(".d")
    if not dep.exists():
        return True
    text = dep.read_text(encoding="utf-8", errors="replace").replace("\\\n", " ")
    files = text.split(":", 1)[1].split() if ":" in text else []
    for f in files:
        f = f.replace("\\ ", " ")
        try:
            if os.path.getmtime(f) > t:
                return True
        except OSError:
            return True
    return False


def compile_one(unit):
    src, flags = unit
    obj = obj_of(src)
    if not stale(src, obj):
        return src, True, ""
    cmd = ZIG + ["c++" if src.suffix in (".cpp", ".cxx") else "cc"] + COMMON + flags + \
        ["-MMD", "-MF", str(obj.with_suffix(".d")), "-c", str(src), "-o", str(obj)]
    p = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    return src, p.returncode == 0, (p.stdout + p.stderr).strip()


def compile_all(units):
    OBJ.mkdir(parents=True, exist_ok=True)
    ok = True
    with cf.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        for src, good, out in ex.map(compile_one, units):
            if out:
                print(f"--- {rel(src)}\n{out}")
            if not good:
                ok = False
                print(f"FAILED: {rel(src)}")
    return ok


def run(cmd, **kw):
    p = subprocess.run(cmd, **kw)
    return p.returncode == 0


def build_app(base_units):
    py = sys.executable
    run([py, str(ROOT / "tools/gen_strings.py")], stdout=subprocess.DEVNULL)
    if not run([py, str(ROOT / "tools/gen_assets.py"), str(ROOT), str(OUT)]):
        print("gen_assets.py failed"); return False
    units = base_units + app_sources()
    if not compile_all(units):
        return False
    exe = OUT / "Scrolls.exe"
    objs = [str(obj_of(s)) for s, _ in units]
    # resources: Zig's rc compiler wants paths relative to the script's folder
    adir = OUT / "assets"
    rel = (adir / "assets.rc").read_text(encoding="utf-8").replace(adir.as_posix() + "/", "")
    (adir / "assets_rel.rc").write_text(rel, encoding="utf-8")
    resources = []
    for rc, cwd in ((ROOT / "src/resources/scrolls.rc", ROOT / "src/resources"), (adir / "assets_rel.rc", adir)):
        res = OUT / (rc.stem + ".res")
        if not res.exists() or res.stat().st_mtime < max(f.stat().st_mtime for f in cwd.iterdir() if f.is_file()):
            if not run(ZIG + ["rc", "/fo", str(res), rc.name], cwd=str(cwd)):
                print(f"resource compile FAILED: {rc.name}"); return False
        resources.append(str(res))
    cmd = ZIG + ["c++"] + TARGET + ["-municode", "-mwindows", "-Wl,--subsystem,windows", "-s"] + objs + resources + \
        ["-o", str(exe)] + ["-l" + l for l in LIBS]
    print("linking Scrolls.exe")
    if not run(cmd):
        return False
    # the same link once more with a .pdb of public symbols, never shipped: tools/crash_symbols.py turns the
    # "Scrolls.exe+0x..." lines of crash.log into function names with it
    syms = OUT / "Scrolls.syms.exe"
    run([str(syms) if c == str(exe) else c for c in cmd if c != "-s"] + ["-g"])
    chk = OUT / "check_imports.exe"
    if not chk.exists() or chk.stat().st_mtime < (ROOT / "tools/check_imports.cpp").stat().st_mtime:
        if not run(ZIG + ["c++"] + TARGET + ["-std=c++20", "-O2", str(ROOT / "tools/check_imports.cpp"), "-o", str(chk)]):
            return False
    if not run([str(chk), str(exe)]):
        print("offline import check FAILED"); return False
    dist = ROOT / "dist"
    dist.mkdir(exist_ok=True)
    target = dist / "Scrolls.exe"
    if target.exists():
        old = ROOT / "build" / "old"
        old.mkdir(parents=True, exist_ok=True)
        shutil.copy2(target, old / "Scrolls.last.exe")
        cur = ROOT / "build" / "syms" / "dist"
        if cur.exists():
            prev = ROOT / "build" / "syms" / "last"
            shutil.rmtree(prev, ignore_errors=True)
            shutil.copytree(cur, prev)
    try:
        shutil.copy2(exe, target)
    except PermissionError:
        print("dist/Scrolls.exe is in use (close Scrolls); the new build is in build/zig/Scrolls.exe"); return False
    if syms.exists() and syms.with_suffix(".pdb").exists():
        cur = ROOT / "build" / "syms" / "dist"   # the symbols of the exe now in dist/
        cur.mkdir(parents=True, exist_ok=True)
        shutil.copy2(syms, cur / syms.name)
        shutil.copy2(syms.with_suffix(".pdb"), cur / syms.with_suffix(".pdb").name)
    print(f"Done: dist/Scrolls.exe ({target.stat().st_size // 1024} KB)")
    return True


def build_tests(base_units, core):
    tflags = CXX + STRICT + ['-DSC_SOURCE_DIR="' + str(ROOT).replace("\\", "/") + '"', "-I" + str(ROOT / "tests")]
    tests = [(f, tflags) for f in [ROOT / "tests/main.cpp"] + sorted(ROOT.glob("tests/test_*.cpp"))]
    if not compile_all(base_units + tests):
        return False
    exe = OUT / "scrolls_tests.exe"
    objs = [str(obj_of(s)) for s, _ in base_units + tests]
    if not run(ZIG + ["c++"] + TARGET + ["-municode", "-Wl,--subsystem,console"] + objs + ["-o", str(exe)]):
        return False
    return run([str(exe)], cwd=str(OUT))


def main():
    what = sys.argv[1] if len(sys.argv) > 1 else "app"
    base, core = sources()
    ok = True
    if what in ("app", "all"):
        ok = build_app(base) and ok
    if what in ("tests", "all"):
        ok = build_tests(base, core) and ok
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
