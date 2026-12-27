#!/usr/bin/env python3
"""Fuzzing campaigns: runs libFuzzer targets of the linux-fuzz build for a fixed time, in
parallel and, with --merge, merges what each found back into its committed seed corpus.

    tools/fuzz/campaign.py --merge              # every target, one CPU-hour each
    tools/fuzz/campaign.py --seconds 600 --jobs 4 tcp_connection_fuzz
    tools/fuzz/campaign.py --smoke --seconds 60 tcp_connection_fuzz    # while writing one

Only the targets named are built (all when none is). Each works in
build/fuzz-campaigns/<target>/corpus (kept between campaigns, never committed), seeded from the
committed corpus named in <binary>.corpus. A crash stops that target and leaves its reproducer in
build/fuzz-campaigns/<target>/; the next campaign moves it to previous/ there, where every one
stays, and says so. --smoke first fuzzes each target for 10 s from the committed corpus alone, so
one that fails at once does not wait for the long run, and ends with a line per target: the inputs
run, and the coverage gained over the committed corpus.

Without --merge the committed corpus stays as it is, and what was found is in the working
corpus for a later run with it: a first campaign of a small parser found 1,409 inputs
beside its 7 seeds. With it, libFuzzer's `-merge=1` reduces the committed plus
working corpus to a small set covering the same features, so CI's `<target>_replay` tests
replay everything the campaign reached. The merge replaces only the files libFuzzer names
(40 hexadecimal digits, the content's SHA-1): a seed with any other name was written by
hand and stays as it is. A corpus that several targets share only grows, since an input
one of them does not need may be another's.

One line per target goes to stdout, in the table format of tools/fuzz/campaigns.md. Notes
go to stderr: a target that ran under FEW inputs a second, whose clean result means little,
an earlier reproducer, what was not merged, and how many files a merge added and deleted: 30 s of
a target with 158 seeds added 477 and deleted 36, so look at `git status` before the commit.

A run is "clean" only when it tried LEAST inputs beside the seeds that it loaded, and ran, seeds
included as loading them takes time too, LEAST_A_SECOND. Else its result is "too few inputs": the
exit status is 1, nothing is merged (with a broken fixture the merge would delete the seeds that no
longer cover anything), and a line on stderr says what to do.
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
import threading

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from mutate import held  # noqa: E402

ROOT = pathlib.Path(__file__).resolve().parents[2]
BUILD = ROOT / "build" / "linux-fuzz"
WORK = ROOT / "build" / "fuzz-campaigns"
SMOKE_SECONDS = 10
FEW = 100  # inputs a second: audio_rate_fuzz ran 16, 1,887 in two minutes
# Under either of these a run says nothing. 1,000 tries hit a fault that one input in 300 shows
# with 96 % (1 - e^-3.3), and miss most rarer ones. Under 10 a second an input takes a tenth of a
# second, which no parser needs: it waits for something. The slowest sound target on record ran 16
# a second and 1,887 in all; one with a broken fixture 110 in 60 s, as many as the repaired one
# loads as seeds, and that one then 974,492.
LEAST, LEAST_A_SECOND = 1000, 10
MAX_LEN = "-max_len=8192"
GENERATED = re.compile(r"[0-9a-f]{40}")  # the name libFuzzer gives an input it writes
ARTIFACTS = ("crash-*", "timeout-*", "leak-*", "oom-*")
MERGING = threading.Lock()  # merges are short, and two targets can share a corpus


def corpora():
    """{target: its committed corpus}, for every target of the configured tree: the
    configure writes each <binary>.corpus, whether or not the binary is built."""
    return {f.name[:-len(".corpus")]: pathlib.Path(f.read_text().strip())
            for f in BUILD.rglob("*_fuzz.corpus")}


def targets():
    for f in sorted(BUILD.rglob("*_fuzz")):
        if f.is_file() and os.access(f, os.X_OK) and (f.parent / (f.name + ".corpus")).exists():
            yield f


def refuse_unknown(names):
    unknown = sorted(set(names) - set(corpora()))
    if unknown:
        sys.exit("no fuzz target %s in %s" % (", ".join(unknown), BUILD))


def configure_and_build(names):
    """Configures linux-fuzz and builds the targets `names`, or every one when empty. An
    unknown name stops it before the build, and so does a mutation run in this checkout."""
    held.stop_if_held(str(ROOT))
    subprocess.run(["cmake", "--preset", "linux-fuzz"], cwd=ROOT, check=True,
                   stdout=subprocess.DEVNULL)
    refuse_unknown(names)
    subprocess.run(["cmake", "--build", "--preset", "linux-fuzz"]
                   + (["--target"] + names if names else []),
                   cwd=ROOT, check=True, stdout=subprocess.DEVNULL)


def files_in(directory):
    return {f.name for f in directory.iterdir() if f.is_file()}


def reproducers(work):
    """The names of the inputs that failed, in a target's working directory."""
    return [p.name for kind in ARTIFACTS for p in sorted(work.glob(kind))]


