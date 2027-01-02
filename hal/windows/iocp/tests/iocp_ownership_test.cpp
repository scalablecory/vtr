// Who owns what while Windows works on it (decision 0211): each case takes one promise the
// port makes about a buffer, a socket or a write side, and what ends it.
#include "fixtures.hpp"

#include <memory>
#include <optional>
#include <vtr/io/testing/thrown.hpp>

using namespace vtr;
using namespace vtr::iocp::testing;
using io::ipv4_endpoint;
using io::testing::caught;
using io::testing::kind_of;
using io::testing::thrown;
using iocp::port;
using iocp::tcp_listener;
using iocp::tcp_stream;
using iocp::udp_socket;

namespace {
constexpr caught closed_throw{thrown::state_conflict, vtr::errc::closed};

// What an operation came to. `buffer` is the lease it gave back.
struct seen {
  bool done = false;
  bool ok = false;
  std::size_t size = 0;
  io::error code{};
  caught threw{};
  lease buffer;
};
void note(seen* out, io::completion<std::size_t> c) {
  out->ok = c.status.has_value();
  if (c.status)
    out->size = *c.status;
  else
    out->code = c.status.error();
  out->buffer = std::move(c.buffer);
}
task<void> read(tcp_stream& s, lease buffer, seen* out, io::cancel_token t = {}) {
  try {
    note(out, co_await s.read(std::move(buffer), t));
  } catch (const vtr::failure& failed) {
    out->threw = {kind_of(failed), failed.code()};
  }
  out->done = true;
}
task<void> write(tcp_stream& s, lease buffer, seen* out, io::cancel_token t = {},
                 io::write_mode o = io::write) {
  try {
    note(out, co_await s.write(std::move(buffer), t, o));
  } catch (const vtr::failure& failed) {
    out->threw = {kind_of(failed), failed.code()};
  }
  out->done = true;
}
task<void> receive(udp_socket& s, lease buffer, seen* out) {
  try {
    auto c = co_await s.receive_from(std::move(buffer));
    out->ok = c.status.has_value();
    out->buffer = std::move(c.buffer);
  } catch (const vtr::failure& failed) {
    out->threw = {kind_of(failed), failed.code()};
  }
  out->done = true;
}
task<void> accept(tcp_listener& listener, seen* out, tcp_stream* stream) {
  auto s = co_await listener.accept();
  out->ok = s.has_value();
  if (s)
    *stream = std::move(*s);
  else
    out->code = s.error();
  out->done = true;
}
task<void> take_pair(port& p, tcp_stream* a, tcp_stream* b) {
  auto pair = co_await connected_pair<ipv4_endpoint>(p);
  *a = std::move(pair.first);
  *b = std::move(pair.second);
}
// Reads `s` to its end: how many bytes came, or nothing when a read failed.
task<void> read_all(tcp_stream& s, lease buffer, std::optional<std::size_t>* out) {
  std::size_t total = 0;
  try {
    for (;;) {
      buffer.clear();
      auto c = co_await s.read(std::move(buffer));
      if (!c.status)
        co_return;
      if (*c.status == 0)
        break;
      total += *c.status;
      buffer = std::move(c.buffer);
    }
    *out = total;
  } catch (const vtr::failure&) {
    out->reset();
  }
}

// Time for Windows to complete what was just started, without asking the port: it completes
// an accept after the call even when the connection waits already.
void let_windows_finish() {
  const auto until = iocp::monotonic_clock{}.now() + time::milliseconds(50);
  while (iocp::monotonic_clock{}.now() < until) {
  }
}

constexpr std::uint32_t big = 8u << 20;
fixed_buffer_pool<big, 3> big_pool; // too large for the stack

// Two connected streams.
struct streams {
  port events;
  fixed_buffer_pool<256, 8> pool;
  tcp_stream near, far;
  streams() { VTR_ASSERT(drive(events, take_pair(events, &near, &far))); }

