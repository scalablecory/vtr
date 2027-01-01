// tcp_exchange_stream (decision 0054's stream contract over loopback TCP, receiving through
// a buffer_ring): the contract suite (stream_exchange_contract.hpp) and its panics, then
// what only the buffer ring shows: an idle connection holds no buffer, a read ends
// no_buffer_space at once when the ring is full and empty or the pool is dry, the ring's
// growth from its pool
// and what it gives back, and its refusals.
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/testing/stream_exchange_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/exchange.hpp>

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <optional>
#include <utility>
#include <vector>

using namespace vtr;

namespace {

void print(const io::testing::report& rep) {
  if (!rep.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n",
                 rep.suite_case ? rep.suite_case : "?", rep.expr, rep.line);
}

// Runs the ring until `done` or the limit; false on the limit (each case takes milliseconds
// on loopback: a stall fails well inside mutate.py's timeout).
template <class Done>
bool pump(uring::ring& r, Done done, time::duration limit = time::seconds(5)) {
  const auto end = uring::monotonic_clock{}.now() + limit;
  while (!done()) {
    if (uring::monotonic_clock{}.now() > end)
      return false;
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  }
  return true;
}

// Runs `t` to completion with nothing but the ring.
bool drive(uring::ring& r, task<void> t) {
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(std::move(t), &hook);
  return pump(r, [&] { return hook.done; });
}

const io::ipv4_address loopback = io::ipv4_address::from_octets(127, 0, 0, 1);

struct exchange_fixture {
  using stream_type = uring::tcp_exchange_stream;
  uring::ring ring;
  fixed_buffer_pool<2048, 64> pool;
  std::optional<uring::buffer_ring> bufs;
  std::uint32_t entries;

  explicit exchange_fixture(uring::buffer_ring_config cfg = {.entries = 32})
      : entries(cfg.entries) {
    VTR_ASSERT(ring.init().has_value());
    bufs.emplace(ring, pool, cfg);
  }
  // The streams' last operations end in the ring: let them, before the buffer ring goes.
  ~exchange_fixture() {
    (void)pump(ring, [&] { return ring.table().in_use() == 0; });
  }

  static task<void> do_accept(uring::tcp_listener& listener, uring::tcp_stream* out) {
    auto s = co_await listener.accept();
    VTR_ASSERT(s.has_value());
    *out = std::move(*s);
  }
  static task<void> do_connect(uring::ring& r, io::ipv4_endpoint ep, uring::tcp_stream* out) {
    auto s = co_await uring::connect(r, ep);
    VTR_ASSERT(s.has_value());
    *out = std::move(*s);
  }
  task<std::pair<stream_type, stream_type>> connect() {
    auto listener = uring::tcp_listener::listen(ring, {loopback, 0});
    uring::tcp_stream a, b;
    co_await when_all(do_accept(listener, &b), do_connect(ring, listener.local_endpoint(), &a));
    co_return std::pair{stream_type(std::move(a), *bufs), stream_type(std::move(b), *bufs)};
  }
  bool run(task<void> t) { return drive(ring, std::move(t)); }
  // The ring's buffers no reader holds.
  std::size_t buffers_free() const noexcept { return entries - bufs->stats().out; }
};

bool exchange_case(const char* name) {
  exchange_fixture fixture;
  auto rep = io::testing::run_stream_exchange_case(fixture, name);
  print(rep);
  return rep.ok();
}

bool panic_case(const char* name) {
  return testing::panics([name] {
    exchange_fixture fixture;
    (void)io::testing::run_stream_exchange_case(fixture, name);
  });
}

task<void>
make_pair(exchange_fixture& f,
          std::optional<std::pair<uring::tcp_exchange_stream, uring::tcp_exchange_stream>>& out) {
  out.emplace(co_await f.connect());
}

std::span<const std::byte> text(const char* chars) {
  return {reinterpret_cast<const std::byte*>(chars), std::strlen(chars)};
}

// Writes `chars` on `from`, then reads it whole on `to` into `out` (one buffer).
task<void> send_one(uring::tcp_exchange_stream& from, uring::tcp_exchange_stream& to,
                    const char* chars, lease& out) {
  (void)co_await from.write(text(chars), io::flush);
  auto in = co_await to.read();
  VTR_ASSERT(in.has_value());
  out = std::move(*in);
}

// A read left outstanding, its result kept.
task<void> read_later(uring::tcp_exchange_stream& s, std::optional<io::outcome<lease>>& out,
                      io::cancel_token token = {}) {
  out.emplace(co_await s.read(token));
}

// A read that close() ends: `closed` once it threw state_conflict (closed).
task<void> read_closed(uring::tcp_exchange_stream& s, bool& closed) {
  try {
    (void)co_await s.read();
  } catch (const vtr::state_conflict& e) {
    closed = e.is(vtr::errc::closed);
  }
}

task<void> write_text(uring::tcp_exchange_stream& w, const char* chars) {
  (void)co_await w.write(text(chars), io::flush);
}

void make_ring(uring::ring& owner, buffer_pool& source, uring::buffer_ring_config cfg) {
  uring::buffer_ring made(owner, source, cfg);
}

} // namespace

