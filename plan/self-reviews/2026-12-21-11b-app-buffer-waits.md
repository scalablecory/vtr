# Self-review: the web hosts and the web application wait for HTTP buffers

- Date: 2026-12-21
- Task: M5 unit "the web application, hello-web's hosts and their images wait for HTTP
  buffers" (steps 1 to 3), and the native read fix
- Plan item: `plan/phase-11b-io-model.md`, under "Bind sources at composition roots and
  migrate actual source-bound callers"
- Branch: `worktree-agent-a811ceb6853aa8664`, reviewed tip a3d1549e
- Merge: caed56f8 on main, pushed; the lead reports `ci.sh deps` rc=0 and no fixes of its
  own.

## Process

- I learned the frame cost of waiting (step 1's trials: plain 11,656 to 17,360 bytes, TLS
  14,056 to 21,048) before designing the option. That made the opt-in decision easy to
  defend, and it is the order I would use again.
- Writing the hello-web twin before the host wiring was right: the twin's 13 cases found
  the `until()` bug and the sim host's `web::metrics` without `web::https` compile error
  in minutes. I wrote the Linux and QEMU clients after the twin passed. The
  reset-on-expiry finding (`ConnectionResetError`) only showed up on Linux, which I
  should have predicted from "the request was never read".
- I added assertions to an existing scenario (`m1_sim_exhausted_*`) from an assumption
  instead of from the code: that the ordinary server counts a response-pool 503 in
  `no_buffer`. It does not (the 503 goes out in the request's buffer). I should have read
  `connection::finish`'s refusal path first, as the agent file says ("Before writing twin
  cases that inject a failure, read the failure path").
- I ran the not-selected footprint comparison only on clang images and linux-clang. GCC
  at -Og keeps `settings_for<void>` out of line, and its return type named
  `waiting_config`. The gate's linux-gcc footprint test found it at the end, which cost a
  second round of gates (about 25 minutes). Rule already in the agent file: "Build a
  changed header template on linux-gcc and linux-clang both at its first build"; I built
  both, but ran the footprint forbid tests on clang only.

## Inefficiency

- One `check.py test` list included unlabelled web-app tests (`m1_footprint_linux` and
  friends, with no `build-target:` label). It built the whole linux-clang tree: 546 s, at
  most 60 s of which were needed. The agent file says to inspect `check.py test --plan`
  before a named script-test run; I skipped that step because the names looked familiar.
- The waits tests take 45 to 59 s each, most of it real-time deadlines: one 30 s request
  wait, an upload stalled for 30 s, and the 60 s write_timeout bounding nothing in the
  run. Every run of `hello_web_waits_linux` and `_qemu` (about 12 in all, mutants
  included) paid that.
- I measured "selected" costs by editing hello.cpp and minimal.cpp temporarily and
  reverting with `git checkout`. That worked, but a reviewer cannot rerun it from the
  tree.
- The task spanned a context compaction; re-reading the tree after it cost little, since
  the scratch plan and the adhoc evidence file held the state.

## Rework

- The `m1_sim_exhausted_response_buffer` assertion described above (cause: a wrong
  assumption about an existing counter). Fixed before commit.
- The `waits_mutations.json` #5 mutant was INVALID: it left `response_pages` unused under
  `-Werror` (cause: the `(void)name` rule in tests.md, which I knew and missed for a
  constructor parameter). One extra mutation run.
- `settings_for`'s return type, fixed in a3d1549e (cause above).
- The twin's `until()` jumped to the next event (my helper's bug), and the plain twin's
  `metrics_of` needed `if constexpr (secure)`. Both were found by the first build.
- The lead made no fixes at the merge.

### Why `hello_minimal` on qemu-aarch64 changed 4 bytes while unselected

`option_services::config_of` (`uefi_services.hpp`) had
`return web_host::server_config();`, a prvalue returned with guaranteed elision. It now
returns `web_host::settings_for<waits_type>(web_host::server_config())`. That function
takes the settings by `const&` and returns a copy. Inlined into the constructor, the
temporary plus copy gives Clang's AArch64 backend a different instruction sequence for
initializing `cfg_` (one instruction fewer). x86-64 happens to emit the same bytes.

This is an inference from the diff, not a disassembly comparison: the base binary's
worktree was deleted by `footprint.py`. The fix is to keep the old statement on the path
without waiting (`if constexpr (!context_type::waits) return web_host::server_config();`)
and to check with `footprint.py diff --symbols --same` on qemu-aarch64. The same pattern
in the Linux and sim hosts did not change their symbols.

## The work product

- The option has the right shape: an application selects it with one argument, and no
  existing template gained a parameter.
