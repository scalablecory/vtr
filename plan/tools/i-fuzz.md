# Tools: I. Fuzz

## I. Fuzz

*4 done: [in full](../done/tools.md).*

- [ ] **I4.** `campaign.py --reach`: which seeds reach a named function (by coverage),
  so a worker can show its hand-written seeds hit the path they were written for. (From
  the QUIC and HTTP/3 batch's self-review, 2026-12-24.)

- [ ] **I3.** A tools/fuzz/seed.py that writes binary seeds, since Write cannot. (From
  the F6 findings' self-review, 2026-12-13.)
- [ ] **I64.** `campaign.py --merge` keeps the old corpus files where their coverage is the
  same: one merge took 499 files to 734 and showed 650 changed ones that nobody reads.
  (From the 12m hosts-table self-review, 2026-12-25.)
- [ ] **I61.** `campaign.py` prints how many corpus files its merge wrote, not their names.
- [ ] **I60.** A command that replays a fuzz corpus against another commit's headers and
  lists the inputs whose result differs, to show a fault on old code in one step. (The Pi
  worker, 2026-12-23.)

Done:

- [x] **I63.** `campaign.py` warns when a target ran under 100 inputs a second. (The Windows
  PC's tools batch 12, 2026-12-25; from the 12m audio self-review, part three.)
  - [ ] `audio_rate_fuzz` managed 1,887 inputs in 120 s: it should convert fewer frames for
    each.
