// The logger of one line, and what no output does: raise SIGPIPE when its reader has gone.
#include <vtr/log/drain.hpp>
#include <vtr/log/system.hpp>
#include <vtr/testing/testing.hpp>

#include <csignal>
#include <fcntl.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <termios.h>
#include <thread>
#include <unistd.h>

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
  pipe_pair(const pipe_pair&) = delete;
  pipe_pair& operator=(const pipe_pair&) = delete;
  ~pipe_pair() {
    lose_reader();
    ::close(write_fd);
  }
  void lose_reader() {
    if (read_fd >= 0)
      ::close(read_fd);
    read_fd = -1;
  }
  // What is in the pipe, each line without its time.
  std::string read_lines() const {
    ::fcntl(read_fd, F_SETFL, O_NONBLOCK);
    std::string all, out;
    char part[4096];
    for (ssize_t n = 0; (n = ::read(read_fd, part, sizeof part)) > 0;)
      all.append(part, static_cast<std::size_t>(n));
    for (std::size_t at = 0; at < all.size();) {
      const std::size_t end = all.find('\n', at);
      const std::string line = all.substr(at, end - at);
      out += line.substr(line.find(' ') + 1) + "\n";
      at = end == std::string::npos ? all.size() : end + 1;
    }
    return out;
  }
};

// Another file in place of a standard one, until the end of the scope.
class in_place_of {
public:
  in_place_of(int standard, int fd) : standard_(standard), saved_(::dup(standard)) {
    ::dup2(fd, standard);
  }
  in_place_of(const in_place_of&) = delete;
  in_place_of& operator=(const in_place_of&) = delete;
  ~in_place_of() {
    ::dup2(saved_, standard_);
    ::close(saved_);
  }

private:
  int standard_;
  int saved_;
};

int volatile broken_pipes = 0;

// Counts SIGPIPE in this process, until the end of the scope.
class counts_broken_pipes {
public:
  counts_broken_pipes() {
    broken_pipes = 0;
    struct sigaction count{};
    count.sa_handler = [](int) { broken_pipes = broken_pipes + 1; };
    ::sigaction(SIGPIPE, &count, &before_);
  }
  counts_broken_pipes(const counts_broken_pipes&) = delete;
  counts_broken_pipes& operator=(const counts_broken_pipes&) = delete;
  ~counts_broken_pipes() { ::sigaction(SIGPIPE, &before_, nullptr); }

private:
  struct sigaction before_{};
};

::sigset_t only_broken_pipe() {
  ::sigset_t set;
  ::sigemptyset(&set);
  ::sigaddset(&set, SIGPIPE);
  return set;
}
bool blocked() {
  ::sigset_t now;
  ::pthread_sigmask(SIG_BLOCK, nullptr, &now);
  return ::sigismember(&now, SIGPIPE) == 1;
}
bool waiting() {
  ::sigset_t now;
  ::sigpending(&now);
  return ::sigismember(&now, SIGPIPE) == 1;
}

} // namespace

