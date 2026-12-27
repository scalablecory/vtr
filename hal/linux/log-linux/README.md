# log-linux

Status: experimental (0.1.0). Decision 0108 (item 23).

Names: target `vtr::log-linux`, include `<vtr/log/system.hpp>`, namespace `vtr::log`: the
Linux side of `log`'s console sink. Its parts are `vtr::log::linux_stderr` in
`<vtr/log/linux.hpp>`.

The log console on a Linux process: `console_logger` is `log::logger` with its clock,
output and sink in one line. Of its parts, `fd_out` writes `log::console_sink`'s lines to
a file descriptor (stderr by default), and `options_for` turns colours on when the
descriptor is a terminal and `NO_COLOR` is unset or empty. Host-OS specific (`write`,
`isatty`, `getenv`): kind `hosted`.

- `console_logger<Config>`: never waits for its reader, unless it is given an output that
  does. `flush()` and its end write what was logged. log-windows has the same class in a
  header of the same path; `log-system` in CMake is the one for the system built for.
- No write raises SIGPIPE, whatever the program does about it. The signal's disposition
  and the thread's mask stay as they are.
- `fd_out::write`: the whole piece, across partial writes and EINTR; any other failure
  drops the rest of the line and is counted, never retried in a spin; a line cut after
  some of it went out is still ended (SGR 0 on a terminal, and a newline).
- Lines dropped are counted (`dropped_lines()`), and the next line written follows a
  notice of how many: `log: 12 lines dropped: the output was not ready`.
- `fd_out::never_blocking(fd)`: an output that never waits for its reader, for a drain
  that shares its core with other work: a pipe, FIFO or terminal through a non-blocking
  open file description of its own (from `/proc/self/fd`, so the shared description
  keeps its flags), a socket through `send(MSG_DONTWAIT | MSG_NOSIGNAL)`; a full one
  drops the line.
- `colors_wanted(is_terminal, no_color)`: the rule alone; `options_for(fd, origin)` and
  `stderr_options(origin)` read the process's state.

API: `vtr/log/system.hpp`, `vtr/log/linux.hpp`. [USAGE.md](USAGE.md) shows it in use.

Untrusted input: none (the field texts are escaped by `log`).
Footprint gate: `log-linux_footprint`.

## Files
- `include/vtr/log/system.hpp`: `console_logger`, `stream`.
- `include/vtr/log/linux.hpp`: `fd_out`, `colors_wanted`, `options_for`, `stderr_options`.
- `src/linux.cpp`: their bodies over `write(2)`, `send(2)`, `open(2)`, `isatty(3)` and
  `getenv(3)`.

## Ownership, cancellation, allocation
`fd_out(fd)` holds a descriptor it does not own and never closes, and its counts.
`never_blocking` on a pipe, FIFO or terminal owns the description it opened and closes it
when destroyed (moved, the new owner does); the caller's descriptor stays open. Nothing
allocates. A write through `fd_out(fd)` on a blocking descriptor blocks the caller (the
log's drain, never a logging call site, but the drain's whole core) while the terminal or
pipe is full; `never_blocking` drops the line instead. There is nothing to cancel.

### Errors
Nothing throws. A failed write (EPIPE, EBADF, EAGAIN on a
non-blocking descriptor, a write of zero bytes) drops what was left of its line (the
rest of its piece, and the later pieces up to the one ending in a newline) and
increments `failures()`: a console's failure is not the logging caller's (decision
0096). A line cut after some of it went out is ended with one more write, `"\x1b[0m\n"`
on a terminal (isatty at construction) or `"\n"`, so neither a colour nor the next line
runs on from it; that write is counted too when it fails.

## Limits and frames
- No limit of its own; `log`'s console passes pieces of at most `console_chunk` bytes.
- No coroutines, no frames.

## Known hazards
- An end without the logger's destructor (`std::exit`, a crash) loses the lines that were
  not flushed.
- A line to a pipe makes two system calls more than one to a file, to hold SIGPIPE back.
- `never_blocking` without `/proc`, or on another user's pipe or terminal, cannot open a
  description of its own. It asks before each write whether there is room, and can wait
  when somebody else takes it in between, or a terminal has less than the piece needs:
  `blocks()` is then true. A regular file or block device
  is always written as it is: its writes wait on the disk, not on a reader.

## Not supported
- Colour detection beyond isatty and NO_COLOR (TERM, terminfo, `FORCE_COLOR`).
- Writing a file the sink opens itself.

## Verification
`tests/log_linux_logger_test.cpp` (10 cases): a reader that has gone raises no SIGPIPE on
a pipe or a socket, waiting or not, or in the middle of a write; a signal that waited
already, for the thread or the process, stays alone, and the thread's mask with it; a pipe
that cannot be opened again is not waited for; `console_logger` on both standard streams,
with a configuration of its own, its flush and its end, which waits for no full pipe and
no stopped terminal, also where they cannot be opened again.

`tests/log_linux_test.cpp`: a whole line, a write larger than the pipe across partial
writes, a write interrupted by a signal and retried, a closed reader (counted twice, no
crash), a full non-blocking pipe (dropped, counted, returns), a failed piece dropping
the rest of its line and ending it (and a line that failed whole leaving no empty line),
a cut line on a pseudo-terminal ending with SGR 0, the drop notice after a stall,
`never_blocking` on a pipe (its own description, the shared one left blocking, a full pipe
dropping, moved and closed once), on a socket (no wait, no SIGPIPE) and on a regular
file, the colour rule's table,
`options_for` on a pipe and on a pseudo-terminal with NO_COLOR unset, set and empty,
and a console sink's line through `fd_out`. Mutations: `tests/mutations.json`.

## Benchmarks

A record's coloured console line written to `/dev/null` takes 405.4 ns. 2026-12-24, AMD
Ryzen 9 5950X (32 hardware threads, not pinned), kernel 6.18.58.1-microsoft-standard-WSL2,
clang 20.1.2 optimized (linux-clang), under the measurement lock at a 1-minute load
average of 0.94 to 1.10, fastest of 5 runs. Reproduce with
`tools/bench/collect.py --preset linux-clang --runs 5 log_linux_bench`. A line through a
pipe has its own benchmark there and no number yet.
