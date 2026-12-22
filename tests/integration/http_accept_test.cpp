// http::serve's accept loop on io_uring kernel sockets with no descriptor free (EMFILE):
// the accept fails no_descriptors as a value, the loop waits for one of its connections to
// end (io::accept_gate) with no timer and no retry before it, and the connection waiting
// in the kernel's backlog is served once one ends. Run in a forked child, since it lowers
// RLIMIT_NOFILE, and bounded by an alarm, so a loop that never wakes fails the case.
#include <cstdio>
#include <cstring>
#include <netinet/in.h>
#include <string>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/server.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/legacy.hpp>

using namespace vtr;

namespace {

struct hello {
  void operator()(const http::request&, http::response& rs) { rs.write("ok"); }
};

// A blocking client socket connected to `port` on loopback; -1 on failure.
int connect_to(std::uint16_t port) {
  const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0)
    return -1;
  ::sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (::connect(fd, reinterpret_cast<const ::sockaddr*>(&a), sizeof a) < 0) {
    ::close(fd);
    return -1;
  }
  return fd;
}

// The lowest descriptor number free now.
int lowest_free() {
  const int fd = ::dup(0);
  ::close(fd);
  return fd;
}

// Sends a request on `fd`.
void ask(int fd) {
  static constexpr char request[] = "GET / HTTP/1.1\r\nHost: t\r\n\r\n";
  (void)::send(fd, request, sizeof request - 1, MSG_NOSIGNAL);
}
// Whether `fd` holds bytes to read.
bool readable(int fd) {
  char byte = 0;
  return ::recv(fd, &byte, 1, MSG_PEEK | MSG_DONTWAIT) > 0;
}
// What `fd` holds once the server answered.
std::string answer(int fd) {
  char buf[512];
  const ::ssize_t n = ::recv(fd, buf, sizeof buf, MSG_DONTWAIT);
  return n > 0 ? std::string(buf, static_cast<std::size_t>(n)) : std::string{};
}

// The child's check: on failure it says which and exits at once, without unwinding the
// server it leaves running.
void need(bool ok, const char* what) {
  if (ok)
    return;
  std::fprintf(stderr, "http_accept: %s\n", what);
  vtr::testing::exit_child(1);
}

// The case's steps, in the child.
void run_case() {
  fixed_buffer_pool<4096, 8> conn_pool;
  fixed_buffer_pool<4096, 8> resp_pool;
  uring::ring ring;
  need(ring.init().has_value(), "ring");
  uring::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  auto listener = uring::legacy::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  need(listener.has_value(), "listen");
  const std::uint16_t port = listener->local_endpoint().port();
  hello h;
  http::server_config cfg;
  http::server_stats stats;
  io::cancel_source stop;
  ex.spawn(http::serve(*listener, ex, ex, conn_pool, resp_pool, h, cfg, stats, 4, stop.token()));
  const int first = connect_to(port);
  const int second = connect_to(port); // both wait in the backlog
  need(first >= 0 && second >= 0, "connect");
  // Room for one descriptor more: the first accept takes it, the second finds none.
  ::rlimit limit{};
  ::getrlimit(RLIMIT_NOFILE, &limit);
  limit.rlim_cur = static_cast<::rlim_t>(lowest_free() + 1);
  need(::setrlimit(RLIMIT_NOFILE, &limit) == 0, "setrlimit");
  exec::event_loop(ex, [&] { return stats.accept_errors != 0; }, ring);
  need(stats.connections == 1 && stats.active == 1, "the first connection is not the one served");
  // The first is served while the loop waits; then it ends.
  ask(first);
  exec::event_loop(ex, [&] { return readable(first); }, ring); // the response's send ended
  need(answer(first).starts_with("HTTP/1.1 200 OK\r\n"), "the first connection's answer");
  ::close(first);
  // Its end wakes the loop: the second is accepted and served.
  exec::event_loop(ex, [&] { return stats.connections == 2; }, ring);
  ask(second);
  exec::event_loop(ex, [&] { return readable(second); }, ring);
  need(answer(second).starts_with("HTTP/1.1 200 OK\r\n"), "the second connection's answer");
  need(stats.accept_errors == 1, "the loop retried before a connection ended");
  ::close(second);
  stop.request_cancel();
  exec::drain(ex, ring);
}

} // namespace

TEST_CASE("http accept, io_uring: with no descriptor free the loop waits for a connection's "
          "end, then serves the one waiting") {
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(5); // a loop that never wakes ends here (the case takes milliseconds)
    run_case();
    vtr::testing::exit_child(0);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(!WIFSIGNALED(status)); // SIGALRM: the loop never woke
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}
