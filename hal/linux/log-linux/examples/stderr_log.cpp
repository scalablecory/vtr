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
