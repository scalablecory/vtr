# Self-review: web's error page on Windows and registered memory for I/O rings

## 1. Header

- 2026-12-23. Phase 13g: the error page's causes on the Microsoft ABI, the silent end of
  `rio_datagram_test`, and `ring::register_memory`.
- Branch `windows`, 7613ab38c to d855b39ec. Pushed with the next batch at 31a6404d6.
- The lead's notes, for both batches: accepted; a trial merge with `pi` conflicts only in
  `PLAN.md` and the decisions index, and eight Linux test programs pass on it.

## 2. Process

- The error page should have been asked about a batch earlier, as the review before this
  one says. Here it was small once started.
- For the silent test the useful step was to build the code of that hour again and run
  that. Today's code had already been cured by another commit, so running it could only
  have shown that nothing was wrong.
- I sized the load for reproducing it by what the processor could take. The count that
  mattered was TCP ports.

## 3. Inefficiency

- **The load run that used up the ports.** 32 programs for five minutes left 8,359 ports
  in TIME_WAIT on the owner's PC, so other programs there may have failed to connect for
  some minutes. One TCP test run takes 23 to 33 ports. A minute of arithmetic would have
  said so. It also produced a second set of failures (185 of 2,308 runs, 58 of them hung)
  that were the load's own and took part of the next batch to explain.
- The lint step failed only at the gate: tidy checked the Windows sources as Linux ones.

## 4. Rework

- **A process that cannot be ended.** A probe removed a registered buffer while a read
  was using it. Windows waits for that read inside the kernel, and `taskkill` does not
  help. Cause: I tried a forbidden order to see what happens, without asking what would
  end the program if it blocked.
- **`cause_of` could end the program.** The first version rethrew inside a `noexcept`
  function when it met a layout it did not know. The next batch replaced that with
  checks that answer "a cause, not named".
- Decision 0212 had said that no registered buffers were wanted; item 9 was rewritten.

## 5. The work product

- Reading causes from the exception's record is sound, but I called the layout of
  `std::exception_ptr` undocumented. The runtime's sources, which Visual Studio installs
  under `crt/src/stl/excptptr.cpp`, state it: a `shared_ptr` to an `EXCEPTION_RECORD`.
  I found that only while designing the traces. The README's hazard should cite it.
- `throw_trace::captures` was made for a system without a capture. If Windows gets one,
  the constant and its patch for web go again.

## 6. Scripts and tools

- A runner for load on Windows, with the number of programs, a time limit and a check of
  TIME_WAIT before it starts, was written by hand three times. `tools/win_load.py TEST
  --jobs 8 --seconds 120` would do, refusing to start above 2,000.
- Registering a source's lint profile with its build guard: `tools/tidy_profiles.py`
  could refuse a `_microsoft.cpp` that no Windows profile has.

## 7. Instructions

- The brief allowed any test program I built and said nothing of what a run uses up. The
  lead's later rule (8 programs, two minutes, TIME_WAIT under 2,000) is the right one and
  is written down only in our messages.

## 8. Recommendations

- rule (`debug-network` or `tests.md`): a load run on somebody's machine states what it
  consumes (ports, handles, memory) before it starts, and stops by that count.
- rule (`tests.md`): before a probe tries an order an API forbids, say what ends the
  program if the call never returns.
- rule (`toolchain.md`): the Microsoft runtime's sources are installed; read them before
  calling a layout undocumented.
- script: `tools/win_load.py`, as above.
