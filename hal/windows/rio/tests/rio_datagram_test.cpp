// Registered I/O UDP sockets where they differ from others: the posted receives are the
// whole receive buffer, requests go to Windows in batches, and one send can carry many
// datagrams.
#include "fixtures.hpp"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <thread>
#include <vector>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/testing/panics.hpp>

using namespace vtr;
using namespace vtr::rio::testing;
using io::ipv4_endpoint;
using io::ipv6_endpoint;
using io::testing::caught;
using io::testing::caught_from;
using io::testing::thrown;

namespace {
using pool_type = fixed_buffer_pool<2048, 64>;

// How a send or a receive ended.
struct ended {
  bool done = false;
  std::optional<std::size_t> size;
  io::error value{}; // when it ended with a value other than success
  caught threw;
  bool truncated = false;
  lease buffer;
};

task<void> receive(rio::udp_socket& s, lease buffer, ended* out, io::cancel_token token = {}) {
  try {
    auto in = co_await s.receive_from(std::move(buffer), token);
    if (in.status) {
      out->size = in.status->size;
      out->truncated = in.status->truncated;
    } else {
      out->value = in.status.error();
    }
    out->buffer = std::move(in.buffer);
  } catch (const vtr::failure& e) {
    out->threw = {io::testing::kind_of(e), e.code()};
  }
  out->done = true;
}
// Sends the lease as one datagram, or as segments of `segment` bytes.
task<void> send(rio::udp_socket& s, lease buffer, ipv4_endpoint to, ended* out,
                std::optional<std::uint16_t> segment = {}, io::cancel_token token = {}) {
  try {
    io::completion<std::size_t> done{std::unexpected(io::error::io_failure), {}};
    if (segment)
      done = co_await s.send_segments(std::move(buffer), to, *segment, token);
    else
      done = co_await s.send_to(std::move(buffer), to, token);
    if (done.status)
      out->size = *done.status;
    else
      out->value = done.status.error();
    out->buffer = std::move(done.buffer);
  } catch (const vtr::failure& e) {
    out->threw = {io::testing::kind_of(e), e.code()};
  }
  out->done = true;
}

lease letter(pool_type& pool, std::uint32_t size, std::uint8_t first) {
  lease out = pool.try_acquire();
  REQUIRE(!out.empty());
  const auto bytes = out.append(size);
  for (std::uint32_t i = 0; i < size; ++i)
    bytes[i] = static_cast<std::byte>(first + i);
  return out;
}

constexpr rio::datagram_limits depth(std::uint32_t receives, std::uint32_t sends = 64) {
  return {.receives = receives, .receive_size = 1500, .sends = sends, .send_size = 1500};
}
rio::udp_socket bound(rio::engine& on, const rio::datagram_limits& limits) {
  return rio::udp_socket::bind(on, loopback<ipv4_endpoint>(), limits);
}

// Sends `count` numbered datagrams from `from`, all under way at once, on its own port, so
// that `to`'s loop does not turn meanwhile.
bool burst(iocp::port& senders, rio::udp_socket& from, pool_type& pool, ipv4_endpoint to,
           std::uint32_t count, std::uint8_t first = 0) {
  std::vector<ended> sent(count);
  for (std::uint32_t i = 0; i < count; ++i)
    start_detached(
        send(from, letter(pool, 100, static_cast<std::uint8_t>(first + i)), to, &sent[i]));
  return turn_until(senders, [&] {
    for (const ended& e : sent)
      if (!e.size)
        return false;
    return true;
  });
}
// Takes the datagrams that are there: their first bytes.
std::vector<int> taken(iocp::port& p, rio::udp_socket& s, pool_type& pool) {
  std::vector<int> first;
  for (;;) {
    ended in;
    io::cancel_source stop;
    start_detached(receive(s, pool.try_acquire(), &in, stop.token()));
    if (!turn_until(p, [&] { return in.done; }, 5)) {
      stop.request_cancel();
      REQUIRE(turn_until(p, [&] { return in.done; }));
      if (!in.size)
        return first;
    }
    REQUIRE(in.size.has_value());
    first.push_back(std::to_integer<int>(in.buffer.bytes()[0]));
  }
}
std::vector<int> numbers(int from, int count) {
  std::vector<int> all;
  for (int i = 0; i < count; ++i)
    all.push_back(from + i);
  return all;
}

// A sender with a loop of its own and a receiver.
struct two_ports {
  iocp::port senders;
  iocp::port own;
  rio::engine sending{senders, roomy()};
  rio::engine on{own, roomy()};
  pool_type pool;
};
} // namespace

