// Registered I/O streams where they differ from other sockets: how a connection closes, what
// a cancel can do, and what happens at each limit. The peer is a registered stream where
// the case is about what it may lose, else an ordinary socket.
#include "fixtures.hpp"

#include <cstring>
#include <memory>
#include <optional>
#include <vector>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/testing/panics.hpp>

using namespace vtr;
using namespace vtr::rio::testing;
using io::ipv4_endpoint;
using io::testing::caught;
using io::testing::caught_from;
using io::testing::thrown;

namespace {
// How an operation ended.
struct ended {
  bool done = false;
  bool ok = false;
  io::error value{}; // when it ended with a value other than success
  caught threw;
  lease got; // a read's
};
bool failed(const ended& e, thrown kind, vtr::errc code) {
  return e.done && !e.ok && e.threw == caught{kind, code};
}
bool is_value(const ended& e, io::error code) {
  return e.done && !e.ok && e.threw == caught{} && e.value == code;
}

task<void> write(rio::tcp_stream& s, std::span<const std::byte> bytes, ended* out,
                 io::cancel_token token = {}, io::write_option option = io::write_option::none) {
  try {
    const auto done = co_await s.write(bytes, option, token);
    out->ok = done.has_value();
    if (!done)
      out->value = done.error();
  } catch (const vtr::failure& e) {
    out->threw = {io::testing::kind_of(e), e.code()};
  }
  out->done = true;
}
task<void> read(rio::tcp_stream& s, ended* out, io::cancel_token token = {}) {
  try {
    auto done = co_await s.read(token);
    out->ok = done.has_value();
    if (done)
      out->got = std::move(*done);
    else
      out->value = done.error();
  } catch (const vtr::failure& e) {
    out->threw = {io::testing::kind_of(e), e.code()};
  }
  out->done = true;
}
// Reads until the end or a failure, `pause` milliseconds before each read; `out->ok` is
// whether the end came.
void sleep(int milliseconds);
task<void> read_slowly(rio::tcp_stream& s, std::vector<std::byte>* bytes, int pause, ended* out) {
  for (;;) {
    ended one;
    sleep(pause);
    co_await read(s, &one);
    if (one.ok && !one.got.empty()) {
      const auto part = one.got.bytes();
      bytes->insert(bytes->end(), part.begin(), part.end());
      continue;
    }
    *out = std::move(one);
    co_return;
  }
}

std::vector<std::byte> pattern(std::size_t size) {
  std::vector<std::byte> bytes(size);
  for (std::size_t i = 0; i < size; ++i)
    bytes[i] = static_cast<std::byte>(i * 131 + i / 251);
  return bytes;
}

using ordinary = iocp::tcp_stream;
struct pair {
  rio::tcp_stream left;
  rio::tcp_stream right;
};
task<void> connect_pair(rio::engine& on, rio::stream_options options, pair* out) {
  auto [a, b] = co_await connected_pair<ipv4_endpoint>(on, options);
  out->left = std::move(a);
  out->right = std::move(b);
}
pair registered_pair(rio::engine& on, rio::stream_options options = {}) {
  pair made;
  REQUIRE(drive(on.owner(), connect_pair(on, options, &made)));
  return made;
}
task<void> connect_sockets(iocp::port& p, bool registered, ordinary* peer, ordinary* own) {
  auto [a, b] = co_await connected_sockets<ipv4_endpoint>(p, false, registered);
  *peer = std::move(a);
  *own = std::move(b);
}
// A connected socket for a stream, and its ordinary peer.
struct sockets {
  ordinary peer;
  ordinary own;
};
sockets open_sockets(iocp::port& p, bool registered = true) {
  sockets made;
  REQUIRE(drive(p, connect_sockets(p, registered, &made.peer, &made.own)));
  return made;
}

task<void> peer_read(ordinary& peer, lease buffer, std::optional<std::size_t>* size,
                     caught* threw) {
  try {
    auto in = co_await peer.read(std::move(buffer));
    if (in.status)
      *size = *in.status;
  } catch (const vtr::failure& e) {
    *threw = {io::testing::kind_of(e), e.code()};
  }
}
// What the ordinary peer's next read gives: a size, or what it threw.
struct seen {
  std::optional<std::size_t> size;
  caught threw;
};
seen peer_sees(iocp::port& p, ordinary& peer) {
  fixed_buffer_pool<2048, 1> pool;
  seen out;
  REQUIRE(drive(p, peer_read(peer, pool.try_acquire(), &out.size, &out.threw)));
  return out;
}
constexpr caught reset{thrown::connection_failure, vtr::errc::connection_reset};

task<void> peer_write(ordinary& peer, lease buffer, caught* threw) {
  try {
    (void)co_await peer.write(std::move(buffer));
  } catch (const vtr::failure& e) {
    *threw = {io::testing::kind_of(e), e.code()};
  }
}
// Whether the ordinary peer's connection is gone, and not only half closed: it can no
// longer write.
bool was_reset(iocp::port& p, ordinary& peer) {
  fixed_buffer_pool<2048, 1> pool;
  lease out = pool.try_acquire();
  out.append(1);
  caught threw;
  REQUIRE(drive(p, peer_write(peer, std::move(out), &threw)));
  return threw.kind == thrown::connection_failure;
}
constexpr caught closed{thrown::state_conflict, vtr::errc::closed};
constexpr caught aborted{thrown::connection_failure, vtr::errc::connection_aborted};

rio::engine_limits limits(std::uint32_t requests, std::uint32_t buffers, std::uint32_t size,
                          time::duration wait = time::seconds(10)) {
  return {.requests = requests, .buffers = buffers, .buffer_size = size, .close_wait = wait};
}
} // namespace

