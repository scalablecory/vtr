# Self-review: phase 12q, each protocol's line lights its own rows, and the new recording

## 1. Header

2026-12-26. Phase 12q (`plan/phase-12q-website.md`), branch
`worktree-agent-a4ddd578665942502`, reviewed at `192793451`: the log row "HTTP/1.1 TLS",
the capture tool's `--recording`, the website's lines, the live recording. The lead merged
it in their own checkout; that merge was not on `origin/main` yet when this was written,
so its commit is not named. Three conflicts, all because the Contour page went first: the
website's README, its `mutations.json` (my entry for `.with` in `contour.css` dropped, its
rule being gone) and the phase file. No fix to the work. The check round was still
running, so what it finds is not in here. Times are local, from git and the logs in
`build/`.

## 2. Process

- **The test that my change broke ran last.** `db823cc65` changed what the console prints,
  at 23:34. `hello_web_qemu` reads those lines, and its first run with the new image was
  at 00:05, after the gate. The images were built from the first footprint diff on
  (23:12): a boot then takes 22 s and would have shown it before the commit.
- **I grepped for the old line, but not in every reader.** I looked at the twins, the
  mutation entries, the READMEs, the showcase and the website. I left out the script tests
  of QEMU, though the worker's file names them ("the `.py` script tests").
- **Asking before building the log row was right.** The question took one message, with
  the four files and the bytes, and the answer brought the case of a throw over TLS, which
  I had not listed.
- **Trying every line of `app_main`, not only the three, was worth it.** It found four
  more lines that lit nothing useful or the wrong rows. One of them (`web::h2{}`, whose
  handshake was off the screen) was the owner's own remark in another place.

## 3. Inefficiency

- One live capture was thrown away: 1,002,980 bytes against a limit of 1,000,000. The
  fixture draft had already been over the limit at the default pacing. I went to the live
  run with too little room, while the other workers were paused for it.
- After the QEMU failure I reasoned from the test's source for three calls before I booted
  with `--keep-console` and read the lines. That boot answered it at once.
- The failing run keeps no console: the lab's directory goes with it, and the log shows
  dnsmasq's lines and the pattern that was missing. So a second boot was needed to see
  anything.

## 4. Rework

| What | Cause |
|---|---|
| `hello_qemu_test.py`'s patterns, after the gate | a reader of the console not searched for, and its test run last |
| the live capture taken twice | the byte budget not worked out from the draft with a margin |
| the connection's row on the display cut off | the longer version text was written into every row before I looked at the display's width; its label says HTTPS already |
| `check_addresses` would have refused every live capture | Python's `ipaddress` counts QEMU's `fec0::` prefix as global; found by running it over a draft, before the live run |
| three new mutation entries survived or hung at first | written before I had traced which test reaches the line |
| footprint figures sent to the lead, then corrected | measured before the last edit of `event_log.hpp`; `db823cc65`'s message still has the old one (-1392, the final figure is -1568) |

## 5. The work product

- The row is a string comparison away from the truth in one place: `connection_status`
  cuts " TLS" off again at the first space. It would be cleaner for the status to take the
  plain version text and only the request's line to add TLS. It is a few lines, worth
  doing when that header is next changed, not alone.
- `hello_web_qemu` asks for lines on a console that drops lines by design. Its own burst
  dropped 42 records in the run that I read. A line that the test asks for once (`/fail`,
  the POST over TLS) fails the test when it is among those. I did not boot an image from
  before the change, so I cannot say whether the four more characters on some lines make
  it more frequent. The test could read `/log`'s counts, or leave a pause before each
  request whose line it needs.
- The website's three lines are tied to the tool's own list of requests (`FINALE`), so the
  recording and the patterns cannot drift apart unseen. That shape is right.
- The recording's size leaves 16% under its limit. The next longer run needs the pacing
  looked at first.

## 6. Scripts and tools

- **`hello_qemu_test.py`: say what was on the console.** On "no log line matching", print
  the lines nearest to the pattern (the same path, whatever the version or status) and any
  "dropped N records" lines. Output: about ten lines. It would have saved the second boot
  and the reading before it.
- **`screenshots.py`: the size against the limit in every draft.** A line such as "835 KB
  of 1000 KB, 16% left", and a warning under 10%. It would have saved the first live
  capture.
- **A search for readers of a printed line:** `tools/check.py list --readers "GET /now
  HTTP/1.1"`, which looks through tests, `.out` files, `USAGE.md`, `lines.toml`, `tools/`
  and mutation specs with the regular expressions' escapes removed. A plain grep for
  `HTTP/1.1` does not find `HTTP/1\.1`, which is how all of these tests write it.
- `check.py test` reports a known skip as `[SKIP]` with its reason. That was clear and
  correct: every other check of `hello_web_qemu` had passed.

## 7. Instructions

- The worker's file has the rule: "Before changing what a program prints (console lines,
  display rows), grep its old lines across every consumer: the twins, the `.py` script
  tests, ...". I did not follow it whole. It does not say that these files write the line
  as a regular expression, so the search needs `HTTP/1\\?\.1`.
- "QEMU runs only when image-specific code changed or the brief names one" reads as a
  reason to leave QEMU to the end. A changed console line is not image-specific code, but
  the image tests are what read it.
- The brief's "No private address of a real network in any picture" was replaced by the
  owner while the work was under way. Nobody could have known that beforehand.

## 8. Recommendations

- **agent:** to the rule on what a program prints, add that script tests hold the line as
  a regular expression (`HTTP/1\.1`), and that one boot of the image test that reads it
  comes before the commit.
- **script:** `hello_qemu_test.py` prints the nearest lines and the drops when a line is
  missing.
- **script:** `screenshots.py` prints the room left under the size limit, and warns under
  10%.
- **code:** `hello_web_qemu` should not depend on a line that the console may drop:
  `/fail` and the POST over TLS are asked for once.
- **code:** `connection_status` takes the plain version text instead of cutting " TLS"
  off.
- **skill (`measure`):** before a quiet window for a capture is asked for, the last draft
  is under its limit by a stated margin.