TEST_CASE("rio: a burst as deep as the posted receives arrives whole and in order") {
  two_ports t;
  auto from = bound(t.sending, depth(1));
  auto to = bound(t.on, depth(16));
  // Nothing turned the receiver's loop since it was bound: the receives are posted already.
  REQUIRE(burst(t.senders, from, t.pool, to.local_endpoint(), 16));
  CHECK(taken(t.own, to, t.pool) == numbers(0, 16));
  CHECK_EQ(to.stats().received, 16u);
  CHECK_EQ(to.stats().dry, 1u);
  // Each receive was posted again: the next burst has the same room.
  REQUIRE(burst(t.senders, from, t.pool, to.local_endpoint(), 16, 100));
  CHECK(taken(t.own, to, t.pool) == numbers(100, 16));
}

TEST_CASE("rio: a burst deeper than the posted receives loses its end; the socket goes on") {
  two_ports t;
  auto from = bound(t.sending, depth(1));
  auto to = bound(t.on, depth(8));
  REQUIRE(burst(t.senders, from, t.pool, to.local_endpoint(), 20));
  CHECK(taken(t.own, to, t.pool) == numbers(0, 8));
  CHECK_EQ(to.stats().dry, 1u);
  REQUIRE(burst(t.senders, from, t.pool, to.local_endpoint(), 7, 50));
  CHECK(taken(t.own, to, t.pool) == numbers(50, 7));
  CHECK_EQ(to.stats().dry, 1u);
  CHECK_EQ(to.stats().received, 15u);
}

TEST_CASE("rio: leases that the consumer keeps take nothing from the depth") {
  two_ports t;
  auto from = bound(t.sending, depth(1));
  auto to = bound(t.on, depth(4));
  std::vector<ended> kept(12);
  for (std::uint32_t round = 0; round < 3; ++round) {
    REQUIRE(burst(t.senders, from, t.pool, to.local_endpoint(), 4,
                  static_cast<std::uint8_t>(4 * round)));
    for (std::uint32_t i = 4 * round; i < 4 * (round + 1); ++i) {
      REQUIRE(drive(t.own, receive(to, t.pool.try_acquire(), &kept[i])));
      CHECK(kept[i].size.has_value());
    }
    t.own.poll(); // posts them again
  }
  for (std::uint32_t i = 0; i < 12; ++i)
    CHECK_EQ(std::to_integer<std::uint32_t>(kept[i].buffer.bytes()[0]), i);
}

TEST_CASE("rio: sends and receives go to Windows in batches, all before the port sleeps") {
  iocp::port p;
  rio::engine on(p, roomy());
  pool_type pool;
  auto from = bound(on, depth(1));
  auto to = bound(on, depth(32));
  p.poll();
  const std::uint64_t before = on.stats().commits;
  std::vector<ended> sent(32), got(32);
  for (std::uint32_t i = 0; i < 32; ++i)
    start_detached(receive(to, pool.try_acquire(), &got[i]));
  for (std::uint32_t i = 0; i < 32; ++i)
    start_detached(
        send(from, letter(pool, 10, static_cast<std::uint8_t>(i)), to.local_endpoint(), &sent[i]));
  CHECK_EQ(on.stats().commits, before); // queued only
  // Each wait has no other reason to end before a far deadline.
  const auto start = iocp::monotonic_clock{}.now();
  int waits = 0;
  while (!got[31].done && ++waits < 200)
    p.wait(start + time::seconds(5));
  CHECK(iocp::monotonic_clock{}.now() - start < time::seconds(2));
  for (std::uint32_t i = 0; i < 32; ++i) {
    CHECK_EQ(got[i].size.value_or(0), 10u);
    CHECK_EQ(std::to_integer<std::uint32_t>(got[i].buffer.bytes()[0]), i); // served in order
  }
  // One batch of sends, and the receives posted again in few.
  CHECK(on.stats().commits - before < 20);
}

