# Self-review: 12g (b) NTP loose ends

- **Date:** 2026-12-16
- **Task:** the six open sub-items of phase 12g (b) "Time from NTP": a GCC-broken web
  mutation entry, a case for the step moving `event_`, poll and kisses on `/ntp`, the
  meaning of `offset_s` after a first step (decision 0108 A5, proposed), each UEFI DNS
  hook alone, and a gate for `platforms/web-host`.
- **Branch:** `worktree-agent-ac6806e53d3134227`, merged as a2d679ba.
- **Lead's merge notes:** merged with tests and push pending; no fixes reported. One
  mid-task note: main widened the holdover `/now` bound (`max_offset_s=RTC_SLACK_S +
  2.0`), which my A5 change made obsolete; I kept the default bound at the merge.

## Process

- Items were done in the brief's order, and that order was right for 1 to 3. Item 4
  (what `offset_s` means) should have come before item 3: both edit `time_page.cpp` and
  the web spec, and item 4 rewrote entries item 3 had just run (the `synchronized`,
  stratum and leap mutants moved into `clock_system`), so they ran twice.
- Item 5: I first ran the existing `hello_web_qemu_dns6` against the IPv6-hook mutant (a
  baseline, then the mutant: about 3 minutes). It survived. Reading the code first would
  have saved that run: DHCPv6 answering before the lease binds is visible from the
  RFC 5227 probe delay in the DHCP client, and `console_dhcp_host::changed()` fires the
  address hook at bind. The run did prove the guess, though, so it was not wasted.
- Item 6: writing the four-line plan and sending it before building worked. The lead's
  change (the registry, not a table in `check.py`) cost nothing because nothing was
  built yet.
- The tests ran early for each unit. The gates came at the end, as one gate for
  web, ntp and web-json together (18 min 22 s), after the web-host gate (3 min 52 s).

## Inefficiency

- The three-component gate took 18 minutes, most of it builds on three presets. It was
  required, but web's and web-json's linux-asan builds dominate it. I ran it once, which
  was the minimum.
- The context compaction in the middle of item 6 cost a re-read of `check_release.py`
  and `readme_checks.py`. I could not have avoided it.
- `ci.sh deps` ran three times (the first failed on a docs-check word, "untested", in a
  ticked line; 64 to 70 s each). If I had run `tools/check-deps/docs_check.py` (seconds)
  after ticking, it would have found that before the first deps run.
- I spent a few idle tool calls (`echo`, `true`) while waiting for notices. They cost
  little but bought nothing.

## Rework

- The plan wording "each hook alone is untested" stayed in the ticked line, and
  docs-check refused it. The cause: I ticked by appending "Landed: ..." to the old text
  instead of rewording the first clause. The rule is in `plan/rules.md`; I knew it and
  missed it.
- A web spec entry went stale twice: #88's filter after I renamed a test, and the
  wall-clock entry after `offset_` changed. `--check-spec` caught both, at the cost of a
  rerun each.
- A web-json test used a `has` helper that did not exist in that file. I had assumed it
  from another test file, and wrote a local lambda instead.
- The usage line in `hello_qemu_test.py` went past 100 characters, so py_lint stopped
  the first QEMU run before it started (an `&&` chain). That cost one round trip.
- Main's `max_offset_s=` argument at the merge: no rework, but it would have raised a
  TypeError if the merge had taken main's side. The lead's warning made it visible.

## The work product

- **A5 and `clock_system`:** the page and the JSON now share one view of the system. The
  `time_status` struct still carries the engine's raw `system` beside it, and a caller can
  read the wrong one. Making `clock_system`'s view the struct's only system field would
  remove that trap, but it changes what `time_status` exposes to every host. It should
  wait for the owner's verdict on A5.
- **`--dns6-late`:** it restarts dnsmasq after the routes. That relies on dnsmasq sending
  an unsolicited RA soon after it starts; it did, in 21 to 22 s, in every run I made
  (4). If a future dnsmasq waits for an RS, the test fails by its 60 s timeout rather
  than giving a clear message. A check with its own bound on "RA seen in dnsmasq's log"
  would fail with a better message. That is small and worth doing when the file is next
  touched.
- **Header sets:** `check_header_set` repeats the "Footprint gate:" parsing from
  `check()`. I extracted the shared `SECTIONS` tuple but not the footprint parsing. One
  more extraction would make the two agree by construction. It is small and worth doing.
- **Header-set namespace check:** it greps `namespace vtr::` in the headers itself, not
  through `registry.namespace_of`, because that function needs a `CMakeLists.txt`.
  That is a second namespace scanner. It is acceptable for one header set, but a second
  header set should move this into `registry.py`.
- **Files:** `hello_qemu_test.py` keeps growing: it has four mode flags now and is over
  760 lines. Splitting the DNS lab modes into a `dns_modes.py` beside it would keep each
  mode readable.

## Scripts and tools

- I chained `tools/check.py test A,B -p kvm-x86_64` with `mutate.py --match` for the
  QEMU-oracle entries by hand four times. A `mutate.py --spec F --test NAME --preset P`
  run exists; what I lacked was "run this test's baseline once, then its entries". That
  is already what `--match` does, so no new tool is needed: I should have gone straight
  to `--match`.
- The `readme_image.py measure --build --check` step then needed `measure` (rewrite) and
  `--check` again: three commands. A `measure --build --write` that rewrites and then
  verifies would save the round trip; small.
- `footprint.py diff --symbols --base main` worked well. It built both images in under a
  minute each, and its output fit in a screen.
- `check.py gate` prints no per-step totals for tests apart from builds. The lead asked
  for "the gate's tests time", and I had to add the build and test lines by hand. A
  final line "tests: N s, builds: M s" per preset would answer that directly.

## Instructions

- The brief said "If hello-web's tests on both presets together take over 5 minutes, say
  so". The gate output gives this only as separate lines; see the tool note above.
- `.claude/rules/tests.md` says to trace the path a test's input takes before writing an
  entry. For a QEMU entry, the "path" includes the order of network events in the lab,
  which no source trace shows. A line saying "for a hook or event-order mutant on QEMU,
  check the serial log for the order first" would have saved the dns6 run.
- `plan/rules.md` on ticking: the rule against `untested` under a tick is clear. What I
  missed is that the item's own first clause can say it. A note in `.claude/rules/plan.md`
  ("reword the item's first clause when ticking; docs-check reads the whole line") would
  help.

## Recommendations

- **script:** `check.py gate` ends with a per-preset line of test time and build time.
- **script:** `readme_image.py measure --build --write`: rewrite, then check, in one
  command.
- **rule** (`.claude/rules/plan.md`): when ticking, reword the item's first sentence; a
  ticked line that still says "untested" fails docs-check.
- **rule** (`.claude/rules/tests.md`): for a QEMU mutant about event order (hooks, DNS
  sources), read the serial or dnsmasq log of a baseline run for the order before
  choosing its oracle.
- **code:** `check_release.py`: one helper for the "Footprint gate:" parse, shared by
  `check()` and `check_header_set()`.
- **code:** `hello_qemu_test.py --dns6-late`: a bounded wait for dnsmasq's first RA, with
  its own message.
- **code** (after the owner accepts A5): `time_status` exposes one system view.