  static lease full() {
    lease all = big_pool.try_acquire();
    VTR_ASSERT(!all.empty());
    all.commit(big);
    return all;
  }
  lease letter() {
    lease one = pool.try_acquire();
    one.append(1);
    return one;
  }
  // Leaves `near` in the state where the next large send waits for the peer: Windows took
  // one whole, and holds it.
  void fill() {
    set_buffers(near.socket(), 4096);
    set_buffers(far.socket(), 4096);
    seen first;
    VTR_ASSERT(drive(events, write(near, full(), &first)));
    VTR_ASSERT(first.ok && first.size == big);
  }
};
} // namespace

TEST_CASE("iocp: an abandoned receive keeps its buffer until Windows lets go") {
  port p;
  fixed_buffer_pool<2048, 4> pool;
  auto s = udp_socket::bind(p, loopback<ipv4_endpoint>());
  seen got;
  {
    auto t = receive(s, pool.try_acquire(), &got);
    t.handle().resume();
    p.poll();
    CHECK_EQ(pool.available(), 3u);
    CHECK_EQ(p.in_flight(), 1u);
  } // the coroutine is destroyed: the port cancels its operation
  CHECK_EQ(pool.available(), 3u);
  CHECK(turn_until(p, [&] { return pool.available() == 4; }));
  CHECK_EQ(p.table().in_use(), 0u);
  CHECK_EQ(p.in_flight(), 0u);
  CHECK_EQ(p.table().stats().abandoned, 1u);
}

TEST_CASE("iocp: an abandoned send keeps its buffer until Windows lets go") {
  streams f;
  f.fill();
  seen sent;
  {
    auto t = write(f.near, streams::full(), &sent);
    t.handle().resume();
    REQUIRE(f.events.in_flight() == 1);
    CHECK_EQ(big_pool.available(), 2u);
  }
  CHECK_EQ(big_pool.available(), 2u);
  CHECK(turn_until(f.events, [&] { return big_pool.available() == 3; }));
  CHECK_EQ(f.events.table().in_use(), 0u);
}

TEST_CASE("iocp: a port destroyed with operations in flight waits for Windows to end them") {
  fixed_buffer_pool<2048, 4> pool;
  std::optional<port> p(std::in_place);
  std::optional<udp_socket> s(udp_socket::bind(*p, loopback<ipv4_endpoint>()));
  seen waited, abandoned;
  auto t = receive(*s, pool.try_acquire(), &waited);
  t.handle().resume();
  {
    auto u = receive(*s, pool.try_acquire(), &abandoned);
    u.handle().resume();
    CHECK_EQ(p->in_flight(), 2u);
  }
  s.reset();
  CHECK_EQ(pool.available(), 2u); // nobody has polled since
  p.reset();
  // The table would give the leases back in any case; a delivered end shows the wait.
  CHECK(waited.threw == closed_throw);
  CHECK_EQ(pool.available(), 4u);
}

namespace {
task<void> accept_one(iocp::port& p, tcp_listener& listener, bool* ended_closed) {
  (void)p;
  try {
    const auto s = co_await listener.accept();
    *ended_closed = !s && s.error() == io::error::closed;
  } catch (const vtr::failure& failed) {
    *ended_closed = failed.code() == vtr::errc::closed;
  }
}
// As a server holds them: the listener goes first.
struct server {
  port events;
  tcp_listener listener = tcp_listener::listen(events, loopback<ipv4_endpoint>());
};
} // namespace

TEST_CASE("iocp: an owner destroyed with an accept in flight ends it, and the port goes") {
  bool detached_ended = false;
  {
    server s; // the accepting coroutine is on its own
    start_detached(accept_one(s.events, s.listener, &detached_ended));
    CHECK_EQ(s.events.in_flight(), 1u);
  }
  CHECK(detached_ended);
  bool owned_ended = false;
  {
    server s; // the owner's coroutine goes before the listener
    auto accepting = accept_one(s.events, s.listener, &owned_ended);
    accepting.handle().resume();
    CHECK_EQ(s.events.in_flight(), 1u);
  }
  CHECK(!owned_ended);
  bool outlived = false;
  {
    auto s = std::make_unique<server>(); // the coroutine goes after both
    auto accepting = accept_one(s->events, s->listener, &outlived);
    accepting.handle().resume();
    s.reset();
    CHECK(outlived);
  }
}