TEST_CASE("uring exchange: written bytes arrive intact, in buffers the reader owns") {
  CHECK(exchange_case("transfer"));
}
TEST_CASE("uring exchange: a send ring's slices with eight writes outstanding arrive in order") {
  CHECK(exchange_case("bulk"));
}
TEST_CASE("uring exchange: writes take their place at the call and complete in that order") {
  CHECK(exchange_case("issue_order"));
  CHECK(exchange_case("several_writers"));
}
TEST_CASE("uring exchange: no byte of a write is read after it completed") {
  CHECK(exchange_case("untouched_after_completion"));
}
TEST_CASE("uring exchange: a shutdown write ends the output after its bytes; reading goes on") {
  CHECK(exchange_case("half_close"));
  CHECK(exchange_case("shutdown_alone"));
}
TEST_CASE("uring exchange: a canceled read loses nothing") {
  CHECK(exchange_case("cancel_read_local"));
}
TEST_CASE("uring exchange: a read waits through many writes of its own end") {
  CHECK(exchange_case("read_through_writes"));
}
TEST_CASE("uring exchange: a canceled token cancels a read and a write before they start") {
  CHECK(exchange_case("precanceled"));
  CHECK(exchange_case("cancel_queued_write"));
}
TEST_CASE("uring exchange: close ends every outstanding operation, each still awaited") {
  CHECK(exchange_case("close_ends_outstanding"));
}
TEST_CASE("uring exchange: the peer's close ends reads and refuses writes") {
  CHECK(exchange_case("peer_close"));
}
TEST_CASE("uring exchange: an abort reaches the peer as a reset after its data") {
  CHECK(exchange_case("abort_resets_peer"));
}
TEST_CASE("uring exchange: an abandoned write, an abandoned read and a second read panic") {
  CHECK(panic_case("abandoned_write"));
  CHECK(panic_case("abandoned_read"));
  CHECK(panic_case("second_read"));
}

TEST_CASE("uring exchange: an idle connection's pending read holds no buffer") {
  exchange_fixture f;
  std::optional<std::pair<uring::tcp_exchange_stream, uring::tcp_exchange_stream>> pair;
  REQUIRE(f.run(make_pair(f, pair)));
  auto& [left, right] = *pair;
  const std::size_t pool_before = f.pool.available();
  std::optional<io::outcome<lease>> got;
  start_detached(read_later(right, got));
  (void)pump(f.ring, [] { return false; }, time::milliseconds(30)); // the receive is in the kernel
  CHECK(!got.has_value());
  CHECK_EQ(right.stats().recvs, 1u);
  CHECK_EQ(f.bufs->stats().out, 0u);         // no buffer is held for it
  CHECK_EQ(f.pool.available(), pool_before); // nor taken from the pool
  lease sent;
  REQUIRE(f.run(send_one(right, left, "ping", sent))); // the other way meanwhile
  REQUIRE(f.run(write_text(left, "pong")));
  REQUIRE(pump(f.ring, [&] { return got.has_value(); }));
  REQUIRE(got->has_value());
  CHECK_EQ((*got)->size(), 4u);
  CHECK_EQ(f.bufs->stats().out, 2u); // the two delivered buffers, until dropped
  got.reset();
  sent.reset();
  CHECK_EQ(f.bufs->stats().out, 0u);
  CHECK_EQ(f.bufs->stats().recycled, 2u);
  left.close();
  right.close();
}

