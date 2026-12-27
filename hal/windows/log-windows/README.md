# log-windows

Status: experimental (0.1.0). Windows only. Decision 0214.

Names: target `vtr::log-windows`, include `<vtr/log/system.hpp>`, namespace `vtr::log`:
the Windows side of `log`'s console sink. Its parts are `vtr::log::windows_console` in
`<vtr/log/windows.hpp>`.

`console_logger` is `log::logger` with its clock, output and sink in one line. Of its
parts, `console_out` is an output for `log::console_sink` that never makes the logging
loop wait for the console: `hal/linux/log-linux`'s `never_blocking` for Windows, where a
console's writes always wait. A thread writes; the loop copies each line into a ring and
goes on.

- `console_logger<Config>`: `flush()` and its end hand over what was logged. log-linux has
  the same class in a header of the same path; `log-system` in CMake is the one for the
  system built for.
- A full ring drops the line whole and counts it. The next line that fits follows a notice
  of how many were lost: `log: 12 lines dropped: the output was not ready`.
- UTF-8 on a console whatever its code page, and colours unless `NO_COLOR` is set and not
  empty. The console gets its mode back at the end.
- A panic waits for the log's last lines before it prints, and does not print to a console
  that is stuck, so the process always ends.

API: `vtr/log/system.hpp` (`console_logger`), `vtr/log/windows.hpp` (`console_out`,
`output_options`). [USAGE.md](USAGE.md) shows it in use.

Untrusted input: none (the field texts are escaped by `log`)
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8)

## Files

- `include/vtr/log/system.hpp`: `console_logger`, `stream`.
- `include/vtr/log/windows.hpp`: `console_out` and its options, `standard_output`.
- `src/windows.cpp`: the ring, the writer thread, and what a panic does with them.

## Ownership, cancellation, allocation

A `console_out` owns its ring and its thread, and borrows the handle it writes to. The
constructor allocates the ring, an event and the thread; nothing allocates after that. One
thread writes every line, the one that wrote the first (asserted). The object may be moved
between lines.

The destructor gives the thread `end_wait` to empty the ring, then cancels its write and
waits up to 200 ms more, in which the thread gives the console its mode back. A thread
that Windows cannot free from its write is left behind with the ring, and frees both if
the write ever ends. A write function of the program's own is one I/O call, or one that
begins no second after a cancelled one: Windows' cancel waits for the second and does not
cancel it.

**An end without the destructor**, by `std::exit`, `ExitProcess`, or Windows' own handling
of Ctrl+C and of a closed window, does not hang on a stuck console. But it loses the lines
in the ring and leaves the console in the mode the output set. A program that wants both
keeps the output in `main`'s scope and handles Ctrl+C itself: a handler that rings the
loop's `iocp::doorbell` and lets `main` return.

**A panic**, on any thread:

- It waits while the console takes lines, up to 2 s, then prints its message after them.
- A console that takes nothing for 250 ms is stuck. The panic then aborts without
  printing. Its message is on the panicking thread's stack, for a dump, and goes to the
  debugger if one is attached.
- A console that sticks later, in the panic's own print, is given 5 s: then the writer
  thread aborts.
- Two panics at once do the same side by side, and the first to abort ends the process.
- A panic on the writer thread itself aborts at once, without printing.
- It takes no lock and nothing from the heap, whatever another thread holds.

### Errors

The constructor throws `state_conflict` (`exists`) while another output lives,
`invalid_argument` for a ring under 1 KiB, `out_of_space` or `io_failure` when Windows
refuses the event or the thread, and `std::bad_alloc`. Nothing else throws. A write that
fails is not tried again: it loses what it was given, at most 1 KiB, and counts in
`failures()`; each line it cut counts in `dropped_lines()`.

## Limits and frames

- The ring holds 64 KiB unless `ring_bytes` says otherwise. A longer line is always dropped.
- The thread reserves 256 KiB of address space for its stack.
- One output at a time per process: a second is refused until the first has ended. To
  replace one, end it, then make the next.
- No coroutines, no frames.

## Known hazards

- **A crash that is not a panic loses the lines in the ring**, and so does ending the
  process without destroying the output.
- **A console slower than 4 KiB/s counts as stuck**, since the thread writes up to 1 KiB at
  a time. A panic's message then does not reach the screen.
- **A console whose terminal has stopped reading holds more than writes.** Such is a remote
  session whose network stalls; selecting text in a console's window is not. Windows then
  does not deliver Ctrl+C or the window's close to any program on it. A thread that starts
  meanwhile hangs before its first line, and with it a later `exit` or `_Exit` of the
  process, and `console_out`'s constructor. A panic still ends it. Start threads before the
  log gets busy, or end with `TerminateProcess`.
- **A panic that comes while the output is stuck but the log goes elsewhere prints blind.**
  When the log writes to another output than standard error, nothing says whether standard
  error takes a print. The panic prints and may need the 5 s.
- **A thread left behind gives the console's mode back when its write ends.** An output
  made after it then has its escape sequences shown as text.

## Not supported

- Several producers. A second thread's line panics.
- Text in the console's own code page, and consoles before Windows 10 for colours.

## Verification

All run on Windows (decision 0210 item 5), in the `windows-clang` preset. Mutations:
`tests/mutations.json`.

- `log_windows_test` (18 cases): `console_logger` on both standard streams, with a
  configuration of its own, its flush and its end; order across the ring's end, a pipe
  nobody reads, the notice's place, failed and partial writes, UTF-8, the end with a stuck
  output, in the middle of a slow one's line and with a thread that cannot be ended, and a
  second output refused.
- `log_windows_panic_test` (11 cases): each panic above in a child process, one with another
  thread holding the heap's lock.
- `log_windows_console_test` (6 cases): on a pseudoconsole, colours, UTF-8 and the mode
  given back, also by an end that cuts the log short. With nobody reading it, the log and
  the destructor, in eight processes at once and half of them with the writer's next call
  made before the cancel of its last returns; a panic; four ways to exit. In a console's
  own window, hidden, with its text selected by the window's menu command: Ctrl+C, closing
  the window, `std::exit` and a panic.
- **Not tested**: a user's own selection by mouse, and `OutputDebugStringA` under a debugger
  in this code (a probe did, decision 0214).
- **Not verified**: that the abort leaves a dump. The tests turn error reporting off.

## Benchmarks

`log_windows_bench`, nanoseconds, median of 5 runs, range in brackets. 2026-12-23 on a
Ryzen 9 5950X with Windows 11 build 26300 and the "High performance" power plan; WSL's load
was at most 0.58, Windows' CPU use before each run at most 4.8%:

| | |
|---|---|
| a record's line into the ring, one after another | 308 (302-314) |
| the same after a pause of 400 spins, its cost included | 8,344 (8,327-8,404) |
| the same written by the loop itself | 451 (444-456) |
