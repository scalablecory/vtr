# Self-review: M5, 12g (c) "Every HTTP version from one route table", what was left

- Date: 2026-12-23.
- Task: the brief `brief-m5-http-versions.md`. Item 0 was 13i's outer-tier blocker (the gheap
  tests); items 1 to 7 were 12g (c)'s open lines (the audit, h2 on port 80, response
  trailers on HTTP/2, the flush during a park, completion order in the twin, curl
  `--http3-only` on QEMU, the input buffer per read).
- Branch `worktree-agent-aa22dc45e3ba31545`, final commit 653baf2b9.
- Merged into main as 8755a245f. The lead's notes: merged and pushed; the intent review
  said it serves; the lead asked why `hello_web_qemu --h3` now skips whole without
  decision 0222's curl (answered in section 5).

## 1. Process

- I would have built item 3 (trailers) out of line from the start. The first shape put
  the trailer logic in `fill_output` through an enum and called `response_done` from the
  cold function, which outlined `response_done`. That was +640 .text on hello_web; it
  took two more footprint diffs, at about 1 minute each once the base was built, to
  reach +512.
- The lead's direction already said "keep everything but the end-of-stream check out of
  line". The right first shape was a single cold call that returns `data_written`, so
  the hot loop's `if (w.ended) response_done(*c)` serves both paths.
- I read `response_stream`'s memory too late. That it has no `response_more` memory, so
  `add_field` past `inline_fields` is refused, showed up only when a test I wrote for
  "fields past inline, no trailers" failed. Reading the constructor first would have
  saved that test and its removal.
- The order was good. Item 0 went first and was committed alone. The audit was its own
  commit, and the proposal for item 7 went to the lead before any code.
- I tested each case on gcc as soon as it was written, then clang. The mutations were
  written right after their tests.

## 2. Inefficiency

- Item 0's investigation was the costliest part. An `strace -c` of the model test ran
  far past a useful time, and I stopped it.
- The case-time script read stdout while `--list` prints to stderr, so its first run
  produced nothing.
- linux-aarch64's runs under qemu-user took 473 s (`gheap_model_test`) and 261 s
  (`sync_rings_test_3`) before the switch fix. They told me little beyond "emulated
  presets are slow", and two sub-items now record that.
- The first build of `hello_web_twin` on clang after the merge ran 180 s and was moved to
  the background. Expected, but it was a wait.
- I ran `mutate.py` without `--quiet` and then searched `build/logs/` by hand to see
  *which* check killed a mutant (section 6). I did that twice.

## 3. Rework

- **Trailers, restructured once after the first footprint.** Cause: I did not apply the
  direction's "out of line" to the release path (`response_done`), only to the write.
- **A mutant survived:** a stream reset for its trailers not released. Cause: the
  oversized-trailer case ran once, so a leaked slot could not show. `tests.md` says a
  fault that costs a resource repeats more often than there are slots. I wrote the case
  without applying that rule; the survivor made me apply it.
- **Three spec entries went stale** after the restructure. I caught them at once with
  `--check-spec`, rewrote them, and reran them.
- **A wrong expectation:** I asserted no content-length on the 40,000-byte trailer
  response. The handler finishes before its head goes out, so the length is declared.
  Cause: I assumed the body crossed a flush, which only the `/trailers-flushed` variant
  does. I then wrote that variant so both paths are covered.
- **An `INFO` macro that does not exist in the harness:** one build error. Cause: I
  assumed doctest's vocabulary.
- **A `short-name` lint failure** on `take_events` after my edit pushed `p` and `r` past
  30 lines. Fixed by moving the new code into `note_section`.
- **The lead's fixes after the merge:** none reported.

## 4. Wasted effort avoided or not

- Item 7 was proposed and stopped as the brief said. Nothing was built that the answer
  changed.
- Item 2 was found stale (the code already did it). I asked the lead before ticking
  rather than adding a behaviour.

## 5. The work product

- **Trailers.** The shape is right for HTTP/2: the hot path pays one null-pointer test
  per check, and all the trailer logic is cold. The remaining +94 on the hot paths is
  the compiler's layout. Zero would need a compile-time signal that a handler calls
  `add_trailer`, and C++ gives none. Not worth more now.
- **The gap left open in passing:** HTTP/2 `response_stream` refusing `add_field` past
  `inline_fields`. It is a real defect for a handler written for HTTP/1.1, which accepts
  them. It should be its own item: construct `more_` with the stream's pool and arena
  memory, then measure, since it is two pointers per stream.
