# HTTP/2's streams from a pool: self-review (2027-01-01, `phase-16-kept-read.md`)

1. **The limit that went had bounded work too, not only places.** I asked what stops Rapid
   Reset without the 100, and wrote "three events go through all streams" into the README
   without asking who starts them and how often. The reader did; repaired in db2c551b6.
2. **A constant was cut without its reason:** 116 remembered resets became 16, and a test of
   my own held the new number, so nothing was red.
3. **Three interop tests broke unseen until `done`:** h2spec skips a case where no limit is
   announced. A changed default needs a grep for the outside tools that read it.
4. **The reader came after the mutations,** against the workers' brief: 11 entries were
   written or run again.
5. **For `vtr-worker.md` and `code.md`:** "a diff that removes a limit says what the old one
   also ended" should add "and which work it bounded".
