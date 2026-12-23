# Self-review: when the Hyper-V devices demo may write to a disk

1. **Header.** 2026-12-23. Phase 13g, StorVSC: the devices demo's blank rule. Branch
   `hyperv`, from 14cd00668; not yet merged when this was written.
2. **Process.** The decision should have been a function over a block device when the demo
   first wrote to a disk. Inside the demo no test could reach it, and only a second demo
   with the same fault showed it.
3. **Inefficiency.** Six mutation entries took 5 minutes 2 s, most of it for one that
   looped for ever.
4. **Rework.**
   - The mutant that drops the size check made the loop endless, so it was INVALID, not
     killed. It now answers "blank" instead.
   - The test's short reader was a `task`, which is not the awaiter that `io::block_device`
     asks for: one failed build on each compiler.
5. **The work product.** An explicit mark on the disk would be a better rule than zeros. It
   needs the installed runner to write one, which was out of scope. After the demo has
   written, the same disk is no longer blank, so a grown disk is not written to again.
6. **Scripts and tools.** None wanted.
7. **Instructions.** `.claude/rules/tests.md` says that a hang is invalid for a wait's
   deadline; it holds for a loop's bound too.
8. **Recommendations.** Rule (`drivers.md`): a demo that writes to a disk takes its decision
   from a tested function, and says what that function cannot see.
