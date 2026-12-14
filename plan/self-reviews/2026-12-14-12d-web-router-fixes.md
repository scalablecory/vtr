# Self-review: 12d `web`, the router self-review's fixes

## 1. Header

- Date: 2026-12-14. Task: phase 12d, "From the web-app router self-review (2026-12-14),
  one `web` item (S to M)". It covers `OPTIONS *`, 501 for unknown methods, the wall
  clock (which closes "The Linux host sends no `Date` field"), and a light absolute-form
  splitter in `uri`. File: `plan/phase-12d-application-libraries.md`.
- Branch `worktree-agent-a78ac3aafe649d1d6`.
- Lead feedback came in two rounds before any merge:
  - The first report shipped a splitter that checked an IP literal's characters only.
    The lead ruled that a deviation on input and asked for an exact check.
  - The lead's merge then conflicted with main's HTTPS-on-host work (decision 0103).
    That work refactored the Linux host's `run` into `run_with`, and the conflicts were
    in `platforms/web-host/linux/include/vtr/web/app.hpp` and the host's README. I
    merged main myself and moved the realtime clock into `run_with`, so HTTPS responses
    carry Date as well.
- No merge commit of the lead's exists yet.

## 2. Process

Order as it happened:
1. Baseline image sizes, taken before any edit.
2. The 501 and `OPTIONS *` in the router, with tests.
3. The wall-clock concept, the Linux host's clock and the web-app `front` cut.
4. The splitter.
5. Mutations, docs, the matrix rows and the gates.
6. A merge of main, the kvm runs and the report.
7. The lead's fix-up: the exact IP-literal check, a one-pass `is_ipv6`, an
   out-of-line `valid_chars`, and a second baseline built from main.

What I would change:
- **Settle the input contract before the code.** The brief said "RFC 9110 9.3.7 and
  15.6.2, with no deviation on output". I read "on output" as leave to be lenient on
  input, and wrote the leniency up as a Known hazard. The owner's standing direction
  (no deviations; on input, only a named compatibility exception) is in memory and in
  `plan/rules.md`. Checking the splitter against it before writing would have saved a
  rewrite of the splitter, its tests, its fuzz differential, eight mutation entries, two
  READMEs, decision 0101's amendment, the plan text and the footprint gate. That is
  roughly a third of the session.
- **Take the size baseline from main at the merge base, not only before editing.** My
  baseline was taken at my branch point. Main then moved (the Intel NIC work changed the
  same images), so "before against after" mixed in other work. I had to build main's
  images again from a `git archive main` copy (about 6 minutes of build). A baseline
  rebuilt at report time, from the merge base the branch is compared against, is the one
  to quote.
- **Build one target on the first test run.** The first `check.py test` on linux-gcc
  built the whole tree (345 s), because script tests carry no build-target labels and the
  set I named included one.

## 3. Inefficiency

- The 345 s first build above.
- The main-baseline copy build (`git archive` plus a configure plus 94 steps on
  kvm-x86_64): needed only because of the timing of the baseline.
- `m1_sim_week` takes 68 s in every twin run. It predates this work and is over the
  one-minute bar.
- Diagnosing the size growth symbol by symbol with `llvm-nm-20 -S -C | grep`. I ran it
  about eight times with different filters, and the output of the TLS image is long
  (every `http::connection` coroutine piece). The +324 bytes in `web_app_uefi_tls` are
  still not attributed.
- `ci.sh deps` ran three times (37 s, then 85 s after a merge); `gate` runs it again
  inside (70 s). That is about four minutes of repeated dependency checks in one item.

## 4. Rework

- **The lenient splitter**, rewritten to be exact. Cause: a wrong reading of the brief
  (see Process). The owner's direction was known and should have been checked first.
- **Two mutation entries were INVALID**: their mutants did not build under `-Werror`
  (an unused variable). Cause: I wrote `to` text that removed a use without running
  `--check-spec` or a build of the mutant first.
- **Two stale spec entries after the `is_ipv6` rewrite** (entry #3 and the
  `before + after <= 7` entry). Cause: a rewrite of a function that spec entries quote.
  The rule says so for parameter refactors; it applies equally to any rewrite.
- **A wrong expected value in a test**: `[1::3:4:5:6:1.2.3.4]` is valid (seven groups
  with the gap). Cause: counting by hand. `tools/probe.py --link uri` against the old
  `parse_target` settled it in seconds; that check should come before writing a refuse
  list.
- **A dropped mutant**: the trailing single-':' mutant reads out of bounds, so its
  "killed" would be undefined behaviour, not a test failing. I dropped it rather than
  keep it as `survives`.
- **GCC refused a `requires` expression in a `static_assert` outside a template.** Fixed
  with a helper concept in the test.
- **Merge conflicts** in prose (the plan, `platforms/web-host/README.md`,
  `examples/web-app/README.md`). Both sides were kept, and none touched code.
- **A wrong claim in my first report**: I said an out-of-line `valid_chars` would move
  uri's benchmark numbers. The README has none ("Not yet measured"). Applying it saved
  208 bytes.
- **The clock's placement, after main's HTTPS-on-host.** My `run` bound the clock in its
  own body; main moved that body into `run_with`, which is shared with the HTTPS `run`.
  - Git reported a content conflict, so nothing was lost silently. But the two branches
    changed the same function in parallel, and the lead's merge failed on it.
  - The fix was small: the clock and its `static_assert` now live in `run_with`. The new
    `hello_web_linux` and `hello_web_https_linux` (from main) let me check Date at run
    time on both schemes, which closed the plan's "compile time only" gap.
  - Cause: two workers changed the same host entry point at once. The briefs named
    each other's files only for the UEFI host, not `platforms/web-host/linux`.
  - Merging main again just before the report would not have helped: the HTTPS work
    landed after my report.