TEST_CASE("rio: a segmented send arrives as datagrams of its size, the last one shorter") {
  iocp::port p;
  rio::engine on(p, roomy());
  pool_type pool;
  auto from = bound(on, depth(1));
  auto to = bound(on, depth(16));
  ended sent;
  REQUIRE(drive(p, send(from, letter(pool, 1000, 0), to.local_endpoint(), &sent, 300)));
  CHECK_EQ(sent.size.value_or(0), 1000u);
  CHECK_EQ(from.stats().sent, 1u);
  std::uint32_t at = 0;
  for (const std::size_t size : {300u, 300u, 300u, 100u}) {
    ended in;
    REQUIRE(drive(p, receive(to, pool.try_acquire(), &in)));
    CHECK_EQ(in.size.value_or(0), size);
    CHECK_EQ(std::to_integer<int>(in.buffer.bytes()[0]), static_cast<int>(at % 256));
    at += static_cast<std::uint32_t>(size);
  }
  // The size is that one send's: the next goes as one datagram, from the same slot.
  ended plain, in;
  REQUIRE(drive(p, send(from, letter(pool, 1000, 0), to.local_endpoint(), &plain)));
  REQUIRE(drive(p, receive(to, pool.try_acquire(), &in)));
  CHECK_EQ(in.size.value_or(0), 1000u);
}

TEST_CASE("rio: a socket closed with receives posted and waiting ends them; its share is free") {
  iocp::port p;
  rio::engine on(p, roomy(0));
  pool_type pool;
  for (int i = 0; i < 5; ++i) { // the memory and the queue's places are used again
    auto s = bound(on, depth(32, 8));
    CHECK_EQ(on.reserved(), 40u);
    ended one, two;
    start_detached(receive(s, pool.try_acquire(), &one));
    start_detached(receive(s, pool.try_acquire(), &two));
    s.close();
    CHECK(!one.done); // never from inside the call
    CHECK_EQ(on.reserved(), 0u);
    CHECK(turn_until(p, [&] { return one.done && two.done; }));
    constexpr caught closed{thrown::state_conflict, vtr::errc::closed};
    CHECK(one.threw == closed && two.threw == closed);
    CHECK_EQ(s.stats().received, 0u);
    // Its requests end through the loop: 32, none of them a datagram.
    CHECK(turn_until(p,
                     [&] { return on.stats().completions == 32u * static_cast<unsigned>(i + 1); }));
  }
}

TEST_CASE("rio: a socket closed right after a send, before the loop turned, ends it") {
  iocp::port p;
  rio::engine on(p, roomy(0));
  pool_type pool;
  auto to = bound(on, depth(4));
  p.poll();
  const std::size_t others = on.locked_bytes();
  ended sent;
  {
    auto from = bound(on, depth(1));
    start_detached(send(from, letter(pool, 10, 7), to.local_endpoint(), &sent));
    from.close();
    CHECK(!sent.done); // never from inside the call
  }
  CHECK(turn_until(p, [&] { return sent.done && on.locked_bytes() == others; }));
  CHECK(sent.threw == (caught{thrown::state_conflict, vtr::errc::closed}));
  CHECK_EQ(pool.available(), 64u);
  // The datagram did not go out: Windows had not been told of it.
  CHECK(!turn_until(p, [&] { return to.stats().received != 0; }, 10));
}

