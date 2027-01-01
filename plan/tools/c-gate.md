# Tools: C. check.py gate and lint

## C. check.py gate and lint

*42 done: [in full](../done/tools.md).*

- [ ] **C25.** `check.py gate` keeps a `deps` pass by tree hash, so a second gate call on
  the same tree reuses it, and prices a step from a warm tree's time when its outputs are
  built. Splitting a refused `gate hello-web` by preset ran `deps` four times on one tree,
  about 17 minutes. (12g j8, 2026-12-26.)

- [ ] **C24.** `check.py gate`'s estimate prices a step with no time in this worktree from
  another worktree's time for the same step (the freestanding probes and a sanitizer build
  are the same work everywhere), and the deps step from the last `ci.sh deps` when a commit
  followed it. The http2 gate said 10 min 01 s and took 20 min 21 s. (Phase 11 review
  fixes, 2026-12-26.)

- [ ] **C83.** `check.py gate --only release,lint` runs the release step first (50 s for 14
  components), and goes on after a failed step: the lint's nine minutes stopped at a fault
  of main's, and the release step's own finding came later. (Write levels 1 and 2
  self-review, 2026-12-31.)
- [ ] **C84.** `footprint.py diff --renamed OLD=NEW` pairs symbols whose names differ only
  by a template's or a class's new name, and lists what is left: 110 names differed in one
  diff, nearly all by the name alone. (Hyper-V lanes 5 and 6 self-review, 2026-12-31.)
- [ ] **C85.** One memory of clang-tidy's verdicts, by the inputs of each unit, for `gate`,
  `precheck` and `done`: after 508 files in 583 s, `precheck` tidied 43 of them again in
  206 s with no code changed, and `done` twice didn't end for it. And `done` prices
  `precheck` before it starts it, and says at once when it can't fit. (Room on the card
  self-review, 2027-01-01.)
- [ ] **C22.** `check.py gate A,B,C` runs tidy once over the named components' units: six
  gates in a row tidied the same translation units about ten times over (over 15 min).
  (12g async log, 2026-12-24.)
- [ ] **C23.** After a change to a header a gate tidies every unit of its component, not
  only those that include it: netstack's gate spent 229 s tidying 135 units for 13
  changed. (12g defects, 2026-12-25. The rest is done, compared 2026-12-28 by tools batch
  27: `gate NAME --price` prints the priced steps, of the `.cpp` files only the changed
  ones are tidied, and a passed `deps` is not repeated on the same files.)

- [ ] **C63.** A gate step says how many things it checked and fails at 0, in one place
  (`step` in `tools/gate.py`): today each script has a rule of its own, and a new step can
  forget it. Input: the count in a script's last line. (From the gate-windows self-review,
  2026-12-24.)
- [ ] **C64.** `check.py list --presets NAME`: the presets that have a component and its
  tests. A scratch program answered it for C62. (The same self-review.)
- [ ] **C70.** `check.py gate --only STEPS` lists the component's targets that no chosen step
  built, with their presets. `--only release,lint` passed for an example that no hosted
  compiler takes, and main's Linux builds broke. (From the cpu-defects self-review,
  2026-12-24.)
- [ ] **C68.** `check.py test --affected HEADER[,..] [--exclude REGEX]`: builds and runs the
  tests that use a changed header, which `affected-tests` only names. Its size on the preset
  first, against the tier's limit: `executor.hpp` has 426. (From the executor-defects
  self-review, 2026-12-24.)
- [ ] **C5.** Gate stage and aggregate results persist apart from the owning session:
  agent, handle, PID, revision and input identity, completed stages, start and end,
  monotonic elapsed and exit; a log-write interval is not elapsed time, per-stage passes
  are not an overall pass, and a live job is not restarted to recover output. (From the M5
  native HTTP continuation self-review, 2026-12-19; also counted-parts and adjacent
  receive, 2026-12-20: a first log interval of 970 s against a 288.86 s stopwatch;
  parser experiments, 2026-12-20; selected source waits, 2026-12-21: a 590.15 s
  log-write interval, no stopwatch; selected exchange sources, 2026-12-21: 737.79 s;
  native capacity, 2026-12-21: 183.25 s, deps 108.2 s, tidy 17 units 9.2 s.)
