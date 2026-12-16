# Self-review: 12g (g) screenshots in the README

- Date: 2026-12-15
- Task: phase 12g item "(g) Screenshots in the README": a script that boots hello_web
  under QEMU, drives HTTP/1.1 and HTTP/2 traffic, takes the display (an animated GIF,
  added by the owner mid-task) and renders the error pages in a headless browser;
  optimized images under `examples/hello-web/docs/`, shown in both READMEs; decision 0111.
- Branch: worktree-agent-afa8795efd4fd3ff0, final commit 9bd5f482; merged as f212c9dd.
- Lead's merge notes: no conflicts; plan, docs_check, decisions, indexes, readme sources
  and deps ok. The lead asked whether the screen's 00:00:45 UTC was a fixed clock: it was
  the real time (the run was at 16:00 PST). Decision: retake both images later at a
  normal hour, with the error pages once (b) and (c) land; no pinning.

## Process

Reading `hello_qemu_test.py` first was the best step of the session: the lab (netns,
dnsmasq, chronyd), the display device, the monitor socket and the screendump were all
there, and the 800x480 probe through it (19.5 s, its `--save-screen`) showed in the
first ten minutes that OVMF honours `xres/yres` and that scale 1 fills the screen. The
script imports that test's helpers rather than copying them.

What I would do differently:

- Look at the console log of the probe run, not only its picture, before writing the
  script's waits. Two runs failed on things the probe's log already showed: the ready
  line names `vtr.local` (hello.cpp passes `web::mdns`), and the DHCP lease comes about
  10 s after it (DHCP's random first delay).
- Decide the HTTP/2 client before writing the traffic. I started from the brief's
  `curl --http2 --parallel`, then saw that it sends its requests in one burst, so its
  lines cannot interleave with HTTP/1.1's in a set order. The small in-tree client
  (`h2.py`) was right, but its status decoding came only after a run failed on a
  Huffman-coded `201`. Reading `http2/prepared.hpp` (Huffman when it is shorter) first
  would have saved that run.
- Check the picture's text against what the owner wants before the second run. The
  640x480 default I chose cut the status line off (80 columns, the line is about 92), and
  a DNS "server failure" warning showed in yellow on every run until I read dnsmasq's
  query log (an AAAA query refused, with no upstream: fixed by `--filter-AAAA`).
- Tests were written beside each module and run at once, which caught two bugs early
  (`_chunks` reading past IEND, a crop width I had wrong in the test).

## Inefficiency

- Eight full QEMU runs of the script (30 to 50 s each, plus build and optimizer time),
  four of which failed on the things above. Each was cheap, but together about eight
  minutes of waiting and context.
- Mutation runs: the first full spec run took 9 minutes, and two reruns of a single entry
  took about 5 minutes each, because one mutant (`next_code < 8192`) made unittest's
  `assertEqual` diff two 40,000-element lists, which runs until mutate's timeout. The
  whole spec, once fixed, takes 47 s. A tool test should never compare long lists with
  `assertEqual`.
- My shell reproduction of that mutant was blocked twice by the edit hook (an inline
  Python that read a repository file and wrote to the scratchpad, then a `mkdir` in the
  same blocked command), and once failed because `mutate.py` had the file mutated at the
  time. Writing the script to the scratchpad first worked.

## Rework

- The console went from a PNG to an animated GIF mid-task (the owner's direction).
  The PNG code stayed and is now the still. The GIF writer, its capture thread, its tests
  and twenty mutation entries were added. Nothing was thrown away.
- The 640x480 default was changed to 800x480 after the first picture (status line cut).
- The TLS certificate check moved from `self_signed_check.trust` (its own handshake,
  which printed "tls handshake, ALPN (none)" on the screen) to a fingerprint check on
  the HTTP/2 connection's own handshake.
- Four mutants survived the first spec run: an equivalent Paeth tie mutant (replaced by
  one a targeted test kills), a crop background mutant and a non-digit status mutant
  (tests added), and a traffic entry too weak to matter (replaced). Cause: entries
  written from the code before checking which inputs the tests feed.
- After merging, the lead found that the time shown, 00:00:45 UTC, reads as a reset. It
  was real: I took the final set at 16:00 PST without thinking of the UTC hour.

## The work product

- `tools/screenshots/` is four files (screenshots.py about 470 lines, png.py, gif.py,
  h2.py), each with its own test file. The split is right; `screenshots.py` is the only
  one that knows about QEMU and the lab, and it is the only untested part (`take`,
  `boot`), by design: no QEMU in unit tests.
- `screenshots.py` imports `examples/hello-web/tests/hello_qemu_test.py` for the lab.
  A tool depending on an example's test file is a seam the wrong way. Extracting the
  lab setup (tap, chronyd, dnsmasq, boot command, monitor) into `tools/netns/` or a
  shared `hello-web/tests/lab.py` would be cleaner; not urgent.
- The run is not deterministic (QEMU timing, DHCP's delay, step or slew). The retry on
  a slew keeps the NTP step in the pictures. `docs/README.md` names the commit instead
  of a staleness check, as the item allowed.
- The error pages are rendered at device scale 1 (374 px wide). On HiDPI screens they
  look small; rendering at 2 with `width` halved in the README would be sharper for
  about 2.5 times the bytes. Worth doing at the retake.
- The GIF has no optimizer pass (none installed). At 97 KB it does not need one.

## Scripts and tools

- `mutate.py` reported the `assertEqual` diff as "the run timed out (a hang is not a
  failed check)" after its full timeout. A per-entry timeout derived from the oracle's
  baseline time (say 20 times the baseline, at least 30 s) would have flagged it in
  seconds rather than five minutes.
- I waited on background jobs with `tools/wait.py --file OUTPUT --until '^exit'` after
  appending `echo exit $?` to each command; that worked well. A `wait.py --task ID` that
  knows the harness's output path would save composing it.
- A `screenshots.py --keep DIR` that keeps the console log, dnsmasq's log and every
  screendump of a run would have shown the DNS warning's cause at once, instead of a
  temporary debug edit.

## Instructions

- The brief suggested `curl --http2 --parallel` for multiplexed HTTP/2. It multiplexes,
  but in one burst, which defeats "log lines interleaved". A brief that names a tool as
  "e.g." is fine; this one read as the way to do it.
- `.claude/rules/tests.md` says to write mutation entries right after each test. I wrote
  the PNG and HTTP/2 specs after their tests, but ran them only once the GIF work had
  landed, about an hour later. The rule is right; the survivors would have surfaced
  earlier.
- Nothing told me that the time of day of a screenshot run matters. The retake
  sub-item now says when not to run it.

## Recommendations

- [script] `mutate.py`: a per-entry timeout scaled from the baseline time of its oracle.
- [rule] `tests.md`: in a Python tool test, compare long sequences with `assertTrue(a ==
  b, ...)` or by length and first difference, never `assertEqual` (its diff is quadratic).
- [code] Extract hello_web's QEMU lab setup from `hello_qemu_test.py` into a module both
  it and `tools/screenshots/screenshots.py` import.
- [script] `screenshots.py --keep DIR` for the run's logs and screendumps.
- [prompt] For a screenshot or demo item, say what the owner should see (the status line
  whole, no warnings) as a checklist the worker checks each picture against.
