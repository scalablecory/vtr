# Changelog: log-linux

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `console_logger` (`vtr/log/system.hpp`): a logger to standard error, standard output or
  any descriptor in one line. log-windows has the same one, and the component name
  `log-system` stands for the one of the system that is built for.
- No write of `fd_out` raises SIGPIPE any more, on a pipe, a FIFO or a socket: a reader
  that has gone is a counted failure, whatever the program does about the signal. A
  socket given to `fd_out(fd)` is written with `send(2)`.
- `fd_out::never_blocking` on another user's pipe or terminal, or without `/proc`, drops a
  line that finds no room. It waited for the reader.
- A usage guide (`USAGE.md`), and an example whose reader stands still.
- `fd_out::never_blocking`: a pipe, FIFO or terminal written through a non-blocking
  description of its own, a socket with `MSG_DONTWAIT | MSG_NOSIGNAL`; `blocks()`.
  `fd_out` is movable and counts the lines it drops (`dropped_lines()`), writing a notice
  of them before the next line that goes out.

- A failed write drops the rest of its line, not only of its piece, and a line cut after
  some of it went out is ended (SGR 0 on a terminal, and a newline).
- Experimental: `fd_out`, the log console's output to a file descriptor (stderr by
  default), and the colour rule from isatty and NO_COLOR (decision 0108 item 23).