TEST_CASE("iocp: closing a socket ends each of its operations as closed, the leases back") {
  port p;
  fixed_buffer_pool<2048, 4> pool;
  auto s = udp_socket::bind(p, loopback<ipv4_endpoint>());
  auto other = udp_socket::bind(p, loopback<ipv4_endpoint>());
  seen got[4];
  auto t0 = receive(s, pool.try_acquire(), &got[0]);
  auto t1 = receive(s, pool.try_acquire(), &got[1]);
  auto t2 = receive(s, pool.try_acquire(), &got[2]);
  auto t3 = receive(other, pool.try_acquire(), &got[3]);
  for (auto* t : {&t0, &t1, &t2, &t3})
    t->handle().resume();
  s.close();
  CHECK(!got[0].done); // from poll, not from the close
  CHECK(turn_until(p, [&] { return got[0].done && got[1].done && got[2].done; }));
  for (int i = 0; i < 3; ++i)
    CHECK(got[i].threw == closed_throw);
  CHECK_EQ(pool.available(), 3u);
  CHECK(!got[3].done); // another socket's goes on
  CHECK_EQ(p.in_flight(), 1u);
  other.close();
  CHECK(turn_until(p, [&] { return got[3].done; }));
}

TEST_CASE("iocp: a stream moved with a read in flight takes it along") {
  streams f;
  seen got;
  auto t = read(f.near, f.pool.try_acquire(), &got);
  t.handle().resume();
  REQUIRE(f.events.in_flight() == 1);
  tcp_stream moved = std::move(f.near);
  f.near.close(); // empty now: nothing to close
  seen sent;
  CHECK(drive(f.events, write(f.far, f.letter(), &sent)));
  CHECK(turn_until(f.events, [&] { return got.done; }));
  CHECK(got.ok);
  CHECK_EQ(got.size, 1u);

  seen canceled;
  io::cancel_source stop;
  auto u = read(moved, f.pool.try_acquire(), &canceled, stop.token());
  u.handle().resume();
  tcp_stream again;
  again = std::move(moved);
  stop.request_cancel(); // through the socket where it is now
  CHECK(turn_until(f.events, [&] { return canceled.done; }));
  CHECK(canceled.code == io::error::canceled);

  seen closed;
  auto v = read(again, f.pool.try_acquire(), &closed);
  v.handle().resume();
  again.close();
  CHECK(turn_until(f.events, [&] { return closed.done; }));
  CHECK(closed.threw == closed_throw);
}

TEST_CASE("iocp: an operation that ends inside its call resumes its caller from poll") {
  streams f;
  seen sent;
  auto t = write(f.near, f.letter(), &sent);
  t.handle().resume();
  CHECK_EQ(f.events.in_flight(), 0u); // Windows took it at once
  CHECK(!sent.done);
  CHECK(f.events.poll());
  CHECK(sent.done);
  CHECK_EQ(sent.size, 1u);
}

TEST_CASE("iocp: an operation that ended inside its call and is abandoned gives its lease back") {
  streams f;
  seen sent;
  {
    auto t = write(f.near, f.letter(), &sent);
    t.handle().resume();
    CHECK_EQ(f.pool.available(), 7u);
  }
  f.events.poll();
  CHECK_EQ(f.pool.available(), 8u);
  CHECK_EQ(f.events.table().in_use(), 0u);
  CHECK(!sent.done);
}

TEST_CASE("iocp: a cancel or close after an operation ended does not change its result") {
  streams f;
  io::cancel_source stop;
  seen sent;
  auto t = write(f.near, f.letter(), &sent, stop.token());
  t.handle().resume();
  stop.request_cancel();
  f.near.close();
  CHECK_EQ(f.events.stats().cancels, 0u);
  CHECK(f.events.poll());
  CHECK(sent.ok);
  CHECK_EQ(sent.size, 1u);
}

TEST_CASE("iocp: a send canceled while Windows sends it closes the write side") {
  streams f;
  f.fill();
  io::cancel_source stop;
  seen sent;
  auto t = write(f.near, streams::full(), &sent, stop.token());
  t.handle().resume();
  REQUIRE(f.events.in_flight() == 1);
  stop.request_cancel();
  CHECK(turn_until(f.events, [&] { return sent.done; }));
  CHECK(sent.code == io::error::canceled);
  // How much of it went out is unknown: nothing may follow it.
  seen next;
  CHECK(drive(f.events, write(f.near, f.letter(), &next)));
  CHECK(next.threw == closed_throw);
  CHECK(io::testing::caught_from([&] { f.near.shutdown_write(); }) == closed_throw);
  // The read side goes on.
  seen reply, got;
  CHECK(drive(f.events, write(f.far, f.letter(), &reply)));
  CHECK(drive(f.events, read(f.near, f.pool.try_acquire(), &got)));
  CHECK_EQ(got.size, 1u);
}

