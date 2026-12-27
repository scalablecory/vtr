# Changelog: log-windows

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `console_logger` (`vtr/log/system.hpp`): a logger to standard error, standard output or
  any handle in one line. log-linux has the same one, and the component name `log-system`
  stands for the one of the system that is built for. `standard_output()` is the handle.
- Experimental: `console_out`, the log console's output on Windows, written by a thread of
  its own, and a panic that waits for it and never hangs on it (decision 0214).
- A second `console_out` is refused (`state_conflict`, `exists`) while one lives: the end of
  the first turned the console's escape sequences off under it, and a panic lost its last
  lines. New hazard: "A thread left behind gives the console's mode back when its write
  ends".
  Usage guide unchanged: its program makes one output, in `main`.
- Fixed: the end of an output hung for good on a console that nobody reads, more often on
  a busy machine. The writer thread went from its cancelled write to giving the mode back,
  and `CancelSynchronousIo` waits for a call begun before it returns. The thread now asks
  first.
  Usage guide unchanged: it promises the end that this mends.
- A usage guide (`USAGE.md`), with an example whose output is checked.
- Known hazards (README): A crash that is not a panic loses the lines in the ring;
  A console slower than 4 KiB/s counts as stuck;
  A console whose terminal has stopped reading holds more than writes;
  A panic that comes while the output is stuck but the log goes elsewhere prints blind.
