// io_uring descriptor lifetime (ring::close_fd): closing a stream while an operation that
// names its descriptor is still in the kernel must not let that operation act on the next
// socket the process opens, which the kernel gives the lowest free number. A send with
// flush_and_shutdown_write links IORING_OP_SHUTDOWN after it, and some kernels (6.14
// among them; not 7.0) resolve the linked operation's descriptor only when an io-wq worker
// issues it, after the send completes: a close in between shut down the new socket's sending
// side, a FIN its client saw before sending anything. So the descriptor stays open until
// the terminal completion of every operation on it. The first case shows the effect on a
// kernel that resolves late; the others check the descriptor's lifetime on any kernel.
// Driven by a plain loop on the ring, as uring_test.
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/net.hpp>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace vtr;

namespace {

const io::ipv4_address loopback = io::ipv4_address::from_octets(127, 0, 0, 1);

task<void> accept_into(uring::tcp_listener& listener, uring::tcp_stream* out) {
  auto s = co_await listener.accept();
  VTR_ASSERT(s.has_value());
  *out = std::move(*s);
}
task<void> connect_into(uring::ring& r, io::ipv4_endpoint ep, uring::tcp_stream* out) {
  auto s = co_await uring::connect(r, ep);
  VTR_ASSERT(s.has_value());
  *out = std::move(*s);
}
task<void> pair_on(uring::ring& r, uring::tcp_listener& listener, uring::tcp_stream* a,
                   uring::tcp_stream* b) {
  co_await when_all(accept_into(listener, b), connect_into(r, listener.local_endpoint(), a));
}

// Runs `t` to completion with nothing but the ring.
bool drive(uring::ring& r, task<void> t) {
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(std::move(t), &hook);
  const auto end = uring::monotonic_clock{}.now() + time::seconds(20);
  while (!hook.done) {
    if (uring::monotonic_clock{}.now() > end)
      return false;
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(100));
  }
  return true;
}

// A write with flush_and_shutdown_write; `done` once it ends, whatever its result.
task<void> write_and_shut(uring::tcp_stream& s, lease bytes, bool* done) {
  try {
    (void)co_await s.write(std::move(bytes), {}, io::write_option::flush_and_shutdown_write);
  } catch (const vtr::failure&) { // closed under it: only the descriptor's fate is checked
  }
  *done = true;
}

// A plain listening socket on loopback, accepted from without the ring.
struct plain_listener {
  int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  ::sockaddr_in at = uring::to_sockaddr({loopback, 0});
  plain_listener() {
    ::socklen_t n = sizeof at;
    VTR_ASSERT(fd >= 0);
    VTR_ASSERT(::bind(fd, reinterpret_cast<const ::sockaddr*>(&at), sizeof at) == 0);
    VTR_ASSERT(::listen(fd, 8) == 0);
    VTR_ASSERT(::getsockname(fd, reinterpret_cast<::sockaddr*>(&at), &n) == 0);
  }
  plain_listener(const plain_listener&) = delete;
  plain_listener& operator=(const plain_listener&) = delete;
  ~plain_listener() { ::close(fd); }
  // A connected client socket (a blocking connect: the backlog takes it).
  [[nodiscard]] int client() const {
    const int c = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    VTR_ASSERT(c >= 0);
    VTR_ASSERT(::connect(c, reinterpret_cast<const ::sockaddr*>(&at), sizeof at) == 0);
    return c;
  }
};

// What one round saw: whether the write ended, and whether the next socket's client saw a
// FIN (or a reset) the server never asked for.
struct round_result {
  bool write_ended = false;
  bool fin_seen = false;
};

