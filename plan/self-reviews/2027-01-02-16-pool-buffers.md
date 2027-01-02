# Self-review: the native TCP's buffers from the pool

2027-01-02, phase 16, decision 0297 step 2. Held merge at `0c424522d`; the reader found
four things to repair, all repaired after it.

- **Process.** The receiving half went in as one commit of 87 files. The window's rule was
  written three times, each judged by frames and trials; a table of "what was told, what is
  aimed at, what lies unread" would have shown the negative window before the reader did.
- **Rework.** The 32-bit link probe failed only after the work was committed: the brief's
  "at its first build" was not kept. Scale 14 followed from "no limit that nobody set";
  what it costs in steps was seen, tested as expected, and not questioned.
- **Lost time.** A new case hung for 120 s and then failed five times, since its stranger
  had no answer yet to read a window from. `m1_sim_stats` was in no set I ran first on
  linux-gcc: `--dependents tcp` has it, `--component-set` does not.
- **Tests.** The page heap's "those freed first" was false for a large surplus, and no test
  said so. Two mutants lived: which range is pushed out, and a second copy.
- **Recommendations.** [agent] A default that fixes a unit is listed with its step as well
  as its cap. [tool] `precheck` of a library that gains a destructor links the 32-bit probe
  first. [code] The sender should keep `snd_nxt_` when a window closes by under a segment.
