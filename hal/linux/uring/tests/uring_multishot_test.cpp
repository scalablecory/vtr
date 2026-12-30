// uring::multishot_listener (multishot.hpp): one IORING_ACCEPT_MULTISHOT request delivers
// several connections; connections completed while no accept waits are held in the
// listener's queue, in order, at most its limit, and past it (or with the queue's memory
// refused) closed and counted at once; the request is submitted again after the kernel ends
// it; cancellation and close end it without leaving a slot behind. Driven by a plain loop on
// the ring, as uring_descriptor_test; clients are plain blocking sockets (the backlog takes
// their connect).
#include <vtr/allocators/pages.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/listener_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/multishot.hpp>

#include <cerrno>
#include <cstdio>
#include <netinet/in.h>
#include <optional>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <type_traits>
#include <unistd.h>

using namespace vtr;

namespace {

const io::ipv4_address loopback = io::ipv4_address::from_octets(127, 0, 0, 1);
using listener_type = uring::multishot_listener<uring::tcp_listener>;

listener_type listen_on(uring::ring& r, std::uint32_t limit) {
  return listener_type(uring::tcp_listener::listen(r, {loopback, 0}), limit);
}

// A connected client socket (blocking: the backlog takes it), or -1.
int connect_to(const listener_type& listener) {
  const int c = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  const ::sockaddr_in at = uring::to_sockaddr(listener.local_endpoint());
  if (c < 0 || ::connect(c, reinterpret_cast<const ::sockaddr*>(&at), sizeof at) < 0)
    return -1;
  return c;
}
int client_of(const listener_type& listener) {
  const int c = connect_to(listener);
  VTR_ASSERT(c >= 0);
  return c;
}
// The client's own port: the accepted stream's peer port.
std::uint16_t port_of(int client) {
  ::sockaddr_in a{};
  ::socklen_t n = sizeof a;
  VTR_ASSERT(::getsockname(client, reinterpret_cast<::sockaddr*>(&a), &n) == 0);
  return ntohs(a.sin_port);
}
// Whether the server closed the client's connection (end of stream or a reset).
bool closed_by_server(int client) {
  char byte = 0;
  const ::ssize_t n = ::recv(client, &byte, 1, MSG_DONTWAIT | MSG_PEEK);
  return !(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
}

// What one accept got: a stream's peer port, or the code.
struct accept_seen {
  bool done = false;
  std::uint16_t peer = 0;
  io::error code = io::error::io_failure;
};
task<void> accept_one(listener_type& listener, io::cancel_token token, accept_seen* out) {
  try {
    auto s = co_await listener.accept(token);
    if (s)
      out->peer = s->peer_endpoint().port();
    else
      out->code = s.error();
  } catch (const vtr::failure&) {
    out->code = io::error::io_failure;
  }
  out->done = true;
}

// Waits on the ring until `until` holds, at most two seconds; whether it does.
template <class Pred>
bool wait_for(uring::ring& r, Pred until) {
  for (int i = 0; i < 200 && !until(); ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  return until();
}

// The system pages, refused while `refuse` is set (the queue's growth, after the ring took
// its slots and descriptor table).
struct refusing_pages {
  bool refuse = false;
  static void* take(void* ctx, std::size_t bytes) noexcept {
    return static_cast<refusing_pages*>(ctx)->refuse ? nullptr : alloc::pages::allocate(bytes);
  }
  static void give(void*, void* memory, std::size_t bytes) noexcept {
    alloc::pages::deallocate(memory, bytes);
  }
  io::op_page_source source() noexcept { return {this, &take, &give}; }
};

} // namespace

TEST_CASE("uring multishot: one submission delivers several connections") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  auto listener = listen_on(r, 8);
  const std::uint64_t sqes = r.stats().sqes;
  int clients[3];
  for (int& c : clients) {
    accept_seen seen;
    start_detached(accept_one(listener, {}, &seen));
    c = client_of(listener);
    REQUIRE(wait_for(r, [&] { return seen.done; }));
    CHECK_EQ(seen.peer, port_of(c));
  }
  CHECK_EQ(listener.stats()->submissions, 1u);
  CHECK_EQ(listener.stats()->accepted, 3u);
  CHECK_EQ(r.stats().sqes - sqes, 1u); // one SQE for the three
  CHECK_EQ(r.table().in_use(), 1u);    // the request, still in the kernel
  for (const int c : clients)
    ::close(c);
}

TEST_CASE("uring multishot: connections completed with no accept waiting are held in order") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  auto listener = listen_on(r, 8);
  accept_seen first;
  start_detached(accept_one(listener, {}, &first)); // submits the request
  const int c0 = client_of(listener);
  REQUIRE(wait_for(r, [&] { return first.done; }));
  int later[3];
  for (int& c : later)
    c = client_of(listener);
  REQUIRE(wait_for(r, [&] { return listener.stats()->accepted == 4; }));
  CHECK_EQ(listener.stats()->queued, 3u);
  for (const int c : later) {
    accept_seen seen;
    start_detached(accept_one(listener, {}, &seen));
    CHECK(seen.done); // at once, from the queue
    CHECK_EQ(seen.peer, port_of(c));
  }
  CHECK_EQ(listener.stats()->queued, 0u);
  CHECK_EQ(listener.stats()->queue_peak, 3u);
  CHECK_EQ(listener.stats()->submissions, 1u);
  ::close(c0);
  for (const int c : later)
    ::close(c);
}