TEST_CASE("rio: a socket closed right after it took a datagram ends the receive it posted again") {
  iocp::port p;
  rio::engine on(p, roomy(0));
  pool_type pool;
  auto from = bound(on, depth(1));
  p.poll();
  const std::size_t others = on.locked_bytes();
  {
    auto to = bound(on, depth(4));
    ended sent, in;
    REQUIRE(drive(p, send(from, letter(pool, 10, 7), to.local_endpoint(), &sent)));
    REQUIRE(turn_until(p, [&] { return to.stats().received == 1; }));
    start_detached(receive(to, pool.try_acquire(), &in));
    CHECK(in.done && in.size.has_value()); // taken inside the call: nothing committed since
    to.close();
  }
  CHECK(turn_until(p, [&] { return on.locked_bytes() == others; }));
}

TEST_CASE("rio: an engine destroyed with requests that no pass committed ends") {
  // In a child that ends itself: an engine that waits for good would hang the test.
  CHECK(vtr::testing::holds_in_child([] {
    std::thread([] {
      std::this_thread::sleep_for(std::chrono::seconds(5));
      std::_Exit(3);
    }).detach();
    iocp::port p;
    pool_type pool;
    ended sent, in;
    {
      rio::engine on(p, roomy());
      auto from = bound(on, depth(1));
      auto to = bound(on, depth(4));
      if (!drive(p, send(from, letter(pool, 10, 7), to.local_endpoint(), &sent)) ||
          !turn_until(p, [&] { return to.stats().received == 1; }))
        return false;
      sent = {};
      start_detached(receive(to, pool.try_acquire(), &in));
      start_detached(send(from, letter(pool, 10, 8), to.local_endpoint(), &sent));
    }
    return in.done && sent.done;
  }));
}

TEST_CASE("rio: datagrams on the way survive a canceled receive; a canceled send still goes") {
  iocp::port p;
  rio::engine on(p, roomy());
  pool_type pool;
  auto from = bound(on, depth(1));
  auto to = bound(on, depth(8));
  io::cancel_source stop;
  ended canceled, sent, in;
  start_detached(receive(to, pool.try_acquire(), &canceled, stop.token()));
  start_detached(send(from, letter(pool, 10, 7), to.local_endpoint(), &sent, {}, stop.token()));
  stop.request_cancel();
  CHECK(!canceled.done && !sent.done);
  CHECK(turn_until(p, [&] { return canceled.done && sent.done; }));
  CHECK(canceled.value == io::error::canceled && !canceled.buffer.empty());
  CHECK(sent.value == io::error::canceled && !sent.buffer.empty());
  REQUIRE(drive(p, receive(to, pool.try_acquire(), &in)));
  CHECK_EQ(in.size.value_or(0), 10u);
}

TEST_CASE("rio: a send past the limit of sends ends no_buffer_space, and frees nothing") {
  iocp::port p;
  rio::engine on(p, roomy());
  pool_type pool;
  auto from = bound(on, depth(1, 2));
  auto to = bound(on, depth(8));
  std::vector<ended> sent(3);
  for (ended& e : sent)
    start_detached(send(from, letter(pool, 10, 0), to.local_endpoint(), &e));
  CHECK(sent[2].done && sent[2].value == io::error::no_buffer_space); // inside the call
  CHECK(turn_until(p, [&] { return sent[0].done && sent[1].done; }));
  CHECK(sent[0].size && sent[1].size);
  ended again;
  REQUIRE(drive(p, send(from, letter(pool, 10, 0), to.local_endpoint(), &again)));
  CHECK(again.size.has_value());
}