TEST_CASE("uring exchange: readers hold more buffers than the kernel's ring has slots") {
  // The ring's entries bound the buffers waiting in the kernel, not those readers hold
  // (decision 0124: it grows with them).
  exchange_fixture f({.entries = 2});
  std::optional<std::pair<uring::tcp_exchange_stream, uring::tcp_exchange_stream>> pair;
  REQUIRE(f.run(make_pair(f, pair)));
  auto& [left, right] = *pair;
  lease held[5];
  const char* const texts[5] = {"one", "two", "three", "four", "five"};
  for (int i = 0; i < 5; ++i)
    REQUIRE(f.run(send_one(left, right, texts[i], held[i])));
  CHECK_EQ(f.bufs->stats().out, 5u);
  CHECK_EQ(f.bufs->stats().refusals, 0u);
  CHECK_EQ(right.stats().no_buffer, 0u);
  for (auto& l : held)
    l.reset();
  CHECK_EQ(f.bufs->stats().out, 0u);
  CHECK(f.bufs->stats().ready <= 2u); // what the kernel's ring keeps: the rest went back
  left.close();
  right.close();
}

TEST_CASE("uring exchange: a read that finds the buffer ring empty and the pool dry ends "
          "no_buffer_space at once, and the next read gets the data") {
  // No spare: the kernel's ring is empty whenever no receive is pending.
  exchange_fixture f({.entries = 2, .spare = 0});
  std::optional<std::pair<uring::tcp_exchange_stream, uring::tcp_exchange_stream>> pair;
  REQUIRE(f.run(make_pair(f, pair)));
  auto& [left, right] = *pair;
  lease first, second;
  REQUIRE(f.run(send_one(left, right, "one", first)));
  REQUIRE(f.run(send_one(left, right, "two", second)));
  REQUIRE(f.bufs->stats().ready == 0u);
  std::vector<lease> rest; // the pool's other buffers, so it is dry: out of memory
  for (lease l = f.pool.try_acquire(); !l.empty(); l = f.pool.try_acquire()) {
    VTR_ASSERT(rest.size() < 64);
    rest.push_back(std::move(l));
  }
  std::optional<io::outcome<lease>> got;
  start_detached(read_later(right, got));
  REQUIRE(f.run(write_text(left, "three")));
  REQUIRE(pump(f.ring, [&] { return got.has_value(); }));
  REQUIRE(!got->has_value()); // refused, not waited out
  CHECK(got->error() == io::error::no_buffer_space);
  CHECK_EQ(right.stats().no_buffer, 1u);
  CHECK_EQ(f.bufs->stats().refusals, 1u);
  rest.clear(); // memory comes back: the next read is served
  got.reset();
  start_detached(read_later(right, got));
  REQUIRE(pump(f.ring, [&] { return got.has_value(); }));
  REQUIRE(got->has_value());
  CHECK_EQ((*got)->size(), 5u);
  CHECK(std::memcmp((*got)->bytes().data(), "three", 5) == 0);
  got.reset();
  first.reset();
  second.reset();
  left.close();
  right.close();
}

TEST_CASE("uring exchange: close ends a read whose receive is in the kernel") {
  exchange_fixture f;
  std::optional<std::pair<uring::tcp_exchange_stream, uring::tcp_exchange_stream>> pair;
  REQUIRE(f.run(make_pair(f, pair)));
  auto& [left, right] = *pair;
  bool closed = false;
  start_detached(read_closed(right, closed));
  (void)pump(f.ring, [] { return false; }, time::milliseconds(30)); // the receive is submitted
  CHECK_EQ(right.stats().recvs, 1u);
  right.close();
  CHECK(!closed); // ended from the receive's completion, not inside close()
  REQUIRE(pump(f.ring, [&] { return closed; }));
  left.close();
}

