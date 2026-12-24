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

  // guide: log
  using log::linux_stderr::fd_out;
  using console = log::console_sink<fd_out>;
  steady clock;
  const int to = ends[1]; // STDERR_FILENO in your server
  log::logger<log::config, log::sinks<console>> lg(
      time::clock_ref(clock),
      log::sinks<console>(
          console(fd_out::never_blocking(to), log::linux_stderr::options_for(to, clock.now()))));
  // guide: end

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