TEST_CASE("iocp: a send canceled before it started leaves the write side open") {
  streams f;
  io::cancel_source stop;
  stop.request_cancel();
  seen sent;
  CHECK(drive(f.events, write(f.near, f.letter(), &sent, stop.token())));
  CHECK(sent.code == io::error::canceled);
  seen next;
  CHECK(drive(f.events, write(f.near, f.letter(), &next)));
  CHECK_EQ(next.size, 1u);
}

TEST_CASE("iocp: a shutdown write that waits for the peer sends every byte, then EOF") {
  streams f;
  f.fill();
  seen sent;
  std::optional<std::size_t> total;
  auto t = write(f.near, streams::full(), &sent, {}, io::flush | io::end);
  t.handle().resume();
  REQUIRE(f.events.in_flight() == 1);
  CHECK(drive(f.events, read_all(f.far, big_pool.try_acquire(), &total)));
  CHECK(sent.ok);
  CHECK(total == std::size_t{2} * big);
}

TEST_CASE("iocp: a shutdown write abandoned after Windows took it still shuts down") {
  streams f;
  {
    seen sent;
    auto t = write(f.near, f.letter(), &sent, {}, io::flush | io::end);
    t.handle().resume();
    REQUIRE(f.events.in_flight() == 0);
  }
  std::optional<std::size_t> total;
  CHECK(drive(f.events, read_all(f.far, f.pool.try_acquire(), &total)));
  CHECK(total == std::size_t{1});
}

TEST_CASE("iocp: a shutdown write whose stream closes before the shutdown throws closed") {
  streams f;
  seen sent;
  auto t = write(f.near, f.letter(), &sent, {}, io::flush | io::end);
  t.handle().resume();
  REQUIRE(f.events.in_flight() == 0); // the byte is out, the shutdown is due at the next poll
  f.near.close();
  f.events.poll();
  CHECK(sent.done);
  CHECK(sent.threw == closed_throw);
}

TEST_CASE("iocp: an abandoned accept closes the socket it had opened") {
  port p;
  auto listener = tcp_listener::listen(p, loopback<ipv4_endpoint>());
  seen got;
  tcp_stream stream;
  const auto abandon = [&] {
    auto t = accept(listener, &got, &stream);
    t.handle().resume();
  };
  abandon(); // what Windows opens once per process is open after this
  CHECK(turn_until(p, [&] { return p.in_flight() == 0; }));
  const unsigned before = open_handles();
  for (int i = 0; i < 50; ++i) {
    abandon();
    CHECK(turn_until(p, [&] { return p.in_flight() == 0; }));
  }
  CHECK(open_handles() < before + 25);
}

TEST_CASE("iocp: an accept that closes the socket it had opened fires descriptor_freed") {
  port p;
  auto listener = tcp_listener::listen(p, loopback<ipv4_endpoint>());
  static int fired;
  fired = 0;
  io::cancel_registration freed;
  REQUIRE(p.descriptor_freed().register_callback(
      freed, [](io::cancel_registration*) noexcept { ++fired; }));
  seen got;
  tcp_stream client, server;
  {
    auto t = accept(listener, &got, &server);
    VTR_ASSERT(drive(p, connect_into(p, listener.local_endpoint(), &client)));
    CHECK(drive(p, std::move(t)));
  }
  CHECK(got.ok);
  CHECK_EQ(fired, 0); // the stream has the socket: nothing was closed
  {
    auto t = accept(listener, &got, &server);
    t.handle().resume();
  }
  CHECK_EQ(fired, 0); // canceled, and Windows still holds it
  CHECK(turn_until(p, [&] { return p.in_flight() == 0; }));
  CHECK_EQ(fired, 1);
}

