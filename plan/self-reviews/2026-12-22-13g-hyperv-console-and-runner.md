# Self-review: the console that nobody empties, and the runner's new actions

## Header

- Date: 2026-12-22. Task: batch 7 of phase 13g (M9): the x86-64 serial console's stall,
  the wording of 0207's evidence, the runner in `tools/hyperv/`, the CPUID search, a test
  of what the image does at its end, and runs on the real host.
- Plan item: `plan/phase-13g-virtual-machines.md`, the Hyper-V sections.
- Branch: `hyperv`, accepted by the PC's lead at 927b470d3, not merged into main when this
  was written. The lead ran the gates of `x86_64` and `hyperv-x86_64`, docs_check and
  deps, all passing, and `runner_check.ps1` with no failure. It asked for the first two
  sections below and for the note on the runner's clean-up.

## For the Linux lead

**What the console fix still allows.** A far end is live as long as the port takes one
character within each wait of `serial_stall_ticks` (100 ms at 3 GHz). The line looks for
room before each character, so the slowest live reader is one character a wait, not one
FIFO: up to 410 s of the single core for a text of 4,096 characters. At a FIFO of 16 a
wait it is 26 s. These are computed, not measured. A bound for each text, or a budget as
`write_some` has, would end it. The READMEs of `hal/x86_64` and `platforms/hyperv-x86_64`
say it.

**The other consoles have the old bound, for every byte.** Not fixed, and no plan file
that this task may edit fits: please file it.

| Driver | Bound |
|---|---|
| `hal/arm/include/vtr/arm/pl011.hpp` | `max_polls` |
| `hal/cadence/include/vtr/cadence/uart.hpp` | `uart_max_polls` |
| `hal/bcm2835/include/vtr/bcm2835/aux_uart.hpp` | `aux_uart_max_polls` |
| `hal/cortex_m/include/vtr/cortex_m/cmsdk_uart.hpp` | `max_polls` |
| `hal/riscv/include/vtr/riscv/ns16550.hpp` | `max_polls` |

The last was not in my report; I looked after it. Each is 100,000 reads of a status
register. `put` starts again with each character and only counts what it drops. So a
stalled reader costs 100,000 reads a character, and about 410 million for a text of 4,096.
At 100 ns a read, which is assumed and not measured, that is 41 s. The bound is in the
driver's `put`, not in the console, so the fix has another shape than `serial_line.hpp`:
the text's begin has to reach the driver, and a bound in time needs a clock there.
`.claude/rules/tests.md` says that QEMU's PL011 blocks the vCPU on a stalled reader, so
QEMU does not show the fault there; a register model has to.

**hello_web grew by 384 bytes** on kvm-x86_64 against 8ab2f4822: .text +352, .rodata +32.
By symbol it is 354 bytes. About 323 of them are the console: `wait_for_room` 62,
`tell_lost` 39, `console_try_again` 14, 9 of state, and the look before each text and
character, inlined into `print`, `write` and the formatter. The rest is the CPUID search,
which knows Hyper-V's signature. The search cost 207 bytes until `kvm_features` was kept
out of line, because it had been inlined into both callers. `web_app_hyperv` grew by 880
and 64, with the end policy that moved into a header.

## Process

- The console was fixed for QEMU's case and by reading the code. That the real host has
  the fault was found after the fix, by the first run with the new runner: the old image
  answered nothing for 19 s. If the runner had come first, the run would have been the
  reproduction, and the README's "has not been seen" would never have been written.
- The end policy moved from `hyperv.cpp` into `hyperv_app.hpp` as batch 6's self-review
  had proposed. The twin then ran the whole path within an hour. It should have had that
  shape from the start.
- I started the closing gates before the lead had installed the runner, knowing that the
  real host could change the documents and might change code. It did both. Three of the
  four gates ran again.

## Inefficiency

- The first full gate of `x86_64` failed after 181 s on the name of a test file
  (`tests/serial_line_test.cpp`). `gate NAME --only release` says it in 3.5 s. The
  worker's instructions ask for that step right after the first commit; batch 6's
  self-review has the same lapse.
- Several `check.py test` calls did nothing, because one guessed test name in a list of
  five stopped them all (`hyperv_qemu`, `a64_fault_demo_qemu`, `hyperv_demo_qemu`).
- The scripted wait for a mutation run took many calls of three minutes. The time was used
  only once, for `hv_traffic.py`.

## Rework

- **Two weak tests.** Of the first 14 mutants two survived: a count of lost characters is
  visible only after a second stall, which no case had.
- **A mutant that did not build** (`(void)end;` left a parameter unused).
  `mutate.py --check --compile` would have said so in seconds, before the run of minutes.
- **`hyperv_devices_demo` skipped the DVD drive.** It opened its one later disk again for
  every other unit. The run printed disk 5 twice, and I nearly wrote down that a DVD drive
  "is listed and nothing more". Reading the output against the code showed it.
- **Order of events.** `Sort-Object` in Windows PowerShell is not stable, and I had not
  thought of it. The lead's harness found it by running the script; my test in Python only
  compares lists of names. The elevated pipe that lets its server impersonate the runner
  is also the lead's find, in code that I wrote.
- **The lead's harness had one check that could not fail** (each new adapter had the same
  address). I found it while tidying.

## The work product

- `serial_line.hpp` is small and tested on a model, and portable except for its ticks. If
  the other consoles get the same behaviour, it should move to a shared place with a
  `Port` for each, not be copied five times.
- The wait is for each character. For each text would be the better contract, as above. It
  is worth doing when the other consoles are done, not alone.
- `console_try_again()` is an empty function on two AArch64 platforms, for the shared
  panic handler. It goes away if those consoles get the behaviour.
- The runner deletes the VM without waiting for it to be off. One clean-up failed so, and
  the next run repaired it. The fix is a bounded wait in `remove_ours`, for the next time
  that the file is replaced anyway; it is in `tools/hyperv/README.md`.

## Scripts and tools

- `probe.py` (scratch): a request a second through a run's events, with the times that
  were not answered. It made eleven of the runs, and it found the stall. It could be a
  mode of `hv_traffic.py`, `probe`: about 40 lines, output of ten. I did not land it
  because the batch was closing.
- `check.py test A,B,C` should run the names it knows and fail at the end for those it
  does not, or list all unknown names at once. It would have saved three calls.

## Instructions

- "Run the release and lint steps of each component that gained a file right after its
  first commit" is right, and I did not follow it. It is one line among many.
  `check.py gate` could run release first instead, as it takes seconds and the tests take
  minutes: then forgetting the line costs nothing.
- `.claude/rules/compositions.md`: "A host's output sink (a log drain, a console) never
  blocks the executor". No console driver met it for a stalled reader, and nothing checks
  it.

## Recommendations

- code: the five consoles above, with one shared line and a bound for each text.
- script: `check.py gate` runs the release step before the tests.
- script: `check.py test` names every unknown test, and runs the others.
- script: `hv_traffic.py probe`, when the real host is next needed.
- rule (tools): a script that runs elevated is run once whole against stand-ins, not only
  parsed, before anyone is asked to install it.
- code: `remove_ours` waits for Off, at the runner's next replacement.