- Selection goes through `waiting_https<Https, Waits>` wrapping the https option type,
  and `carried_listener<Waits, Listener>`. That indirection is the least obvious part of
  the code; a reader of `secure_server` has to find `https_parts` to see it. A comment at
  `server_for`'s specialization pointing to it would help. Worth doing next time the file
  is touched, not now.
- `web_host::settings_for` returning `auto` to keep a type out of a symbol is fragile:
  the next helper that names `waiting_config` in a signature reached by an ordinary
  program will trip the same gate. The gate catches it, so this is acceptable.
- **The waits tests' duration (proposed item, concrete).** The test programs use the
  hosts' default timeouts (30 s idle and body, a derived 60 s write). Item: give
  `tests/waits_app.cpp` a short `server_config()`, for example `idle_timeout` 3 s,
  `body_timeout` 3 s and `write_timeout` 4 s (longer than the body's, as `checked`
  requires).
  - The UEFI set already takes an application's `server_config()`. The Linux host's
    plain and secure servers and the sim host do not, so the item first adds that hook to
    them: the same `config_of` the UEFI set has, through `waiting_config::checked`.
  - Then set `waits_client.TIMEOUT` from the program's value, which the program prints
    at start.
  - Expected: `hello_web_waits_linux` about 10 s and `_qemu` under 25 s on kvm-x86_64.
    The expiry and the 408 become about 3 s each, and the recovery cases are unchanged.
  - If splitting is preferred, run `check_expiry` and `check_recovery` as two ctest
    entries (`waits_client.py --only expiry|recovery`). That halves each test's time but
    not the total.
  - The first option also tests the application-settings path on real hosts, which today
    only the twin covers.
- The decision record and the README describe what landed. The adhoc evidence file keeps
  the step-1 trial table labelled as superseded by "What landed".

## Scripts and tools

- **`footprint.py diff --symbols --same --base REV` over a list of images.** I ran it 12
  times (one call per target and preset) and grepped the logs by hand. Proposal:
  `footprint.py same --base REV --preset P TARGET... [--preset Q TARGET...]`. It would
  print one line per image ("+0", or the differing symbols with their sizes), keep each
  base binary in a named directory for a later `objdump` diff, and exit non-zero on any
  difference. It would have saved the reruns, and the deleted base binary I needed for
  question (2).
- **A "selected cost" mode:** `footprint.py diff --with-option FILE:ARGUMENT`, applying a
  temporary edit to a `run` call, building, diffing and reverting. It would replace my
  manual edit and checkout.
- **`check.py test` refusing a run whose plan is a whole-tree build** unless it is
  confirmed (`--allow-tree`). The `--plan` step exists, but it relies on the agent
  remembering to run it.
- **`mutate.py --estimate`'s per-spec lines** name the file only by basename
  ("mutations.json" eleven times). Printing the spec's path would make the old-entry
  estimate reportable without a second lookup.
- **`check.py gate` given a non-component** (`hello-minimal`) fails after the other gates
  have run. It could validate every name before starting.

## Instructions

- The brief's "never raise a footprint budget" plus "every shipped image must match the
  base" was clear. But it did not say whether the Linux host programs count as shipped.
  They changed slightly because of the lifetime fix, and I reported it rather than ask.
  "Shipped images (UEFI, kernel) and Linux programs: say which" would remove the
  ambiguity.
- What slowed me most:
  1. The real-time deadlines in the new end-to-end tests, about 45 to 60 s a run.
  2. The 546 s whole-tree build from an unlabelled test in a mixed list.
  3. The second round of full gates after the linux-gcc footprint failure.
  The brief and tools were otherwise right. The rule "Judge a job by its own exit status,
  not by a command chained after it" mattered: one job's exit 0 was a trailing `cat`'s,
  and I read the log instead.
- The agent file says "run every test `tools/check.py list --exact <component>` names on
  both compilers before the first gate". For an example component (hello-web) the list
  includes the QEMU and footprint tests, which the same file says to leave to the gate.
  A line saying which subset is meant would help.

## Recommendations

- **code:** shorten the waits tests with an application `server_config()` hook on the
  Linux and sim hosts, and short timeouts in `tests/waits_app.cpp` (above). Target: each
  under 25 s.
- **code:** restore `return web_host::server_config();` in `option_services::config_of`'s
  path without waiting, and confirm `hello_minimal` qemu-aarch64 at +0.
- **script:** `footprint.py same` over several targets and presets, keeping base binaries.
- **script:** `check.py test` refuses an implicit whole-tree build without a flag.
- **rule (tests.md or the agent file):** a not-selected footprint check runs the
  component's forbid footprint tests on linux-gcc too. GCC at -Og keeps template
  instantiations whose signatures clang inlines away.
- **rule (agent file):** before adding an assertion to an existing scenario, read the
  counter's increment sites (grep the counter name in the library).
- **prompt:** a brief that says "shipped images match the base" should say whether
  hosted Linux programs are included.
