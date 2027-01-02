// The read that stays under way beside an answer (http_kept_read_test.cpp), over streams that are
// not the test's own: an exchange stream, which panics when a read of it is given up, and TLS,
// whose reads may have something to send.
#include "rooms_below.hpp"

#include "counted_site.hpp"
#include <optional>
#include <string>
#include <vtr/io/stream_adapters.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/exchange_stream.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls_stream/resting_pages.hpp>

namespace {

// One connection of `Below` with its client, and what a server needs.
struct server_twin : simulated_world {
  paged_buffer_pool<> conn_pool{16384}, resp_pool{65536}, client_pool{65536};
  http::server_config cfg;
  http::server_stats stats;
  alloc::arena_memory memory;
  waits_first handler{&ex};
  frame_set frames;
  io::cancel_source stop;
  unsigned reads = 0;

  template <class S>
  task<void> serves(S way) {
    return http::serve_connection(std::move(way), ex, conn_pool, resp_pool, handler, cfg, stats,
                                  stop.token(), frames, memory);
  }
  bool run(task<void> work, duration limit = seconds(60)) {
    work.handle().resume();
    return run_until([&] { return work.handle().done(); }, limit);
  }
};

task<void> keeps_sum(task<std::size_t> of, std::size_t* out) { *out = co_await std::move(of); }
template <class S>
task<void> asks_by_itself(S& way, buffer_pool& buffers, std::size_t* body) {
  const bool answered = co_await asks_once(way, buffers, *body);
  CHECK(answered);
}

// Counts the body's bytes of one read. `more` is false at the end.
template <class S>
task<void> reads_one(S& way, buffer_pool& buffers, std::size_t* body, bool* broken,
                     bool* more = nullptr) {
  auto got = co_await way.read(buffers.try_acquire());
  *broken = !got.status;
  if (more != nullptr)
    *more = got.status && *got.status != 0;
  if (got.status)
    *body += static_cast<std::size_t>(std::ranges::count(got.buffer.bytes(), std::byte{'#'}));
}
template <class S>
task<void> reads_all(S& way, buffer_pool& buffers, std::size_t* body, bool* broken) {
  for (bool more = true; more;)
    co_await reads_one(way, buffers, body, broken, &more);
}

} // namespace

namespace {
struct rests_first : waits_first {
  [[nodiscard]] duration quiet_after() const noexcept { return milliseconds(5); }
};
struct rests_ready {
  [[nodiscard]] duration quiet_after() const noexcept { return milliseconds(5); }
  void operator()(const http::request&, http::response& rs) { (void)rs.write("####"); }
};
// A connection that is quiet before each of three requests. The stream panics when a read of it
// that waits is given up.
template <class Handler>
void check_rests(Handler handler) {
  server_twin at;
  fixed_buffer_pool<16384, 1> its_buffer;
  auto [near, far] = sim::make_exchange_pair(at.b, at.client_pool, at.conn_pool);
  io::stream_as_byte_stream<sim::exchange_stream> client(std::move(near));
  if constexpr (requires { handler.ex; })
    handler.ex = &at.ex;
  auto serving = http::serve_connection(
      io::stream_as_byte_stream<sim::exchange_stream>(std::move(far)), at.ex, its_buffer,
      at.resp_pool, handler, at.cfg, at.stats, at.stop.token(), at.frames, at.memory);
  serving.handle().resume();
  std::size_t body = 0;
  auto asking =
      keeps_sum(asks_by_turns(client, at.client_pool, 3, &at.ex, milliseconds(20)), &body);
  asking.handle().resume();
  const auto taken = [&] { return its_buffer.available() == 0; };
  for (std::size_t n = 0; n < 3; ++n) {
    CHECK(taken());
    CHECK(at.run_until([&] { return !taken(); }, milliseconds(15)));
    CHECK(at.run_until(taken, milliseconds(25)));
  }
  CHECK(
      at.run_until([&] { return serving.handle().done() && asking.handle().done(); }, seconds(60)));
  CHECK_EQ(body, 12u);
}
} // namespace
TEST_CASE(
    "http kept read: over an exchange stream a quiet connection gives its buffer back, and no "
    "read up") {
  check_rests(rests_first{});
  check_rests(rests_ready{});
}

