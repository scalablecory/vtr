# Self-review: examples/https onto the shared connection pool (12g (c))

- Date: 2026-12-16
- Task: 12g (c), "examples/https still keeps its own copy of the TLS slots for HTTP/2;
  retire it onto https_server with h1_h2", and the item "examples/https keeps its own
  h2_request_buffers and a pool sized by it".
- Branch: worktree-agent-a9eb8e0a61858a474; work commit 3a42ba5a, merged as faa3b585.
- Lead's merge notes: merged and pushed with no fixes. The lead kept the retire line
  open (not doing a planned item is the owner's call) and asked for a sub-item saying why
  and what would let it retire, rather than the close I first proposed.

## Process

The order worked: read the plan item, the example's README and `https_server`'s header,
then decide before building. Reading the README first answered the main question within
minutes: the example is the tlsfuzzer, testssl and h2spec server, needs `--tickets`, and
has a TLS client. I had to check `https_server`'s header to confirm it has no tickets
and a fixed slot count. If I did it again, I would grep the example's command-line options
(`--tickets`, `--connections`) against `https_server`'s constructor first: that settles
the "can it retire" question in one step.

My first decision message proposed closing both retire lines "with that reason". That
was a scope decision the lead had to correct. The rule already says so (CLAUDE.md, "Scope
belongs to the owner"); I read "record in the plan why it stays separate" in the brief
as permission to close. Next time: a "stays separate" outcome is an open sub-item, never a
tick.

I ran the tests soon enough: one build of the four targets on gcc and clang right after the
edit (about 2 minutes), then the interop and suite tests, then the mutations.

## Inefficiency

- The first gate failed on linux-clang and linux-asan on all three tlsfuzzer parts with
  "VTR_TLS_INTEROP_PEER does not name tls_interop_peer": the gate builds only the
  component's own targets (https, https_h2, the two sims), not `tls_interop_peer`, which
  those tests take through the environment. On gcc the binary existed only because my
  earlier `check.py test` of the tlsfuzzer tests had built it. That cost one rerun of the
  test step (about 2 minutes) plus building the peer by hand. A fresh tree hits it every
  time.
- The gate's summary lists the slow tests under a `[FAIL]` line together with the
  failed ones (six names under "3 of 13 failed", `https_h2_sim` among them on ASan).
  I had to open the log to find which three had failed.
- `https_testssl_1` and `_2` take 71 s each on gcc: every https gate pays about
  2.5 minutes for them, three presets over. Not new (already in `plan/upkeep.md`'s slow
  tests).

## Rework

- The gate's format step reflowed `h2_server`'s call: a commit of its own (6a04867f).
  Cause: I did not run `check.py lint --fix --format-only` on the edited files before the
  first commit. The mutation entry's `from` survived only because the two pool arguments
  stayed on one line.
- The decision message, corrected by the lead (above).

## The work product

- `h2_server` now takes the whole `server_context` to reach its pools and the greeter.
  That couples the HTTP/2 part to the context, but the two live in one example, and it
  removes two pointers that could disagree with the context's. Worth keeping.
- The spare-buffer count (8) is in both `https.cpp` and `sim.cpp`, each with its own
  comment. One shared constant in `https_app.hpp` would tie them together. Small; not worth
  a change on its own.
- Mutation #2 (https.cpp's spare count set to 0) survives: no hermetic test loads the
  real program with many HTTP/2 connections at once. h2spec does, but it runs one
  connection at a time. A load case in `h2_interop_test.py` (curl `--parallel` over
  several connections while one uploads) would kill it. That is a real gap in proof,
  recorded only as an expected survivor.
- The response pool in the HTTP/2 build stays at 128, sized by one connection's
  `SETTINGS_MAX_CONCURRENT_STREAMS` (100). It is still a count per stream, the shape the
  owner's "pools unlimited, limits elsewhere" direction moves away from. It is shared now,
  but not grown on demand.

## Scripts and tools

- `check.py gate` should build every target a component's tests name in their
  `build-target:` labels (the tlsfuzzer tests carry `build-target:tls_interop_peer`),
  not only the component's own targets. Saves a failed test step and a hand build per
  fresh tree.
- `check.py gate`'s failure summary should print the failed tests apart from the
  slowest list (`failed:` vs `slowest:`), so the reader need not open the log.
- `footprint.py diff --symbols --base` on a Linux executable worked well (two builds,
  about 1 minute each, output short). No change needed.

## Instructions

- The brief said "Then either retire it onto `https_server`, or record in the plan why it
  stays separate." Read with CLAUDE.md's "Scope belongs to the owner", "record" means an
  open sub-item. The brief could say so directly: "record ... as an unticked sub-item;
  the retire line stays open".
- The brief required "`footprint.py diff` on the https example's image(s) on kvm-x86_64
  and qemu-aarch64 if it has one". Clear enough. Hosted examples have no image; diffing
  the Linux executable instead was the right substitute, and the lead accepted it.
- vtr-worker.md: "Before the first gate, run every test `tools/check.py list --exact
  <component>` names ... on linux-gcc and linux-clang both". I ran the full list on gcc
  only, and the clang half was what the gate then failed. Following the line exactly would
  have shown the missing peer one step earlier, and no cheaper.

## Recommendations

- script: `check.py gate` builds the targets named in its tests' `build-target:` labels
  (`tls_interop_peer` for `https_tlsfuzzer_*`), so a fresh tree's gate does not fail on
  a missing peer binary.
- script: `check.py gate` prints failed tests apart from the slowest list.
- prompt: a "decide whether X still has a purpose" brief states that a decision not to do
  a planned item is recorded as an open sub-item for the owner, not a tick.
- code: a load case in `examples/https/h2_interop_test.py` (several HTTP/2 connections
  with one uploading) to kill the spare-buffer survivor in
  `examples/https/tests/mutations.json`.
- upkeep: `https_testssl_1` and `_2` are over the one-minute limit (71 s each on gcc);
  split them further or trim the checks.
