# Self-review: 12d web routing performance analysis (2026-12-16)

## 1. Header

- Task: the analysis sub-item of 12d's "`web`'s routing as fast as hand-written dispatch",
  then (asked at merge) `tools/perf/insn.py`.
- Branch `worktree-agent-a7efca614500092da`; analysis `d2c461ab`, merged on main as
  `8fb87d2e`; the tool `00ef9b5c`.
- Lead's merge notes: merged clean; the push waited on its checks. The lead also asked
  for the instruction-count tool, which three self-reviews had already proposed.

## 2. Process

- What worked: I counted instructions with callgrind from the first hour, not wall
  time, and prototyped every change in scratch copies of `libraries/net/web`, put first
  on the include path. Nothing in the tree changed, and each variant took about a
  minute to measure.
- I should have built the equal-duty twin first. The main finding (the twin is 1.03 of
  the router once it does the same work) came last. It changes how every other number
  reads.
- I used one variant per change, all on main. Combining changes early (v11 held both
  the full head switch and WRP-1) hid the head switch's +3.5 KB until a separate
  variant showed it.

## 3. Inefficiency

- About 25 minutes on a fused Accept scanner (WRP-5) for 11 instructions a request.
  My first version was slower, and the second was briefly wrong. The equivalence test
  caught both quickly.
- Hosted `hello.cpp.o` compiles took about 2 minutes each, and I wasted one batch.
  First I summed `vtr::web` symbols, but hello_web's router is inlined into web-host
  code with other names. Two variants came out at the same size, which exposed it.
- About 10 minutes writing a per-instruction cost parser for the `--dump-instr`
  callgrind format. Function names first appear on `cfn=` lines, and my first version
  of the parser missed them.

## 4. Rework

- The GCC builds of my prototypes hit an internal compiler error. The cause was a fold
  lambda capturing a reference to a `constexpr` local-class object. A named struct
  avoided it, and the report records this for WRP-1.
- The `no_shell_edits` hook refused two read-only commands. One redirected into a
  `$v/...` path; the other was inline Python whose command line named a worktree file.
  I reran each in another form.
- `ci.sh deps` failed once on `test_wait.py`, which matched other sessions' processes.
  It passed on the rerun.

## 5. The work product

- The report's change ranking stands. WRP-6 (a twin with equal duties) is the one I
  would do first: until it lands, the README's ratio says little.
- `insn.py` uses the harness's new `--iterations N` rather than a driver that includes
  the benchmark source. So it works on any `vtr_benchmark` binary, but it can't count
  one request out of the 32. A per-item mode in the harness would do that (2026-12-14
  router self-review).

## 6. Scripts and tools

- `insn.py` (this branch) replaces the scratch `insn.sh` and `byfn.py`.
- Still missing:
  - `hello_obj.py`: compile one source of an image with the compile database's command
    against another include directory, and print `.text`. It gives a code-size proxy
    with no image build. A `--include-override DIR` for `probe.py` or
    `footprint.py` would cover it.
  - A per-instruction view (`insn.py --annotate FUNCTION`: costs beside the
    disassembly). I wrote one by hand for the node functions.

## 7. Instructions

- The brief named `libraries/net/web/benchmarks/web-minimal-api.md`, which does not
  exist; the lead corrected it within minutes. Before naming a path, a brief could
  check it with `docs_check`'s path logic.
- The brief said "measurements under load are relative only", which fit. An
  instructions-first method would make a brief like this more precise; the `measure`
  skill could say so, now that the tool exists.

## 8. Recommendations

- [skill] `measure`: for a ratio or a before/after of one benchmark, use
  `tools/perf/insn.py` first, and use wall time on a quiet machine only for the
  README.
- [prompt] For a performance-gap analysis, build the "same duties" baseline first.
- [script] `footprint.py` or `probe.py`: compile one image source against an
  overriding include directory and print its `.text`, a code-size proxy with no image
  build.
- [code] `bench.hpp`: a per-item mode (one benchmark over a list, an index argument),
  so `insn.py` can count one request.
