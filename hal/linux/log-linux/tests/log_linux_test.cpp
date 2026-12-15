// fd_out over pipes (whole writes, partial writes, EINTR, a closed reader, a full
// non-blocking pipe) and the colour decision on a pipe and a pseudo-terminal.
#include <vtr/log/linux.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/testing/testing.hpp>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <pthread.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <utility>

using namespace vtr;
namespace lx = vtr::log::linux_stderr;

namespace {

struct pipe_pair {
  int read_fd = -1;
  int write_fd = -1;
  pipe_pair() {
    int fds[2];
    REQUIRE(::pipe(fds) == 0);
    read_fd = fds[0];
    write_fd = fds[1];
  }
  ~pipe_pair() {
    if (read_fd >= 0)
      ::close(read_fd);
    if (write_fd >= 0)
      ::close(write_fd);
  }
  std::string read_all_available() const {
    std::string out;
    const int flags = ::fcntl(read_fd, F_GETFL);
    ::fcntl(read_fd, F_SETFL, flags | O_NONBLOCK);
    char buf[4096];
    for (;;) {
      const ssize_t n = ::read(read_fd, buf, sizeof buf);
      if (n <= 0)
        break;
      out.append(buf, static_cast<std::size_t>(n));
    }
    ::fcntl(read_fd, F_SETFL, flags);
    return out;
  }
};

std::atomic<int> signals_seen{0};
void on_signal(int) { signals_seen.fetch_add(1); }

} // namespace

TEST_CASE("log-linux: a line is written whole") {
  pipe_pair pipes;
  lx::fd_out out(pipes.write_fd);
  out.write("hello\n");
  CHECK_EQ(pipes.read_all_available(), std::string("hello\n"));
  CHECK_EQ(out.failures(), 0u);
}