TEST_CASE("uring multishot: a connection past the queue's limit is closed and counted at once") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  auto listener = listen_on(r, 2);
  accept_seen first;
  start_detached(accept_one(listener, {}, &first));
  const int c0 = client_of(listener);
  REQUIRE(wait_for(r, [&] { return first.done; }));
  int later[3];
  std::uint64_t expected = 1;
  for (int& c : later) { // one at a time, so the kernel completes them in this order
    c = client_of(listener);
    ++expected;
    REQUIRE(wait_for(r, [&] { return listener.stats()->accepted == expected; }));
  }
  CHECK_EQ(listener.stats()->queued, 2u); // the limit
  CHECK_EQ(listener.stats()->overflow, 1u);
  CHECK(!closed_by_server(later[0]));
  CHECK(!closed_by_server(later[1]));
  CHECK(wait_for(r, [&] { return closed_by_server(later[2]); })); // the third, past the limit
  ::close(c0);
  for (const int c : later)
    ::close(c);
}

TEST_CASE("uring multishot: a connection the queue's memory is refused for is closed and "
          "counted at once") {
  refusing_pages pages;
  uring::ring r(pages.source());
  REQUIRE(r.init().has_value());
  auto listener = listen_on(r, 8);
  accept_seen first;
  start_detached(accept_one(listener, {}, &first));
  r.poll();            // submitted: the slot and the descriptor table have their memory
  pages.refuse = true; // the queue holds no room yet: its first connection needs some
  const int c1 = client_of(listener);
  REQUIRE(wait_for(r, [&] { return first.done; }));
  CHECK(first.code == io::error::no_buffer_space); // resumed for the connection it lost
  CHECK_EQ(listener.stats()->accepted, 1u);
  CHECK_EQ(listener.stats()->refused, 1u);
  CHECK_EQ(listener.stats()->queued, 0u);
  CHECK(wait_for(r, [&] { return closed_by_server(c1); }));
  CHECK_EQ(listener.stats()->submissions, 1u); // the request goes on
  pages.refuse = false;
  const int c2 = client_of(listener); // room again: queued, then taken
  REQUIRE(wait_for(r, [&] { return listener.stats()->queued == 1; }));
  accept_seen next;
  start_detached(accept_one(listener, {}, &next));
  CHECK(next.done);
  CHECK_EQ(next.peer, port_of(c2));
  ::close(c1);
  ::close(c2);
}

TEST_CASE("uring multishot: a canceled accept ends the request without leaving its slot, and "
          "the next accept submits it again") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  auto listener = listen_on(r, 8);
  io::cancel_source stop;
  accept_seen canceled;
  start_detached(accept_one(listener, stop.token(), &canceled));
  r.poll(); // the request is in the kernel
  REQUIRE(r.table().in_use() == 1u);
  stop.request_cancel();
  REQUIRE(wait_for(r, [&] { return canceled.done; }));
  CHECK(canceled.code == io::error::canceled);
  CHECK_EQ(r.table().in_use(), 0u); // its last completion freed the slot
  accept_seen next;
  start_detached(accept_one(listener, {}, &next));
  const int c = client_of(listener);
  REQUIRE(wait_for(r, [&] { return next.done; }));
  CHECK_EQ(next.peer, port_of(c));
  CHECK_EQ(listener.stats()->submissions, 2u);
  ::close(c);
}

TEST_CASE("uring multishot: closing the listener ends a waiting accept closed and frees the "
          "request's slot") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  auto listener = listen_on(r, 8);
  accept_seen waiting;
  start_detached(accept_one(listener, {}, &waiting));
  r.poll();
  listener.close();
  REQUIRE(wait_for(r, [&] { return waiting.done; }));
  CHECK(waiting.code == io::error::closed);
  CHECK(wait_for(r, [&] { return r.table().in_use() == 0; }));
  accept_seen after;
  start_detached(accept_one(listener, {}, &after)); // a closed listener: closed at once
  CHECK(after.done);
  CHECK(after.code == io::error::closed);
}