namespace {
// The server's end of TLS whose large buffers go back while nobody asks anything.
class resting_line {
public:
  using end_type = tls::server<tls::default_provider, tls::testing::signer>;
  using state_type =
      tls::stream_state<end_type, sim::stream, alloc::default_pool, tls::resting_hook>;
  resting_line(tls::two_rooms& rooms, const tls::stream_rooms& first, crypto::hmac_drbg& chance,
               const tls::testing::identity& who, sim::stream below)
      : end_({.random = chance,
              .clock = tls::clock_ref(time_),
              .certificates = who.chain,
              .key = who.key,
              .alpn = who.alpn},
             first.messages),
        state_(end_, std::move(below), first.buffers) {
    state_.hook().use(rooms);
  }
  state_type& state() noexcept { return state_; }

private:
  tls::testing::no_time time_;
  end_type end_;
  state_type state_;
};
// One connection over it, whose client is secure_below's.
struct resting_twin : server_twin {
  using pages = tls::resting_pages<resting_line>;
  using client_type = secure_below::client;
  secure_below tls;
  pages* block = nullptr;
  rests_first handler{{&ex}};
  std::optional<client_type> client;
  std::optional<task<void>> serving;

  explicit resting_twin(const sim::stream_config& pipe) {
    auto [near, far] = sim::make_stream_pair(b, pipe);
    auto& one = tls.clients.emplace_back(tls, std::move(near));
    block = pages::make(tls.chance, tls.theirs.who(), std::move(far));
    REQUIRE(run(greets(one, block->inside())));
    client.emplace(one.state.handle());
  }
  static task<void> greets(secure_below::side& one, resting_line& other) {
    co_await vtr::when_all(secure_below::hears(one), answers(other));
  }
  static task<void> answers(resting_line& one) {
    const bool secure = co_await one.state().handshake();
    REQUIRE(secure);
  }
  void serves_it() {
    using way = io::legacy_stream<decltype(block->inside().state().handle())>;
    static_assert(http::resting_stream<way>);
    serving.emplace(http::serve_connection(way(block->inside().state().handle()), ex, conn_pool,
                                           resp_pool, handler, cfg, stats, stop.token(), frames,
                                           memory));
    serving->handle().resume();
  }
  void passes(duration time) {
    (void)run_until([] { return false; }, time);
  }
  // Before the states and their buffers go.
  void ends() {
    client.reset();
    REQUIRE(run_until([&] { return serving->handle().done(); }, seconds(60)));
    serving.reset();
    REQUIRE(run(quiet(block->inside())));
    pages::free(block);
    tls.end(*this);
  }
  static task<void> quiet(resting_line& one) {
    one.state().close();
    co_await one.state().quiesce();
  }
};
} // namespace

TEST_CASE("http kept read: over TLS that rests, requests with pauses between them are answered") {
  resting_twin at({});
  at.serves_it();
  std::size_t body = 0;
  for (int n = 0; n < 4; ++n) {
    const std::size_t seen = body;
    REQUIRE(at.run(asks_by_itself(*at.client, at.client_pool, &body)));
    CHECK_EQ(body, seen + 4);
#if VTR_ALLOC_PAGES_FROM_NEW // (the gauge doesn't see those)
    at.passes(milliseconds(20));
#else
    const std::size_t busy = alloc::system_pages_gauge().held;
    at.passes(milliseconds(20));
    CHECK(alloc::system_pages_gauge().held + 16 <= busy); // 64 KiB
#endif
  }
  at.ends();
}

// The read of TLS waits for room behind an answer that the client takes slowly, and what the client
// sent fills its `in`: to end that read ends the output. The quiet time passes in the middle of it.
TEST_CASE("http kept read: over TLS that rests, an answer that the client takes after the quiet "
          "time is whole") {
  for (std::size_t size = 24'000; size <= 42'000; size += 1000) {
    resting_twin at({.capacity = 1000});
    at.handler.size = size;
    at.serves_it();
    lease ask = at.client_pool.try_acquire();
    REQUIRE(at.run(send_text(*at.client, std::move(ask), "GET / HTTP/1.1\r\nHost: a\r\n\r\n")));
    std::size_t body = 0;
    bool broken = false;
    for (int records = 0; records < 3; ++records)
      REQUIRE(at.run(reads_one(*at.client, at.client_pool, &body, &broken)));
    for (int n = 0; n < 900; ++n) { // 27 bytes each
      REQUIRE(at.tls.clients.front().state.update_key(true));
      if (n % 30 == 0)
        at.passes(milliseconds(1));
    }
    at.passes(milliseconds(200));
    CHECK_EQ(at.handler.calls, 1u);
    CHECK(!at.serving->handle().done());
    for (int records = 0; body < size && !broken && records < 1000; ++records)
      REQUIRE(at.run(reads_one(*at.client, at.client_pool, &body, &broken)));
    CHECK_EQ(body, size);
    CHECK(!broken);
    at.ends();
  }
}

