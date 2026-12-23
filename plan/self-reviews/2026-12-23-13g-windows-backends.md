# Self-review: Windows' I/O backends (13g)

## 1. Header

- Date: 2026-12-23. Task B of `plan/briefs/windows-pc.md`, its five steps as one batch: the
  toolchain (0210), the core libraries on Windows, `iocp` (0211), `ioring` (0212), `rio`
  (0213), and the upper layers over `iocp`.
- Branch `windows`, reviewed at 27566508e; not merged to main yet.
- The lead's notes: accepted. It asked for a test of a UDP socket closed with requests not
  committed (Windows ends them; no code changed), the waiting patches in the repository,
  the silent test failure on record, and one run of the outer tier.

## 2. Process

- **Reading Windows' documentation settled little; probes settled most.** What a deferred
  request does, what a close does to one, whether a queue can grow with requests in
  flight, why bulk is no faster: each took a small Winsock program. I should have started
  each backend with those programs. For Registered I/O I built fixed sizes first and
  rewrote the engine when the owner's `INTENT.md` was held against it.
- **I repeated tests last, and that is where the real defects were.** Five repeats of the
  test programs side by side take 38 s. They found the bind that Windows refuses with
  ports free, and two tests that trusted a freed port. They belong after each backend.
- **The lead's review found an untested path that I had recorded as a fact.** 0213 said
  that a deferred request does nothing until a commit. I never asked what then happens to
  one whose socket closes. A measured property needs its consequence for every way out.

## 3. Inefficiency

- `tools/ci.sh standalone`: 1,412 s of a 28-minute run, for tests that other stages run.
  It stopped at `web-json`, whose failure a 0.1 s test on `linux-gcc` shows as well.
- The outer tier did not finish in its 20 minutes from builds that were out of date:
  `linux-gcc` took 353 s and `linux-clang` 436 s, `linux-tsan` was cut at 328 s, and
  `linux-fma` and `kvm-x86_64` never started.
- `mutate.py --estimate` said 63 minutes for 18 of `rio`'s entries. 44 of them took about
  11 minutes: it takes `windows-clang` for a preset that builds and boots images.
- `tools/lint/rewrap.py` over whole READMEs joined the one-line `Untrusted input:` and
  `Footprint gate:` fields to their neighbours; I repaired four files by hand.
- `decisions.py governs --write` rewrote records that I had not touched.

## 4. Rework

- **`rio`'s memory:** fixed at the start, then grown by regions. Cause: I read the owner's
  limits as a style rule and not as a requirement on the design.
- **The benchmark hid a gain.** Bulk TCP was measured on fresh connections only, where it
  saves 2%; after one transfer that the peer read to its end it saves 17%. I spent hours on
  why there was no gain before I varied the connection's history.
- **`SO_REUSE_UNICASTPORT`:** I put it into `iocp` with a comment, a test and a decision
  item because the documentation fitted the symptom. A probe showed no effect, and I took
  it all out. The probe should have come first; it took ten minutes.
- **Two wrong causes for one flaky test.** I first blamed Windows' limit on ICMP reports,
  which is real but was not the reason; the retried test failed again. The random ports
  are uneven, and another socket had taken the "free" one.
- A mutation run was refused because its oracle failed on the unmodified tree. That
  failure was a real defect: a closed UDP socket held its registered memory.
- `<memory>` in a public header: found by lint after the code was written.

## 5. The work product

- `iocp`'s packet source, one hook for other completion queues, served both `ioring` and
  `rio` without a change to either's shape. The doorbell can probably use it too.
- `loopback_only.cpp` sees every bind and listen of a test program. It enforced the
  loopback rule and later injected refusals. It is linked by path into `rio` and
  `tests/windows`; it should be a small test library. Worth doing with the web host.
- `ioring`'s fixed size is the weakest point against `INTENT.md`.
- The compiler plugin of 0210 is a real cost: it must be rebuilt for each Clang, and it
  goes away only when Clang is fixed (`bug-reports/clang/`).
- The contract fixtures' `refused_pair` still sends once to a port it believes free.

## 6. Scripts and tools

- **A repeat mode for tests:** I wrote `ctest --repeat until-fail:N` by hand five times and
  searched its log each time. `tools/check.py test --repeat 5 --parallel 8`, printing one
  line per test and, for a failure, its output and exit code. The exit code would have
  told what the silent `rio_datagram_test` failure was.
- **`mutate/estimate.py`** should cost `windows-clang` as a host preset.
- **The last-line tier's `standalone` stage** compiles nothing: it looks for target `tcp`,
  and the target is `vtr_tcp`.
- **`no_shell_edits.py`** refuses scratchpad writes when the path is in a variable, and
  reads some inline Python as a repository write. A literal path works.
- **`tidy`** fails on main for a source that only `kvm-x86_64` compiles and that
  `tools/tidy_profiles.py` does not name (`hal/hyperv/src/timer.cpp`; `synic.cpp` is next).
  A component's gate does not see it; the check could run in `ci.sh deps`.
- **A hand-written include list** (`libraries/net/web/CMakeLists.txt`) broke when a header
  gained an include. It could be read from the target.

## 7. Instructions

- The brief's "20 repeats" and "the whole gate at the end" pulled against `CLAUDE.md`'s
  tiers until the lead replaced them. A brief should give a time, not a count.
- `vtr-worker.md`, "Never run `tools/ci.sh outer` or `last-line`", against the brief's
  `standalone` and the lead's later `outer`: say who may order an exception.
- "Files change only through Write and Edit" costs a full retyping for generated patches.
- Phase 13g's text named Wine and a VM; the owner's PC replaced both. The brief said so,
  the plan did not until this batch.

## 8. Recommendations

- **Script:** `check.py test --repeat N`, keeping the exit code (section 6).
- **Script:** the estimate for `windows-clang`; the `standalone` stage's target name;
  `tidy`'s profile check in `ci.sh deps`.
- **Rule (tests):** a test that needs a port nobody holds asks for a new one on each try;
  a freed port is not a free one.
- **Rule (drivers or code):** an option set because documentation says so gets a probe that
  shows its effect before it gets a comment.
- **Agent file:** tests with threads or timing are repeated 5 times side by side when
  their component first passes, not at the batch's end.
- **CLAUDE.md:** a map line for `bug-reports/<project>/NNN-<name>/`: reports for other
  projects, not sent, with examples.
- **Code:** apply `plan/briefs/windows-pc-patches/`; `web-includes.patch` first, since main
  is red without it.
- **Code:** `ntp` and `quic` servers wait up to a second after each refusal; a refusal
  needs no wait.
