#!/usr/bin/env python3
"""check_keg_paths.py <tree> --prefix <install prefix> [--allow FILE] [--report FILE]

Release gate: every path the keg carries must point inside the keg, at something that
exists, or at the system. <tree> is the keg's files (the packaged install/ dir, or the
installed Cellar keg); <prefix> is where the formula puts them
(/opt/homebrew/opt/ros2-<distro>), so a reference to <prefix>/x is checked as <tree>/x.

Checks, over EVERY regular file (text and Mach-O alike):
  runner   /Users/runner/...              build machine's checkout, build or install dir
  tmp      /private/tmp, /private/var/folders, /tmp/buildd   build sandboxes (a plain
           /tmp/<name> is a runtime default the program really uses, not a leak)
  cellar   /opt/homebrew/Cellar/...       versioned keg paths; stale after any upgrade
  sdk      a VERSIONED SDK (MacOSX26.sdk) or /Applications/Xcode*   machine-specific
  python   a Python other than the keg's own (--python)
  kegref   <prefix>/... that does not exist in the keg (text files only)
A hit inside a binary (compiled-in string, static archive) is reported as <category>-bin:
a config is wrong if it names the build machine; a compiled-in string is only wrong if the
program looks it up, and bundled Homebrew bottles carry their own build records there.
A hit in a thin Mach-O's debug information -- the symbol table's string table or a __DWARF
section -- is not reported at all: see debug_ranges(). That is where the linker's debug map
keeps each .o's absolute path, nothing resolves a path from there, and `strip -S` removes
it; it was 21 of the 36 findings on kilted 46119747309 and recurs in every C++ package.
and for Mach-O load commands:
  load     absolute load path outside the keg, the system and the keg's Python
  rpath    @rpath/@loader_path/@executable_path load that resolves to nothing in the keg
  mixed    vendor/opt/<f>/... linked to a bundled file the manifest records as ANOTHER
           formula's (same name, different library: boost-1.89 vs boost, qt@5 vs Qt6)

An earlier gate asked "does this path exist on this machine?", which the CI runner
answered yes for python.org 3.12 and Homebrew simdjson, so jazzy 26.11.16.7 shipped
both. Nothing here consults the host filesystem except /usr/lib and /System.

--allow: lines "<category> <fnmatch glob on the keg-relative file> # reason". A finding is
allowed only when both match, so every exception is per category, per file and visible.
Exit 1 if any finding is not allowed.
"""
import argparse, collections, fnmatch, mmap, os, re, subprocess, sys

ap = argparse.ArgumentParser()
ap.add_argument("tree")
ap.add_argument("--prefix", required=True)
ap.add_argument("--allow")
ap.add_argument("--report")
ap.add_argument("--python", default=os.environ.get("PYTHON_VERSION", "3.11"), metavar="X.Y",
                help="the one Python this keg runs on: Homebrew's python@X.Y (default: the "
                     "distro's PYTHON_VERSION). Any other Python, and any python.org framework, "
                     "is reported. 'brew:X.Y' is accepted too.")
a = ap.parse_args()
py_ver = a.python.split(":", 1)[1] if a.python.startswith("brew:") else a.python
if not re.fullmatch(r"3\.\d+", py_ver):
    ap.error("--python must be X.Y (Homebrew python@X.Y)")
tree = os.path.realpath(a.tree)
prefix = a.prefix.rstrip("/")

