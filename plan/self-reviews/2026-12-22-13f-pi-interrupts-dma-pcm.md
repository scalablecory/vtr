# Self-review: the BCM2837's interrupts, DMA ownership, PWM, PCM and PL011 DMA

1. **Header.** 2026-12-22. Task C of `plan/briefs/windows-pc.md`, batch 1: phase 13f's
   "BCM2837 on QEMU `raspi3b`". Branch `pi`, reviewed at 09bbd90b5; not yet merged into
   main. Lead's notes: accepted; the quarantine, the release and the destructor hold; its
   own gate of `bcm2835`, docs-check and deps pass; the `aarch64-kernel` gate fails in the
   tool, as reported.

2. **Process.** What I would do in another order:
   - **Read QEMU's models before planning the QEMU test.** I wrote a demo in which each
     driver is polled only when its line fires, then five documents that said raspi3b
     completes operations "by their interrupts alone". QEMU's BSC, SPI0 and DMA end every
     operation inside the register write that starts it (`hw/i2c/bcm2835_i2c.c`,
     `hw/ssi/bcm2835_spi.c`, `hw/dma/bcm2835_dma.c`), so no driver ever waits there. An
     hour's reading order cost a hung test and a correction in seven places. `tests.md`
     asks for this reading for back-pressure only. `research/drivers-13f.md` (SPI NOR) had
     more that I read only after the batch: QEMU's `bcm2835_spi` drives no chip select, so
     a flash there answers one command a boot. SPI0's raspi3b test shows bytes moving, and
     nothing of the chip select.
   - **Write the record's promises from the tests, not beside them.** Decision 0215 said a
     lost interrupt "costs the wait until then, never the operation". I had tested that
     for the DMA channel only. For a bus transfer longer than the FIFO it is false
     (timeout at the bound). I found it when I went to add the three missing tests, after
     the report's text was already in my head.
   - **Run the release step at the first commit.** The brief says so; I ran it first in
     the closing gate, five library commits later. It failed on eleven findings.

