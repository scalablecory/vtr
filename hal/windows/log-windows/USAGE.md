# log-windows: a log that never waits for the console

Click into a Windows console, and its text is selected. From then on, a program that
prints there stands still until you press a key. A server on one thread then answers
nobody. With this library's logger it goes on. A program that has nobody waiting for it is
fine with `printf`.

## What you get

Link `vtr::log-windows` and include `<vtr/log/system.hpp>`. `log::console_logger lg;` is
the whole set-up.

- **It writes to standard error,** or with `lg(log::stream::standard_output)` to standard
  output, or to a file that you opened:
  `lg(log::windows_console::console_out({.handle = file}))`.
- **When the console stands still, lines are lost,** and not time. The next line that gets
  through comes after `log: 12 lines dropped: the output was not ready`, and
  `lg.console().out().dropped_lines()` has the count.
- **Text is UTF-8,** and warnings and errors have colours, on a console and unless
  `NO_COLOR` is set.
- **A panic of vtr's** waits for the lines that were flushed before it, and ends the
  program even when the console is stuck.

**Lines are written when you say so:** at `lg.flush()`, and when the logger is destroyed.
Until then up to 64 lines wait in memory; the log says how many more there were. In a
server on vtr's event loop, the task `log::drain` writes them. A thread of the logger's
own does the writing. Handing it a line takes about 0.3 µs, or 8 µs when that thread
sleeps and has to be woken ([README](README.md#benchmarks)).

**Let `main` return.** The last lines are lost at `std::exit`, at a crash, and at Ctrl+C
if you do not handle it. The [guide of `iocp`](../iocp/USAGE.md) shows a server that does.

**One logger at a time, on one thread.** A second one is refused with an exception.

**Print nothing beside the log.** What your program prints itself, with `printf` for one,
may come before lines that it logged earlier.

**A program for Linux too** links `vtr::log-system`, and its text is the same on both.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

<!-- example: examples/log_windows_first.cpp -->
```cpp
// A server's log: coloured on a console, plain in a pipe or a file.
#include <vtr/io/address.hpp>
#include <vtr/log/system.hpp>

using namespace vtr;

int main() {
  log::console_logger lg(log::stream::standard_output); // without this, standard error

  lg.info<log::cat::dhcp, "lease {addr} for {lease_s}s">(
      io::ipv4_address::from_octets(10, 0, 2, 15), 86400u);
  lg.notice<log::cat::ntp, "synchronized, offset {offset}">(time::microseconds(-312));
  lg.warning<log::cat::tls, "handshake failed: alert {alert}">(40u);
  lg.error<log::cat::http, "GET {path} {status}">("/fail", 500u);
} // and here the lines are written, unless lg.flush() did it before
```

<!-- output: examples/log_windows_first.out -->
```text
+0.00... I dhcp lease 10.0.2.15 for 86400s
+0.00... N ntp  synchronized, offset -312.000 us
+0.00... W tls  handshake failed: alert 40
+0.00... E http GET /fail 500
```

`+0.00...` is the time in seconds since the logger was made. `dhcp`, `ntp`, `tls` and
`http` are categories of vtr's own. How to make yours, and what to log, is in the [guide
of `log`](../../../libraries/core/log/USAGE.md).

On a console the lines are coloured. The program does not show a console that stands
still, but the tests have one, with its text selected.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It does what it promises, on the one Windows 11 machine that its tests ran on.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "A crash that is not a panic loses the lines in the ring" breaks 4: those are the lines
  that one wants after a crash. Wanted: a handler for crashes that writes them.