TEST_CASE("uring exchange: close keeps the descriptor until its receive's terminal completion, "
          "then closes it") {
  exchange_fixture f;
  std::optional<std::pair<uring::tcp_exchange_stream, uring::tcp_exchange_stream>> pair;
  REQUIRE(f.run(make_pair(f, pair)));
  auto& [left, right] = *pair;
  bool closed = false;
  start_detached(read_closed(right, closed));
  (void)pump(f.ring, [] { return false; }, time::milliseconds(30)); // the receive is submitted
  const int fd = right.fd();
  right.close();
  CHECK_EQ(right.fd(), -1);
  CHECK(::fcntl(fd, F_GETFD) >= 0); // the receive may still name it: no socket takes it yet
  REQUIRE(pump(f.ring, [&] { return closed; }));
  errno = 0;
  CHECK_EQ(::fcntl(fd, F_GETFD), -1); // closed at the receive's terminal completion
  CHECK_EQ(errno, EBADF);
  left.close();
}

TEST_CASE("uring buffer_ring: refuses a bad config, a short pool and a group taken") {
  uring::ring ring;
  REQUIRE(ring.init().has_value());
  fixed_buffer_pool<2048, 8> pool;
  using make_fn = void (*)(uring::ring&, buffer_pool&, uring::buffer_ring_config);
  make_fn volatile make = &make_ring;
  bool refused = false;
  try {
    make(ring, pool, {.entries = 3}); // not a power of two
  } catch (const vtr::invalid_argument& e) {
    refused = e.is(vtr::errc::invalid_argument); // by the config's check, not the kernel's
  }
  CHECK(refused);
  refused = false;
  try {
    make(ring, pool, {.entries = 2, .spare = 4}); // more spare buffers than slots
  } catch (const vtr::invalid_argument& e) {
    refused = e.is(vtr::errc::invalid_argument);
  }
  CHECK(refused);
  refused = false;
  try {
    make(ring, pool, {.entries = 2, .headroom = 2048}); // no room after the headroom
  } catch (const vtr::invalid_argument&) {
    refused = true;
  }
  CHECK(refused);
  refused = false;
  try {
    make(ring, pool, {.entries = 16, .spare = 16}); // the pool has 8
  } catch (const vtr::out_of_space&) {
    refused = true;
  }
  CHECK(refused);
  CHECK_EQ(pool.available(), 8u); // every buffer it took went back
  uring::buffer_ring kept(ring, pool, {.group = 3, .entries = 4, .spare = 4});
  refused = false;
  try {
    make(ring, pool, {.group = 3, .entries = 4});
  } catch (const vtr::state_conflict& e) {
    refused = e.is(vtr::errc::exists);
  }
  CHECK(refused);
  CHECK_EQ(pool.available(), 4u);
}

TEST_CASE("uring buffer_ring: destroying it while a reader holds a buffer panics") {
  CHECK(testing::panics([] {
    exchange_fixture f({.entries = 2});
    std::optional<std::pair<uring::tcp_exchange_stream, uring::tcp_exchange_stream>> pair;
    VTR_ASSERT(f.run(make_pair(f, pair)));
    lease held;
    VTR_ASSERT(f.run(send_one(pair->first, pair->second, "x", held)));
    pair.reset();
    f.bufs.reset();
  }));
}

TEST_CASE("uring buffer_ring: takes buffers from its pool as receives need them, then gives "
          "the surplus back") {
  exchange_fixture f({.entries = 32, .spare = 2});
  CHECK_EQ(f.bufs->held(), 2u); // the spare ones, not the 32 slots
  CHECK_EQ(f.pool.available(), 62u);
  std::optional<std::pair<uring::tcp_exchange_stream, uring::tcp_exchange_stream>> pair;
  REQUIRE(f.run(make_pair(f, pair)));
  auto& [left, right] = *pair;
  std::array<lease, 8> held;
  for (lease& one : held)
    REQUIRE(f.run(send_one(left, right, "data", one)));
  CHECK_EQ(right.stats().recvs, 8u); // each receive found a buffer: the ring kept 2 ready
  CHECK_EQ(right.stats().no_buffer, 0u);
  CHECK_EQ(f.bufs->stats().out, 8u);
  CHECK_EQ(f.bufs->stats().ready, 2u);
  CHECK_EQ(f.bufs->stats().acquired, 10u);
  for (lease& one : held)
    one.reset();
  CHECK_EQ(f.bufs->stats().recycled, 2u); // back into the ring up to twice spare
  CHECK_EQ(f.bufs->stats().returned, 6u); // the rest back to the pool
  CHECK_EQ(f.bufs->held(), 4u);
  CHECK_EQ(f.pool.available(), 60u);
  left.close();
  right.close();
}