#include <Windows.h>
namespace {
void sleep(int milliseconds) {
  if (milliseconds != 0)
    ::Sleep(static_cast<DWORD>(milliseconds));
}
} // namespace

// --- closing ------------------------------------------------------------------------------

namespace {
// Writes the response and closes at once; `out_read` is what the reader had by then.
task<void> respond(rio::tcp_stream& s, const std::vector<std::byte>& response,
                   const std::vector<std::byte>& got, std::size_t* out_read, ended* sent) {
  co_await write(s, response, sent);
  *out_read = got.size();
  s.close();
}
} // namespace

TEST_CASE("rio: a last response written and closed reaches a slow registered reader whole") {
  iocp::port p;
  rio::engine on(p, roomy());
  // The first fits the connection unread; the second does not.
  for (const std::size_t size : {std::size_t{50'000}, std::size_t{1'000'000}}) {
    auto [client, server] = registered_pair(on);
    const std::uint64_t clean = on.stats().closed_clean;
    const auto response = pattern(size);
    ended sent, end;
    std::vector<std::byte> got;
    std::size_t read_by_then = 0;
    start_detached(respond(server, response, got, &read_by_then, &sent));
    if (size > 100'000)
      start_detached(read_slowly(client, &got, 1, &end));
    REQUIRE(turn_until(p, [&] { return sent.done; }, 1000));
    CHECK(sent.ok);
    CHECK(read_by_then < size);
    if (size < 100'000) { // the reader comes long after the close
      CHECK(!turn_until(p, [] { return false; }, 5));
      start_detached(read_slowly(client, &got, 1, &end));
    }
    REQUIRE(turn_until(p, [&] { return end.done; }, 1000));
    CHECK(end.ok);
    CHECK(got == response);
    CHECK_EQ(on.closing(), 1u); // the reader has not closed its side
    client.close();
    CHECK(turn_until(p, [&] { return on.closing() == 0; }));
    CHECK_EQ(on.stats().closed_clean, clean + 2);
  }
  CHECK_EQ(on.stats().closed_expired + on.stats().closed_evicted + on.stats().closed_by_peer, 0u);
  CHECK_EQ(on.reserved(), 0u);
}

TEST_CASE("rio: a stream closed after its peer ended needs no wait, and resets nothing") {
  iocp::port p;
  rio::engine on(p, roomy());
  auto [peer, own] = open_sockets(p);
  auto stream = adopted(on, std::move(own));
  peer.shutdown_write();
  ended end;
  REQUIRE(drive(p, read(stream, &end)));
  CHECK(end.ok && end.got.empty());
  stream.close();
  CHECK_EQ(on.closing(), 0u);
  CHECK_EQ(on.stats().closed_clean, 1u);
  CHECK_EQ(on.reserved(), 0u);
  CHECK_EQ(peer_sees(p, peer).size.value_or(99), 0u);
}

TEST_CASE("rio: a peer that never closes is reset after close_wait, from a sleeping port") {
  iocp::port p;
  rio::engine on(p, limits(16, 4, 4096, time::milliseconds(80)));
  auto [peer, own] = open_sockets(p);
  auto stream = adopted(on, std::move(own));
  const iocp::monotonic_clock clock;
  const auto start = clock.now();
  stream.close();
  // One wait for a far deadline has to end in time by itself.
  int waits = 0;
  while (on.closing() != 0 && ++waits < 10)
    p.wait(start + time::seconds(5));
  const auto took = clock.now() - start;
  CHECK(took >= time::milliseconds(80));
  CHECK(took < time::seconds(2));
  CHECK_EQ(on.stats().closed_expired, 1u);
  CHECK_EQ(on.stats().closed_clean, 0u);
  CHECK_EQ(on.reserved(), 0u);
  CHECK(was_reset(p, peer));
}

namespace {
bool carries_bytes(iocp::port& p, rio::tcp_stream& stream, ordinary& peer) {
  ended sent;
  const auto bytes = pattern(100);
  return drive(p, write(stream, bytes, &sent)) && sent.ok &&
         peer_sees(p, peer).size.value_or(0) == 100u;
}
std::vector<sockets> many_sockets(iocp::port& p, int count) {
  std::vector<sockets> made;
  for (int i = 0; i < count; ++i)
    made.push_back(open_sockets(p));
  return made;
}
} // namespace

TEST_CASE("rio: a new connection takes the place of the oldest one that is closing") {
  iocp::port p;
  constexpr std::uint32_t share = 3; // a receive and two sends
  rio::engine on(p, limits(3 * share, 4, 4096));
  std::vector<sockets> made = many_sockets(p, 5);
  std::vector<rio::tcp_stream> streams;
  for (int i = 0; i < 3; ++i)
    streams.push_back(adopted(on, std::move(made[static_cast<std::size_t>(i)].own)));
  // While all three are open, nothing gives way: the answer comes at once, and the socket
  // stays its owner's.
  auto refused = rio::tcp_stream::adopt(on, std::move(made[3].own));
  REQUIRE(!refused.has_value());
  CHECK(refused.error() == io::error::no_buffer_space);
  CHECK(made[3].own.socket() != iocp::no_socket);
  // Closed, in an order of their own, with peers that say nothing.
  for (const std::size_t i : {1u, 0u, 2u})
    streams[i].close();
  CHECK_EQ(on.closing(), 3u);
  auto fourth = rio::tcp_stream::adopt(on, std::move(made[3].own));
  CHECK(fourth.has_value());
  CHECK_EQ(on.stats().closed_evicted, 1u);
  CHECK_EQ(on.closing(), 2u);
  CHECK(was_reset(p, made[1].peer)); // the first one closed
  auto fifth = rio::tcp_stream::adopt(on, std::move(made[4].own));
  CHECK(fifth.has_value());
  CHECK_EQ(on.stats().closed_evicted, 2u);
  // The last one closed is still waiting: its peer's end finishes it cleanly.
  made[2].peer.close();
  CHECK(turn_until(p, [&] { return on.closing() == 0; }));
  CHECK_EQ(on.stats().closed_clean, 1u);
  CHECK(carries_bytes(p, *fifth, made[4].peer));
}

TEST_CASE("rio: an engine destroyed with connections closing ends them and frees its memory") {
  iocp::port p;
  std::vector<sockets> made;
  for (int i = 0; i < 4; ++i)
    made.push_back(open_sockets(p));
  time::instant start;
  {
    rio::engine on(p, roomy());
    for (sockets& s : made) {
      auto stream = adopted(on, std::move(s.own));
      // A receive holds one of the buffers when the stream closes.
      io::cancel_source cancel;
      ended in;
      start_detached(read(stream, &in, cancel.token()));
      cancel.request_cancel();
      CHECK(turn_until(p, [&] { return in.done; }));
      CHECK(is_value(in, io::error::canceled));
    }
    CHECK_EQ(on.closing(), 4u);
    CHECK_EQ(on.buffers().available(), 60u);
    start = iocp::monotonic_clock{}.now();
  } // the pool checks that every buffer came back
  // Not by Windows' own timeout, which ends such a connection after two minutes.
  CHECK(iocp::monotonic_clock{}.now() - start < time::seconds(5));
  for (sockets& s : made)
    CHECK(was_reset(p, s.peer));
}

TEST_CASE("rio: engines come and go on one port with their packets on the way") {
  iocp::port p;
  for (int i = 0; i < 50; ++i) {
    auto [peer, own] = open_sockets(p);
    rio::engine on(p, roomy());
    auto stream = adopted(on, std::move(own));
    ended in;
    start_detached(read(stream, &in));
    p.wait(iocp::monotonic_clock{}.now() + time::milliseconds(1)); // asks for a packet
    CHECK_EQ(on.stats().notifies, 1u);
    if (i % 2 == 0)
      peer.close(); // the packet comes, perhaps before the engine goes
    stream.close();
    while (!in.done)
      p.poll();
    CHECK(in.ok || in.threw == closed);
  }
  p.wait(iocp::monotonic_clock{}.now() + time::milliseconds(1));
}

TEST_CASE("rio: data that arrives for a closed stream ends its wait") {
  iocp::port p;
  rio::engine on(p, roomy());
  auto [client, server] = registered_pair(on);
  server.close();
  CHECK_EQ(on.closing(), 1u);
  const auto bytes = pattern(100);
  ended sent;
  REQUIRE(drive(p, write(client, bytes, &sent)));
  CHECK(turn_until(p, [&] { return on.closing() == 0; }));
  CHECK_EQ(on.stats().closed_by_peer, 1u);
  CHECK_EQ(on.stats().closed_clean, 0u);
}

TEST_CASE("rio: a stream closed with received bytes unread waits for nothing") {
  iocp::port p;
  rio::engine on(p, roomy());
  auto [client, server] = registered_pair(on);
  // The read is canceled; its receive stays and takes the bytes.
  io::cancel_source cancel;
  ended in, sent;
  start_detached(read(server, &in, cancel.token()));
  cancel.request_cancel();
  const auto bytes = pattern(100);
  REQUIRE(drive(p, write(client, bytes, &sent)));
  CHECK(turn_until(p, [&] { return in.done; }));
  const std::size_t free = on.buffers().available();
  server.close();
  CHECK_EQ(on.closing(), 0u);
  CHECK_EQ(on.buffers().available(), free + 1);
  CHECK_EQ(on.reserved(), 3u); // the client's
}

TEST_CASE("rio: close with a write pending resets the connection; the write ends closed") {
  iocp::port p;
  rio::engine on(p, roomy());
  auto [client, server] = registered_pair(on);
  const auto bytes = pattern(1'000'000);
  ended sent, in;
  start_detached(write(server, bytes, &sent));
  start_detached(read(server, &in));
  CHECK(!turn_until(p, [&] { return sent.done; }, 5));
  server.close();
  CHECK(!sent.done); // never from inside the call
  CHECK(turn_until(p, [&] { return sent.done && in.done; }));
  CHECK(failed(sent, thrown::state_conflict, vtr::errc::closed));
  CHECK(failed(in, thrown::state_conflict, vtr::errc::closed));
  CHECK_EQ(on.closing(), 0u);
  ended seen;
  std::vector<std::byte> got;
  REQUIRE(drive(p, read_slowly(client, &got, 0, &seen)));
  CHECK(seen.threw == reset);
}

// --- canceling ----------------------------------------------------------------------------

TEST_CASE("rio: a write canceled in part ends canceled; the writes after it fail, reads go on") {
  iocp::port p;
  rio::engine on(p, roomy());
  auto [client, server] = registered_pair(on);
  const auto bytes = pattern(1'000'000);
  io::cancel_source cancel;
  ended first, second, third;
  start_detached(write(server, bytes, &first, cancel.token()));
  start_detached(write(server, std::span(bytes).first(10), &second));
  CHECK(!turn_until(p, [&] { return first.done; }, 5));
  cancel.request_cancel();
  CHECK(!first.done);
  CHECK(turn_until(p, [&] { return first.done && second.done; }));
  CHECK(is_value(first, io::error::canceled));
  CHECK(second.threw == aborted);
  REQUIRE(drive(p, write(server, std::span(bytes).first(10), &third)));
  CHECK(third.threw == aborted);
  // The other direction.
  ended sent, in;
  REQUIRE(drive(p, write(client, std::span(bytes).first(10), &sent)));
  REQUIRE(drive(p, read(server, &in)));
  CHECK(in.ok);
  CHECK_EQ(in.got.size(), 10u);
}

TEST_CASE("rio: a canceled write whose bytes were all copied goes out whole and succeeds") {
  iocp::port p;
  rio::engine on(p, limits(64, 4, 1 << 20));
  auto [client, server] = registered_pair(on);
  const auto bytes = pattern(500'000); // one piece, more than the connection takes unread
  io::cancel_source cancel;
  ended sent, end;
  start_detached(write(server, bytes, &sent, cancel.token()));
  CHECK(!turn_until(p, [&] { return sent.done; }, 5));
  cancel.request_cancel();
  CHECK(turn_until(p, [&] { return sent.done; }));
  CHECK(sent.ok);
  server.close(); // with those bytes still on the way
  CHECK_EQ(on.closing(), 1u);
  std::vector<std::byte> got;
  REQUIRE(drive(p, read_slowly(client, &got, 1, &end)));
  CHECK(end.ok);
  CHECK(got == bytes);
}

TEST_CASE("rio: a stream closed after its peer's end still sends what is under way") {
  iocp::port p;
  rio::engine on(p, limits(64, 4, 1 << 20));
  auto [client, server] = registered_pair(on);
  ended asked, end;
  REQUIRE(drive(p, write(client, {}, &asked, {}, io::write_option::flush_and_shutdown_write)));
  REQUIRE(drive(p, read(server, &end)));
  CHECK(end.ok && end.got.empty());
  const auto bytes = pattern(500'000);
  io::cancel_source cancel;
  ended sent, all;
  start_detached(write(server, bytes, &sent, cancel.token()));
  cancel.request_cancel(); // it goes on without its caller
  CHECK(turn_until(p, [&] { return sent.done; }));
  CHECK(sent.ok);
  server.close();
  CHECK_EQ(on.closing(), 1u); // for the bytes, not for the peer's end
  std::vector<std::byte> got;
  REQUIRE(drive(p, read_slowly(client, &got, 1, &all)));
  CHECK(all.ok);
  CHECK(got == bytes);
}

TEST_CASE("rio: canceling a write sent from the engine's buffers gives them back by a reset") {
  iocp::port p;
  rio::engine on(p, limits(64, 4, 1 << 20));
  auto [client, server] = registered_pair(on);
  lease own = server.buffers().try_acquire();
  own.append(1 << 20);
  io::cancel_source cancel;
  ended sent, in, later;
  start_detached(write(server, own.bytes(), &sent, cancel.token()));
  start_detached(read(server, &in));
  CHECK(!turn_until(p, [&] { return sent.done; }, 5));
  CHECK_EQ(on.buffers().available(), 2u); // this lease and the read's: nothing was copied
  cancel.request_cancel();
  CHECK(turn_until(p, [&] { return sent.done && in.done; }));
  CHECK(is_value(sent, io::error::canceled));
  CHECK(in.threw == aborted);
  REQUIRE(drive(p, write(server, own.bytes(), &later)));
  CHECK(later.threw == aborted);
  ended seen;
  std::vector<std::byte> got;
  REQUIRE(drive(p, read_slowly(client, &got, 0, &seen)));
  CHECK(seen.threw == reset);
}

TEST_CASE("rio: a canceled read's receive serves the next read, with one buffer in all") {
  iocp::port p;
  rio::engine on(p, roomy());
  auto [client, server] = registered_pair(on);
  const std::size_t free = on.buffers().available();
  for (int i = 0; i < 3; ++i) {
    io::cancel_source cancel;
    ended in;
    start_detached(read(server, &in, cancel.token()));
    cancel.request_cancel();
    CHECK(!in.done);
    CHECK(turn_until(p, [&] { return in.done; }));
    CHECK(is_value(in, io::error::canceled));
    CHECK_EQ(on.buffers().available(), free - 1);
  }
  const auto bytes = pattern(100);
  ended sent, in;
  start_detached(read(server, &in));
  REQUIRE(drive(p, write(client, bytes, &sent)));
  CHECK(turn_until(p, [&] { return in.done; }));
  CHECK(in.ok);
  CHECK(std::memcmp(in.got.bytes().data(), bytes.data(), 100) == 0);
}

// --- limits -------------------------------------------------------------------------------

TEST_CASE("rio: with every buffer in use, reads and writes end no_buffer_space at once") {
  iocp::port p;
  rio::engine on(p, limits(64, 2, 4096));
  auto [client, server] = registered_pair(on);
  lease one = on.buffers().try_acquire();
  lease two = on.buffers().try_acquire();
  const auto bytes = pattern(100);
  ended in, out;
  start_detached(read(server, &in));
  start_detached(write(server, bytes, &out));
  CHECK(is_value(in, io::error::no_buffer_space)); // inside the call
  CHECK(is_value(out, io::error::no_buffer_space));
  CHECK_EQ(on.stats().no_buffer, 2u);
  // Bytes in one of the buffers need no other.
  one.append(100);
  ended own;
  REQUIRE(drive(p, write(server, one.bytes(), &own)));
  CHECK(own.ok);
  // The stream was not harmed.
  two.reset();
  ended again;
  REQUIRE(drive(p, write(server, bytes, &again)));
  CHECK(again.ok);
}

TEST_CASE("rio: a write larger than every buffer together goes out in pieces") {
  iocp::port p;
  rio::engine on(p, limits(64, 2, 1000)); // one of them is the reader's
  auto [client, server] = registered_pair(on, {.sends = 2});
  const auto bytes = pattern(50'500);
  ended sent, end;
  std::vector<std::byte> got;
  start_detached(read_slowly(client, &got, 0, &end));
  start_detached(write(server, bytes, &sent, {}, io::write_option::flush_and_shutdown_write));
  REQUIRE(turn_until(p, [&] { return sent.done && end.done; }, 1000));
  CHECK(sent.ok);
  CHECK(end.ok);
  CHECK(got == bytes);
}

TEST_CASE("rio: streams refuse a socket not opened for them, a closed one, and bad options") {
  iocp::port p;
  rio::engine on(p, roomy());
  const auto adopting = [&](ordinary& from, rio::stream_options options) {
    return caught_from([&] { (void)rio::tcp_stream::adopt(on, std::move(from), options); });
  };
  constexpr caught invalid{thrown::invalid_argument, vtr::errc::invalid_argument};
  auto plain = open_sockets(p, false);
  CHECK(adopting(plain.own, {}) == invalid);
  CHECK(plain.own.socket() != iocp::no_socket);
  auto good = open_sockets(p);
  CHECK(adopting(good.own, {.sends = 0}) == invalid);
  CHECK(adopting(good.own, {.sends = rio::max_sends + 1}) == invalid);
  good.own.close();
  CHECK(adopting(good.own, {}) == closed);
  CHECK_EQ(on.reserved(), 0u);
}

TEST_CASE("rio: an engine refuses limits that are 0 or more than Windows takes") {
  iocp::port p;
  const auto making = [&](rio::engine_limits l) {
    return caught_from([&] { const rio::engine on(p, l); }).kind;
  };
  CHECK(making(limits(0, 4, 4096)) == thrown::invalid_argument);
  CHECK(making(limits(16, 4, 0)) == thrown::invalid_argument);
  CHECK(making(limits(16, 4, 4096, time::duration{0})) == thrown::invalid_argument);
  CHECK(making(limits(1u << 31, 4, 4096)) == thrown::invalid_argument);
  CHECK(making(limits(16, 1u << 20, 8192)) == thrown::invalid_argument); // 8 GiB
  CHECK(making(limits(16, 0, 0)) == thrown::none);                       // for UDP sockets alone
}

TEST_CASE("rio: the memory an engine locks is what its limits say") {
  iocp::port p;
  const rio::engine on(p, limits(16, 32, 4096));
  CHECK(on.locked_bytes() >= 32u * 4096);
  CHECK(on.locked_bytes() < 33u * 4096);
}

TEST_CASE("rio: misuse panics: a second read, an abandoned write, an engine before its stream") {
  CHECK(vtr::testing::panics([] {
    iocp::port p;
    rio::engine on(p, roomy());
    auto [client, server] = registered_pair(on);
    ended one, two;
    start_detached(read(server, &one));
    start_detached(read(server, &two));
  }));
  CHECK(vtr::testing::panics([] {
    iocp::port p;
    rio::engine on(p, roomy());
    auto [client, server] = registered_pair(on);
    const auto bytes = pattern(1'000'000);
    {
      auto dropped = server.write(bytes);
    }
  }));
  CHECK(vtr::testing::panics([] {
    iocp::port p;
    auto on = std::make_unique<rio::engine>(p, roomy());
    auto [client, server] = registered_pair(*on);
    on.reset();
  }));
}
