# log-windows: a log that never waits for the console

Click into a Windows console, and its text is selected. From then on, a program that
prints there stands still until you press a key. A server on one thread then answers
nobody. If your program writes [`vtr::log`](../../../libraries/core/log/USAGE.md) to a
console, use this for its output. If it writes to a file, or has nobody waiting for it,
`std::fwrite` does.

## What you get

Link `vtr::log-windows`, and give `log::console_sink` a `console_out` where the log's
guide has a type of its own. It writes from a thread of its own. Your thread copies the
line into a buffer of 64 KiB and goes on, which takes about 0.3 µs, or 8 µs when that
thread sleeps and has to be woken ([README](README.md#benchmarks)).

- **When the console stands still, lines are lost,** and not time. The next line that gets
  through comes after `log: 12 lines dropped: the output was not ready`.
- **Text is UTF-8,** and warnings and errors have colours, on a console and unless
  `NO_COLOR` is set.
- **A panic of vtr's** waits for the lines before it, and ends the program even when the
  console is stuck.

**Let `main` return.** The last lines are written when the `console_out` is destroyed.
They are lost at `std::exit`, at a crash, and at Ctrl+C if you do not handle it. The
[guide of `iocp`](../iocp/USAGE.md) shows a server that does. Only one thread may write,
the one that wrote first.

**Print nothing beside the log.** What your program prints itself, with `printf` for one,
may come before lines that it logged earlier.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

<!-- example: examples/stderr_log.cpp -->
```cpp
// A server's log on a Windows console: coloured there unless NO_COLOR is set, plain in a pipe
// or a file.
#define NOMINMAX // or windows.h makes macros of min and max, and vtr's headers do not compile
#include <windows.h>

#include <chrono>
#include <vtr/io/address.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/windows.hpp>

using namespace vtr;

// The time since Windows started, for the log.
struct steady {
  time::instant now() noexcept {
    return time::instant{
        std::chrono::nanoseconds(std::chrono::steady_clock::now().time_since_epoch()).count()};
  }
};

int main() {
  using log::windows_console::console_out;
  using console = log::console_sink<console_out>;
  steady clock;
  console_out out({.handle = ::GetStdHandle(STD_OUTPUT_HANDLE)}); // without this, standard error
  const log::console_options options = out.console_options(clock.now());
  log::logger<log::config, log::sinks<console>> lg(
      time::clock_ref(clock), log::sinks<console>(console(std::move(out), options)));

  lg.info<log::cat::dhcp, "lease {addr} for {lease_s}s">(
      io::ipv4_address::from_octets(10, 0, 2, 15), 86400u);
  lg.notice<log::cat::ntp, "synchronized, offset {offset}">(time::microseconds(-312));
  lg.warning<log::cat::tls, "handshake failed: alert {alert}">(40u);
  lg.error<log::cat::http, "GET {path} {status}">("/fail", 500u);
  lg.drain_some(8); // hands the lines to the thread that writes them
} // and here that thread writes what it still has
```

<!-- output: examples/stderr_log.out -->
```text
+0.000 I dhcp lease 10.0.2.15 for 86400s
+0.000 N ntp  synchronized, offset -312.000 us
+0.000 W tls  handshake failed: alert 40
+0.000 E http GET /fail 500
```

`dhcp`, `ntp`, `tls` and `http` are categories of vtr's own. How to make yours, and when a
server calls `drain_some`, is in the [guide of
`log`](../../../libraries/core/log/USAGE.md).

On a console the lines are coloured. The program does not show a console that stands
still, but the tests have one, with its text selected.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It does what it promises, on the one Windows 11 machine that its tests ran on. To set it
up takes more words than it should.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `time::clock_ref(clock), log::sinks<console>(console(std::move(out), options)));` breaks
  1: the output, its options, the sink and the list of sinks are four steps. Wanted:
  `log::logger lg(clock, log::windows_console::sink());`.
- "A crash that is not a panic loses the lines in the ring" breaks 4: those are the lines
  that one wants after a crash. Wanted: a handler for crashes that writes them.