round_result close_during_linked_shutdown(uring::ring& r, uring::tcp_listener& listener,
                                          const plain_listener& next,
                                          fixed_buffer_pool<2048, 4>& pool) {
  uring::tcp_stream client, server;
  VTR_ASSERT(drive(r, pair_on(r, listener, &client, &server)));
  const int waiting = next.client(); // in the backlog: the next accept takes it
  lease out = pool.try_acquire();
  VTR_ASSERT(!out.empty());
  std::memcpy(out.append(5).data(), "bye\r\n", 5);
  bool write_ended = false;
  // Runs to its first suspension: the send and its linked shutdown are queued.
  start_detached(write_and_shut(server, std::move(out), &write_ended));
  server.close(); // submits the queue with the cancels
  // The lowest free number: the server's, had close() released it.
  const int fresh = ::accept4(next.fd, nullptr, nullptr, SOCK_CLOEXEC);
  VTR_ASSERT(fresh >= 0);
  round_result seen;
  // Let the kernel finish whatever the closed stream left: the write's completion, then a
  // few more rounds for work an io-wq worker runs.
  for (int i = 0; i < 200 && !write_ended; ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  for (int i = 0; i < 5; ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  seen.write_ended = write_ended;
  char byte = 0;
  const ::ssize_t n = ::recv(waiting, &byte, 1, MSG_DONTWAIT | MSG_PEEK);
  seen.fin_seen = !(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
  ::close(fresh);
  ::close(waiting);
  return seen;
}

} // namespace

TEST_CASE("uring: closing a stream while its send and linked shutdown are in flight never "
          "shuts down the next socket that takes its descriptor number") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 4> pool;
  auto listener = uring::tcp_listener::listen(r, {loopback, 0});
  const plain_listener next;
  int ended = 0;
  int fins = 0;
  constexpr int rounds = 20;
  for (int i = 0; i < rounds; ++i) {
    const round_result seen = close_during_linked_shutdown(r, listener, next, pool);
    ended += seen.write_ended ? 1 : 0;
    fins += seen.fin_seen ? 1 : 0;
  }
  CHECK_EQ(ended, rounds);
  CHECK_EQ(fins, 0);
  CHECK_EQ(r.table().in_use(), 0u);
}

namespace {
// Whether `fd` is an open descriptor of the process.
bool open_fd(int fd) noexcept { return ::fcntl(fd, F_GETFD) >= 0; }

// A connected pair on `r` and a write with flush_and_shutdown_write started on `server`
// (queued, not yet submitted); `old` is the server's descriptor.
struct closing_pair {
  uring::tcp_stream client, server;
  bool write_ended = false;
  int old = -1;
};
void start_shutdown_write(uring::ring& r, closing_pair& p, fixed_buffer_pool<2048, 4>& pool) {
  auto listener = uring::tcp_listener::listen(r, {loopback, 0});
  VTR_ASSERT(drive(r, pair_on(r, listener, &p.client, &p.server)));
  lease out = pool.try_acquire();
  VTR_ASSERT(!out.empty());
  std::memcpy(out.append(5).data(), "bye\r\n", 5);
  start_detached(write_and_shut(p.server, std::move(out), &p.write_ended));
  p.old = p.server.fd();
}
} // namespace

TEST_CASE("uring: a stream closed with operations in flight keeps its descriptor until their "
          "terminal completions, then closes it") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 4> pool;
  closing_pair p;
  start_shutdown_write(r, p, pool);
  p.server.close();
  CHECK_EQ(p.server.fd(), -1);
  CHECK(open_fd(p.old)); // the send and the linked shutdown still name it
  for (int i = 0; i < 200 && r.table().in_use() != 0; ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  CHECK(p.write_ended);
  CHECK_EQ(r.table().in_use(), 0u);
  CHECK(!open_fd(p.old)); // closed at the last terminal completion
}

namespace {
// What an operation's coroutine saw when it resumed after the close: whether the descriptor
// was still open, and whether the other operation had ended by then.
struct end_seen {
  bool ended = false;
  bool fd_open = false;
  bool other_ended = false;
};
void note_end(int fd, end_seen& me, const end_seen& other) {
  me.fd_open = open_fd(fd);
  me.other_ended = other.ended;
  me.ended = true;
}
task<void> read_and_note(uring::tcp_stream& s, lease room, int fd, end_seen* me,
                         const end_seen* other) {
  try {
    (void)co_await s.read(std::move(room));
  } catch (const vtr::failure&) { // closed under it
  }
  note_end(fd, *me, *other);
}
task<void> shut_and_note(uring::tcp_stream& s, lease bytes, int fd, end_seen* me,
                         const end_seen* other) {
  try {
    (void)co_await s.write(std::move(bytes), {}, io::write_option::flush_and_shutdown_write);
  } catch (const vtr::failure&) {
  }
  note_end(fd, *me, *other);
}
} // namespace

TEST_CASE("uring: a stream closed with two operations in flight keeps its descriptor until the "
          "later one's terminal completion") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 4> pool;
  auto listener = uring::tcp_listener::listen(r, {loopback, 0});
  uring::tcp_stream client, server;
  REQUIRE(drive(r, pair_on(r, listener, &client, &server)));
  const int old = server.fd();
  end_seen read, write;
  start_detached(read_and_note(server, pool.try_acquire(), old, &read, &write));
  r.poll(); // the receive is in the kernel
  lease out = pool.try_acquire();
  REQUIRE(!out.empty());
  std::memcpy(out.append(5).data(), "bye\r\n", 5);
  start_detached(shut_and_note(server, std::move(out), old, &write, &read));
  server.close();
  for (int i = 0; i < 200 && !(read.ended && write.ended); ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  REQUIRE(read.ended);
  REQUIRE(write.ended);
  // Whichever ended first found the descriptor open, the other one still in the kernel;
  // the later one found it closed.
  CHECK_EQ(read.fd_open, !read.other_ended);
  CHECK_EQ(write.fd_open, !write.other_ended);
  CHECK(read.other_ended != write.other_ended);
  CHECK(!open_fd(old));
}

namespace {
// Counts descriptor_freed() firings, registering again after each (it runs once).
struct freed_counter : io::cancel_registration {
  uring::ring* ring = nullptr;
  int fired = 0;
  void arm() { VTR_ASSERT(ring->descriptor_freed().register_callback(*this, &on_fire)); }
  static void on_fire(io::cancel_registration* self) noexcept {
    ++static_cast<freed_counter*>(self)->fired;
  }
  ~freed_counter() { unregister(); }
};
} // namespace

TEST_CASE("uring: descriptor_freed fires when a deferred close closes the descriptor, not at "
          "close()") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 4> pool;
  closing_pair p;
  start_shutdown_write(r, p, pool);
  freed_counter freed;
  freed.ring = &r;
  freed.arm();
  p.server.close();
  CHECK(open_fd(p.old));
  CHECK_EQ(freed.fired, 0); // the number is still taken: a waiting accept would fail again
  for (int i = 0; i < 200 && r.table().in_use() != 0; ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  CHECK(!open_fd(p.old));
  CHECK_EQ(freed.fired, 1);
  freed.arm();
  p.client.close(); // nothing in flight: closed, and fired, at once
  CHECK_EQ(freed.fired, 2);
}

TEST_CASE("uring: a stream closed with nothing in flight closes its descriptor at once") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  auto listener = uring::tcp_listener::listen(r, {loopback, 0});
  uring::tcp_stream client, server;
  REQUIRE(drive(r, pair_on(r, listener, &client, &server)));
  const int old = server.fd();
  server.close();
  CHECK(!open_fd(old));
}