- [ ] **C7.** A gate checks the generated files first: the indexes before `ci.sh deps`'s
  slow steps, and it goes on past a deps failure that is only a stale `PLAN.md`. (From the
  12g request counts self-review, 2026-12-17: a stale decision index failed a
  three-minute gate; also uring exchange, 2026-12-18.)
- [ ] **C10.** A compact Tidy ownership explanation from the existing compile, Ninja and
  CTest metadata: profiles, command variants, missing header graphs, contract owners and
  current passed coverage, exceptional sources, selected-TU counts and actual lint-cache
  reuse reasons (a compiler-cache hit is not a Tidy-cache hit). Reuse existing helpers.
  (From the tidy target self-review, 2026-12-19; also M5 TAP/holes, 2026-12-20: HTTP's
  189 TUs took 238.0 s, and a repeated 32-TU gate 85.8 s despite an unchanged-source
  cache.)
- [ ] **C11.** Compile and tidy every translation unit that includes a header, from the
  compile database, without ninja: `check.py tidy FILE...` and `check.py syntax HEADER`
  (`-fsyntax-only`). (From the 13j E8 redesign-core self-review, 2026-12-14; also
  network-headers split, 2026-12-14: forks' syntax checks took about 15 minutes each at
  load 22 to 31.)
- [ ] **C12.** `check.py lint` routes tidy for a source missing from linux-clang's compile
  database to a preset that has it, replacing the `TIDY_CROSS` entries, and a tidy
  failure on a cross-only source names `TIDY_CROSS`. (From the 13j E4 self-review,
  2026-12-13; also 13j E5, 2026-12-13.)
- [ ] **C13.** `.clang-tidy`'s `HeaderFilterRegex` names `drivers/`, which does not exist
  (`'.*/(libraries|drivers|platforms)/.*'` at bb844ffd4), so tidy never reports in `hal/`
  headers: name `hal/` and ratchet the backlog it surfaces. (From the workers'
  self-reviews, 2026-12-13.)
- [ ] **C14.** 13h B15's tidy half: a full `readability-non-const-parameter` run against
  a fresh compile database, then enable it; a sampled tidy_size.py that refuses a stale
  database; `source_lint.py --survey CHECK [N]` for tuning a check. (From the workers'
  self-reviews, 2026-12-13.)
- [ ] **C15.** `check.py lint` on a `.c` file under `tools/` formats it or says it skipped
  it (today it prints "no changed C++ sources" and passes). (From the kernel_vm.py
  self-review, 2026-12-22.)
- [ ] **C16.** `check.py lint --format-only` skips deleted paths instead of crashing, and
  formats C++ under `research/` too (then format research/web-minimal-api/). (From the
  12d HTTPS-on-host self-review, 2026-12-14; also web minimal-API research, 2026-12-13.)
- [ ] **C19.** The source checks and the size rule read what follows a function with a
  requires-clause. (Found by the PC's lead; the PC's tools batch 6, 2026-12-23.)
  - [x] The body after void f() requires X was taken for an initializer that runs to the next ;, so... (done: plan/done/tools.md)
  - [ ] Those 13 names, each given a word: `t` of `gpio_bank::pin::wait_edge` (bcm2835);
    `t` of `wait_edge` and of `wait_level`, `b` and `t` of `level_awaiter`'s constructor
    and `h` of its `await_suspend` (rp1); the local `p` of `split_send` and of
    `split_ended` (dwc2); `p` of `allocator_ref::deallocate`, `d` of
    `local::atomic::fetch_sub`, `a` and `b` of its `compare_exchange_strong` (allocators);
    `n` of `bounded::resize` (json).
  - [ ] A default argument in braces (`wait_edge(io::cancel_token t = {}) noexcept`) still
    cuts the head: `size_check.py` names that function `?`.

Done:

- [x] C77. The release check's freestanding names a component that has only headers and that no... (done: plan/done/tools.md)
  - [ ] The eight held in `tools/check-release/ratchet.json` get a probe: `clocksim`,
    `gheap`, `sciosense`, `sdio`, `sifive`, `spi-nor`, `tls-stream`, `topology`.

- [ ] **C26.** `check.py gate` refused at its budget suggests the split by `--presets` that
  fits, not `--yes`; and its estimate counts a cold preset (none built since the last
  merge) at its cold build time. (From the 12g leftovers 3 self-review, 2026-12-27.)