- **`client_response::order`** counts over the span at each completion: O(n) per
  response, O(n^2) per exchange. Fine at the twin's sizes; a counter field would be O(1)
  if exchanges grow.
- **The twin's interleave check** is pinned by a client-side mutant only. No server-side
  mutant serializes the streams and keeps every response, because the core reads frames
  in order and answers a GET when its HEADERS arrive. So the check proves the twin
  *reports* interleaving; the server's part is a structural property, not one a mutant
  can remove.
- **Why `hello_web_qemu --h3` now skips whole without the 0222 curl.** I followed the
  brief's "SKIP (exit 77, as Linux does)" literally, and put the check before boot, as
  chronyd's is. That is not what Linux does: `hello_linux_test.py` appends to a
  `skipped` list (line 717), runs every other check including aioquic's, and reports
  the skip at the end (line 794). The QEMU form loses all of aioquic's HTTP/3 checks,
  and every other check of the test, on a machine without that curl. **It should
  change** to Linux's pattern: run aioquic's checks, then record "curl with HTTP/3 is
  not built" and exit 77 only after everything else passed. It is a few lines in
  `hello_qemu_test.py` (a `skipped` list, the `check_curl` call guarded on `curl_h3`,
  the exit at the end). It does not matter on this machine, which has the curl. I did
  not make the change after the merge, since the lead asked for no builds.

## 6. Scripts and tools

- **`mutate.py` gives no way to see which assertion killed a mutant.** I needed to know
  whether the twin's mutant died on the order checks or on the status codes; it died on
  both for `h2_streams = 1`, and on order alone for the client one. I opened
  `build/logs/<preset>-test-<name>.failed-*.log` by hand twice. Proposal: `mutate.py
  --why-killed` prints, per killed mutant, the first three `check failed:` lines of its
  oracle's output. That would have saved two greps and one rerun without `--quiet`.
- **`footprint.py diff --symbols --base REV` needed the image's target name**, and I
  found it by grepping old self-reviews. Proposal: list the targets `diff` accepts for
  a preset (`footprint.py targets -p PRESET`), or name hello_web and hello_minimal in its
  `--help`.
- **`tools/lint/rewrap.py` on a long Verification list item** (examples/hello-web/README.md)
  rewrapped 80 lines for a one-clause edit. It is correct, but the diff hides the change.
  Not a tool defect; a README whose list item is 80 lines is the issue (section 8).
- **The harness's macro set** (`TEST_CASE`, `CHECK`, `CHECK_EQ`, `REQUIRE`, `SKIP`) is
  in `tests.md`, but I assumed `INFO`. No tool needed; the rule names the set.

## 7. Instructions

- The brief's item 6, "If it is None, SKIP (exit 77, as Linux does)", was ambiguous.
  Linux's form is "skip at the end, after the other checks"; I read it as "exit before
  boot". A brief citing another test's behaviour should name the function or lines it
  means.
- The vtr-worker file's "A case in which a peer's fault costs a resource repeats the
  fault more often than there are slots" is in `tests.md`, not the agent file. I knew it,
  and still wrote the single-round case first. It earns a mention in the trailer or
  reset context of `protocols.md`, or a lint is not practical: the rule needs judgement.
- The footprint rule ("compare the largest changed symbols' callees") worked as meant.
  The first diff showed that `response_done` had been outlined, which pointed at the
  fix.

## 8. Recommendations

- **code:** in `hello_qemu_test.py`, a missing 0222 curl adds a skip reason at the end,
  as hello_linux_test does, instead of exiting before boot. aioquic's HTTP/3 checks then
  still run on a machine without the curl.
- **code (plan item):** HTTP/2 `response_stream` gets `response_more` memory at
  construction, so `add_field` past `inline_fields` works as on HTTP/1.1. Measure
  hello_web first.
- **script:** `mutate.py --why-killed`: the first `check failed:` lines per killed mutant.
- **script:** `footprint.py targets -p PRESET`, or name the image targets in `diff --help`.
- **prompt:** a brief that says "as X does" names the function or lines in X.
- **rule (`tests.md`, "Cases"):** add to the slot-repetition bullet: "a reset or refusal
  path that releases a slot counts", with `http2_streaming_test`'s oversized-trailer case
  as the example.
- **README:** split examples/hello-web/README.md's Verification list items by test file,
  so one edit does not rewrap 80 lines.