TEST_CASE("uring multishot: closing the listener closes its queued connections and frees the "
          "request's slot") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  auto listener = listen_on(r, 8);
  accept_seen first;
  start_detached(accept_one(listener, {}, &first));
  const int c0 = client_of(listener);
  REQUIRE(wait_for(r, [&] { return first.done; }));
  const int queued = client_of(listener);
  REQUIRE(wait_for(r, [&] { return listener.stats()->queued == 1; }));
  listener.close(); // no accept waits: the request is abandoned
  CHECK(wait_for(r, [&] { return closed_by_server(queued); }));
  CHECK(wait_for(r, [&] { return r.table().in_use() == 0; }));
  ::close(c0);
  ::close(queued);
}

TEST_CASE("uring multishot: the request the kernel ends with no descriptor free is "
          "no_descriptors, and the next accept submits it again") {
  // EMFILE ends the request (a CQE without IORING_CQE_F_MORE): in a child, since it lowers
  // RLIMIT_NOFILE to the next descriptor number, as uring_descriptor_test's. The kernel
  // takes the limit when it prepares the request, so it is lowered before the submission.
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(5);
    uring::ring r;
    if (!r.init())
      vtr::testing::exit_child(2);
    auto listener = listen_on(r, 8);
    const int c = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    const int next = ::dup(0);
    ::close(next);
    ::rlimit limit{};
    ::getrlimit(RLIMIT_NOFILE, &limit);
    const ::rlim_t old = limit.rlim_cur;
    limit.rlim_cur = static_cast<::rlim_t>(next); // no number free for the accept
    if (c < 0 || ::setrlimit(RLIMIT_NOFILE, &limit) < 0)
      vtr::testing::exit_child(3);
    accept_seen failed;
    start_detached(accept_one(listener, {}, &failed));
    r.poll(); // submitted
    const ::sockaddr_in at = uring::to_sockaddr(listener.local_endpoint());
    if (::connect(c, reinterpret_cast<const ::sockaddr*>(&at), sizeof at) < 0)
      vtr::testing::exit_child(4);
    if (!wait_for(r, [&] { return failed.done; }) || failed.code != io::error::no_descriptors)
      vtr::testing::exit_child(5);
    if (r.table().in_use() != 0) // the request ended: its slot is free
      vtr::testing::exit_child(8);
    limit.rlim_cur = old;
    ::setrlimit(RLIMIT_NOFILE, &limit);
    accept_seen again; // the connection waited in the backlog
    start_detached(accept_one(listener, {}, &again));
    if (!wait_for(r, [&] { return again.done; }) || again.peer != port_of(c))
      vtr::testing::exit_child(6);
    vtr::testing::exit_child(listener.stats()->submissions == 2 ? 0 : 7);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(WIFEXITED(status));
  CHECK_EQ(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0);
}

namespace {
// In a child: a listener queueing at most `queue` connections, with `spare` descriptor
// numbers free past the queue's. A first accept takes one connection (and closes it), then
// `queue` connect with no accept waiting, then one more. The exit status: 0 when the queue
// filled, the last connection was closed as overflow and the request is still in the
// kernel; 10 when the kernel ended the request (no descriptor for the last), and the accept
// after the queued ones took the last by a second request; else a step's.
int fill_queue_within(std::uint32_t queue, int spare) {
  const ::pid_t pid = ::fork();
  if (pid < 0)
    return -1;
  if (pid == 0) {
    ::alarm(5);
    uring::ring ring;
    if (!ring.init())
      vtr::testing::exit_child(2);
    auto listener = listen_on(ring, queue);
    int clients[9];
    if (queue + 2 > std::size(clients))
      vtr::testing::exit_child(3);
    for (std::uint32_t i = 0; i < queue + 2; ++i)
      if ((clients[i] = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0)) < 0)
        vtr::testing::exit_child(3);
    const int next = ::dup(0); // every descriptor below it is the process's own
    ::close(next);
    ::rlimit limit{};
    ::getrlimit(RLIMIT_NOFILE, &limit);
    limit.rlim_cur = static_cast<::rlim_t>(next) + queue + static_cast<::rlim_t>(spare);
    if (::setrlimit(RLIMIT_NOFILE, &limit) < 0)
      vtr::testing::exit_child(3);
    const ::sockaddr_in at = uring::to_sockaddr(listener.local_endpoint());
    const auto dial = [&](int c) {
      return ::connect(c, reinterpret_cast<const ::sockaddr*>(&at), sizeof at) == 0;
    };
    accept_seen first;
    start_detached(accept_one(listener, {}, &first)); // submits the request under the limit
    if (!dial(clients[0]) || !wait_for(ring, [&] { return first.done; }) ||
        first.code == io::error::no_descriptors)
      vtr::testing::exit_child(4);
    for (std::uint32_t i = 1; i <= queue; ++i)
      if (!dial(clients[i]))
        vtr::testing::exit_child(5);
    if (!wait_for(ring, [&] { return listener.stats()->queued == queue; }))
      vtr::testing::exit_child(6);
    if (!dial(clients[queue + 1]))
      vtr::testing::exit_child(7);
    if (wait_for(ring, [&] { return listener.stats()->overflow == 1; }))
      vtr::testing::exit_child(listener.stats()->submissions == 1 ? 0 : 8);
    // No overflow: the queued connections come first, and closing them frees descriptors, so
    // the accept after them takes the last one by a new request.
    for (std::uint32_t i = 0; i <= queue; ++i) {
      accept_seen next_seen;
      start_detached(accept_one(listener, {}, &next_seen));
      if (!wait_for(ring, [&] { return next_seen.done; }))
        vtr::testing::exit_child(9);
      if (next_seen.peer != port_of(clients[i + 1]))
        vtr::testing::exit_child(11);
    }
    if (listener.stats()->submissions == 2)
      vtr::testing::exit_child(10);
    vtr::testing::exit_child(12);
  }
  int status = 0;
  if (::waitpid(pid, &status, 0) != pid || !WIFEXITED(status))
    return -1;
  return WEXITSTATUS(status);
}
} // namespace