TEST_CASE("log-linux: a write larger than the pipe is finished across partial writes") {
  pipe_pair pipes;
  ::fcntl(pipes.write_fd, F_SETPIPE_SZ, 4096);
  // A blocking pipe write returns short only when a signal interrupts it after part of
  // it went in: the writer fills the pipe, blocks, and a signal cuts that write short.
  struct sigaction sa{};
  sa.sa_handler = &on_signal; // no SA_RESTART
  sigemptyset(&sa.sa_mask);
  struct sigaction old{};
  REQUIRE(::sigaction(SIGUSR1, &sa, &old) == 0);
  signals_seen = 0;
  const std::string big(16 * 1024, 'x');
  lx::fd_out out(pipes.write_fd);
  std::atomic<bool> wrote{false};
  std::thread writer([&] {
    out.write(big);
    wrote = true;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(100)); // let it fill and block
  ::pthread_kill(writer.native_handle(), SIGUSR1);
  ::fcntl(pipes.read_fd, F_SETFL, ::fcntl(pipes.read_fd, F_GETFL) | O_NONBLOCK);
  std::string got;
  char buf[4096];
  for (int step = 0; step < 5000 && got.size() < big.size(); ++step) { // bounded
    const ssize_t n = ::read(pipes.read_fd, buf, sizeof buf);
    if (n > 0) {
      got.append(buf, static_cast<std::size_t>(n));
      continue;
    }
    if (wrote.load())
      break; // the writer gave up with the pipe drained
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  writer.join();
  ::sigaction(SIGUSR1, &old, nullptr);
  CHECK_EQ(signals_seen.load(), 1);
  CHECK_EQ(got.size(), big.size());
  CHECK_EQ(out.failures(), 0u);
}

TEST_CASE("log-linux: a write interrupted by a signal is retried") {
  pipe_pair pipes;
  ::fcntl(pipes.write_fd, F_SETPIPE_SZ, 4096);
  // Fill the pipe, so the next write blocks having written nothing.
  ::fcntl(pipes.write_fd, F_SETFL, ::fcntl(pipes.write_fd, F_GETFL) | O_NONBLOCK);
  std::size_t filled = 0;
  const char block[512] = {};
  for (;;) {
    const ssize_t n = ::write(pipes.write_fd, block, sizeof block);
    if (n <= 0)
      break;
    filled += static_cast<std::size_t>(n);
  }
  ::fcntl(pipes.write_fd, F_SETFL, ::fcntl(pipes.write_fd, F_GETFL) & ~O_NONBLOCK);
  struct sigaction sa{};
  sa.sa_handler = &on_signal; // no SA_RESTART: the blocked write returns EINTR
  sigemptyset(&sa.sa_mask);
  struct sigaction old{};
  REQUIRE(::sigaction(SIGUSR1, &sa, &old) == 0);
  signals_seen = 0;
  lx::fd_out out(pipes.write_fd);
  std::atomic<bool> wrote{false};
  std::thread writer([&] {
    out.write("tail\n");
    wrote = true;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(100)); // let it block
  ::pthread_kill(writer.native_handle(), SIGUSR1);
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  CHECK(!wrote.load()); // still waiting for room, not given up
  std::string got;
  char buf[4096];
  while (!wrote.load() || got.size() < filled + 5) {
    const ssize_t n = ::read(pipes.read_fd, buf, sizeof buf);
    if (n <= 0)
      break;
    got.append(buf, static_cast<std::size_t>(n));
    if (got.size() >= filled + 5)
      break;
  }
  writer.join();
  ::sigaction(SIGUSR1, &old, nullptr);
  CHECK_EQ(signals_seen.load(), 1);
  CHECK_EQ(out.failures(), 0u);
  CHECK(got.ends_with("tail\n"));
}

TEST_CASE("log-linux: a closed reader is a counted failure, not a crash or a spin") {
  pipe_pair pipes;
  ::close(pipes.read_fd);
  pipes.read_fd = -1;
  struct sigaction ign{};
  ign.sa_handler = SIG_IGN;
  struct sigaction old{};
  ::sigaction(SIGPIPE, &ign, &old);
  lx::fd_out out(pipes.write_fd);
  out.write("lost\n");
  out.write("lost again\n");
  ::sigaction(SIGPIPE, &old, nullptr);
  CHECK_EQ(out.failures(), 2u);
}

TEST_CASE("log-linux: a full non-blocking pipe drops the line and returns") {
  pipe_pair pipes;
  ::fcntl(pipes.write_fd, F_SETPIPE_SZ, 4096);
  ::fcntl(pipes.write_fd, F_SETFL, ::fcntl(pipes.write_fd, F_GETFL) | O_NONBLOCK);
  lx::fd_out out(pipes.write_fd);
  const std::string big(16 * 1024, 'y');
  out.write(big); // fills 4096, then EAGAIN
  CHECK_EQ(out.failures(), 1u);
  CHECK_EQ(pipes.read_all_available().size(), 4096u);
}

TEST_CASE("log-linux: a failed piece drops the rest of its line, which still ends; the next "
          "line is whole") {
  pipe_pair pipes;
  ::fcntl(pipes.write_fd, F_SETPIPE_SZ, 4096);
  ::fcntl(pipes.write_fd, F_SETFL, ::fcntl(pipes.write_fd, F_GETFL) | O_NONBLOCK);
  lx::fd_out out(pipes.write_fd);
  // A piece larger than PIPE_BUF may be written in part: 4096 bytes go in, then EAGAIN.
  out.write(std::string(8000, 'a'));
  CHECK_EQ(out.failures(), 1u);
  CHECK_EQ(pipes.read_all_available(), std::string(4096, 'a'));
  // The reader caught up: the line's later pieces are still dropped, its end is not.
  out.write("ccc");
  out.write("ddd\n");
  CHECK_EQ(pipes.read_all_available(), std::string("\n"));
  CHECK_EQ(out.dropped_lines(), 1u);
  // The next line goes after the notice of the one cut.
  out.write("next\n");
  CHECK_EQ(pipes.read_all_available(),
           std::string("log: 1 line dropped: the output was not ready\nnext\n"));
  CHECK_EQ(out.failures(), 1u);
  // A line that fails before any of it went out vanishes whole: no empty line.
  const std::string fill(4096, 'f');
  REQUIRE(::write(pipes.write_fd, fill.data(), fill.size()) == 4096);
  out.write("gone\n");
  CHECK_EQ(out.failures(), 2u);
  CHECK_EQ(pipes.read_all_available(), fill);
  out.write("after\n");
  CHECK_EQ(pipes.read_all_available(),
           std::string("log: 1 line dropped: the output was not ready\nafter\n"));
  CHECK_EQ(out.dropped_lines(), 2u);
}

TEST_CASE("log-linux: lines dropped while the reader stalls are counted, and one notice of "
          "them goes before the next line written") {
  pipe_pair pipes;
  ::fcntl(pipes.write_fd, F_SETPIPE_SZ, 4096);
  ::fcntl(pipes.write_fd, F_SETFL, ::fcntl(pipes.write_fd, F_GETFL) | O_NONBLOCK);
  lx::fd_out out(pipes.write_fd);
  const std::string fill(4096, 'f');
  REQUIRE(::write(pipes.write_fd, fill.data(), fill.size()) == 4096);
  for (int i = 0; i < 12; ++i) {
    out.write("lost ");
    out.write("line\n");
  }
  CHECK_EQ(out.dropped_lines(), 12u);
  CHECK_EQ(pipes.read_all_available(), fill);
  out.write("back\n");
  out.write("again\n");
  CHECK_EQ(pipes.read_all_available(),
           std::string("log: 12 lines dropped: the output was not ready\nback\nagain\n"));
  CHECK_EQ(out.dropped_lines(), 12u);
}

TEST_CASE("log-linux: never_blocking writes a pipe through its own non-blocking description, "
          "and leaves the shared one blocking") {
  pipe_pair pipes;
  ::fcntl(pipes.write_fd, F_SETPIPE_SZ, 4096);
  {
    lx::fd_out moved(-1); // owns nothing until the move below
    {
      lx::fd_out out = lx::fd_out::never_blocking(pipes.write_fd);
      CHECK(!out.blocks());
      CHECK(out.fd() != pipes.write_fd);
      CHECK((::fcntl(pipes.write_fd, F_GETFL) & O_NONBLOCK) == 0);
      out.write("first\n");
      CHECK_EQ(pipes.read_all_available(), std::string("first\n"));
      // Nobody reads: the pipe fills and the rest is dropped, each write returning.
      const std::string line(100, 'z');
      for (int i = 0; i < 100; ++i) {
        out.write(line);
        out.write("\n");
      }
      CHECK(out.dropped_lines() >= 50u);
      const std::size_t got = pipes.read_all_available().size();
      CHECK(got <= 4096u);
      CHECK(got >= 4000u);
      // Moved (constructed, then assigned), the description goes with the output: the
      // moved-from ones end here and must not close it.
      lx::fd_out taken(std::move(out));
      moved = std::move(taken);
    }
    moved.write("after\n");
    CHECK(pipes.read_all_available().ends_with("not ready\nafter\n"));
  }
  // Closed with the output: the pipe's write side is the caller's alone again, and stays open.
  CHECK(::fcntl(pipes.write_fd, F_GETFD) >= 0);
}

TEST_CASE("log-linux: never_blocking on a socket sends without waiting and without SIGPIPE") {
  int pair[2];
  REQUIRE(::socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
  lx::fd_out out = lx::fd_out::never_blocking(pair[0]);
  CHECK(!out.blocks());
  CHECK_EQ(out.fd(), pair[0]);
  out.write("hello\n");
  char buf[16];
  CHECK_EQ(::read(pair[1], buf, sizeof buf), 6);
  // Nobody reads: the socket's buffer fills, and writes return with lines dropped.
  const std::string line(1000, 's');
  for (int i = 0; i < 2000 && out.dropped_lines() == 0; ++i) { // bounded
    out.write(line);
    out.write("\n");
  }
  CHECK(out.dropped_lines() > 0u);
  // The reader gone, SIGPIPE at its default: a counted failure, not a death.
  ::close(pair[1]);
  const std::uint64_t before = out.failures();
  out.write("gone\n");
  CHECK(out.failures() > before);
  ::close(pair[0]);
}

TEST_CASE("log-linux: never_blocking writes a regular file as it is") {
  char path[] = "/tmp/vtr-log-linux-XXXXXX";
  const int fd = ::mkstemp(path);
  REQUIRE(fd >= 0);
  ::unlink(path);
  lx::fd_out out = lx::fd_out::never_blocking(fd);
  CHECK(!out.blocks());
  CHECK_EQ(out.fd(), fd);
  out.write("kept\n");
  char buf[8]{};
  CHECK_EQ(::pread(fd, buf, sizeof buf, 0), 5);
  CHECK_EQ(std::string(buf, 5), std::string("kept\n"));
  ::close(fd);
}

TEST_CASE("log-linux: on a terminal a cut line ends with a colour reset") {
  const int master = ::posix_openpt(O_RDWR | O_NOCTTY);
  if (master < 0 || ::grantpt(master) != 0 || ::unlockpt(master) != 0)
    SKIP("no pseudo-terminal here");
  const int pty = ::open(::ptsname(master), O_RDWR | O_NOCTTY | O_NONBLOCK);
  REQUIRE(pty >= 0);
  ::fcntl(master, F_SETFL, ::fcntl(master, F_GETFL) | O_NONBLOCK);
  lx::fd_out out(pty);
  out.write("\x1b[91m");
  out.write(std::string(1 << 20, 'x')); // the terminal fills: EAGAIN
  CHECK_EQ(out.failures(), 1u);
  // Drain the terminal (the pty moves its data asynchronously: until 50 ms pass quiet).
  char buf[4096];
  for (int quiet = 0, step = 0; quiet < 50 && step < 5000; ++step) { // bounded
    if (::read(master, buf, sizeof buf) > 0) {
      quiet = 0;
      continue;
    }
    ++quiet;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  out.write("end\n"); // the line's last piece: dropped, and the line ended
  std::string got;
  for (int step = 0; step < 2000 && got.find('\n') == std::string::npos; ++step) { // bounded
    const ssize_t n = ::read(master, buf, sizeof buf);
    if (n > 0)
      got.append(buf, static_cast<std::size_t>(n));
    else
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK(got.starts_with("\x1b[0m"));
  CHECK(got.find("end") == std::string::npos);
  CHECK_EQ(out.failures(), 1u);
  ::close(pty);
  ::close(master);
}

TEST_CASE("log-linux: colours only on a terminal, and NO_COLOR set and non-empty turns them off") {
  CHECK(lx::colors_wanted(true, nullptr));
  CHECK(lx::colors_wanted(true, ""));
  CHECK(!lx::colors_wanted(true, "1"));
  CHECK(!lx::colors_wanted(false, nullptr));
  CHECK(!lx::colors_wanted(false, ""));
}

TEST_CASE("log-linux: options_for reads isatty and NO_COLOR") {
  pipe_pair pipes;
  const char* saved = std::getenv("NO_COLOR");
  const std::string saved_value = saved != nullptr ? saved : "";
  ::unsetenv("NO_COLOR");
  CHECK(!lx::options_for(pipes.write_fd, {}).colors); // a pipe
  const int master = ::posix_openpt(O_RDWR | O_NOCTTY);
  if (master < 0 || ::grantpt(master) != 0 || ::unlockpt(master) != 0)
    SKIP("no pseudo-terminal here");
  const int pty = ::open(::ptsname(master), O_RDWR | O_NOCTTY);
  REQUIRE(pty >= 0);
  CHECK(lx::options_for(pty, time::instant{5}).colors);
  CHECK_EQ(lx::options_for(pty, time::instant{5}).uptime_origin.ns, 5);
  ::setenv("NO_COLOR", "1", 1);
  CHECK(!lx::options_for(pty, {}).colors);
  ::setenv("NO_COLOR", "", 1);
  CHECK(lx::options_for(pty, {}).colors);
  ::close(pty);
  ::close(master);
  if (saved != nullptr)
    ::setenv("NO_COLOR", saved_value.c_str(), 1);
  else
    ::unsetenv("NO_COLOR");
}

TEST_CASE("log-linux: a console sink over fd_out writes its lines to the descriptor") {
  pipe_pair pipes;
  struct clock0 {
    time::instant now() noexcept { return time::instant{1'250'000'000}; }
  } clock;
  using console = log::console_sink<lx::fd_out>;
  log::logger<log::config, log::sinks<console>> lg(
      time::clock_ref(clock), log::sinks<console>(console(lx::fd_out(pipes.write_fd),
                                                          lx::options_for(pipes.write_fd, {}))));
  lg.info<log::cat::http, "GET {path} {status}">("/", 200u);
  lg.drain_some(1);
  CHECK_EQ(pipes.read_all_available(), std::string("+1.250 I http GET / 200\n"));
}