MAGIC = {b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe"}
END = rb"[^\s\"'`;:,()<>\[\]{}|\\\x00-\x1f\x7f-\xff]*"
_fw, _v = rb"/Library/Frameworks/Python\.framework/Versions/", re.escape(py_ver).encode()
# Homebrew Python only: any python.org framework path, or another python@X, is a leak.
python_re = re.compile(_fw + rb"\d+\.\d+|/opt/homebrew/opt/python@(?!" + _v + rb"\b)3\.\d+" + END)
PY_DIR = f"/opt/homebrew/opt/python@{py_ver}/"
PATTERNS = {
    "runner": re.compile(rb"/Users/runner/" + END),
    "tmp": re.compile(rb"(?:/private/tmp/|/private/var/folders/|/tmp/buildd/)" + END),
    "cellar": re.compile(rb"/opt/homebrew/Cellar/" + END),
    "sdk": re.compile(rb"(?:/[\w./-]*/SDKs/MacOSX\d[\d.]*\.sdk|/Applications/Xcode[\w.-]*\.app)" + END),
    "python": python_re,
    "kegref": re.compile(re.escape(prefix.encode()) + rb"(?:/" + END + rb")?"),
}

allow = []
if a.allow:
    for line in open(a.allow):
        line = line.split("#", 1)[0].split()
        if len(line) >= 2:
            allow.append((line[0], line[1]))
def allowed(cat, rel):
    return any(c == cat and fnmatch.fnmatch(rel, g) for c, g in allow)

def in_keg(p):
    """True/False for a <prefix> path, None for anything else."""
    if p != prefix and not p.startswith(prefix + "/"):
        return None
    t = tree + p[len(prefix):]
    if os.path.lexists(t):
        return True
    # a prefix the consumer completes (gz's cmdfuel9 -> cmdfuel9.rb, lib/libfoo -> .dylib)
    d, b = os.path.split(t)
    return bool(b) and os.path.isdir(d) and any(n.startswith(b) for n in os.listdir(d))

findings = collections.defaultdict(lambda: collections.defaultdict(set))  # cat -> value -> files
def add(cat, value, rel):
    if not allowed(cat, rel):
        findings[cat][value].add(rel)

THIN = b"\xcf\xfa\xed\xfe"
_dbg_cache = {}
def debug_ranges(f):
    """Byte ranges of a thin Mach-O that hold debug information and nothing else: the
    symbol table's string table, and any __DWARF section.

    Without a dSYM the DWARF stays in the .o files and the linker records each one's
    ABSOLUTE path in the debug map, as an OSO stab whose name lives in that string
    table -- 53 of them in libsick_scan_xd_shared_lib.dylib, which is every
    /Users/runner path that file still carries. -ffile-prefix-map is a compiler flag
    and cannot reach them; only the linker (-oso_prefix) or `strip -S` can, and both
    mean relinking or stripping a tree that has already passed its load test.

    Nothing resolves a path out of either region: dyld reads neither, and `strip -S`
    deletes both without changing what the binary does. So a hit here is build
    provenance by construction, not a lookup -- which is the distinction the <cat>-bin
    categories were introduced to make, now drawn mechanically instead of per file.

    Thin only. A fat binary's section offsets are slice-relative, so the arithmetic
    below would mask the wrong bytes; those keep the old, stricter treatment.
    """
    if f in _dbg_cache:
        return _dbg_cache[f]
    out = subprocess.run(["otool", "-l", f], capture_output=True, text=True).stdout
    rng, cur = [], {}
    for line in out.splitlines():
        s = line.strip()
        for k in ("segname", "size", "offset", "stroff", "strsize"):
            if s.startswith(k + " "):
                cur[k] = s.split(None, 1)[1].strip()
        try:
            if s.startswith("strsize "):                     # LC_SYMTAB string table
                rng.append((int(cur["stroff"]), int(cur["strsize"])))
            elif s.startswith("offset ") and cur.get("segname") == "__DWARF":
                rng.append((int(cur["offset"]), int(cur["size"], 16)))
        except (KeyError, ValueError):
            continue
    _dbg_cache[f] = rng
    return rng

machos, n_files = [], 0
for root, dirs, names in os.walk(tree):
    for n in names:
        f = os.path.join(root, n)
        if os.path.islink(f) or not os.path.isfile(f):
            continue
        n_files += 1
        rel = os.path.relpath(f, tree)
        try:
            with open(f, "rb") as h:
                if os.fstat(h.fileno()).st_size == 0:
                    continue
                with mmap.mmap(h.fileno(), 0, access=mmap.ACCESS_READ) as m:
                    is_macho = m[:4] in MAGIC
                    # A static archive is a binary whatever its first 8 KiB look like:
                    # libcartographer.a has no NUL in that window and was classified as
                    # TEXT, which the allow file never excuses. It is also link-time
                    # input only -- nothing in it is ever loaded.
                    is_ar = m[:8] == b"!<arch>\n"
                    is_text = not is_macho and not is_ar and b"\0" not in m[:8192]
                    if is_macho:
                        machos.append(f)
                    pending = []
                    for cat, rx in PATTERNS.items():
                        if cat == "kegref" and not is_text:
                            continue
                        for hit in rx.finditer(m):
                            v = hit.group().decode("utf-8", "replace").rstrip(".")
                            if cat == "kegref":
                                v = v.rstrip("/")
                                if re.search(r"[$%*@]", v) or in_keg(v) is not False:
                                    continue
                            if is_macho:
                                pending.append((cat, v, hit.start()))
                            else:
                                add(cat if is_text else cat + "-bin", v, rel)
                    # One otool call per mach-o that actually has a hit (35 of 6947 on
                    # kilted 45603889822), not per mach-o.
                    rng = debug_ranges(f) if pending and m[:4] == THIN else []
                    for cat, v, off in pending:
                        if any(o <= off < o + sz for o, sz in rng):
                            continue            # the linker's debug map, not a lookup
                        add(cat + "-bin", v, rel)
        except (OSError, ValueError):
            continue

for i in range(0, len(machos), 200):
    batch = machos[i:i + 200]
    out = subprocess.run(["otool", "-l"] + batch, capture_output=True, text=True).stdout
    info, cur, cmd = {}, None, None
    for line in out.splitlines():
        if line.endswith(":") and line[:-1] in batch:
            cur = line[:-1]; info[cur] = ([], []); continue
        s = line.strip()
        if s.startswith("cmd "):
            cmd = s.split()[1]
        elif cur and s.startswith(("name ", "path ")):
            p = s.split(None, 1)[1].rsplit(" (offset", 1)[0]
            if cmd in ("LC_LOAD_DYLIB", "LC_REEXPORT_DYLIB", "LC_LOAD_UPWARD_DYLIB"):
                info[cur][0].append(p)
            elif cmd == "LC_RPATH":
                info[cur][1].append(p)
    for f, (loads, rpaths) in info.items():
        rel = os.path.relpath(f, tree)
        ldir = prefix + "/" + os.path.dirname(rel) if os.path.dirname(rel) else prefix
        rps = [r.replace("@loader_path", ldir).replace("@executable_path", ldir) for r in rpaths]
        for p in loads:
            if p.startswith(("/usr/lib/", "/System/")) or p.startswith(PY_DIR):
                continue
            if p.startswith("/"):
                if in_keg(p) is not True:
                    add("load", p, rel)
                continue
            if p.startswith(("@loader_path/", "@executable_path/")):
                cands = [p.replace("@loader_path", ldir).replace("@executable_path", ldir)]
            elif p.startswith("@rpath/"):
                cands = [os.path.join(r, p[len("@rpath/"):]) for r in rps]
            else:
                continue
            ok = False
            for c in cands:
                c = os.path.normpath(c)
                if in_keg(c) or c.startswith(("/usr/lib/", "/System/")) or c.startswith(PY_DIR):
                    ok = True; break
            if not ok:
                add("rpath", p, rel)

# mixed: a formula's dev tree (vendor/opt/<f>/...) must link the runtime copy of THAT
# formula. Matching by file name alone linked boost-1.89's dev tree to Homebrew boost 1.92's
# dylibs and Qt6's QtQml.framework to qt@5's (jazzy 26.11.16.7): an overlay then compiles
# against one version's headers and links another's binaries.
man_p = os.path.join(tree, "vendor", ".manifest.json")
if os.path.exists(man_p):
    import json
    src_of = {}
    for src, dst in json.load(open(man_p)).items():
        src_of[os.path.normpath(os.path.join(tree, "vendor", "lib", dst))] = src
    vopt = os.path.join(tree, "vendor", "opt")
    for f_name in (os.listdir(vopt) if os.path.isdir(vopt) else []):
        for root, dirs, names in os.walk(os.path.join(vopt, f_name)):
            for n in list(names) + list(dirs):
                q = os.path.join(root, n)
                if not os.path.islink(q):
                    continue
                real = os.path.realpath(q)
                hit = next((v for k, v in src_of.items() if real == k or real.startswith(k + "/")), None)
                if hit is None and real.endswith(".framework"):
                    hit = next((v for k, v in src_of.items() if k.startswith(real + "/")), None)
                # Homebrew's `qt` is an umbrella formula: every framework under opt/qt is a
                # symlink into a modular Qt 6 keg (qtbase, qtsvg, ...), so its dev tree linking
                # those copies is the same file, not a second Qt (humble smoke 45977199947:
                # vendor/opt/qt/.../QtOpenGL -> qtbase). qt@5 is still a mismatch.
                own = re.escape(f_name) + (r"(?:[a-z0-9]+)?" if f_name == "qt" else "")
                if hit and not re.search(r"/(?:opt|Cellar)/" + own + r"(?:/|$)", hit):
                    add("mixed", hit, os.path.relpath(q, tree))

lines = [f"files scanned: {n_files}   mach-o: {len(machos)}   allow rules: {len(allow)}"]
total = 0
for cat in ("runner", "tmp", "cellar", "sdk", "python", "kegref", "load", "rpath", "mixed",
            "runner-bin", "tmp-bin", "cellar-bin", "sdk-bin", "python-bin"):
    vals = findings.get(cat, {})
    files = collections.defaultdict(set)
    for v, fs in vals.items():
        for f in fs:
            files[f].add(v)
    total += len(files)
    lines.append(f"\n## {cat}: {len(files)} files, {len(vals)} distinct values")
    for f in sorted(files):
        vs = sorted(files[f])
        lines.append(f"  {f}\n      {vs[0][:200]}" + (f"   (+{len(vs) - 1} more)" if len(vs) > 1 else ""))
text = "\n".join(lines) + "\n"
if a.report:
    open(a.report, "w").write(text)
summary = [l for l in lines if l.startswith(("files", "\n## "))]
print("\n".join(s.strip() for s in summary))
if total:
    print(f"::error::{total} file(s) carry a path that does not point inside the keg"
          + (f" (full list: {a.report})" if a.report else ""))
    sys.exit(1)
print("every path in the keg points inside the keg or at the system")
