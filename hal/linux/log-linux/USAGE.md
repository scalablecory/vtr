# log-linux: a log that never waits for its reader

Your server writes its log to a pipe, and the program at the other end stops reading:
somebody pressed Ctrl+S in the terminal, or the collector hangs. The pipe holds 64 KiB.
Then the next `fprintf(stderr, ...)` waits, and a server on one thread answers nobody. If
your program writes [`vtr::log`](../../../libraries/core/log/USAGE.md) to a terminal or a
pipe, use this for its output. If it writes to a file, or may wait, an output of your own
that calls `std::fwrite` is enough, as in that guide.

## What you get

Link `vtr::log-linux`. It has one type, `fd_out`, the output for `log::console_sink`. A
line took 0.4 µs to `/dev/null` on a Ryzen 9 5950X ([README](README.md#benchmarks)).

- **`fd_out::never_blocking(fd)` loses lines, and not time,** when the reader stands
  still. The next line that gets through comes after
  `log: 12 lines dropped: the output was not ready`; if none does, nobody reads of the
  loss, and `dropped_lines()` has the count. It works for a pipe, a terminal and a socket.
  It does not set `O_NONBLOCK` on your standard error, which the shell that started the
  program shares.
- **`fd_out(fd)` waits,** for ever if the reader never wakes up, and loses nothing. Take
  it for a tool that has nobody to serve.
- **Colours** for warnings and errors come with `options_for(fd, now)`, on a terminal and
  unless `NO_COLOR` is set.

**A file is written as it is:** the write waits for the disk, if it has to.

**Ignore `SIGPIPE`.** When the reader of a pipe has gone, Linux ends a program that writes
to it. After `std::signal(SIGPIPE, SIG_IGN);` the lines are lost, and the server lives.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

Here the reader sleeps while the server serves 200 pages. The pipe is a small one, so that
it is soon full:

<!-- example: examples/stderr_log.cpp -->
```cpp
// A server logs to a pipe, and the program that reads it stands still for a while. The server
// does not: it loses lines, and says how many.
#include <chrono>
#include <cstdio>
#include <fcntl.h>
#include <string>
#include <unistd.h>
#include <vtr/log/linux.hpp>
#include <vtr/log/logger.hpp>

using namespace vtr;

// The time since Linux started, for the log.
struct steady {
  time::instant now() noexcept {
    return time::instant{
        std::chrono::nanoseconds(std::chrono::steady_clock::now().time_since_epoch()).count()};
  }
};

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

  using log::linux_stderr::fd_out;
  using console = log::console_sink<fd_out>;
  steady clock;
  const int to = ends[1]; // STDERR_FILENO in your server
  log::logger<log::config, log::sinks<console>> lg(
      time::clock_ref(clock),
      log::sinks<console>(
          console(fd_out::never_blocking(to), log::linux_stderr::options_for(to, clock.now()))));

  for (unsigned page = 1; page <= 200; ++page) {
    lg.info<log::cat::http, "GET {path} {status}">("/news", 200u);
    lg.drain_some(8);
  }
  std::puts("200 pages served; the reader wakes up, and reads to:");
  read_log(ends[0], 2);

  lg.warning<log::cat::http, "GET {path} {status}">("/old", 404u);
  lg.drain_some(8);
  std::puts("then:");
  read_log(ends[0], 2);
  ::close(ends[0]);
  ::close(ends[1]);
}
```

`...` is the time in seconds:

<!-- output: examples/stderr_log.out -->
```text
200 pages served; the reader wakes up, and reads to:
+... I http GET /news 200
+... I http GET /news 200
then:
log: 54 lines dropped: the output was not ready
+... W http GET /old 404
```

146 lines were in the pipe, 54 were lost, and the server noticed nothing. `http` is a
category of vtr's own. `drain_some(8)` writes up to 8 of the lines that were logged, and
nothing is written without it. How to make your own category, what to log, and how
several threads log is in the [guide of `log`](../../../libraries/core/log/USAGE.md).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

vtr's own web servers log through it. To set it up takes more words than it should.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `log::sinks<console>(console(fd_out::never_blocking(to),` breaks 1: the output, its
  options, the sink and the list of sinks are four steps. Wanted:
  `log::logger lg(clock, log::linux_stderr::sink());`.
- "With SIGPIPE at its default, a write to a pipe whose reader has gone kills the process"
  breaks 5: the program has to know that, and do something about it. Wanted: an output
  that never raises the signal.