TEST_CASE("http kept read: over TLS each request is one read, and none is canceled") {
  server_twin at;
  secure_below tls;
  auto [client, server] = tls.pair(at, {});
  auto serving = at.serves(counts_reads(std::move(server), at.reads));
  serving.handle().resume();
  std::size_t body = 0;
  REQUIRE(at.run(keeps_sum(asks_by_turns(client, at.client_pool, 5), &body)));
  REQUIRE(at.run_until([&] { return serving.handle().done(); }, seconds(60)));
  CHECK_EQ(body, 20u);
  CHECK_EQ(at.reads, 7u); // (counted_site.hpp)
  tls.end(at);
}

namespace {
// A client over TLS that asks, reads three records of the answer and ends its side.
struct ended_early : server_twin {
  secure_below tls;
  std::optional<secure_below::client> client;
  std::optional<task<void>> serving;
  std::size_t body = 0;
  bool broken = false;

  explicit ended_early(std::size_t size) : ended_early(size, [](http::server_config&) {}) {}
  ended_early(std::size_t size, auto set) {
    set(cfg);
    handler.size = size;
    auto [near, far] = tls.pair(*this, {.capacity = 1000});
    client.emplace(std::move(near));
    serving.emplace(serves(std::move(far)));
    serving->handle().resume();
    lease ask = client_pool.try_acquire();
    REQUIRE(run(send_text(*client, std::move(ask), "GET / HTTP/1.1\r\nHost: a\r\n\r\n")));
    for (int records = 0; records < 3; ++records)
      REQUIRE(run(reads_one(*client, client_pool, &body, &broken)));
    (void)client->shutdown_write();
  }
  void passes(duration time) {
    (void)run_until([] { return false; }, time);
  }
  [[nodiscard]] bool served() const { return serving->handle().done(); }
};
} // namespace

TEST_CASE("http kept read: over TLS a client that has ended its side and reads slowly gets the "
          "whole answer") {
  for (std::size_t size = 24'000; size <= 62'000; size += 1000) {
    ended_early at(size);
    at.passes(milliseconds(20));
    REQUIRE(at.run(reads_all(*at.client, at.client_pool, &at.body, &at.broken)));
    CHECK_EQ(at.body, size);
    CHECK(!at.broken); // close_notify came too
    REQUIRE(at.run_until([&] { return at.served(); }, seconds(60)));
    at.tls.end(at);
  }
}

// 30,000 bytes: the handler has returned, and a part of its answer is still TLS's.
TEST_CASE("http kept read: over TLS a client that has ended its side and never reads holds its "
          "connection for write_timeout, and not past the cut") {
  for (const bool cut : {false, true}) {
    io::cancel_source now; // before the connection, which goes first
    ended_early at(30'000, [&](http::server_config& cfg) { cfg.cut = now.token(); });
    at.passes(milliseconds(20));
    CHECK(!at.served());
    if (cut)
      now.request_cancel();
    const auto from = at.ex.now();
    CHECK(at.run_until([&] { return at.served(); }, seconds(60)));
    const duration took = at.ex.now() - from;
    CHECK(cut ? took < milliseconds(1) : took > seconds(29) && took <= seconds(30));
    at.tls.end(at);
  }
}

TEST_CASE("http kept read: over TLS the server's stop leaves an answer whole beside a read that "
          "waits for room behind it") {
  // The client reads a part, asks for a new key many times and ends its side. So the read has
  // answers to send, finds no room for them, and has nothing to read while it waits: if it is
  // canceled, TLS ends the output. The stop comes while the handler's answer is being written.
  for (std::size_t size = 52'000; size <= 62'000; size += 1000) {
    server_twin at;
    at.handler.size = size;
    secure_below tls;
    auto [client, server] = tls.pair(at, {.capacity = 1000});
    auto serving = at.serves(std::move(server));
    serving.handle().resume();
    lease ask = at.client_pool.try_acquire();
    REQUIRE(at.run(send_text(client, std::move(ask), "GET / HTTP/1.1\r\nHost: a\r\n\r\n")));
    std::size_t body = 0;
    bool broken = false;
    for (int records = 0; records < 3; ++records) // small writes below fill TLS's `out`
      REQUIRE(at.run(reads_one(client, at.client_pool, &body, &broken)));
    for (int n = 0; n < 400; ++n) {
      REQUIRE(tls.clients.front().state.update_key(true));
      if (n % 30 == 0)
        (void)at.run_until([] { return false; }, milliseconds(1));
    }
    (void)client.shutdown_write();
    (void)at.run_until([] { return false; }, milliseconds(20));
    CHECK_EQ(at.handler.calls, 1u);
    CHECK(!serving.handle().done());
    at.stop.request_cancel();
    (void)at.run_until([] { return false; }, milliseconds(20));
    REQUIRE(at.run(reads_all(client, at.client_pool, &body, &broken)));
    CHECK_EQ(body, size);
    CHECK(!broken);
    REQUIRE(at.run_until([&] { return serving.handle().done(); }, seconds(60)));
    tls.end(at);
  }
}
