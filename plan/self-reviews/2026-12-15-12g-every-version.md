# Self-review: 12g (c) every HTTP version from one route table (h1, TLS, h2; no h3)

- Date: 2026-12-15
- Task: phase 12g item (c), the parts that do not wait for HTTP/3:
  - the X.509 DER writer;
  - the self-signed certificate behind `web::https{}`;
  - `web::h2{}`;
  - http2's awaited handler kind;
  - `always_fields`;
  - the version refusal.
  Decision 0108 items 13 to 19.
- Branch `worktree-agent-a8e7e8b9953decf7d`, base `eddc35eb` (01:43), final `02cb9c07`
  (04:59). Merged as `9605ec85`.
- Lead's merge notes: no conflicts, no code fixes; plan, docs, decisions, deps and compliance
  were all ok. The default-pool frame (a deviation from item 16) was accepted. My two
  reported costs were filed as open work, because strict pay-for-use is an invariant:
  - hello_web +173 bytes from a runtime `always_fields` check;
  - about 1 MB of .bss from an h2 frame pool sized by formula.

  The second part of this session does both (below).

## Process

The order was library first (http2's awaited kind, `always_fields`, the web refusal), then
the hosts, then the tests. That order was right: the libraries' tests passed before any
host code depended on them. What I would change is the time from writing to first compile
on the host side:
- I wrote every web-host part, the twin, hello_https.cpp, the README and the plan text
  (about 1,000 lines over 13 files) before compiling any of it.
- It compiled with two errors, both in the twin. One was `tls::client<provider>` without the
  authenticator parameter, the other `==` on two `std::span`s. Either would have shown in
  30 s if I had compiled the twin's header use first.
- It worked out, but only because the code was mostly mechanical. Writing `self_signed` alone
  and compiling a probe of it before the hosts would have cost nothing extra.

I read `tls::server` for item 18 before writing the reissue, which settled the design: two
buffers kept only as a defence. That was the right moment to read it.

The QEMU probe rule: I did not boot a probe before writing. The first `hello_web_https_qemu`
run passed (22 s), so it cost nothing this time. On a device item it would have.

## Inefficiency

- **Three merges of main, each with conflicts in the same web-host files.**
  - 03:00 to 03:12: NTP. It rewrote the twin's /now and hello_https.cpp and added the RTC.
  - 03:44 to 03:56: static event reports. This added a third `https_server` template
    parameter beside my fourth, and conflicted in six host files.
  - 04:40 to 04:59: RTC seed. Only specs and CHANGELOGs conflicted.
  - Each merge needed a rebuild on gcc, clang and kvm (about 6 to 8 minutes a round).
  - The second merge was the expensive one: I had to redo every `https_server<...>` spelling
    by hand in eight places.
  - The brief warned of the NTP worker. It did not say the event-log worker would also change
    `https_server`'s template parameters.
- **The gates failed on lint steps a 10-second check would have found earlier:**
  - clang-tidy had no compile command for `web_version_refused.cpp`, a `-fsyntax-only` test
    file whose includes need http2;
  - x509's new test files lacked the `x509_` prefix (`check_release`'s test-files rule).
  - Each gate rerun cost about 3 minutes for all three.
- **Hand-picked test lists went wrong three times:**
  - `grep -v web_` emptied the kvm list;
  - I named `hello_web_mdns_footprint` on linux-gcc, where it does not exist;
  - I passed `--skip-missing`, which no tool accepts (a self-review proposed it).
  - Each mistake cost a rerun of the whole background job (2 to 6 minutes).
- **`mutate.py --spec A --spec B --spec C` ran only C.** I found out only when the log named
  one spec, then reran the others (about 8 minutes).
- **`footprint.py diff --workdir DIR` failed because DIR did not exist.** That cost one
  background round.

## Rework

- **Two mutation entries did not build.** One emptied an `if` body with `;`, the other left a
  local unused; `-Werror` rejected both. Both rules were in main's tests.md by then, merged
  after my base.
- **Two filter strings went stale after I renamed the twin's first test case.** check-spec
  caught them after the fact.