TEST_CASE("uring buffer_ring: with no spare, a receive that finds the ring empty takes a "
          "buffer from the pool, and an idle ring holds none") {
  exchange_fixture f({.entries = 2, .spare = 0});
  CHECK_EQ(f.bufs->held(), 0u);
  std::optional<std::pair<uring::tcp_exchange_stream, uring::tcp_exchange_stream>> pair;
  REQUIRE(f.run(make_pair(f, pair)));
  auto& [left, right] = *pair;
  for (const char* word : {"one", "two", "three"}) { // more rounds than slots: ids are reused
    lease got;
    REQUIRE(f.run(send_one(left, right, word, got)));
    CHECK_EQ(got.size(), std::strlen(word));
    got.reset();
    CHECK_EQ(f.bufs->held(), 0u); // given back to the pool at once
  }
  CHECK_EQ(right.stats().recvs, 6u); // each read: the receive that found none, and the retry
  CHECK_EQ(right.stats().no_buffer, 0u);
  CHECK_EQ(f.bufs->stats().acquired, 3u);
  CHECK_EQ(f.bufs->stats().returned, 3u);
  CHECK_EQ(f.bufs->ids(), 1u); // one id served every round
  CHECK_EQ(f.pool.available(), 64u);
  left.close();
  right.close();
}

TEST_CASE("uring buffer_ring: with the pool dry, a read ends no_buffer_space at once, and the "
          "next is served once a buffer is back") {
  exchange_fixture f({.entries = 32, .spare = 0});
  std::optional<std::pair<uring::tcp_exchange_stream, uring::tcp_exchange_stream>> pair;
  REQUIRE(f.run(make_pair(f, pair)));
  auto& [left, right] = *pair;
  lease first;
  REQUIRE(f.run(send_one(left, right, "one", first)));
  std::array<lease, 64> hog; // the rest of the pool, taken from under the ring
  std::size_t hogged = 0;
  for (lease got = f.pool.try_acquire(); !got.empty(); got = f.pool.try_acquire()) {
    REQUIRE(hogged < hog.size());
    hog[hogged++] = std::move(got);
  }
  CHECK_EQ(hogged, 63u);
  std::optional<io::outcome<lease>> got;
  start_detached(read_later(right, got));
  REQUIRE(f.run(write_text(left, "two")));
  REQUIRE(pump(f.ring, [&] { return got.has_value(); }));
  REQUIRE(!got->has_value());
  CHECK(got->error() == io::error::no_buffer_space);
  CHECK_EQ(right.stats().no_buffer, 1u);
  CHECK_EQ(f.bufs->stats().refusals, 1u);
  hog[0].reset(); // a buffer back in the pool: the next read's receive grows the ring
  got.reset();
  start_detached(read_later(right, got));
  REQUIRE(pump(f.ring, [&] { return got.has_value(); }));
  REQUIRE(got->has_value());
  CHECK(std::memcmp((*got)->bytes().data(), "two", 3) == 0);
  CHECK_EQ(f.bufs->stats().refusals, 1u);
  got.reset();
  first.reset();
  for (lease& one : hog)
    one.reset();
  left.close();
  right.close();
}

TEST_CASE("uring buffer_ring: spare buffers past one block of ids are taken when made and all "
          "go back when destroyed") {
  uring::ring ring;
  REQUIRE(ring.init().has_value());
  fixed_buffer_pool<256, 128> pool;
  {
    uring::buffer_ring made(ring, pool, {.entries = 128, .spare = 100});
    CHECK_EQ(made.held(), 100u);
    CHECK_EQ(made.stats().ready, 100u);
    CHECK_EQ(pool.available(), 28u);
  }
  CHECK_EQ(pool.available(), 128u);
}
