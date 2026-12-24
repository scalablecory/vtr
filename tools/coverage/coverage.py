#!/usr/bin/env python3
"""Source-based code coverage per library (M1b): builds the linux-coverage preset (Clang 20,
-fprofile-instr-generate -fcoverage-mapping, debug), runs its ctest tests (unit tests, the
fuzz corpus replays, the simulated composition and the namespace tests of the Linux
compositions; not the "long" simulated week), merges the profiles and reports line,
function and branch coverage for each library and driver.

    tools/coverage/coverage.py                  # build, test, report (markdown on stdout)
    tools/coverage/coverage.py --no-build       # report again from the last run's profiles
    tools/coverage/coverage.py --html out/      # also annotated sources, one tree per binary
    tools/coverage/coverage.py --uncovered http # list the uncovered lines of one library

Only library and driver sources count (tests, fuzz targets, benchmarks, examples and tools
are excluded). Header-only code counts where the tests instantiate it.
"""
import argparse
import collections
import concurrent.futures
import os
import pathlib
import shutil
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from mutate import held  # noqa: E402

ROOT = pathlib.Path(__file__).resolve().parents[2]
BUILD = ROOT / "build" / "linux-coverage"
PROFILES = BUILD / "profiles"
PROFDATA = BUILD / "coverage.profdata"
IGNORE = (r"(/tests/|/fuzz/|/benchmarks/|/examples/|^" + str(ROOT)
          + r"/(tools|build|platforms)/|/usr/)")


def sh(cmd, **kw):
    return subprocess.run(cmd, cwd=ROOT, **kw)


def binaries():
    """Every executable the tests ran: test binaries, fuzz replays, example apps."""
    out = []
    for f in sorted(BUILD.rglob("*")):
        if f.is_file() and os.access(f, os.X_OK) and f.suffix == "" and "CMakeFiles" not in f.parts:
            with open(f, "rb") as h:
                if h.read(4) == b"\x7fELF":
                    out.append(str(f))
    return out


def build_and_test(jobs):
    held.stop_if_held(str(ROOT))
    if sh(["cmake", "--preset", "linux-coverage"], stdout=subprocess.DEVNULL).returncode:
        sys.exit("configure failed")
    if sh(["cmake", "--build", "--preset", "linux-coverage"], stdout=sys.stderr).returncode:
        sys.exit("build failed")
    shutil.rmtree(PROFILES, ignore_errors=True)
    PROFILES.mkdir(parents=True)
    env = dict(os.environ, LLVM_PROFILE_FILE=str(PROFILES / "%p-%m.profraw"))
    rc = sh(["ctest", "--preset", "linux-coverage", "-LE", "^(long|qemu)$", "-j", str(jobs)],
            env=env, stdout=sys.stderr).returncode
    if rc:
        print("warning: some tests failed; coverage still reported", file=sys.stderr)
    raws = [str(p) for p in PROFILES.glob("*.profraw")]
    if sh(["llvm-profdata-20", "merge", "-sparse", "-o", str(PROFDATA)] + raws).returncode:
        sys.exit("llvm-profdata merge failed")


def component(path):
    rel = pathlib.Path(path).resolve().relative_to(ROOT).parts
    if rel[0] == "libraries":  # libraries/<area>/<name>/... (decision 0024)
        return "/".join(rel[:3]) if len(rel) > 3 else None
    if rel[0] == "hal" and len(rel) > 2:  # hal/<name>/... or hal/<backend>/<name>/...
        if (ROOT / rel[0] / rel[1] / "CMakeLists.txt").exists():
            return rel[0] + "/" + rel[1]
        return "/".join(rel[:3]) if len(rel) > 3 else None
    return None


def cov_args(binary):
    return ["-instr-profile", str(PROFDATA), "-ignore-filename-regex", IGNORE, binary]


def export_one(binary):
    out = subprocess.run(["llvm-cov-20", "export", "-format=lcov"] + cov_args(binary),
                         cwd=ROOT, capture_output=True, text=True)
    return out.stdout if out.returncode == 0 else ""


