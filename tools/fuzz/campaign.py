#!/usr/bin/env python3
"""Fuzzing campaigns: runs every libFuzzer target of the linux-fuzz build for a fixed time,
in parallel, then merges what each found back into its committed seed corpus.

    tools/fuzz/campaign.py                      # every target, one CPU-hour each
    tools/fuzz/campaign.py --seconds 600 --jobs 4 tcp_connection_fuzz

Each target works in build/fuzz-campaigns/<target>/corpus (kept between campaigns, never
committed), seeded from the committed corpus named in <binary>.corpus. A crash stops that
target and leaves its reproducer in build/fuzz-campaigns/<target>/. Afterwards, with
--merge (the default), the committed corpus is replaced by `-merge=1` of committed plus
working corpus: the smallest set libFuzzer finds covering the same features, so CI's
`<target>_replay` tests replay everything the campaign reached. One line per target goes
to stdout, in the table format of tools/fuzz/campaigns.md.
"""
import argparse
import concurrent.futures
import datetime
import os
import pathlib
import platform
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
BUILD = ROOT / "build" / "linux-fuzz"
WORK = ROOT / "build" / "fuzz-campaigns"


def targets():
    for f in sorted(BUILD.rglob("*_fuzz")):
        if f.is_file() and os.access(f, os.X_OK) and (f.parent / (f.name + ".corpus")).exists():
            yield f


def run(binary: pathlib.Path, seconds: int, merge: bool):
    name = binary.name
    seeds = pathlib.Path((binary.parent / (name + ".corpus")).read_text().strip())
    work = WORK / name
    corpus = work / "corpus"
    corpus.mkdir(parents=True, exist_ok=True)
    # Artifacts of an earlier run (already reproduced and fixed, or not) move aside, so they
    # do not fail this one; they stay in previous/ for inspection.
    for kind in ("crash-*", "timeout-*", "leak-*", "oom-*"):
        for old in work.glob(kind):
            (work / "previous").mkdir(exist_ok=True)
            old.replace(work / "previous" / old.name)
    log = work / "fuzz.log"
    cmd = [str(binary), f"-max_total_time={seconds}", "-print_final_stats=1",
           f"-artifact_prefix={work}/", "-max_len=8192", str(corpus), str(seeds)]
    with open(log, "w") as out:
        rc = subprocess.run(cmd, stdout=out, stderr=subprocess.STDOUT, cwd=work).returncode
    text = log.read_text(errors="replace")
    runs = re.findall(r"stat::number_of_executed_units:\s*(\d+)", text)
    cov = re.findall(r"cov: (\d+) ft: (\d+)", text)
    crashes = sorted(p.name for p in work.glob("crash-*")) + sorted(p.name for p in work.glob("timeout-*")) \
        + sorted(p.name for p in work.glob("leak-*")) + sorted(p.name for p in work.glob("oom-*"))
    merged = None
    if merge and rc == 0 and not crashes:
        with tempfile.TemporaryDirectory(dir=WORK) as tmp:
            subprocess.run([str(binary), "-merge=1", "-max_len=8192", tmp, str(seeds), str(corpus)],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True, cwd=work)
            for f in seeds.iterdir():
                f.unlink()
            for f in pathlib.Path(tmp).iterdir():
                shutil.copy(f, seeds / f.name)
            merged = len(list(seeds.iterdir()))
    return {
        "name": name, "rc": rc, "seconds": seconds,
        "runs": int(runs[-1]) if runs else 0,
        "cov": cov[-1][0] if cov else "?", "ft": cov[-1][1] if cov else "?",
        "crashes": crashes, "merged": merged, "log": log,
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("names", nargs="*", help="targets to run (default: all)")
    ap.add_argument("--seconds", type=int, default=3600)
    ap.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 1))
    ap.add_argument("--no-merge", dest="merge", action="store_false")
    ap.add_argument("--no-build", dest="build", action="store_false")
    a = ap.parse_args()
    if a.build:
        subprocess.run(["cmake", "--preset", "linux-fuzz"], cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
        subprocess.run(["cmake", "--build", "--preset", "linux-fuzz"], cwd=ROOT, check=True,
                       stdout=subprocess.DEVNULL)
    todo = [t for t in targets() if not a.names or t.name in a.names]
    if not todo:
        sys.exit("no fuzz targets found (build the linux-fuzz preset)")
    WORK.mkdir(parents=True, exist_ok=True)
    day = datetime.date.today().isoformat()
    cpu = platform.processor() or platform.machine()
    try:
        cpu = next(l.split(":", 1)[1].strip() for l in open("/proc/cpuinfo") if l.startswith("model name"))
    except (OSError, StopIteration):
        pass
    print(f"# {day}, {cpu}, {a.seconds} s per target, {a.jobs} in parallel")
    print("| Target | Date | CPU s | Runs | Coverage (edges / features) | Corpus after merge | Result |")
    print("|---|---|---|---|---|---|---|")
    failed = False
    with concurrent.futures.ThreadPoolExecutor(a.jobs) as ex:
        for r in ex.map(lambda t: run(t, a.seconds, a.merge), todo):
            ok = r["rc"] == 0 and not r["crashes"]
            failed |= not ok
            result = "clean" if ok else f"FAILED (exit {r['rc']}; {', '.join(r['crashes']) or 'see log'}; {r['log']})"
            print(f"| `{r['name']}` | {day} | {r['seconds']} | {r['runs']:,} | {r['cov']} / {r['ft']} | "
                  f"{r['merged'] if r['merged'] is not None else '-'} | {result} |", flush=True)
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