- **The plan's size note first said the TLS image keeps `uri::parse`.** It does not: it
  has none of `parse`, `parse_target` or `parse_authority`. Fixed in its own commit.

## 5. The work product

- **The splitter's exact check** costs about 1.2 KB of `.text` at the symbol level over
  the characters-only version: `is_ipv6` (1,069 bytes) is now linked into the routed
  images. The one-pass `is_ipv6` (624 bytes less than the old one with `ipv6_groups`)
  and the noinline `valid_chars` (208 bytes) recover about two thirds of that.
  - uri's code in `web_app_uefi` is 3,072 bytes, against 5,938 with `parse_target`.
  - Images, main at the merge base against this branch:
    - `web_app_uefi` -1,156 bytes;
    - `web_app_uefi_e1000e` -1,172;
    - `hello_web` -2,420;
    - `web_app_uefi_tls` +324, unexplained.
- **The splitter duplicates `parse_target`'s grammar.** The fuzz differential holds them
  equal, but two implementations of one grammar are a standing cost. A better shape:
  `parse_target` built on the splitter plus a host parse, so there is one checker. That
  is a refactor of uri's core with its own tests and mutations, not worth doing in this
  item. I'd queue it if uri changes again.
- **`router::unix_time()` takes the first state that is a `wall_clock`**, silently.
  Two clocks are almost surely a mistake. A `static_assert` on "at most one" would be
  stricter, but the test names "the first clock wins" as behaviour, and I left it.
- **The `requires` clause on `unix_time()`** cannot be mutated: the mutant makes the
  member exist when no clock does, and no test can observe that except at compile time.
  It is left as an unticked gap in the plan.
- **The Linux host's Date** is checked at run time on both schemes since the merge, by
  `hello_linux_test.py` (an IMF-fixdate within a minute of now). Two mutations
  (`CLOCK_REALTIME` to `CLOCK_MONOTONIC`, under `hello_web_linux` and
  `hello_web_https_linux`) are killed. The minute's tolerance is loose but cannot flake.
- **Decision 0101's amendment** (item 10) is short and now says no leniency. Fine.

## 6. Scripts and tools

- **Image size against main.** I did this by hand: build main from a `git archive` copy,
  run `llvm-size-20` on four ELFs in two trees, and diff. Proposal:
  - `tools/size/image_delta.py --base REF --preset kvm-x86_64 TARGET...`.
  - It builds the base in a cached worktree under the scratchpad and prints one line per
    image: `name base -> head (delta)`.
  - It takes a `--symbols REGEX` option to print the symbol-size diff for matching
    symbols only.
  - It would have saved the copy build's setup and about eight `nm | grep` runs.
- **IPv6 literal oracle.** `tools/probe.py --link uri` with a scratch `main` was my
  oracle for "is this literal valid". That is fine, but it needs a scratch file every
  time. Not worth a tool.
- **`check.py test` with a script test.** It builds the whole preset and says nothing
  about why. Proposal: print "building all of PRESET: TEST has no build-target label"
  before the build, so the agent can drop the test or name targets.
- **`check.py list m1_uefi`** answers "nothing matches", because the M1 tests belong to
  no component. I grepped the CMake for `NAME m1_uefi...` instead. Proposal: `list`
  falls back to ctest test names.

## 7. Instructions

- **The brief said "RFC 9110 9.3.7 and 15.6.2, with no deviation on output."** "On
  output" reads as a scope that leaves input open. The standing direction (no
  deviations; on input only a named compatibility exception) is the rule either way. The
  brief would be unambiguous with "no deviation (input or output)", or with no qualifier
  at all.
- **The agent file: "A refactor that turns globals into parameters changes the call
  text that spec entries quote."** True, but too narrow. Any rewrite of a function that a
  spec entry quotes makes the entry stale. It should say "any rewrite", and point at
  `mutate.py --check-spec` as the first step after one.
- **The brief asked for "the size drop measured against a baseline taken before
  editing".** When main changes the same images during the item, that baseline is wrong
  by the time of the report. Ask for "against main at the merge base" instead.

- **Briefs for two workers on one platform.** "Don't touch them" listed the other
  workers' UEFI files only. The HTTPS-on-host worker and I both changed the Linux host's
  `run`. A brief should name every entry point another worker changes, so that one of
  them goes first or the change is coordinated.

## 8. Recommendations

- [prompt] When two briefs touch one host or composition, name the shared entry points
  (`web::run` on Linux here) in both, and say which worker owns the signature.

- [prompt] State input conformance in briefs as "no deviation on input or output" unless
  a named compatibility exception applies.
- [agent] Widen the stale-spec warning to any rewrite of quoted code, and name
  `mutate.py --check-spec` as the step after it.
- [script] `tools/size/image_delta.py`: base-versus-head image sizes and a filtered
  symbol diff.
- [script] `check.py test`: say when a script test forces a whole-preset build.
- [script] `check.py list`: fall back to ctest test names.
- [code] `m1_sim_week` (68 s) is over the one-minute bar: shrink or split it.
- [code] uri: consider building `parse_target` on `split_absolute_target` plus a host
  parse, so the grammar has one implementation. Not urgent; the fuzz differential holds
  them equal.