def set_aside(work):
    """Moves the reproducers of earlier runs, reproduced and fixed or not, to previous/, so
    that they do not fail this one. Each stays there: one of the same name gets a number
    unless it is the same input. Returns the names moved."""
    moved, previous = reproducers(work), work / "previous"
    for old in moved:
        previous.mkdir(exist_ok=True)
        to, n = previous / old, 1
        while to.exists() and to.read_bytes() != (work / old).read_bytes():
            to, n = previous / f"{old}.{n}", n + 1
        (work / old).replace(to)
    return moved


def fuzz(binary, seconds, log, corpora_read, work):
    """One libFuzzer run, writing new inputs to the first of `corpora_read`: its exit
    status, the inputs run, those of them that it tried after loading the corpora, and the
    coverage as (edges, features) after loading and at the end (None when the log has none)."""
    with open(log, "w") as out:
        rc = subprocess.run([str(binary), f"-max_total_time={seconds}", "-print_final_stats=1",
                             f"-artifact_prefix={work}/", MAX_LEN] + list(map(str, corpora_read)),
                            stdout=out, stderr=subprocess.STDOUT, cwd=work).returncode
    text = log.read_text(errors="replace")
    runs = re.findall(r"stat::number_of_executed_units:\s*(\d+)", text)
    loaded = re.search(r"INITED\s+cov: (\d+) ft: (\d+)", text)
    seeds = re.search(r"^#(\d+)\s+INITED", text, re.M)  # none: the time ended while loading
    cov = re.findall(r"cov: (\d+) ft: (\d+)", text)
    ran = int(runs[-1]) if runs else 0
    return {"rc": rc, "runs": ran, "tried": max(0, ran - int(seeds.group(1))) if seeds else 0,
            "seconds": seconds, "log": log,
            "loaded": tuple(map(int, loaded.groups())) if loaded else None,
            "cov": tuple(map(int, cov[-1])) if cov else None}


def too_few(r):
    """Whether the run `r` tried so few inputs that finding nothing says nothing."""
    return r["tried"] < LEAST or r["runs"] < LEAST_A_SECOND * r["seconds"]