TEST_CASE("iocp: an accept abandoned after its connection came closes the connection") {
  port p;
  fixed_buffer_pool<256, 2> pool;
  auto listener = tcp_listener::listen(p, loopback<ipv4_endpoint>());
  tcp_stream client, server;
  VTR_ASSERT(drive(p, connect_into(p, listener.local_endpoint(), &client)));
  seen got;
  {
    auto t = accept(listener, &got, &server);
    t.handle().resume();
    let_windows_finish(); // the cancel comes too late
  }
  CHECK_EQ(p.in_flight(), 1u);
  CHECK(turn_until(p, [&] { return p.in_flight() == 0; }));
  seen end;
  CHECK(drive(p, read(client, pool.try_acquire(), &end)));
  CHECK(end.done);
  CHECK_EQ(end.size, 0u); // EOF, or the reset a throw reports
  CHECK(!got.done);
}

TEST_CASE("iocp: a listener closed under an accept ends it with the value closed") {
  port p;
  auto listener = tcp_listener::listen(p, loopback<ipv4_endpoint>());
  seen got;
  tcp_stream stream;
  auto t = accept(listener, &got, &stream);
  t.handle().resume();
  listener.close();
  CHECK(turn_until(p, [&] { return got.done; }));
  CHECK(!got.ok);
  CHECK(got.code == io::error::closed);

  const unsigned before = open_handles();
  for (int i = 0; i < 50; ++i) { // the socket each accept had opened is closed too
    auto next = tcp_listener::listen(p, loopback<ipv4_endpoint>());
    auto u = accept(next, &got, &stream);
    u.handle().resume();
    next.close();
    CHECK(turn_until(p, [&] { return p.in_flight() == 0; }));
  }
  CHECK(open_handles() < before + 25);
}

TEST_CASE("iocp: a listener closed after a connection came ends the accept as closed too") {
  port p;
  auto listener = tcp_listener::listen(p, loopback<ipv4_endpoint>());
  tcp_stream client, stream;
  VTR_ASSERT(drive(p, connect_into(p, listener.local_endpoint(), &client)));
  seen got;
  auto t = accept(listener, &got, &stream);
  t.handle().resume();
  let_windows_finish();
  listener.close();
  CHECK(turn_until(p, [&] { return got.done; }));
  CHECK(!got.ok);
  CHECK(got.code == io::error::closed);
}

TEST_CASE("iocp: a stream closed with a send waiting for the peer gives its buffer back") {
  streams f;
  f.fill();
  seen sent;
  auto t = write(f.near, streams::full(), &sent);
  t.handle().resume();
  REQUIRE(f.events.in_flight() == 1);
  f.near.close(); // nobody reads: the send could wait for good
  CHECK(turn_until(f.events, [&] { return sent.done; }));
  CHECK(sent.threw == closed_throw);
  CHECK_EQ(big_pool.available(), 3u);
}

TEST_CASE("iocp: a reset that a write hears first is a reset for each read, and no end") {
  constexpr caught reset{thrown::connection_failure, vtr::errc::connection_reset};
  streams f;
  f.far.abort();
  seen sent;
  for (int i = 0; i < 100 && !(sent.threw == reset); ++i) {
    sent = {};
    REQUIRE(drive(f.events, write(f.near, f.letter(), &sent)));
  }
  CHECK(sent.threw == reset);
  for (int i = 0; i < 2; ++i) {
    seen in;
    REQUIRE(drive(f.events, read(f.near, f.pool.try_acquire(), &in)));
    CHECK(in.threw == reset);
  }
}

TEST_CASE("iocp: closing a socket fires descriptor_freed") {
  port p;
  auto s = udp_socket::bind(p, loopback<ipv4_endpoint>());
  static int fired;
  fired = 0;
  io::cancel_registration freed;
  const auto count = [](io::cancel_registration*) noexcept { ++fired; };
  REQUIRE(p.descriptor_freed().register_callback(freed, count));
  CHECK_EQ(fired, 0);
  s.close();
  CHECK_EQ(fired, 1);
  s.close();
  CHECK_EQ(fired, 1);
  REQUIRE(p.descriptor_freed().register_callback(freed, count)); // not already requested
  CHECK_EQ(fired, 1);
}