TEST_CASE("uring multishot: a queue of `limit` connections needs `limit` descriptors, and one "
          "more for the connection it closes as overflow, or the kernel ends the request") {
  // web::app's reserve_descriptors counts each served listener's queue so (its limit, plus
  // one for the overflow closed at once): with them the request lives on; without the one,
  // EMFILE ends it, and is not told after the queue's connections, whose descriptors are free
  // by then: a server would wait for a close that has already happened.
  CHECK_EQ(fill_queue_within(4, 1), 0);
  CHECK_EQ(fill_queue_within(4, 0), 10);
}

TEST_CASE("uring multishot: a second accept while one waits panics") {
  CHECK(vtr::testing::panics([] {
    uring::ring r;
    VTR_ASSERT(r.init().has_value());
    auto listener = listen_on(r, 8);
    accept_seen a, b;
    start_detached(accept_one(listener, {}, &a));
    start_detached(accept_one(listener, {}, &b));
  }));
}

namespace {
// The listener contract (vtr/io/testing/listener_contract.hpp) over `Listener` on
// loopback, its clients from a uring::tcp_stream_source on the same ring.
template <class Listener>
struct listener_fixture {
  using source_type = uring::tcp_stream_source;
  uring::ring ring;
  fixed_buffer_pool<2048, 16> pool;
  source_type src{&ring};
  std::optional<Listener> under_test;
  listener_fixture() {
    VTR_ASSERT(ring.init().has_value());
    if constexpr (std::is_same_v<Listener, listener_type>)
      under_test.emplace(listen_on(ring, 8));
    else
      under_test.emplace(Listener::listen(ring, {loopback, 0}));
  }
  source_type& source() { return src; }
  Listener& listener() { return *under_test; }
  io::ipv4_endpoint listener_endpoint() const { return under_test->local_endpoint(); }
  lease buffer() { return pool.try_acquire(); }
  // Parks the case until run's loop has waited on the ring a few times, so the kernel's
  // completions for the connections made reach the listener.
  struct settling {
    listener_fixture* fixture;
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) noexcept { fixture->parked = h; }
    void await_resume() const noexcept {}
  };
  settling settle() { return {this}; }
  std::coroutine_handle<> parked; // the case, parked by settle until run resumes it
  bool run(task<void> t) {
    bool done = false;
    start_detached(mark_done(std::move(t), &done));
    for (int round = 0; round < 200 && !done; ++round) {
      ring.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
      if (parked && round % 5 == 4)
        std::exchange(parked, {}).resume();
    }
    return done;
  }
  static task<void> mark_done(task<void> t, bool* done) {
    co_await std::move(t);
    *done = true;
  }
};
template <class Listener>
bool listener_case(const char* name) {
  listener_fixture<Listener> f;
  const auto report = io::testing::run_listener_case(f, name);
  if (!report.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n", report.suite_case,
                 report.expr, report.line);
  f.under_test.reset();
  (void)wait_for(f.ring, [&] { return f.ring.table().in_use() == 0; });
  return report.ok() && f.ring.table().in_use() == 0;
}
} // namespace

// The same contract on the plain listener (one accept request per connection) and the
// multishot one; the native stack's runs in netstack's tests.
TEST_CASE("uring: listener contract: connections no accept waits for are accepted in order") {
  CHECK(listener_case<uring::tcp_listener>("queued_in_order"));
  CHECK(listener_case<listener_type>("queued_in_order"));
}
TEST_CASE("uring: listener contract: a canceled accept ends canceled and loses no connection") {
  CHECK(listener_case<uring::tcp_listener>("cancels"));
  CHECK(listener_case<listener_type>("cancels"));
}