def what_to_do(r, binary):
    """The line for a run with too few inputs."""
    line = "[TOO FEW] %s ran %s inputs in %d s, %s of them beside its seeds: under %%s" % (
        r["name"], format(r["runs"], ","), r["seconds"], format(r["tried"], ","))
    if r["runs"] >= LEAST_A_SECOND * r["seconds"]:
        more = -(-(LEAST - r["tried"]) * r["seconds"] // r["runs"])
        return line % format(LEAST, ",") + ". Run it for longer, %d s at this speed" % (
            r["seconds"] + more)
    return line % f"{LEAST_A_SECOND} a second" + (
        ". An input waits for something, or does far too much: see where the time goes, `%s "
        "ONE_SEED` in a debugger, and repair the target; then run this again" % binary)


def merge_corpus(binary, seeds, extra, shared, work):
    """Reduces the committed corpus `seeds` and the directories `extra` into `seeds`: the
    numbers of files (there afterwards, added, deleted, with a name of their own), or None when
    libFuzzer failed (its output is in <work>/merge.log) and nothing changed."""
    with MERGING, tempfile.TemporaryDirectory(dir=WORK) as tmp:
        before = files_in(seeds)
        # libFuzzer adds to the first directory only what covers more than its files do:
        # it starts from the seeds that stay.
        kept = {n for n in before if shared or not GENERATED.fullmatch(n)}
        for name in kept:
            shutil.copy(seeds / name, pathlib.Path(tmp, name))
        with open(work / "merge.log", "w") as out:
            rc = subprocess.run([str(binary), "-merge=1", MAX_LEN, tmp, str(seeds)]
                                + list(map(str, extra)),
                                stdout=out, stderr=subprocess.STDOUT, cwd=work).returncode
        if rc != 0:
            return None
        result = files_in(pathlib.Path(tmp))
        # The new files first: a run stopped here leaves too many inputs, never too few.
        for name in result - before:
            shutil.copy(pathlib.Path(tmp, name), seeds / name)
        for name in before - result:
            (seeds / name).unlink()
        return (len(result), len(result - before), len(before - result),
                sum(not GENERATED.fullmatch(n) for n in result))


def run(binary, seconds, merge, smoke=False, shared=False):
    """One target's campaign: the smoke run when asked for, the long run unless that one
    failed, and the merge unless either did or too few inputs were tried."""
    name = binary.name
    seeds = pathlib.Path((binary.parent / (name + ".corpus")).read_text().strip())
    work = WORK / name
    corpus = work / "corpus"
    corpus.mkdir(parents=True, exist_ok=True)
    earlier = set_aside(work)
    extra, base, count = [corpus], None, len(files_in(seeds))

    def failed(r):
        crashes = reproducers(work)
        if r["rc"] == 0 and not crashes:
            return None
        return f"exit {r['rc']}; {', '.join(crashes) or 'see log'}; {r['log']}"

    failure = merged = None
    if smoke:
        # A directory of its own, emptied: what this run loads is the committed corpus alone.
        fresh = work / "smoke"
        shutil.rmtree(fresh, ignore_errors=True)
        fresh.mkdir()
        r = fuzz(binary, SMOKE_SECONDS, work / "smoke.log", [fresh, seeds], work)
        base, failure = r["loaded"], failed(r)
        extra.append(fresh)
    if not failure:
        r = fuzz(binary, seconds, work / "fuzz.log", [corpus, seeds] + extra[1:], work)
        failure = failed(r)
        if merge and not failure and not too_few(r):
            merged = merge_corpus(binary, seeds, extra, shared, work)
            if merged is None:
                failure = f"the merge, which changed nothing; {work / 'merge.log'}"
    if merged is None:  # the next smoke run empties its directory
        for directory in extra[1:]:
            for found in files_in(directory):
                shutil.copy(directory / found, corpus / found)
    return dict(r, name=name, base=base, seeds=count, merged=merged, failure=failure,
                few=not failure and too_few(r), binary=binary, earlier=earlier, work=work,
                found=len(files_in(corpus) - files_in(seeds)))


def notes(r, merge):
    """What to say of one target's campaign beside its row, a line each."""
    out = []
    if r["earlier"]:
        out.append("[note] %s: %d reproducer(s) of an earlier run are kept in %s: %s" % (
            r["name"], len(r["earlier"]), r["work"] / "previous", ", ".join(r["earlier"])))
    if r["few"]:
        out.append(what_to_do(r, r["binary"]))
    elif not r["failure"] and r["runs"] < FEW * r["seconds"]:
        out.append("[WARNING] %s: %s inputs in %d s are few, so clean means little (under %d a "
                   "second): make one input cheaper, with a lower bound on its size or steps" % (
                       r["name"], format(r["runs"], ","), r["seconds"], FEW))
    if r["merged"]:
        out.append("[note] %s: the merge added %d and deleted %d of the files that libFuzzer names "
                   "(40 hexadecimal digits); the %d with other names stay" % (
                       r["name"], *r["merged"][1:]))
    if not merge and not r["failure"] and not r["few"] and r["found"]:
        out.append("[note] %s: %s input(s) found stay in %s; --merge adds those that cover "
                   "more to the committed corpus" % (
                       r["name"], format(r["found"], ","), r["work"] / "corpus"))
    return out


def gained(r):
    """--smoke's line for one target: the inputs run and the coverage gained."""
    line = "%s: %s runs in %d s" % (r["name"], format(r["runs"], ","), r["seconds"])
    if r["cov"] and r["base"]:
        line += "; coverage %d / %d, %+d / %+d over the %d committed seeds" % (
            *r["cov"], *(a - b for a, b in zip(r["cov"], r["base"])), r["seeds"])
    return line + ("; FAILED" if r["failure"] else "; TOO FEW INPUTS" if r["few"] else "")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("names", nargs="*", help="targets to build and run (default: all)")
    ap.add_argument("--seconds", type=int, default=3600)
    ap.add_argument("--smoke", action="store_true",
                    help="first %d s from the committed corpus alone, and a last line per "
                         "target with the coverage gained" % SMOKE_SECONDS)
    ap.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 1))
    ap.add_argument("--merge", action=argparse.BooleanOptionalAction, default=False,
                    help="merge what was found into the committed corpus: adds files, and deletes "
                         "those named by libFuzzer that the others make needless")
    ap.add_argument("--no-build", dest="build", action="store_false")
    a = ap.parse_args(argv)
    if a.build:
        configure_and_build(a.names)
    else:
        refuse_unknown(a.names)
    todo = [t for t in targets() if not a.names or t.name in a.names]
    missing = sorted(set(a.names) - {t.name for t in todo})
    if missing:
        sys.exit("not built: %s (run without --no-build)" % ", ".join(missing))
    if not todo:
        sys.exit("no fuzz targets found (build the linux-fuzz preset)")
    of = corpora()
    users = list(of.values())
    WORK.mkdir(parents=True, exist_ok=True)
    day = datetime.date.today().isoformat()
    cpu = platform.processor() or platform.machine()
    try:
        with open("/proc/cpuinfo") as f:
            cpu = next(l.split(":", 1)[1].strip() for l in f if l.startswith("model name"))
    except (OSError, StopIteration):
        pass
    print(f"# {day}, {cpu}, {a.seconds} s per target, {a.jobs} in parallel")
    print("| Target | Date | CPU s | Runs | Coverage (edges / features) "
          "| Corpus after merge | Result |")
    print("|---|---|---|---|---|---|---|", flush=True)
    done = []
    with concurrent.futures.ThreadPoolExecutor(a.jobs) as ex:
        for r in ex.map(lambda t: run(t, a.seconds, a.merge, a.smoke,
                                      users.count(of[t.name]) > 1), todo):
            done.append(r)
            result = f"FAILED ({r['failure']})" if r["failure"] else \
                "too few inputs" if r["few"] else "clean"
            cov, ft = r["cov"] or ("?", "?")
            print(f"| `{r['name']}` | {day} | {r['seconds']} | {r['runs']:,} | {cov} / {ft} | "
                  f"{r['merged'][0] if r['merged'] else '-'} | {result} |", flush=True)
            for line in notes(r, a.merge):
                print(line, file=sys.stderr, flush=True)
    if a.smoke:
        print("\n" + "\n".join(map(gained, done)))
    sys.exit(1 if any(r["failure"] or r["few"] for r in done) else 0)


if __name__ == "__main__":
    main()
