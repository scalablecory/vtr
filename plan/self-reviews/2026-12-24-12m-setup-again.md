# Self-review: a second set-up, a wait that opens its line, and the designware guide

## 1. Header

- Date: 2026-12-24.
- Task: `setup-again` (12m batch 14: five sub-items on set-up functions called twice,
  `gpio::edge_latch::end(error)`, `rp1`'s wrappers, decision 0237), then the `designware`
  guide (12l batch 15).
- Branches: `setup-again` (b728130b7, merged as b1e5a27e1) and `designware-guide`
  (314d9500a).
- Lead's notes: `xhci_demo.cpp` conflicted with main's new watch build and was resolved
  the same way on both sides. Windows, Linux, ASan, the kernel, Cortex-M, RISC-V, KVM and
  Pi tests and `ci.sh outer` passed after the merge of `setup-again`. `designware-guide`:
  only `PLAN.md` conflicted, no fixes.

## 2. Process

- Decision 0237 was written as a design in the plan (fc1cc7359) and reviewed for intent
  before it was built. That was right: the review's six points changed the design, not the
  code.
- One round of gates for the whole of `setup-again` cost 1259 s for 15 components. Two
  rounds, as first ordered, would have built most of the same tests twice.
- I listed the mutants after the tests existed. Two of the 28 survived, because their
  oracles, demos that boot, are satisfied by a single interrupt. "Which test fails when a
  wait opens nothing, on each machine?" asked in the design would have shown that
  `aarch64`'s level SPIs had no test that needs a second interrupt.
- In the guide, I opened the register manual only when I wrote the Pico 2 file. That is
  how the I²C driver's `start()` turned out to be impossible on that chip. The board file
  first and the model program second would have found it at the start.

## 3. Inefficiency

- The gate of 1259 s failed in one tidy step on windows-clang, on a test that uses a moved
  object on purpose. `gate NAME --only lint` after `log-windows`' first commit takes about
  a minute and shows it. `vtr-worker.md` says so; I ran it for the Linux components only.
- A mutant on the Pi's interrupt gate dies only by its test's timeout of about 175 s,
  since that demo waits without a bound. It costs that at each run.
- I merged main or the lead's branch three times into `setup-again` in one hour. Each
  merge conflicted in `PLAN.md` and needed `plan.py resolve`, a stage and a commit in
  separate commands.

## 4. Rework

- **`decisions.py governs --write` rewrote about 40 records** that were not mine, since it
  works on the whole tree. I reverted each by name. Cause: I took it for the writing form
  of the check of one record.
- **A specification cited from memory.** 0237 said what a PLIC does with a completion that
  nobody asked for. I flagged it in my report instead of reading the document, which is
  public and one page long on this. Read now: two of the three statements were right, and
  the third, what the gateway does, is not in the specification at all. The record says
  now which part is our reading. A comment in `plic.cpp` claimed the same and is
  corrected.
- **The level-SPI demo first demanded four interrupts** and got five. The record itself
  says that a wait may bring one with nothing to serve. I wrote the check before I had
  thought its consequence through.
- **The first draft of the guide had 14 statements that a reader with the code in hand
  refused.** Most were true of the model and silent about a board: select 0 moves with
  every pin select, a wire must never be driven high, a handler has to turn the interrupt
  off. The first stands in the README under "Known hazards", the second in the comment
  above `i2c_lines`. I wrote the guide from the code that I had just changed and did not
  go through the hazards.
- **The example read the sensor's reset value as -256 degrees.** `hal/ti`'s driver for the
  same part refuses that value, in the first lines of its header.
- The first program came second for one draft, on a reader's advice, and `usage.py status`
  refused it. The reader had not been told that rule.

## 5. The work product

- **0237's gate as a template parameter** held: +0 bytes where no line is shut, and the
  wrong source does not compile. The price is that a function for several machines is a
  template on the source's type. Main's watch demo showed the second price: code written
  meanwhile against the old type stops compiling, which is the wanted behaviour, but only
  on the kernel preset.
- **`fifo_depth`** is a number that a program copies from a manual. It is right as a
  repair. The better shape is the chip's library handing out the block (12m, open).
- `designware_two_sensors.cpp` repeats the bench class of `designware_freezer.cpp`, 14
  lines. With `ti`'s model in a public header, both can use that one: worth doing when the
  models move.

## 6. Scripts and tools

- Three shell scripts of mine did what a tool could. `ex.sh` formats a component's
  examples, builds them on both compilers and the board preset, and writes their outputs.
  Proposed: `usage.py examples NAME`, printing one line for each example and the outputs
  that changed. It would have replaced six runs.
- `decisions.py governs --write` needs a record's number, or to refuse without one.
- `probe.py` could name the library that holds an undefined symbol. The guide's first
  reader needed four tries for `--link coro,allocators-hosted`, and found the second name
  by listing `build/`.
- `mutate.py` could warn when a mutant died by its test's timeout: "killed" hides that the
  test has no bound.

## 7. Instructions

- `vtr-worker.md`: "A decision record names code symbols only after the first build has
  fixed their shape." There is no such line for specifications. Its place is
  `.claude/rules/protocols.md` or the record template: a sentence that cites a
  specification is written with the document open, and names the section.
- `usage-template.md` asks for two readers and does not say what each is for. What worked:
  one who writes a program from the guide alone, one who holds each sentence against the
  code. The first finds what is missing, the second what is wrong. They hardly overlapped.
- The brief for a reader should say which rules of the guide's form are fixed (the first
  program first, the grade at the end), or part of the advice cannot be used.

## 8. Recommendations

- rule: a statement about a specification or a chip is written with the document open; the
  section is named, and what it does not say is marked as our reading.
- skill (`new-library`, the usage template): before a guide goes to its readers, each of
  the README's "Known hazards" is in the guide or left out on purpose; and the drivers of
  the part that an example talks to are read for the values they refuse.
- skill: the two kinds of reader, as in section 7.
- script: `decisions.py governs --write` takes a record's number.
- script: `usage.py examples NAME`.
- script: `probe.py` names the library for an undefined symbol; `mutate.py` reports a kill
  by timeout.
- code: `kernel_bcm_demo` gives up after a bound of its own.