def union(bins, jobs):
    """Per-binary lcov exports merged: a line, branch or function is instrumented if any
    binary instruments it and covered if any binary covers it. (One llvm-cov call over all
    binaries keeps only one version of header code compiled differently into several of
    them, and reports the others' calls as uncovered.)"""
    lines = collections.defaultdict(dict)     # file -> line -> hits
    branches = collections.defaultdict(dict)  # file -> (line, block, branch) -> taken
    funcs = collections.defaultdict(dict)     # file -> name -> hits
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for text in pool.map(export_one, bins):
            name = None
            for line in text.splitlines():
                if line.startswith("SF:"):
                    name = line[3:]
                elif line.startswith("DA:"):
                    n, hits = line[3:].split(",")[:2]
                    d = lines[name]
                    d[int(n)] = max(d.get(int(n), 0), int(hits))
                elif line.startswith("BRDA:"):
                    ln, blk, br, taken = line[5:].split(",")
                    d = branches[name]
                    k = (ln, blk, br)
                    d[k] = max(d.get(k, 0), 0 if taken == "-" else int(taken))
                elif line.startswith("FNDA:"):
                    hits, fn = line[5:].split(",", 1)
                    d = funcs[name]
                    d[fn] = max(d.get(fn, 0), int(hits))
    return lines, branches, funcs


def report(data):
    lines, branches, funcs = data
    totals = collections.defaultdict(collections.Counter)
    for f in set(lines) | set(funcs):
        c = component(f)
        if not c:
            continue
        t = totals[c]
        t["lines_count"] += len(lines[f])
        t["lines_covered"] += sum(1 for h in lines[f].values() if h)
        t["branches_count"] += len(branches[f])
        t["branches_covered"] += sum(1 for h in branches[f].values() if h)
        t["functions_count"] += len(funcs[f])
        t["functions_covered"] += sum(1 for h in funcs[f].values() if h)

    def pct(t, k):
        n = t[k + "_count"]
        return "%5.1f%%" % (100.0 * t[k + "_covered"] / n) if n else "    -"

    print("| Component | Lines | Functions | Branches |")
    print("|---|---|---|---|")
    grand = collections.Counter()
    for c in sorted(totals):
        t = totals[c]
        grand.update(t)
        print("| %s | %s of %d | %s | %s |" % (c, pct(t, "lines"), t["lines_count"],
                                              pct(t, "functions"), pct(t, "branches")))
    print("| all | %s of %d | %s | %s |" % (pct(grand, "lines"), grand["lines_count"],
                                         pct(grand, "functions"), pct(grand, "branches")))


def uncovered(data, lib):
    found = ([ROOT / "hal" / lib] + sorted((ROOT / "hal").glob("*/" + lib)) +
             sorted((ROOT / "libraries").glob("*/" + lib)))
    prefix = str(next((d for d in found if d.is_dir()), found[0]))
    lines = data[0]
    for name in sorted(f for f in lines if f.startswith(prefix + "/")):
        ns = sorted(n for n, h in lines[name].items() if not h)
        if not ns:
            continue
        ranges, start, prev = [], ns[0], ns[0]
        for n in ns[1:] + [None]:
            if n is not None and n == prev + 1:
                prev = n
                continue
            ranges.append(str(start) if start == prev else "%d-%d" % (start, prev))
            if n is not None:
                start = prev = n
        print("%s: %s" % (os.path.relpath(name, ROOT), " ".join(ranges)))


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--no-build", dest="build", action="store_false")
    ap.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 1))
    ap.add_argument("--html", help="write an annotated source tree to this directory")
    ap.add_argument("--uncovered", metavar="LIB[,LIB]", help="list uncovered lines of libraries")
    a = ap.parse_args()
    if a.build:
        build_and_test(a.jobs)
    bins = binaries()
    if a.html:  # one tree per binary that covers library code
        for b in bins:
            sh(["llvm-cov-20", "show", "-format=html", "-output-dir",
                os.path.join(a.html, os.path.basename(b))] + cov_args(b))
    data = union(bins, a.jobs)
    if a.uncovered:
        for lib in a.uncovered.split(","):
            uncovered(data, lib)
        return
    report(data)


if __name__ == "__main__":
    main()