- **`hello_linux_test.get()` changed to verify `127.0.0.1` broke main's `events_linux_test`,
  which imports it.**
  - I found it only because `mutate.py --since main` picked that test as an oracle and its
    baseline failed.
  - Cause: I changed a shared test helper without grepping for importers. The rule ("list
    every caller before changing what an interface returns") applies to test helpers too.
- **The x509 test files were renamed after the fork committed them.** The fork's brief did not
  mention the test-files naming rule, and the fork did not run `check_release`.

## The work product

- **`always_fields`:** a runtime `prepared_view` in `server_config` cost hello_web 173
  bytes, so it was the wrong design under strict pay-for-use. The worker brief says to
  measure `.text` before and after while choosing the design. I measured only at the end.
  That is the lesson: run the footprint diff at the first compile of a shared-header change,
  not at report time.
- **h2 frame pool:** `2*max_https_connections+16` frames of 16 KiB was a formula with no
  measurement behind it. It should have come from the twin and curl's observed peak.
- **`https::credentials` as a runtime `std::optional`:** the same issue in smaller form. An
  image with credentials links the self-signed path. This is filed as an open item; a
  template choice would remove it.
- **`self_signed` (common, about 250 lines with its detail file):** the right size. Its
  base64 and hex writers are local; if a third user appears they belong in core.
- **The four-parameter `https_server<Listener, Frames, Reports, Versions>`** is getting
  long. A single policy struct (`server_traits`) would read better and conflict less.
  Worth doing at its next change, not now.

## Scripts and tools

- **`tools/check.py test --component-set hello-web,http,http2,web [-p P]`:** the tests of
  several components, every name that exists on the preset, skipping the ones that don't.
  It would have saved the three wrong lists, about 10 minutes. (Today `check.py list
  --exact` gives names one component at a time, without preset filtering.)
- **`mutate.py` with several `--spec` arguments:** either run them all or refuse.
  Silently using the last one is a trap.
- **`footprint.py diff --workdir`:** create the directory.
- **A `check.py gate --only lint,release` dry pass, or a `check.py precheck COMPONENT`:**
  tidy's compile-command coverage of every changed .cpp, plus `check_release`'s naming rules.
  It would run in seconds before the first gate.
- **`git grep` for importers of a changed Python test helper:** a deps check that a test
  module's public functions keep their signature, or simply a rule (below).

## Instructions

- The brief said "the reports.hpp TLS hook globals will be made static by another item;
  don't build on the globals more than needed". It did not say that item changes
  `https_server`'s template parameters. A line in the brief naming the type that another
  worker's change touches would have let me merge main before the second set of
  `https_server` edits.
- The worker brief's "Before changing what an interface returns ... grep the tree's demos,
  examples, sims and tests too" reads as C++ APIs. It should say test helpers
  (`tests/*.py` imported by other tests) count.
- The fork brief I wrote for x509 omitted `check_release`'s test-file naming. The
  `new-library` skill's checklist has it, and the fork did not read it. A fork brief for a
  library change should say "run `check_release.py COMPONENT` before you report".

## Recommendations

- [script] `check.py test` takes component names (several) and filters to the preset's tests.
- [script] `mutate.py`: several `--spec` arguments either all run or error.
- [script] `footprint.py diff --workdir`: create the directory.
- [rule] A change to a shared header's config struct runs `footprint.py diff --symbols` on a
  program that does not use the feature at its first build, before tests or specs.
- [prompt] The lead's brief names the types other in-flight workers change, not only their
  directories.
- [rule] Test helpers imported by other tests are interfaces: grep their importers before
  changing behaviour.
- [skill] Fork briefs for a library change end with `check_release.py COMPONENT` and
  `tools/check.py lint` on the files.

## Follow-up: the two costs (always_fields, the h2 frame pool)

Done after the merge, in commits `0348fb9a`, `2b7026b6` and `32eef4bf`.

**The fix for always_fields.** It became the handler's `always_fields()` member
(`http::fielded_handler`), read under `if constexpr`.
- `footprint.py diff --symbols --same --base 9605ec85^1 hello_web` gave +0, 0 names
  differ. The proof took about 20 s once the base had been built.
- This is the design I should have chosen first. A handler concept is the pattern
  `dated_handler` had already set, one file away.

**The h2 frame pool.** About 40 minutes of work.
- 16 frames instead of 64; hello_web_https is 789,504 bytes smaller.
- A dry pool now makes a connection wait (`http2_pool_test`).
- Measured peaks are checked in tests: the twin's 2, and curl's 3 from the Linux host's
  exit line.

**Rework.**
- A pool test's second client shared the fixture's two-buffer client pool, so it failed
  at once. One rerun.
- Two mutation entries were wrong.
  - One deleted a parameter's only use, so it was INVALID. The rule already says to
    write `(void)name;`, and I missed it again.
  - One disabled the wait's deadline and made the pause spin. A mutant has to keep the
    bound finite, not remove it: `idle_timeout * 720` was killed, while `|| false` hung.
  - Each cost a mutate round of 2 to 5 minutes, and one round timed out.
- I also found an old http entry whose `why` says it survives but which had no
  `expect` field. Fixed.

**Recommendations.**
- [rule] A mutant of a loop's exit condition keeps the loop suspending. Disabling a
  deadline whose pause is `min(next, deadline)` turns the pause into a spin, which
  `mutate.py` reports as INVALID (a hang) rather than killed.
- [script] `mutate.py --check-spec` could flag an entry whose `why` contains
  "survives" but has no `expect`.