3. **Inefficiency.**
   - The closing gates ran twice for `bcm2835`: about 9 minutes for three components, then
     6 for `bcm2835` again and `aarch64-kernel` (from the logs' first and last write).
     `gate NAME --only release,lint` takes about 45 s.
   - `check.py gate A,B,C` runs lint and deps once; I ran the three in a loop and paid
     about 74 s of deps for each.
   - `mutate.py --estimate` said 95 and 18 minutes; both runs together took 28 (the log's
     first to last write). I had put them last because of the estimate.
   - `decisions.py governs --write` rewrote 33 records to change two; I put 31 back with
     `git checkout`. `plan/tools.md` has the request (`governs --write NNNN`).

4. **Rework.**
   - The demo hung for its whole timeout: the service task polled before the work was
     submitted, and nobody polled after. Cause: I copied the shape of `uart_demo.cpp`
     without its kick.
   - The flash's identity was expected as `ef 40 14`, from memory of the real part; QEMU's
     table says `ef 50 14` for `w25q80`.
   - PL011 DMA's first mutation run killed 36 of 43. No test filled the port, and part of
     `sleep()` was redundant. The code moved into `pace()` and new cases kill the rest.
   - `valid()` on three configurations came from the release step and showed a gap:
     `pl011_dma_config` took a priority past 15 and a DREQ past 31, though its comment
     gave the range. A range in a comment with no check is the pattern to look for.
   - Decision 0215 first named CS bit 28 for WAITING_FOR_OUTSTANDING_WRITES; it is bit 6.
   - `rewrap.py` folded the README's `Untrusted input:` line, which must stay one line.

5. **The work product.** It would hold up better with two changes, neither urgent:
   - `bsc.hpp`, `spi0.hpp` and `aux_spi.hpp` keep their bodies in the header, while the
     new drivers use `detail/`. The three also repeat one shape (step, bound, release,
     complete). Splitting them is a pure move, for when 13j's E9 converts them.
   - A bus transfer longer than the FIFO depends on its interrupts. A due time at the
     FIFO's refill, as the BSC has for a repeated START, would let it finish without them,
     at the cost of the promptness the option is for. A level line that never fires is a
     broken board, so timeout is the right answer today.

6. **Scripts and tools.**
   - **The gate's false target `raspi3b`.** Confirmed by reading `tools/check.py` and by
     calling `gate_binary` on this preset's `ctest --show-only=json-v1`, with no build. It
     returns the first argument under the component's build directory. A test of another
     component whose image lies elsewhere still passes
     `--dtb build/<preset>/vtr/aarch64-kernel/raspi3b.dtb`, so the tree's basename becomes
     the target: 33 tests give `raspi3b` and 3 give `zcu102`. My batch report blamed
     missing `build-target` labels in the platform's own tests. That was wrong: their
     image comes first and resolves, and several of the 33
     (`freestanding_link_probe_qemu`) have labels. The fix is `.dtb` beside `.a`, `.o` and
     `.obj` in `gate_binary`: a labelled test then resolves to its first label, and an
     unlabelled one is not this component's. Its case goes in
     `tools/tests/test_check_gate.py`. `plan/tools.md` already asks for it; I take it into
     batch 2.
   - **The two surviving mutants of `hal/arm/tests/mutations.json`** (#11 and #12, both
     surviving on the merge base e185f1dbb). Why they survive is from reading the code:
     - #11 drops `gicp->enable(id)` from `bind_spi`; its oracle is
       `kernel_uart_raspi4b_qemu`. That demo kicks its poller by `self_interrupt`, the
       poller calls `rearm_irq`, and `rearm_spi` enables the SPI. So the test proves that
       the line works once it was re-armed, not that binding enabled it.
     - #12 drops the enable from `rearm_spi`; its oracle is
       `kernel_uart_input_zcu102_qemu`. The host types 17 characters and a newline, which
       the UART's FIFO can hold: one interrupt can deliver the whole line, and nothing
       needs the second.
     - The demo's own check (`irqs.device >= rounds`) does not help: `take_pending` counts
       the doorbell SGI of a kick as a device interrupt too.
     - The two oracles look swapped. I ran each mutant against the other's test: #11 with
       `kernel_uart_input_zcu102_qemu`, whose Cadence path has no kick and needs the first
       interrupt, and #12 with `kernel_uart_raspi4b_qemu`, whose 64 rounds need many. Both
       tests then hang until their timeout, with the unmodified tree passing. `mutate.py`
       calls a hang `[INVALID]`, so this shows that the tests depend on the lines, and not
       yet a kill. What is missing is a bound on the demo's waits (`uart_demo.cpp`), so
       that a lost interrupt prints `uart demo FAILED`. Batch 2: the bound and the swap.
   - **Objects from another worktree, through the shared ccache.** The lead found it: in
     this worktree `coro_exceptions_detached_qemu` failed every time, because its trace
     named files under another worktree, so `symbolize.py` could not make them relative
     and `at tests/freestanding/coro_exceptions.cpp:` did not match. After that program's
     object was deleted and rebuilt with `CCACHE_RECACHE=1`, it passes.
     - Cause: `CMakePresets.json` runs `ccache` with `base_dir=${sourceDir}` and
       `hash_dir=false`, so one worktree's object, debug paths included, serves another.
     - How common: I searched this worktree's objects for the paths of other checkouts of
       vtr. 175 of the 201 objects that hold such a path in `build/qemu-aarch64-kernel`
       name one, 120 of 121 in `build/kvm-x86_64`, 15 of 39 in `build/linux-clang` and 14
       of 39 in `build/linux-gcc`. This counts every occurrence in the file, not only
       debug information. A debugger opens the other checkout's source, which may differ.
     - Proposal, not tried: `-ffile-prefix-map=${sourceDir}=<a fixed name>` in
       `vtr_profile`, so an object is the same in every worktree. It also changes
       `__FILE__`, and what `symbolize.py`, `trace_names.py` and debuggers see
       (`-fdebug-prefix-map` changes the debug paths alone; a debugger then needs a source
       map). `hash_dir=true` would end the sharing instead, at the cost of its hits.
   - A mutation run whose spec I did not write told me something only because I ran the
     same entries on the merge base. `mutate.py --only-regressed REV`, or a note of the
     last run's result beside an entry, would have saved the scratch worktree.

7. **Instructions.**
   - `vtr-worker.md`: "Run the release and lint steps of each component that gained a file
     right after its first commit". Clear, and I did not follow it.
   - `check-release` wants new tests as `tests/<component>_<topic>.cpp`. The brief says to
     match "one existing component of the same kind"; `bcm2835`'s older tests are
     ratcheted exceptions (`gpio_test.cpp`), and I matched those. The brief could say that
     the ratcheted files are not the example.
   - `new-library` and `drivers.md` ask for a test on QEMU, but not for a sentence on what
     QEMU's model cannot show. I now write that sentence before the test.

8. **Recommendations.**
   - rule (`tests.md`): the "read QEMU's device model first" bullet covers any claim about
     waiting, completion or an interrupt, not only back-pressure.
   - rule (`drivers.md`): a range in a configuration's comment is enforced by `valid()`,
     with a test at the limit.
   - agent (`vtr-worker.md`): "match one existing component" excludes names and shapes
     that are held by a ratchet.
   - script (`check.py`): `gate_binary` skips `.dtb` (batch 2).
   - script (`mutate.py`): estimates from the last run's recorded times; ours was four
     times too high.
   - code (`cmake/vtr.cmake`): decide on a prefix map, with the evidence in section 6.
   - code (`hal/arm`): the oracles of mutants #11 and #12 (batch 2); then every entry
     whose oracle demo kicks itself deserves the same look.
