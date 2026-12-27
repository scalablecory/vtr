# log-linux: a log that never waits for its reader

Your server writes its log to a pipe, and the program at the other end stops reading:
somebody pressed Ctrl+S in the terminal, or the collector hangs. The pipe holds 64 KiB.
Then the next `fprintf(stderr, ...)` waits, and a server on one thread answers nobody. If
the collector ends instead, Linux ends your server too. With this library's logger
neither happens. A tool that prints a few lines and has nobody to serve is fine with
`fprintf`.

## What you get

Link `vtr::log-linux` and include `<vtr/log/system.hpp>`. `log::console_logger lg;` is the
whole set-up.

- **It writes to standard error,** or with `lg(log::stream::standard_output)` to standard
  output, or to any descriptor: `lg(log::linux_stderr::fd_out::never_blocking(fd))`.
- **When the reader stands still, lines are lost,** and not time. The next line that gets
  through comes after `log: 12 lines dropped: the output was not ready`; if none does,
  `lg.console().out().dropped_lines()` has the count.
- **When the reader goes, the program lives.** No line raises `SIGPIPE`, and the rest of
  the program keeps the signal as it was.
- **Colours** for warnings and errors come on a terminal, unless `NO_COLOR` is set.

**Lines are written when you say so:** at `lg.flush()`, and when the logger is destroyed.
Until then up to 64 lines wait in memory; the log says how many more there were. They are
lost at `std::exit` and at a crash. In a server on vtr's event loop, the task `log::drain`
writes them.

**A file is written as it is:** the write waits for the disk, if it has to.

**To lose nothing, wait:** `lg(log::linux_stderr::fd_out(fd))` waits for the reader, for
ever if it never wakes up. Flush before 64 lines have gathered.

**Another user's pipe or terminal** (after `sudo -u`) cannot be opened again, which is how
the logger gets a pipe that never waits. It then looks for room before each piece of a
line. That can still wait when somebody else fills the pipe in between, or a terminal is
almost full; `lg.console().out().blocks()` tells you.

**A program for Windows too** links `vtr::log-system`, and its text is the same on both.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

<!-- example: examples/log_linux_first.cpp -->
```cpp
// A server's log: coloured on a terminal, plain in a pipe or a file.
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

<!-- output: examples/log_linux_first.out -->
```text
+0.00... I dhcp lease 10.0.2.15 for 86400s
+0.00... N ntp  synchronized, offset -312.000 us
+0.00... W tls  handshake failed: alert 40
+0.00... E http GET /fail 500
```

`+0.00...` is the time in seconds since the logger was made. `dhcp`, `ntp`, `tls` and
`http` are categories of vtr's own. How to make yours, what to log, and how several
threads log is in the [guide of `log`](../../../libraries/core/log/USAGE.md).

### When nobody reads

Here the reader sleeps while the server serves 200 pages, and later it ends. The pipe is a
small one, so that it is soon full:

<!-- example: examples/stderr_log.cpp -->
```cpp
// A server logs to a pipe. The program that reads it stands still for a while, and then it is
// gone. The server goes on both times: it loses lines, and says how many.
#include <cstdio>
#include <fcntl.h>
#include <string>
#include <unistd.h>
#include <vtr/log/system.hpp>

using namespace vtr;

// Shows the last `lines` lines of what has come through the pipe.
void read_log(int pipe, int lines) {
  std::string text(1 << 16, '\0');
  const ssize_t got = ::read(pipe, text.data(), text.size());
  text.resize(got > 0 ? static_cast<std::size_t>(got) : 0);
  std::size_t from = text.size();
  for (; from > 0; --from)
    if (text[from - 1] == '\n' && lines-- == 0)
      break;
  std::fputs(text.c_str() + from, stdout);
}

int main() {
  int ends[2];
  if (::pipe(ends) != 0)
    return 1;
  ::fcntl(ends[1], F_SETPIPE_SZ, 4096); // a small one, which is soon full

  // In your server: log::console_logger lg;
  log::console_logger lg(log::linux_stderr::fd_out::never_blocking(ends[1]));

  for (unsigned page = 1; page <= 200; ++page) {
    lg.info<log::cat::http, "GET {path} {status}">("/news", 200u);
    lg.flush();
  }
  std::puts("200 pages served; the reader wakes up, and reads to:");
  read_log(ends[0], 2);

  lg.warning<log::cat::http, "GET {path} {status}">("/old", 404u);
  lg.flush();
  std::puts("then:");
  read_log(ends[0], 2);

  ::close(ends[0]); // the reader ends
  lg.info<log::cat::http, "GET {path} {status}">("/news", 200u);
  lg.flush();
  std::printf("nobody reads any more, and the server lives: %llu lines lost in all\n",
              static_cast<unsigned long long>(lg.console().out().dropped_lines()));
  ::close(ends[1]);
}
```

<!-- output: examples/stderr_log.out -->
```text
200 pages served; the reader wakes up, and reads to:
+... I http GET /news 200
+... I http GET /news 200
then:
log: 54 lines dropped: the output was not ready
+... W http GET /old 404
nobody reads any more, and the server lives: 55 lines lost in all
```

146 lines were in the pipe, 54 were lost while the reader slept and one after it had gone.
The server noticed nothing.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

vtr's own web servers log through its output.
