// http::serve's accept loop on io_uring kernel sockets with no descriptor free (EMFILE):
// the accept fails no_descriptors as a value, the loop waits for one of its connections to
// end (io::accept_gate) with no timer and no retry before it, and the connection waiting
// in the kernel's backlog is served once one ends: at the descriptor's close where the
// listener reports it (descriptor_freed), which a close waiting for an operation in the
// kernel puts after the connection's end, else at the connection's end. Each case runs in
// a forked child, since it lowers RLIMIT_NOFILE, and bounded by an alarm, so a loop that
// never wakes fails the case.
#include <cstdio>
#include <cstring>
#include <netinet/in.h>
#include <optional>
#include <string>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/uring/net.hpp>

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

// uring's listener without its descriptor_freed(): the accept loop then waits for a
// connection's end (io::accept_gate::connection_ends), as over a listener that has none.
struct gate_only_listener {
  using stream_type = uring::legacy::tcp_listener::stream_type;
  using endpoint_type = uring::legacy::tcp_listener::endpoint_type;
  uring::legacy::tcp_listener* inner;
  auto accept(io::cancel_token token = {}) { return inner->accept(token); }
  endpoint_type local_endpoint() const noexcept { return inner->local_endpoint(); }
};

// The stream a held_close_stream's close() parked, closed when the case says
// (release_held_close): the child's one.
std::optional<uring::tcp_stream> held_close;

// An io_uring stream whose close() is held until the case releases it, as uring's close
// of a stream with an operation still in the kernel is held until that operation ends: the
// connection ends first, and the descriptor's close (with the ring's descriptor_freed)
// comes later, at a moment the case chooses. An idle connection ended by its timeout alone
// does not make that state over uring: the server's read ends at its cancellation's
// completion, so nothing of the descriptor is left in the kernel at the close, and the
// descriptor is already free when the loop sees the connection's end (a loop woken then
// accepts at once, and the case would pass with the wrong wake).
struct held_close_stream : uring::tcp_stream {
  explicit held_close_stream(uring::tcp_stream&& s) noexcept : uring::tcp_stream(std::move(s)) {}
  void close() noexcept {
    if (fd() >= 0)
      held_close.emplace(std::move(static_cast<uring::tcp_stream&>(*this)));
  }
};

// The held close happens now.
void release_held_close() {
  need(held_close.has_value(), "no close was held");
  held_close->close();
  held_close.reset();
}

// uring's listener whose connections are held_close_streams; its descriptor_freed() is
// the ring's, as tcp_listener's.
struct held_close_listener {
  using stream_type = held_close_stream;
  using endpoint_type = io::ipv4_endpoint;
  uring::tcp_listener* inner;
  // The inner accept, its stream made a held_close_stream when it resumes.
  struct accept_awaiter {
    decltype(std::declval<uring::tcp_listener&>().accept()) inner;
    bool await_ready() noexcept { return inner.await_ready(); }
    template <class H>
    auto await_suspend(H awaiting) noexcept {
      return inner.await_suspend(awaiting);
    }
    io::outcome<stream_type> await_resume() {
      io::outcome<uring::tcp_stream> got = inner.await_resume();
      if (!got)
        return std::unexpected(got.error());
      return stream_type(std::move(*got));
    }
  };
  accept_awaiter accept(io::cancel_token token = {}) noexcept { return {inner->accept(token)}; }
  endpoint_type local_endpoint() const noexcept { return inner->local_endpoint(); }
  io::cancel_token descriptor_freed() noexcept { return inner->descriptor_freed(); }
};

// Sets `*out_done` once `d` has passed on `ex`'s clock: a bound for a loop with nothing else
// due.
vtr::task<void> after(exec::executor& ex, time::duration d, bool* out_done) {
  (void)co_await ex.sleep_until(ex.now() + d, {});
  *out_done = true;
}

// What a case runs: a server over the listener the case chose.
struct server_case {
  fixed_buffer_pool<4096, 8> conn_pool;
  fixed_buffer_pool<4096, 8> resp_pool;
  uring::ring ring;
  uring::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  hello handler;
  http::server_config cfg;
  http::server_stats stats;
  io::cancel_source stop;
};

// Room for one descriptor more from now on: the next accept takes it, the one after it
// finds none.
void one_descriptor_left() {
  ::rlimit limit{};
  ::getrlimit(RLIMIT_NOFILE, &limit);
  limit.rlim_cur = static_cast<::rlim_t>(lowest_free() + 1);
  need(::setrlimit(RLIMIT_NOFILE, &limit) == 0, "setrlimit");
}

