# Self-review: 12g (i4), the configured connection limit

## Header

- Date: 2026-12-17.
- Task: phase 12g item (i4) "The configured limit". The (i1) sub-item: the UEFI `start<>`
  took its limits as a template argument. The (j) arena-page sub-item, if (i4)'s mechanism
  covered it (it did not: no start-up options exist).
- Branch: `worktree-agent-a42ee482a1f4f3d1d`. Final commit before this review: `891bf81d`.
- Merge notes from the lead: main gained the pools follow-up (the `hello_web_report`
  image and its memory report in `platforms/web-host/uefi/src/host.cpp`). My branch
  conflicted with it in PLAN.md, README.md, `showcases/hello-web.md`, the hello-web
  mutation spec and host.cpp. I merged main into the branch myself (`8306f95c`), kept
  both host.cpp features, and reran the QEMU tests, the twin, deps and the README
  measure.

## Process

- I read the host option machinery (`options.hpp`, `uefi_services.hpp`, the sim and Linux
  `app.hpp`) before designing. That paid off: the option needed a part on three hosts
  and an entry in the Linux static_assert list, and I found all of them on the first
  pass.
- I should have built the image (kvm-x86_64) before the host tests. The first image build
  failed: `uefi_services.hpp` named `web_host::reserve_for` from `https.hpp`, which an
  image without HTTPS does not include. The twin and the Linux hosts include `https.hpp`
  through other paths, so the error appears only in the image. The fix moved
  `listener_reserve` and `reserve_for` to `limits.hpp`. Building one image first would
  have caught this before the twin tests and mutation entries were written against the
  old location.
- I wrote the QEMU limits check before any mutant against the boot line existed. The
  check verified the sum of parts and the TCP and HTTP rates, but not that TLS is
  nonzero with HTTPS on. The TLS mutant (#293) survived a 18-minute run. Listing each
  mutant the end-to-end test must kill before writing it (the rule in `tests.md`, "Before
  choosing how a peer behaves...") would have caught it at no cost.

## Inefficiency

- The first hello-web mutation run took about 18 minutes for 15 entries, 2 of them on
  QEMU. Three entries came back unusable (2 INVALID, 1 SURVIVED), and their rerun took
  another few minutes. I could have avoided the INVALIDs with `mutate.py --spec F --check
  --compile --only new` (seconds) before the full run. I knew the rule ("a mutant that
  removes a name's only use writes `(void)name`") and still wrote `return
  listener_reserve;`, which drops the parameter's only use.
- I ran the netstack gate after the web gate, serially. Each spent about 80 s in tidy
  over the same 43 translation units and about 80 s in deps. The two gates share those
  steps, so the second's tidy and deps repeated identical work.
- Merging main twice (once before the report, once on the lead's request) cost two
  `readme_image.py measure` rounds. Each image-number conflict is generated text, so
  resolving it by hand was pure overhead before the tool rewrote it.

## Rework

- Mutation #150 (netstack `return run;`) was INVALID: it left `chunks` and `per_chunk`
  unused under `-Werror`. Cause: a missed rule I knew (`tests.md`, writing the mutant).
- Mutations #284 and #287 were INVALID for the same reason (a parameter's only use
  removed).
- Mutation #293 survived: the QEMU check lacked a TLS assertion. Cause: I wrote the check
  from the parts' arithmetic, not from the list of mutants.
- The kvm-x86_64 build failure (`reserve_for` not declared without HTTPS). Cause: a
  non-dependent name in a template, from a header only some configurations include, and
  a host-first build order.
- `examples/web-app/tests/mutations.json` #10 went stale. It quoted the
  `with_needs(default_limits, ...)` line I rewrote. `--check-spec` in lint caught it.
  Cause: I grepped the specs for removed names, not for the edited line's text.
- Post-merge: conflict markers in a generated block slipped past my first resolution.
  The `no_conflict_markers` hook refused the commit. Cause: I resolved the three
  showcase conflicts by reading the first two and missed the third's closing marker.

## The work product

- `limits_report.hpp` mixes arithmetic (`report_limits`) and a record type that only
  the UEFI host prints. It is small, but the Linux host could print the same line at
  start-up; if it ever does, the header is already in the right place.
- `uefi_services.hpp`'s `limits_report()` builds `memory_inputs` from six sources (the
  stack, the config, the pools' constants, the HTTPS part's slot size). That is the
  host's knowledge and belongs there. Still, a test that a new pool also appears in the
  report does not exist: a host that adds a per-connection pool will undercount silently.
  Open gap 3 under (i4) covers part of this (handler frames and bodies are not counted).
- The twin's limit-4 case holds three slow connections and checks that the fourth gets a
  503. That shows the HTTP budget refuses. It does not show the TCP table refusing a SYN
  at its limit, because the twin's stack has slack (listeners and the options' own
  connections). The stack's refusal at the table limit is tested in netstack, not end to
  end.
- Not worth changing now: the boot line is long (a single printf of about 180
  characters). It wraps on an 80-column console but stays one line in the log, which is
  what the test reads.

## Scripts and tools

- `mutate.py --spec F --only new --check --compile` exists, but I did not run it before
  the long run. A mode on the run itself that stops after the compile stage when any
  mutant is INVALID (`--stop-on-invalid`) would have saved one 18-minute cycle.
- `readme_image.py measure` after every merge of main: I ran it twice by hand after
  resolving its generated blocks by hand. A `readme_image.py resolve` (take either side
  of a conflict inside the generated markers, then rewrite) like `plan.py resolve` would
  remove the hand step. Inputs: none; output: the files rewritten.
- Running `check.py gate A` then `gate B` repeats tidy and deps. `check.py gate A,B`
  (one tidy and deps over both, then each component's build and tests) would save about
  160 s per extra component.
- I grepped `LastTest.log` by hand for the QEMU tests' summary lines (`hello_qemu:
  limits`, `hello_qemu ok`). `check.py test` could print a test's last stdout line on
  success for script tests, so the run's own output carries the timing and the key
  figure.

## Instructions

- The worker file says "Code work starts with `tools/lint/source_lint.py` and
  `tools/size/size_check.py` on the component's headers". For a change spanning a
  library and a host, it does not say whether the host's headers count. I ran it on both.
- `tests.md` says "list the mutants the test must kill" only under exchanges with a peer.
  The same advice applies to any end-to-end check of printed output (a boot line). The
  rule could say so.
- The brief said "gate web". The worker file says "a change to a library's public header
  runs that library's gate". I ran the netstack gate too. The brief could name every
  component whose public header changes.

## Recommendations

- [rule] `tests.md`, "Choosing the oracle": a check of a printed line (a boot report)
  lists each field's mutant before the check is written, and asserts each field
  depends on its input, not only that the fields sum.
- [script] `mutate.py --stop-on-invalid`: end the run after the compile stage when any
  mutant fails to build.
- [script] `readme_image.py resolve`: settle conflicts inside its generated blocks and
  rewrite them, as `plan.py resolve` does for PLAN.md.
- [script] `check.py gate A,B`: one tidy and deps pass for several components.
- [agent] The worker file's first-build list: when a change touches a host header an
  image includes, build one image (kvm-x86_64) before the host tests; a name from a
  header only some configurations include fails only there.
- [prompt] A brief that changes a library's public header names that library's gate too.