TEST_CASE("rio: datagrams of every size, 0 and longer than the slot included") {
  iocp::port p;
  rio::engine on(p, roomy());
  pool_type pool;
  auto from = bound(on, {.receives = 1, .receive_size = 100, .sends = 4, .send_size = 2000});
  auto to = bound(on, {.receives = 4, .receive_size = 100, .sends = 1, .send_size = 100});
  for (const std::uint32_t size : {0u, 1u, 100u, 101u, 2000u}) {
    ended sent, in;
    REQUIRE(drive(p, send(from, letter(pool, size, 1), to.local_endpoint(), &sent)));
    CHECK_EQ(sent.size.value_or(99), size);
    REQUIRE(drive(p, receive(to, pool.try_acquire(), &in)));
    CHECK_EQ(in.size.value_or(99), std::min<std::size_t>(size, 100));
    CHECK_EQ(in.truncated, size > 100);
  }
  constexpr caught too_long{thrown::invalid_argument, vtr::errc::message_too_long};
  constexpr caught invalid{thrown::invalid_argument, vtr::errc::invalid_argument};
  ended over, none;
  REQUIRE(drive(p, send(from, letter(pool, 2001, 1), to.local_endpoint(), &over)));
  CHECK(over.threw == too_long);
  REQUIRE(drive(p, send(from, letter(pool, 10, 1), to.local_endpoint(), &none, 0)));
  CHECK(none.threw == invalid);
}

namespace {
task<void> mapped_case(two_ports& t, rio::udp6_socket& to, rio::udp_socket& from,
                       io::datagram_info<ipv6_endpoint>* out) {
  (void)co_await from.send_to(letter(t.pool, 10, 0),
                              loopback<ipv4_endpoint>(to.local_endpoint().port()));
  auto in = co_await to.receive_from(t.pool.try_acquire());
  if (in.status)
    *out = *in.status;
}
} // namespace

TEST_CASE("rio: a datagram names its source and the address it was sent to") {
  two_ports t;
  auto from = bound(t.on, depth(1));
  // Another address of the loopback network than the sender's.
  constexpr auto elsewhere = io::ipv4_address::from_octets(127, 0, 0, 2);
  auto to = rio::udp_socket::bind(t.on, {elsewhere, 0}, depth(4));
  io::datagram_info<ipv4_endpoint> got;
  auto exchange = [](two_ports& on, rio::udp_socket& a, rio::udp_socket& b,
                     io::datagram_info<ipv4_endpoint>* out) -> task<void> {
    (void)co_await a.send_to(letter(on.pool, 10, 0), b.local_endpoint());
    auto received = co_await b.receive_from(on.pool.try_acquire());
    if (received.status)
      *out = *received.status;
  };
  REQUIRE(drive(t.own, exchange(t, from, to, &got)));
  CHECK(got.source == from.local_endpoint());
  CHECK(got.destination == elsewhere);
  // A dual-stack socket on the mapped loopback address sees an IPv4 peer as mapped.
  auto six = rio::udp6_socket::bind(
      t.on, {io::ipv6_address::mapped(loopback<ipv4_endpoint>().address()), 0}, depth(4));
  io::datagram_info<ipv6_endpoint> info;
  REQUIRE(drive(t.own, mapped_case(t, six, from, &info)));
  const auto v4 = from.local_endpoint();
  CHECK(info.source == (ipv6_endpoint{io::ipv6_address::mapped(v4.address()), v4.port()}));
  CHECK(info.destination == io::ipv6_address::mapped(v4.address()));
}

TEST_CASE("rio: a multicast datagram arrives with the group as its destination") {
  two_ports t;
  static constexpr auto group = io::ipv4_address::from_octets(239, 255, 77, 7);
  const iocp::udp_options member{.multicast_group = group,
                                 .multicast_interface = loopback<ipv4_endpoint>().address()};
  auto from = rio::udp_socket::bind(t.on, loopback<ipv4_endpoint>(), depth(1), member);
  auto to = rio::udp_socket::bind(t.on, loopback<ipv4_endpoint>(), depth(4), member);
  io::datagram_info<ipv4_endpoint> got;
  auto exchange = [](two_ports& on, rio::udp_socket& a, rio::udp_socket& b,
                     io::datagram_info<ipv4_endpoint>* out) -> task<void> {
    (void)co_await a.send_to(letter(on.pool, 10, 0), {group, b.local_endpoint().port()});
    auto received = co_await b.receive_from(on.pool.try_acquire());
    if (received.status)
      *out = *received.status;
  };
  REQUIRE(drive(t.own, exchange(t, from, to, &got)));
  CHECK(got.source == from.local_endpoint());
  CHECK(got.destination == group);
}