TEST_CASE("log-linux: a reader that has gone raises no signal, from a pipe or a socket, waiting "
          "or not") {
  const counts_broken_pipes counted;
  pipe_pair pipes, others;
  int pair[2];
  REQUIRE(::socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
  // The pipe's own description is opened while somebody reads.
  lx::fd_out outs[] = {lx::fd_out(pipes.write_fd), lx::fd_out::never_blocking(others.write_fd),
                       lx::fd_out(pair[0]), lx::fd_out::never_blocking(pair[0])};
  pipes.lose_reader();
  others.lose_reader();
  ::close(pair[1]);
  // A plain write does raise it here.
  CHECK(::write(pipes.write_fd, "x", 1) < 0);
  CHECK_EQ(broken_pipes + 0, 1);
  for (lx::fd_out& out : outs) {
    out.write("lost\n");
    out.write("lost\n");
    CHECK_EQ(out.dropped_lines(), 2u);
    CHECK_EQ(broken_pipes + 0, 1);
    CHECK(!blocked()); // and the next one, of somebody else's, arrives
    CHECK(!waiting());
  }
  ::close(pair[0]);
}

TEST_CASE("log-linux: a SIGPIPE that the thread holds back and had waiting stays, and none is "
          "added") {
  const counts_broken_pipes counted;
  pipe_pair pipes;
  lx::fd_out out(pipes.write_fd);
  pipes.lose_reader();
  const ::sigset_t set = only_broken_pipe();
  ::pthread_sigmask(SIG_BLOCK, &set, nullptr);
  out.write("lost\n");
  CHECK(!waiting());
  CHECK(blocked());
  ::raise(SIGPIPE);
  out.write("lost\n");
  CHECK(waiting());
  CHECK(blocked());
  ::pthread_sigmask(SIG_UNBLOCK, &set, nullptr);
  CHECK_EQ(broken_pipes + 0, 1);
}

TEST_CASE("log-linux: a SIGPIPE that waits for the whole process stays, and none is added") {
  const counts_broken_pipes counted;
  pipe_pair pipes;
  lx::fd_out out(pipes.write_fd);
  pipes.lose_reader();
  const ::sigset_t set = only_broken_pipe();
  ::pthread_sigmask(SIG_BLOCK, &set, nullptr);
  ::kill(::getpid(), SIGPIPE);
  out.write("lost\n");
  CHECK(waiting());
  ::pthread_sigmask(SIG_UNBLOCK, &set, nullptr);
  CHECK_EQ(broken_pipes + 0, 1);
}

TEST_CASE("log-linux: a reader that goes in the middle of a long write raises no signal") {
  const counts_broken_pipes counted;
  pipe_pair pipes;
  REQUIRE(::fcntl(pipes.write_fd, F_SETPIPE_SZ, 4096) == 4096);
  lx::fd_out out(pipes.write_fd);
  std::thread reader([&] {
    char page[4096];
    (void)!::read(pipes.read_fd, page, sizeof page); // comes back once the write has begun
    pipes.lose_reader();
  });
  out.write(std::string(6 * 4096, 'x') + "\n");
  reader.join();
  CHECK_EQ(out.dropped_lines(), 1u);
  CHECK_EQ(broken_pipes + 0, 0);
  CHECK(!blocked());
}

TEST_CASE("log-linux: a pipe that cannot be opened again, as another user's, is not waited for") {
  pipe_pair pipes;
  // Four pages: one of them has no room as soon as a byte is in it.
  REQUIRE(::fcntl(pipes.write_fd, F_SETPIPE_SZ, 4 * 4096) == 4 * 4096);
  REQUIRE(::fchmod(pipes.write_fd, 0) == 0);
  lx::fd_out out = lx::fd_out::never_blocking(pipes.write_fd);
  if (!out.blocks())
    SKIP("this user may open any file");
  CHECK_EQ(out.fd(), pipes.write_fd);
  ::alarm(10); // ends the test, should it wait
  const std::string line = std::string(99, 'x') + "\n";
  for (int i = 0; i < 400; ++i)
    out.write(line);
  const std::uint64_t dropped = out.dropped_lines();
  CHECK(dropped >= 400u - 4 * 4096 / line.size());
  CHECK(dropped < 400u);
  (void)pipes.read_lines();
  out.write(line); // the notice of what was dropped comes with it
  CHECK_EQ(out.dropped_lines(), dropped);
  (void)pipes.read_lines();
  out.write(std::string(8 * 4096, 'x') + "\n"); // longer than the pipe
  ::alarm(0);
  CHECK_EQ(out.dropped_lines(), dropped + 1);
  CHECK(pipes.read_lines().size() >= 3 * 4096u); // the part that found room
}

TEST_CASE("log-linux: a console_logger writes to standard error, to standard output when asked, "
          "and never waits") {
  pipe_pair error, output;
  {
    const in_place_of one(2, error.write_fd);
    log::console_logger lg;
    CHECK(!lg.console().out().blocks());
    lg.info<log::cat::http, "GET {path} {status}">("/", 200u);
    lg.flush();
  }
  {
    const in_place_of one(1, output.write_fd);
    log::console_logger lg(log::stream::standard_output);
    CHECK(!lg.console().out().blocks());
    lg.info<log::cat::http, "GET {path} {status}">("/news", 200u);
    lg.flush();
  }
  CHECK_EQ(error.read_lines(), std::string("I http GET / 200\n"));
  CHECK_EQ(output.read_lines(), std::string("I http GET /news 200\n"));
}

TEST_CASE("log-linux: a console_logger's end writes what was logged, and its times start at 0") {
  pipe_pair pipes;
  {
    log::console_logger lg(lx::fd_out(pipes.write_fd));
    CHECK(lg.clock().now() - lg.console().options().uptime_origin < time::seconds(10));
    lg.warning<log::cat::http, "GET {path} {status}">("/old", 404u);
    CHECK_EQ(pipes.read_lines(), std::string());
  }
  CHECK_EQ(pipes.read_lines(), std::string("W http GET /old 404\n"));
}

namespace {
// Logs to `fd`, which takes nothing, and ends the logger; whether a line was lost by its end.
bool ends_with_nothing_taken(int fd) {
  std::uint64_t dropped = 0;
  ::alarm(10); // ends the test, should the end wait
  {
    log::console_logger lg(lx::fd_out::never_blocking(fd));
    lg.info<log::cat::http, "GET {path} {status}">("/", 200u);
    lg.flush();
    dropped = lg.console().out().dropped_lines();
    lg.info<log::cat::http, "GET {path} {status}">("/last", 200u); // the end's own
  }
  ::alarm(0);
  return dropped == 1;
}
} // namespace

TEST_CASE("log-linux: a console_logger's end waits for no full pipe") {
  pipe_pair pipes;
  const int flags = ::fcntl(pipes.write_fd, F_GETFL);
  ::fcntl(pipes.write_fd, F_SETFL, flags | O_NONBLOCK);
  const std::string page(4096, 'x');
  while (::write(pipes.write_fd, page.data(), page.size()) > 0) {
  }
  ::fcntl(pipes.write_fd, F_SETFL, flags);
  CHECK(ends_with_nothing_taken(pipes.write_fd));
  REQUIRE(::fchmod(pipes.write_fd, 0) == 0); // as another user's: not opened again
  CHECK(ends_with_nothing_taken(pipes.write_fd));
}

TEST_CASE("log-linux: a console_logger's end waits for no stopped terminal") {
  const int master = ::posix_openpt(O_RDWR | O_NOCTTY);
  if (master < 0 || ::grantpt(master) != 0 || ::unlockpt(master) != 0)
    SKIP("no pseudo-terminal here");
  const int pty = ::open(::ptsname(master), O_RDWR | O_NOCTTY);
  REQUIRE(pty >= 0);
  REQUIRE(::tcflow(pty, TCOOFF) == 0); // as Ctrl+S does
  CHECK(ends_with_nothing_taken(pty));
  REQUIRE(::fchmod(pty, 0) == 0); // as another user's: not opened again
  CHECK(ends_with_nothing_taken(pty));
  ::tcflow(pty, TCOON);
  ::close(pty);
  ::close(master);
}

namespace {
struct short_ring : log::config {
  static constexpr std::size_t ring_records = 4;
  static constexpr log::level min_level = log::level::debug;
};
} // namespace

TEST_CASE("log-linux: a console_logger takes a configuration, and flush writes what its ring "
          "holds and the count of what it did not") {
  pipe_pair pipes;
  log::console_logger<short_ring> lg{lx::fd_out(pipes.write_fd)};
  for (unsigned i = 0; i < 6; ++i)
    lg.debug<log::cat::http, "page {number}">(i);
  lg.flush();
  CHECK_EQ(pipes.read_lines(), std::string("D http page 0\nD http page 1\nD http page 2\n"
                                           "D http page 3\nW log  dropped 2 records on core 0\n"));
}
