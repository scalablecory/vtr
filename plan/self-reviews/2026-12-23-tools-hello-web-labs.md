# Self-review: the interop runner's case list and hello-web's test labs

## 1. Header

- 2026-12-23. `plan/tools.md` J1 to J7; J20, J21, A60, A61 and I60 filed. Brief: the
  lead's message for batch 8.
- Branch `tools`, commits 5aaf7f0cb, 9da28515d and 307e8537e, with origin/main 962e57916
  merged in (8cd5e30d9). Written before the lead's merge, at the lead's request.
- The lead's notes: a mutant for each check that moves; hello.cpp is not ours; no code
  that never ran goes into the batch; the PC's requests are numbered from 60 up.

## 2. Process

- The times of every hello-web test were taken before the first edit, one test at a time.
  That is what showed the 3 s that dnsmasq holds each DHCP offer, which was the largest
  saving of the batch and in no request.
- I put `--no-ping` into every lab at once and ran the suite once. It passed. Only repeats
  showed that 5 of 8 boots with IPv6 had no clock. A change to a peer's timing should be
  repeated five times on the test with the most protocols first.
- That failure was a fault of the product: NTP's start could not lose one reply. I would
  report such a finding on the day's first evidence, as I did, before working round it.

## 3. Inefficiency

- A wait on `pgrep -f PATTERN` in a command that held the pattern itself never ended.
  The agent file already says not to do it. `tail --pid=PID -f /dev/null` is the wait.
- A mutation run of 14 QEMU entries stopped at its 10 minutes with 4 killed. Its
  `--skip-proven` repeat selected all 14, because a CMake file had changed, and `-q` had
  not named the 4. Groups by oracle (`--test NAME`), each of 2 to 6 minutes, ran all 14.
- `hello_web_qemu`'s entries cannot run here: without a curl with HTTP/3 the oracle skips,
  and `mutate.py` then refuses the whole selection (A61).

## 4. Rework

- My J2 commit used `string(REGEX REPLACE)` in quic's `CMakeLists.txt`.
  `tools/cmake_tests.py` cannot read it, so `mutate.py --check-spec` left the test names
  of three presets unchecked, with a note that I read past. A test now fails when this
  tree has a CMake line which it cannot read.
- Two mutants of my first tests were not killed: one check hid behind another, and one
  mutant hung. Both needed another test, not another mutant.
- The merge found that `gate --changed` said "`tools/ci.sh outer` tests them" of the
  components it leaves out. That stopped being true with main's new outer tier, and no
  conflict pointed at it. `grep outer tools/` did.
- Three request numbers collided with main's for the third time. The range from 60 up ends
  that; it should have come with the first collision.

## 5. The work product

- `examples/hello-web/tests/hello_lab.py` holds what four tests and the screenshots each
  had a copy of. `tools/screenshots/screenshots.py` now imports a module out of an
  example's tests, which is the wrong direction. The lab would sit better in `tools/`, but
  the CMake lines that name the tests were not ours. Not worth a move by itself.
- `--rtc`'s two older names stay until the Linux lead applies
  `plan/briefs/windows-pc-patches/hello-lab-options.patch`.

## 6. Scripts and tools

- Test times before and after were cut out of `ctest -V` logs by hand twice.
  `check.py test --times BEFORE.txt` could print the two columns and the total.
- `mutate.py -q` could name the entries it killed when it stops at its limit, since the
  rest has to be selected by hand.
- `rewrap.py` does not refill an item that starts with `- [ ]` (G5).
- A failed hello-web test leaves `/tmp/vtr-hello-*` (about 8 MB each) with nothing that
  says which tree made it. With three workers I could not tell mine from others', so all
  70 (504 MB) stay. The directory's name could hold the worktree's.

## 7. Instructions

Text for the skill, the rules and the worker brief:

- `.claude/agents/vtr-worker.md`, "Background jobs": after "No watch loops, polling, or
  waits on `pgrep -f`", add: "To wait for a process you started, use `tail --pid=PID -f
  /dev/null` under a timeout."
- `.claude/rules/tests.md`, "Running": "A run stops itself after 10 minutes. Split a QEMU
  selection by oracle (`--test NAME`) into runs that `--estimate` puts under 6 minutes."
- `.claude/rules/tests.md`, "The harness": "After a change to a peer's timing in a lab
  (dnsmasq's ping, a delay, a poll), run the test with the most protocols five times: a
  delay can hide a race in the product."
- `.claude/rules/plan.md`, "When work lands": "In `plan/tools.md`, the Windows PC's
  sessions number their requests from 60 up in each bucket; every other session stays
  below 60."
- `.claude/skills/merge-worker/SKILL.md`, the merge: "When a tier or a tool changes what
  it covers, grep `tools/` for its name: messages that promise the old coverage do not
  conflict."

## 8. Recommendations

- agent, rule, skill: the five texts of section 7.
- script: A61, G5, and the times and names of section 6.
- code: netstack should not send from a link-local source to a global address while the
  global one is tentative; then J20 takes 3 s off each IPv6 boot.