// The case's steps, in the child: the first connection, served, ends at its client's close;
// with `gate_only`, the loop's wake is the connection's end (connection_ended).
void run_case(bool gate_only) {
  server_case srv;
  need(srv.ring.init().has_value(), "ring");
  auto listener = uring::legacy::listen(srv.ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  need(listener.has_value(), "listen");
  const std::uint16_t port = listener->local_endpoint().port();
  gate_only_listener bare{&*listener};
  if (gate_only)
    srv.ex.spawn(http::serve(bare, srv.ex, srv.ex, srv.conn_pool, srv.resp_pool, srv.handler,
                             srv.cfg, srv.stats, 4, srv.stop.token()));
  else
    srv.ex.spawn(http::serve(*listener, srv.ex, srv.ex, srv.conn_pool, srv.resp_pool, srv.handler,
                             srv.cfg, srv.stats, 4, srv.stop.token()));
  auto& ex = srv.ex;
  auto& ring = srv.ring;
  auto& stats = srv.stats;
  const int first = connect_to(port);
  const int second = connect_to(port); // both wait in the backlog
  need(first >= 0 && second >= 0, "connect");
  one_descriptor_left(); // the first accept takes it, the second finds none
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
  srv.stop.request_cancel();
  exec::drain(ex, ring);
}

// The first connection sends nothing, and idle_timeout ends it; its stream's close is held
// past the connection's end (held_close_stream). The loop waits for the descriptor's close
// (the listener's descriptor_freed), not for the connection's end: woken by that, its
// accept would fail again, the descriptor still taken.
void run_deferred_close() {
  server_case srv;
  srv.cfg.idle_timeout = time::milliseconds(50);
  srv.cfg.linger = time::milliseconds(10);
  need(srv.ring.init().has_value(), "ring");
  auto inner =
      uring::tcp_listener::listen(srv.ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  io::legacy_listener<held_close_listener> listener(held_close_listener{&inner});
  const std::uint16_t port = listener.local_endpoint().port();
  srv.ex.spawn(http::serve(listener, srv.ex, srv.ex, srv.conn_pool, srv.resp_pool, srv.handler,
                           srv.cfg, srv.stats, 4, srv.stop.token()));
  const int idle = connect_to(port);
  const int waiting = connect_to(port); // both wait in the backlog
  need(idle >= 0 && waiting >= 0, "connect");
  one_descriptor_left(); // the idle one takes it, the waiting one finds none
  exec::event_loop(srv.ex, [&] { return srv.stats.accept_errors != 0; }, srv.ring);
  need(srv.stats.connections == 1 && srv.stats.active == 1, "the idle connection is not served");
  // Its timeout ends it, its close held: the loop, given time, does not accept again.
  exec::event_loop(srv.ex, [&] { return srv.stats.active == 0; }, srv.ring);
  need(held_close.has_value(), "the idle connection's close was not held");
  bool waited = false;
  srv.ex.spawn(after(srv.ex, time::milliseconds(50), &waited));
  exec::event_loop(srv.ex, [&] { return waited; }, srv.ring);
  need(srv.stats.accept_errors == 1, "the loop woke at the connection's end, before its close");
  need(srv.stats.connections == 1, "a connection was accepted with no descriptor free");
  // The descriptor's close wakes it: the waiting one is accepted and served.
  release_held_close();
  exec::event_loop(srv.ex, [&] { return srv.stats.connections == 2; }, srv.ring);
  need(srv.stats.accept_errors == 1, "the loop retried before the descriptor's close");
  ask(waiting);
  exec::event_loop(srv.ex, [&] { return readable(waiting); }, srv.ring);
  need(answer(waiting).starts_with("HTTP/1.1 200 OK\r\n"), "the waiting connection's answer");
  ::close(idle);
  ::close(waiting);
  srv.stop.request_cancel();
  exec::drain(srv.ex, srv.ring);
}

// Runs `steps` in a forked child (it lowers RLIMIT_NOFILE) under an alarm, so a loop that
// never wakes fails the case.
template <class Steps>
void in_child(Steps steps) {
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(5); // a loop that never wakes ends here (each case takes under a second)
    steps();
    vtr::testing::exit_child(0);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(!WIFSIGNALED(status)); // SIGALRM: the loop never woke
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

} // namespace

TEST_CASE("http accept, io_uring: with no descriptor free the loop waits for a connection's "
          "end, then serves the one waiting") {
  in_child([] { run_case(false); });
}

TEST_CASE("http accept, io_uring: a connection whose close waits for its read wakes the loop "
          "at the descriptor's close, not at the connection's end") {
  in_child(run_deferred_close);
}

TEST_CASE("http accept: over a listener without descriptor_freed the loop wakes at a "
          "connection's end") {
  in_child([] { run_case(true); });
}
