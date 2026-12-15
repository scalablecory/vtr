# log-linux

Status: experimental (0.1.0). Decision 0108 (item 23).

Names: target `vtr::log-linux`, include `<vtr/log/linux.hpp>`, namespace
`vtr::log::linux_stderr`: the Linux side of `log`'s console sink.

The log console on a Linux process: `fd_out` writes `log::console_sink`'s lines to a file
descriptor (stderr by default), and `options_for` turns colours on when the descriptor
is a terminal and `NO_COLOR` is unset or empty. Host-OS specific (`write`, `isatty`,
`getenv`): kind `hosted`. It is not a logger of its own; `log` is.

- `fd_out::write`: the whole piece, across partial writes and EINTR; any other failure
  drops the rest and is counted, never retried in a spin.
- `colors_wanted(is_terminal, no_color)`: the rule alone; `options_for(fd, origin)` and
  `stderr_options(origin)` read the process's state.

```cpp
namespace lx = log::linux_stderr;
using console = log::console_sink<lx::fd_out>;
console c(lx::fd_out{}, lx::stderr_options(clock.now()));
```

Example: `examples/stderr_log.cpp` (four records on stderr: coloured on a terminal).

Untrusted input: none parsed here (the field texts are escaped by `log`).
Footprint gate: `log-linux_footprint`.

## Files
- `include/vtr/log/linux.hpp`: `fd_out`, `colors_wanted`, `options_for`, `stderr_options`.
- `src/linux.cpp`: their bodies over `write(2)`, `isatty(3)` and `getenv(3)`.

## Ownership, cancellation, allocation
`fd_out` holds a descriptor it does not own and never closes, and a failure count.
Nothing allocates. A write on a blocking descriptor may block the log's drain (never a
logging call site) while the terminal or pipe is full; there is nothing to cancel.

### Errors
Nothing throws. A failed write (EPIPE with SIGPIPE ignored, EBADF, EAGAIN on a
non-blocking descriptor, a write of zero bytes) drops what was left of its piece and
increments `failures()`: a console's failure is not the logging caller's (decision 0096).

## Limits and frames
- No limit of its own; `log`'s console passes pieces of at most `console_chunk` bytes.
- No coroutines, no frames.

## Known hazards
- With SIGPIPE at its default, a write to a pipe whose reader has gone kills the
  process, as any write does: a host that may lose its reader ignores SIGPIPE.

## Not supported
- Colour detection beyond isatty and NO_COLOR (TERM, terminfo, `FORCE_COLOR`).
- Owning or reopening the descriptor; writing a file the sink opens itself.

## Verification
`tests/log_linux_test.cpp`: a whole line, a write larger than the pipe across partial
writes, a write interrupted by a signal and retried, a closed reader (counted twice, no
crash), a full non-blocking pipe (dropped, counted, returns), the colour rule's table,
`options_for` on a pipe and on a pseudo-terminal with NO_COLOR unset, set and empty,
and a console sink's line through `fd_out`. Mutations: `tests/mutations.json`.

## Benchmarks
Not yet measured on a quiet machine (`log_linux_bench`: a record's coloured console line
written to /dev/null).