namespace {
// A receive pending at close() throws state_conflict (closed): recorded as the code.
task<void> receive_until_end(uring::udp_socket& s, lease into, io::error* out) {
  try {
    auto r = co_await s.receive_from(std::move(into));
    *out = r.status ? io::error{} : r.status.error();
  } catch (const vtr::state_conflict& e) {
    *out = e.code();
  }
}
} // namespace

TEST_CASE("uring: a socket closed with several receives in flight ends each of them, then "
          "closes its descriptor") {
  // Receives on an idle socket never end on their own: close must find every one.
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 3> pool;
  auto s = uring::udp_socket::bind(r, {loopback, 0});
  const int old = s.fd();
  io::error e[3]{io::error::io_failure, io::error::io_failure, io::error::io_failure};
  task<void> t[3]{receive_until_end(s, pool.try_acquire(), &e[0]),
                  receive_until_end(s, pool.try_acquire(), &e[1]),
                  receive_until_end(s, pool.try_acquire(), &e[2])};
  for (auto& one : t)
    one.handle().resume();
  r.poll();
  CHECK_EQ(r.table().in_use(), 3u);
  s.close();
  CHECK(open_fd(old)); // held while they are in the kernel
  for (int i = 0; i < 200 && r.table().in_use() != 0; ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  for (int i = 0; i < 3; ++i) {
    CHECK(t[i].handle().done());
    CHECK(e[i] == io::error::closed);
  }
  CHECK(!open_fd(old));
}

TEST_CASE("uring: a ring destroyed while a closed stream's operations are in flight closes "
          "the descriptor") {
  fixed_buffer_pool<2048, 4> pool;
  closing_pair p;
  {
    uring::ring r;
    REQUIRE(r.init().has_value());
    start_shutdown_write(r, p, pool);
    p.server.close();
    CHECK(open_fd(p.old));
    p.client.close();
  } // the destructor waits for the terminal completions
  CHECK(p.write_ended);
  CHECK(!open_fd(p.old));
}

namespace {
// The accept's code, or io_failure when it threw (no_descriptors must not throw).
task<void> accept_code(uring::tcp_listener& listener, io::error* out) {
  try {
    auto s = co_await listener.accept();
    *out = s ? io::error{} : s.error();
  } catch (const vtr::failure&) {
    *out = io::error::io_failure;
  }
}
} // namespace

TEST_CASE("uring: an accept with no descriptor free is no_descriptors, a value") {
  // EMFILE: in a child, since it lowers RLIMIT_NOFILE to the next descriptor number.
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(5);
    uring::ring r;
    if (!r.init())
      vtr::testing::exit_child(2);
    auto listener = uring::tcp_listener::listen(r, {loopback, 0});
    const int client = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    const io::ipv4_endpoint ep = listener.local_endpoint();
    ::sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(ep.port());
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (client < 0 || ::connect(client, reinterpret_cast<const ::sockaddr*>(&a), sizeof a) < 0)
      vtr::testing::exit_child(3);
    const int next = ::dup(0);
    ::close(next);
    ::rlimit limit{};
    ::getrlimit(RLIMIT_NOFILE, &limit);
    limit.rlim_cur = static_cast<::rlim_t>(next); // no number free for the accept
    if (::setrlimit(RLIMIT_NOFILE, &limit) < 0)
      vtr::testing::exit_child(4);
    io::error code = io::error::canceled;
    const bool ended = drive(r, accept_code(listener, &code));
    vtr::testing::exit_child(ended && code == io::error::no_descriptors ? 0 : 1);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(WIFEXITED(status));
  CHECK_EQ(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0);
}