TEST_CASE("rio: a flood of refused sends gives each its value, and the receives come back") {
  iocp::port p;
  rio::engine on(p, roomy());
  pool_type pool;
  auto s =
      rio::udp_socket::bind(on, loopback<ipv4_endpoint>(), depth(4), {.report_unreachable = true});
  int refused = 0;
  for (int i = 0; i < 10; ++i) { // more than twice the depth
    ended in;
    start_detached(receive(s, pool.try_acquire(), &in));
    // Another program may take the port, and Windows limits these reports for the whole
    // machine: send again, to another port, when none came within a second.
    for (int tries = 0; tries < 10 && !in.done; ++tries) {
      const auto nobody = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>()).local_endpoint();
      ended sent;
      REQUIRE(drive(p, send(s, letter(pool, 10, 0), nobody, &sent)));
      (void)turn_until(p, [&] { return in.done; });
    }
    REQUIRE(in.done);
    refused += in.value == io::error::connection_refused;
  }
  CHECK_EQ(refused, 10);
  CHECK_EQ(s.stats().received, 0u);
  ended sent, in; // and datagrams still arrive
  REQUIRE(drive(p, send(s, letter(pool, 10, 0), s.local_endpoint(), &sent)));
  REQUIRE(drive(p, receive(s, pool.try_acquire(), &in)));
  CHECK_EQ(in.size.value_or(0), 10u);
}

TEST_CASE("rio: a socket that did not ask for refusals receives past them") {
  iocp::port p;
  rio::engine on(p, roomy());
  pool_type pool;
  auto s = bound(on, depth(4));
  const auto nobody = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>()).local_endpoint();
  ended refused, sent, in;
  REQUIRE(drive(p, send(s, letter(pool, 10, 0), nobody, &refused)));
  REQUIRE(drive(p, send(s, letter(pool, 10, 0), s.local_endpoint(), &sent)));
  REQUIRE(drive(p, receive(s, pool.try_acquire(), &in)));
  CHECK_EQ(in.size.value_or(0), 10u);
}

TEST_CASE("rio: a UDP socket refuses limits of 0 and more memory than the engine may lock") {
  iocp::port p;
  rio::engine_options tight = roomy(0);
  tight.locked_bytes = 33'000; // 20 slots of depth(16, 4) fit, a 21st does not
  rio::engine on(p, tight);
  const auto binding = [&](rio::datagram_limits l) {
    return caught_from([&] { (void)bound(on, l); });
  };
  constexpr caught invalid{thrown::invalid_argument, vtr::errc::invalid_argument};
  constexpr caught full{thrown::out_of_space, vtr::errc::no_buffer_space};
  CHECK(binding({.receives = 0, .receive_size = 1, .sends = 1, .send_size = 1}) == invalid);
  CHECK(binding({.receives = 1, .receive_size = 0, .sends = 1, .send_size = 1}) == invalid);
  CHECK(binding({.receives = 1, .receive_size = 1, .sends = 0, .send_size = 1}) == invalid);
  CHECK(binding({.receives = 1, .receive_size = 1, .sends = 1, .send_size = 0}) == invalid);
  CHECK(binding(depth(16, 5)) == full);
  CHECK(on.last_refusal().what == rio::resource::locked_bytes);
  auto fits = bound(on, depth(16, 4));
  CHECK(binding(depth(1, 1)) == full);
  // 16 receives of 1500 bytes and 4 sends, each rounded up and with its addresses.
  CHECK(fits.locked_bytes() >= 20u * 1500);
  CHECK(fits.locked_bytes() < 20u * 1700);
  CHECK_EQ(on.locked_bytes(), fits.locked_bytes());
  fits.close();
  CHECK(turn_until(p, [&] { return on.locked_bytes() == 0; }));
}
