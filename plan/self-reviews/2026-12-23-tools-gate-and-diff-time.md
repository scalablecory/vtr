# Self-review: the time of a gate and of a footprint diff

## 1. Header

- 2026-12-23. `plan/tools.md` C0, C1, C2, C3, D1, D2 (with D20 and D21); E19 filed.
  Brief: `plan/briefs/windows-pc-tools.md`, with the lead's brief for batch 4.
- Branch `tools`, from db64b3b7d. Written before the merge, at the lead's request.
- The lead's notes: the standalone step may not be skipped when the component's own files
  changed; `--changed` replaces no gate; `ci.sh standalone` is not to be run.

## 2. Process

- Asking for the rule in ten lines before the code was worth it: checking the rule against
  past failures showed that every standalone failure in the self-reviews came from the
  component's own files or a tool, which is what the new rule keeps.
- The new step's speed comes from asking ninja which targets are the component's, not from
  a list of what to leave out. Measuring `ninja -n` for ten components before writing it
  (http 543 steps to 119) decided the design in minutes.
- Everything for C0 to C3 stayed uncommitted until all four worked. They share functions,
  but C0 could have been a commit of its own on the first day.
- D1 took a fraction of the time of C1, because `build_at.py` of batch 3 already owned the
  hard part: a worktree that goes away however the run ends.

## 3. Inefficiency

- The first E19 timing was thrown away: two components shared one ccache, so the second
  was half warm, and one path was wrong. The cache is now cleared per component.
- I waited with a `sleep` for a background diff that had finished after a minute, instead
  of acting on its notice.
- origin/main conflicted twice in the same two lines of
  `examples/storage-demo/CMakeLists.txt`: a label that batch 3 added and main added too,
  then wrapped differently.

## 4. Rework

- **A wrong claim to the lead.** I wrote that the last line's standalone stage covers the
  hole of C1 without opening `run.py`. It compiles nothing: E19. I had taken a stage's
  name for what it does, which is the defect itself.
- **A stale `main`.** `gate --changed` first listed components that I had only merged from
  origin: this checkout fetches and never moves its `main`. `tools/merge_base.py` came
  from that, late, and C1's "why did the skip not apply" has the same answer in part.
- **Tools named in comments.** The first `tools_run` read a tool's name out of a CMake
  comment and ran the step for it. A sweep over all components showed it, not a test.
- **Two entries that changed sides.** `cmd_precheck` has the two lines that two old
  entries quoted from `cmd_gate`, and `cmd_gate`'s had been reworded: `--check-spec`
  passed, and both survived in the closing run. A third entry timed out, because a fixture
  of mine left `gate_tests_on` real and the mutant began to build tcp. Only the run of the
  whole selection showed all three; `--only new` had said 100% (filed: A37).
- **A mutant that could not die:** in `insn.py`'s test the fake treated an empty name as
  none, so the mutant that passes the empty name on would have lived. Found by reading
  before the run.

## 5. The work product

- `tools/gate_reach.py` is pure: it takes files and returns reasons, so each reason has a
  test without git or a build. `cmd_gate` stays in `check.py`, over 2000 lines: C17 is
  open, and the next change to the gate should start with it.
- The standalone step still configures every required component. That is most of what is
  left for a small library (parse: 3 s in all), so it is not worth more work.
- A known hole remains by design: a required library changed, the component did not, and
  its tests were not run unoptimized against the change. The output says so and names the
  `linux-coverage` run. Nothing makes anyone run it.
- `build/bases` keeps three revisions (107 MB for two images on two presets). A change of
  a configure-time input that no revision or compiler shows (an environment variable)
  would give a stale base. I found none that a preset reads.
- `gate --changed` was run on this branch, where a change in `cmake/` or `tools/testing`
  reaches everything. Its leaving-out was shown by its unit tests and mutants, not yet on
  a real open batch.

## 6. Scripts and tools

- `ninja -n` per component, whole and own targets: a scratch script, run three times. If
  E19 is fixed, its stage prints the same count, so no new tool.
- `git merge-base` across a criss-cross history warns "multiple merge bases" in
  `mutate.py --since` with a range; it picks one, and so does `merge_base.py`. Harmless
  here, since one of them was the last main merged.
- Stale mutation entries after a rewrite are found by index only; I looked up nine by
  hand. `--check-spec` could print each stale entry's `why`.

## 7. Instructions

- `.claude/agents/vtr-worker.md`, "Commits and gates": "The standalone step runs only when
  a CMake file it reads changed since main (`--standalone` forces it)." Proposed: "The
  standalone step runs when a file of the component, a CMake file it reads or a tool its
  build runs changed since main (`--standalone` forces it); when it is skipped although a
  required library changed, the output names the cheaper check."
- The same file, "Designing the change": "Footprint and `insn` diffs compare against the
  merge base (`git merge-base HEAD main`) when main has moved, not `main`:
  `footprint.py diff --base REV` takes the revision; `insn.py --base` takes a binary,
  built at the merge base in a scratch worktree." Proposed: "Footprint and `insn` diffs
  compare against the merge base:
  `footprint.py diff --symbols TARGET[,TARGET] -p PRESET[,PRESET]` and
  `insn.py BIN --base-rev` take it by default."
- The same file, "Cost": "Measure every preset the change compiles into". Add: "in one
  call, `-p kvm-x86_64,qemu-aarch64`; the base is kept, so a second diff takes seconds."
- `.claude/rules/headers.md`, line 50: "`footprint.py diff --symbols --base main`".
  Proposed: leave `--base main` out.
- `.claude/README.md`, line 208: "(`--base main IMAGE -p PRESET` builds main's copy)": the
  same.
- `.claude/skills/new-library/SKILL.md`, line 106: `tools/ci.sh standalone` "builds the
  library on its own", and line 112 says that it compiles at -O0. Neither is true until
  E19 is fixed: `check.py gate NAME --only standalone` does both.
- Nothing tells a worker of `precheck` or `gate --changed`. Proposed for `vtr-worker.md`,
  "Commits and gates": "Before the first gate, `check.py precheck NAME`; while a batch is
  open, `check.py gate --changed`; a finished item is gated by name."

## 8. Recommendations

- code: fix E19 before the last line runs (the Linux lead; `tools/ci/run.py`).
- agent, rule, skill: the lines of section 7.
- script: `mutate.py --check-spec` prints a stale entry's `why`.
- script: C17 before any further change to the gate.
- No proposal to let `gate --changed` stand for a finished item: it has not run on a real
  open batch yet.
