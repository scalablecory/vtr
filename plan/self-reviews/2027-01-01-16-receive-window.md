# Self-review: the receive window's calculation (0297 step 1)

2027-01-01, phase 16, `plan/adhoc/phase-16-receiving.md`, commits 8140332f3 and 500b81911;
merged without conflicts or fixes.

- **Process.** The trial before the unit tests was right: it threw out two of my rules. But
  its first model of a sender was wrong (slow start grew only when full), seen because ours
  beat the best fixed window. A model gets one row whose answer is known, first.
- **Rework.** I wrote "without the bytes behind a gap: 29 MB/s, with them 88" into the record.
  A surviving mutant showed that two changes had been measured as one (29, 77, 88). Each
  rule needs its own run without it, before the sentence.
- **Tests.** Five of 27 mutants lived, and seven cases failed for reasons of their fixture:
  whole bursts at one moment stand at an edge by chance. Random numbers had hidden that.
- **The product.** No fresh reader, and the header was not built for 32 bits.
- **Tools.** Three commands were refused by the shell-edit hook; `build/` is free, and the
  brief could say so. Recommended (prompt): "scratch output goes to `build/<task>/`".
