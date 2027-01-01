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

namespace {

// The other kinds of handler, which answer as waits_first does.
struct at_once {
  exec::executor* ex;
  void operator()(const http::request&, http::response& rs) { (void)rs.write("####"); }
};
struct streams_it {
  exec::executor* ex;
  template <class Body, class Out>
  task<void> stream(const http::request_head&, Body&, Out& out) {
    (void)co_await ex->sleep_for(milliseconds(1));
    out.content_length = 4;
    (void)co_await out.write(std::string_view("####"));
  }
};
struct takes_both : waits_first {
  using waits_first::operator();
  mutable unsigned asked = 0;
  bool streams(const http::request_head&) const noexcept { return asked++ % 2 == 0; }
  template <class Body, class Out>
  task<void> stream(const http::request_head&, Body&, Out& out) {
    out.content_length = 4;
    (void)co_await out.write(std::string_view("####"));
  }
};
// Each of them on a connection that gives its buffer back in a pause.
template <class Handler>
struct rests : Handler {
  [[nodiscard]] duration quiet_after() const noexcept { return milliseconds(5); }
};

// One connection of `Below` with its client, and what a server needs.
template <class Handler = waits_first>
struct server_twin : simulated_world {
  paged_buffer_pool<> conn_pool{16384}, resp_pool{65536}, client_pool{65536};
  fixed_buffer_pool<16384, 1> its_buffer; // the connection's
  http::server_config cfg;
  http::server_stats stats;
  alloc::arena_memory memory;
  Handler handler{};
  frame_set frames;
  io::cancel_source stop;
  unsigned reads = 0;

  server_twin() { handler.ex = &ex; }
  template <class S>
  task<void> serves(S way) {
    return http::serve_connection(std::move(way), ex, its_buffer, resp_pool, handler, cfg, stats,
                                  stop.token(), frames, memory);
  }
  bool run(task<void> work, duration limit = seconds(60)) {
    work.handle().resume();
    return run_until([&] { return work.handle().done(); }, limit);
  }
};

task<void> keeps_sum(task<std::size_t> of, std::size_t* out) { *out = co_await std::move(of); }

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

// Three requests over an exchange stream, 20 ms apart, with each block that the connection asks for
// refused in its turn: it ends that connection alone, which gives up no read (the stream panics).
// Returns how many of these ends came after an answer.
template <class Handler>
unsigned each_block_refused() {
  unsigned after_an_answer = 0;
  for (std::size_t nth = 0;; ++nth) {
    REQUIRE(nth < 100);
    server_twin<Handler> at;
    at.frames.refuse_after = nth;
    at.frames.refusals = 1;
    auto [near, far] = sim::make_exchange_pair(at.b, at.client_pool, at.conn_pool);
    io::stream_as_byte_stream<sim::exchange_stream> client(std::move(near));
    std::optional<task<void>> serving;
    try {
      serving.emplace(at.serves(io::stream_as_byte_stream<sim::exchange_stream>(std::move(far))));
      serving->handle().resume();
    } catch (const vtr::out_of_space&) { // the connection's own frame
    }
    std::size_t body = 0;
    task<void> asking =
        keeps_sum(asks_by_turns(client, at.client_pool, 3, &at.ex, milliseconds(20)), &body);
    asking.handle().resume();
    if constexpr (http::resting_handler<Handler>) { // it does rest, over this stream too
      (void)at.run_until([] { return false; }, milliseconds(15));
      if (at.frames.refused == 0)
        CHECK(!at.its_buffer.try_acquire().empty());
    }
    const auto over = [&] { return !serving || serving->handle().done(); };
    CHECK(at.run_until(over, seconds(60)));
    serving.reset(); // closes its stream, and so the client's read ends
    CHECK(at.run_until([&] { return asking.handle().done(); }, seconds(60)));
    CHECK_EQ(at.frames.in_use(), 0u);
    after_an_answer += at.frames.refused != 0 && body != 0 ? 1 : 0;
    if (at.frames.refused == 0) {
      CHECK_EQ(body, 12u);
      return after_an_answer;
    }
  }
}

} // namespace

TEST_CASE("http kept read: over an exchange stream any one refused block ends one connection, and "
          "its read first") {
  const unsigned after_an_answer = each_block_refused<waits_first>();
  if (!vtr::testing::elides_awaited_frames) // (Clang has no frame there to refuse)
    CHECK(after_an_answer > 0);
  (void)each_block_refused<at_once>();
  (void)each_block_refused<streams_it>();
  (void)each_block_refused<takes_both>();
}

TEST_CASE("http kept read: the same for a connection that gives its buffer back in the pauses") {
  (void)each_block_refused<rests<waits_first>>();
  (void)each_block_refused<rests<at_once>>();
  (void)each_block_refused<rests<streams_it>>();
  (void)each_block_refused<rests<takes_both>>();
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
