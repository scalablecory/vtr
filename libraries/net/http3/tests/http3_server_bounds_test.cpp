// http3::server's bounds and refusals (server.hpp) over the simulator's datagram network,
// against the HTTP/3 test client: a 503 that cannot be sent releasing its request, a
// streaming handler's invalid status answered 500, the stall deadline on a response, the
// connections from one address, and a stop's GOAWAY and drain.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <vtr/coro/testing/counting_frames.hpp>

#include "http3_server_scenario.hpp"

using namespace http3_server_scenario;

namespace {

// A heap that refuses `refusals` takes from the `refuse_at`-th one counted from `takes` = 0,
// and counts the octets it has out.
struct heap_gate {
  std::size_t out = 0, takes = 0, refused = 0;
  std::size_t refuse_at = ~std::size_t{0}, refusals = 0;
};
void* gate_take(void* ctx, std::size_t bytes, std::size_t align) noexcept {
  auto& g = *static_cast<heap_gate*>(ctx);
  const std::size_t n = g.takes++;
  if (n >= g.refuse_at && n - g.refuse_at < g.refusals) {
    ++g.refused;
    return nullptr;
  }
  g.out += bytes;
  return alloc::default_take(nullptr, bytes, align);
}
void gate_give(void* ctx, void* block, std::size_t bytes, std::size_t align) noexcept {
  static_cast<heap_gate*>(ctx)->out -= bytes;
  alloc::default_give(nullptr, block, bytes, align);
}
template <class Scenario>
void gate(Scenario& sc, heap_gate& g) {
  sc.fx.memory.take = gate_take;
  sc.fx.memory.give = gate_give;
  sc.fx.memory.ctx = &g;
  sc.fx.memory.keep_spare = false;
}
// Runs `sc` for `span` of virtual time, or until nothing is left to happen in it: the
// acknowledgments and retirements after an exchange.
template <class Scenario>
void settle(Scenario& sc, time::duration span = time::milliseconds(200)) {
  (void)sc.fx.run_until([] { return false; }, span);
}
} // namespace

namespace {

// What refuses the request at its start, before the heap refuses its 503's queue.
enum class refusal : std::uint8_t { run_record, response_buffer, task_frame };

// A request refused at its start whose 503 cannot be sent (the heap refuses its queue: the
// stream is reset) must release its record and arena then, not hold them until the
// connection ends. On one connection, after a first exchange, each take from the second
// request's decoding on is refused in turn (with the one after it, for `run_record`, whose
// refusal is a take too); after that request's end the heap holds what it held before it.
// True when some round saw the refusal and the reset together.
template <class Handler, class Frames = alloc::default_pool>
bool refusals_release(refusal what) {
  bool seen = false;
  for (std::size_t at = 0; at < 24; ++at) {
    Handler h{};
    heap_gate g; // before the scenario: what it holds goes back to it at the scenario's end
    scenario<Handler, Frames> sc(h);
    if constexpr (requires { h.ex; })
      h.ex = &sc.fx.ex;
    gate(sc, g);
    sc.app.close_when_done = false;
    sc.app.requests.push_back(get("/a"));
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
    REQUIRE(sc.fx.run_until([&] { return sc.app.requests[0].done; }));
    settle(sc);
    std::vector<vtr::lease> held; // the response buffers, for `response_buffer`
    for (int i = 0; what == refusal::response_buffer && i < 64; ++i) { // bounded: 32 buffers
      vtr::lease taken = sc.fx.responses.try_acquire();
      if (taken.empty())
        break;
      held.push_back(std::move(taken));
    }
    if constexpr (requires { sc.frames.refusals; })
      sc.frames.refusals = 1;
    const std::size_t before = g.out;
    g.takes = 0;
    g.refuse_at = at;
    g.refusals = what == refusal::run_record ? 2 : 1;
    sc.app.requests.push_back(get("/b"));
    poke(sc);
    REQUIRE(sc.fx.run_until([&] { return sc.app.requests[1].done; }));
    settle(sc);
    CHECK_EQ(g.out, before);
    CHECK_EQ(sc.server.running(), 0u);
    CHECK_EQ(sc.server.sessions(), 1u);
    const std::uint64_t refused = what == refusal::run_record        ? sc.stats.refused_requests
                                  : what == refusal::response_buffer ? sc.stats.no_response_buffer
                                                                     : sc.stats.no_frame;
    if (refused == 1 && sc.app.requests[1].reset)
      seen = true;
  }
  return seen;
}

// awaited_handler, default-constructible (its executor set by the scenario's user).
struct awaited : awaited_handler {
  awaited() : awaited_handler{nullptr, time::milliseconds(1)} {}
};

} // namespace

TEST_CASE("http3 server: a 503 that cannot be sent releases its request's record and arena") {
  CHECK(refusals_release<awaited>(refusal::run_record));
  CHECK(refusals_release<awaited>(refusal::response_buffer));
  CHECK(refusals_release<buffered_handler>(refusal::response_buffer));
  CHECK(refusals_release<awaited, testing::counting_frames>(refusal::task_frame));
}

namespace {

// Streaming: `pieces` writes of `size` octets, then finish; what each write returned.
struct big_streamer {
  std::size_t pieces = 32, size = 2048;
  std::size_t wrote = 0;
  bool failed = false, stopped = false; // a write refused; the request's stop seen then
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head&, Body&, Out& out) {
    const std::string piece(size, 'b');
    for (std::size_t i = 0; i < pieces; ++i) {
      const bool went = co_await out.write(piece);
      if (!went) {
        failed = true;
        stopped = out.stop().requested();
        co_return;
      }
      ++wrote;
    }
    (void)co_await out.finish();
  }
};

constexpr time::duration stall = time::seconds(2);

// The config of the stall cases: `stall_timeout`, and a write window that holds the whole
// response (`whole`: the handler ends, its response queued) or one piece (it waits).
h3::server_config stall_config(time::duration stall_timeout, bool whole) {
  h3::server_config cfg;
  cfg.stall_timeout = stall_timeout;
  cfg.write_window = whole ? std::size_t{1} << 20 : 4096;
  cfg.write_timeout = time::seconds(60); // longer than any case: the stall decides
  return cfg;
}

// Raises the client's read budget by `octets` every `every`, poking it to read, `rounds`
// times: a slow reader that keeps taking.
task<void> trickle(scenario<big_streamer>& sc, std::size_t octets, time::duration every,
                   std::size_t rounds) {
  for (std::size_t i = 0; i < rounds && !sc.fx.stop.token().requested(); ++i) {
    co_await io::pause_until(sc.fx.ex, sc.fx.ex.now() + every, sc.fx.stop.token());
    sc.app.read_budget += octets;
    poke(sc);
  }
}

} // namespace

TEST_CASE("http3 server: a response the client stops taking is reset at its stall deadline") {
  for (const bool whole : {true, false}) { // queued after the handler ended, or while it waits
    big_streamer streamer;
    heap_gate g; // before the scenario: what it holds goes back to it at the scenario's end
    scenario<big_streamer> sc(streamer, {.latency = time::milliseconds(5)}, 1,
                              stall_config(stall, whole));
    gate(sc, g);
    sc.app.close_when_done = false;
    // A first response, read whole, so what the connection holds is measured after it.
    sc.app.requests.push_back(get("/first"));
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
    REQUIRE(sc.fx.run_until([&] { return sc.app.requests[0].done; }, time::seconds(30)));
    settle(sc);
    const std::size_t before = g.out;
    sc.app.read_budget = 0; // reads nothing: its credit closes at the stream window
    // Past the client's credit and QUIC's ring.
    REQUIRE(streamer.pieces * streamer.size > 4 * stream_window);
    sc.app.requests.push_back(get("/big"));
    const time::instant start = sc.fx.ex.now();
    poke(sc);
    REQUIRE(sc.fx.run_until([&] { return sc.app.requests[1].done; }));
    const time::duration took = sc.fx.ex.now() - start;
    CHECK(took >= stall);                          // not before the deadline
    CHECK(took < stall + time::milliseconds(300)); // and at it, not at a later event
    CHECK(sc.app.requests[1].reset);
    CHECK_EQ(sc.app.requests[1].reset_code, h3::code(h3::error_code::request_cancelled));
    CHECK_EQ(sc.stats.stall_timeouts, 1u);
    CHECK_EQ(sc.stats.write_timeouts, 0u);
    CHECK_EQ(sc.stats.peer_resets, 0u);
    settle(sc);
    CHECK_EQ(sc.server.running(), 0u);
    CHECK_EQ(streamer.failed, !whole);  // a handler still writing is refused its write
    CHECK_EQ(streamer.stopped, !whole); // and its stop requested
    CHECK_EQ(g.out, before);            // the request's record and arena released
    // The connection goes on: the next request, read, is served whole.
    sc.app.read_budget = ~std::size_t{0};
    sc.app.requests.push_back(get("/next"));
    poke(sc);
    REQUIRE(sc.fx.run_until([&] { return sc.app.requests[2].done; }, time::seconds(30)));
    CHECK(!sc.app.requests[2].reset);
    CHECK_EQ(sc.app.requests[2].response_body.size(), streamer.pieces * streamer.size);
    CHECK_EQ(sc.stats.stall_timeouts, 1u);
    CHECK_EQ(sc.server.sessions(), 1u);
  }
}

TEST_CASE("http3 server: a slow client that keeps taking is never cut by the stall deadline") {
  // Half its stream window each second (QUIC's credit moves at half a window read) against
  // a two-second deadline: the whole response, over a quarter of a minute, with no stall
  // reset; without a deadline a stalled client is never cut.
  for (const time::duration limit : {stall, time::duration{}}) {
    big_streamer h;
    scenario<big_streamer> sc(h, {.latency = time::milliseconds(5)}, 1, stall_config(limit, true));
    sc.app.read_budget = 0;
    sc.app.requests.push_back(get("/big"));
    const time::instant start = sc.fx.ex.now();
    if (limit == time::duration{}) // a stall longer than the other's deadline, then reads
      sc.fx.ex.spawn(trickle(sc, ~std::size_t{0} / 2, time::seconds(10), 1));
    else
      sc.fx.ex.spawn(trickle(sc, stream_window / 2, time::seconds(1), 200));
    REQUIRE(sc.run());
    CHECK(sc.fx.ex.now() - start > stall + stall); // longer than the deadline in all
    CHECK(!sc.app.requests[0].reset);
    CHECK_EQ(sc.app.requests[0].response_body.size(), h.pieces * h.size);
    CHECK_EQ(sc.stats.stall_timeouts, 0u);
  }
}

TEST_CASE("http3 server: valid refuses a negative stall deadline") {
  CHECK(h3::server_config{}.valid());
  h3::server_config cfg;
  cfg.stall_timeout = time::seconds(1);
  CHECK(cfg.valid());
  cfg.stall_timeout = time::duration{};
  CHECK(cfg.valid());
  cfg.stall_timeout = time::duration{} - time::milliseconds(1);
  CHECK(!cfg.valid());
}

TEST_CASE("http3 server: a response held in QUIC's stream buffer is reset at its stall deadline") {
  // The client's credit (one stream window) is taken and acknowledged; the rest of the
  // response is all with QUIC, which can send none of it, and nothing waits in the server's
  // own queue. Its twin, read, is served whole on the same connection.
  big_streamer streamer;
  streamer.pieces = 6; // more than one window, less than QUIC's window and ring together
  REQUIRE(streamer.pieces * streamer.size > stream_window);
  REQUIRE(streamer.pieces * streamer.size + 64 < 2 * stream_window);
  heap_gate heap; // before the scenario: what it holds goes back to it at the scenario's end
  scenario<big_streamer> sc(streamer, {.latency = time::milliseconds(5)}, 1,
                            stall_config(stall, true));
  gate(sc, heap);
  sc.app.close_when_done = false;
  sc.app.requests.push_back(get("/first"));
  sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  REQUIRE(sc.fx.run_until([&] { return sc.app.requests[0].done; }, time::seconds(30)));
  settle(sc);
  const std::size_t before = heap.out;
  sc.app.read_budget = 0;
  sc.app.requests.push_back(get("/held"));
  const time::instant start = sc.fx.ex.now();
  poke(sc);
  REQUIRE(sc.fx.run_until([&] { return sc.app.requests[1].done; }, time::seconds(10)));
  const time::duration took = sc.fx.ex.now() - start;
  CHECK(took >= stall);
  CHECK(took < stall + time::milliseconds(300));
  CHECK(sc.app.requests[1].reset);
  CHECK_EQ(sc.app.requests[1].reset_code, h3::code(h3::error_code::request_cancelled));
  CHECK_EQ(sc.stats.stall_timeouts, 1u);
  CHECK(!streamer.failed); // its handler had ended: all of it was queued
  settle(sc);
  CHECK_EQ(heap.out, before); // the record kept for the acknowledgment is released
  sc.app.read_budget = ~std::size_t{0};
  sc.app.requests.push_back(get("/next"));
  poke(sc);
  REQUIRE(sc.fx.run_until([&] { return sc.app.requests[2].done; }, time::seconds(30)));
  CHECK(!sc.app.requests[2].reset);
  CHECK_EQ(sc.app.requests[2].response_body.size(), streamer.pieces * streamer.size);
  settle(sc);
  CHECK_EQ(heap.out, before); // and so is the read one's, once acknowledged
  CHECK_EQ(sc.stats.stall_timeouts, 1u);
}

namespace {

constexpr time::duration idle = time::seconds(2);

h3::server_config idle_config(time::duration idle_timeout) {
  h3::server_config cfg;
  cfg.idle_timeout = idle_timeout;
  return cfg;
}

// The client's keep-alive: a PING every `every` while its connection is established.
task<void> keep_alive(scenario<buffered_handler>& sc, time::duration every) {
  while (!sc.fx.stop.token().requested() && sc.client.state() == quic::conn_state::established) {
    co_await io::pause_until(sc.fx.ex, sc.fx.ex.now() + every, sc.fx.stop.token());
    (void)sc.client.ping();
    poke(sc);
  }
}

// Asks `path` on the scenario's open connection and waits for its answer.
bool ask(scenario<buffered_handler>& sc, std::string path) {
  sc.app.requests.push_back(get(std::move(path)));
  poke(sc);
  return sc.fx.run_until([&] { return sc.app.requests.back().done; });
}

} // namespace

TEST_CASE("http3 server: a connection no request uses, kept alive by PINGs, gets a GOAWAY at "
          "its idle deadline, then a close (H3_NO_ERROR)") {
  // Requests closer together than the deadline keep it open; after the last, PINGs every
  // half second do not. The twin without the bound is open after five deadlines of PINGs.
  // A quiet client, with nothing to wake the server's turns but its timer, is told and
  // closed at the same deadlines (its QUIC idle timeout, 30 s, is far past them).
  struct variant {
    time::duration limit;
    bool pings;
  };
  for (const variant run : {variant{idle, true}, variant{{}, true}, variant{idle, false}}) {
    const time::duration limit = run.limit;
    buffered_handler h;
    scenario<buffered_handler> sc(h, {.latency = time::milliseconds(5)}, 1, idle_config(limit));
    sc.app.close_when_done = false;
    sc.app.requests.push_back(get("/a"));
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
    REQUIRE(sc.fx.run_until([&] { return sc.app.requests[0].done; }));
    if (run.pings)
      sc.fx.ex.spawn(keep_alive(sc, time::milliseconds(500)));
    for (const char* path : {"/b", "/c"}) {
      settle(sc, idle - time::milliseconds(500));
      REQUIRE(ask(sc, path));
    }
    CHECK(sc.app.goaways.empty()); // used every 1.5 s: never idle for 2
    CHECK_EQ(sc.stats.idle_closes, 0u);
    const time::instant last = sc.fx.ex.now();
    const bool told = sc.fx.run_until([&] { return !sc.app.goaways.empty(); },
                                      idle * 5); // a bound: never reached with the deadline
    const time::duration took = sc.fx.ex.now() - last;
    if (limit == time::duration{}) {
      CHECK(!told);
      CHECK_EQ(sc.client.state(), quic::conn_state::established);
      CHECK_EQ(sc.stats.idle_closes, 0u);
      continue;
    }
    REQUIRE(told);
    CHECK(took >= idle);
    CHECK(took < idle + time::milliseconds(300));
    CHECK_EQ(sc.app.goaways.size(), 1u);
    CHECK_EQ(sc.app.goaways[0], 12u); // past the three requests taken: streams 0, 4 and 8
    CHECK_EQ(sc.stats.idle_closes, 1u);
    // The client, which does not close, is closed one deadline after the GOAWAY, which it
    // acknowledged at once: not before.
    const time::instant told_at = sc.fx.ex.now();
    REQUIRE(sc.fx.run_until([&] { return sc.client.state() != quic::conn_state::established; },
                            idle * 2));
    CHECK(sc.fx.ex.now() - told_at >= idle - time::milliseconds(50));
    CHECK(sc.fx.ex.now() - told_at < idle + time::milliseconds(300));
    const quic::close_info& why = sc.client.close_reason();
    CHECK(!why.local);
    CHECK(why.app);
    CHECK_EQ(why.code, h3::code(h3::error_code::no_error));
    CHECK_EQ(sc.stats.acknowledged_closes, 0u); // the idle bound's, not a stop's
    CHECK_EQ(sc.stats.drain_closes, 0u);
  }
}

TEST_CASE("http3 server: a request still arriving keeps its connection from the idle deadline") {
  // Its body never ends, so no handler runs and nothing is sent on its stream: the request
  // is open all the same (its twin, the connection with none, is the case above).
  buffered_handler h;
  scenario<buffered_handler> sc(h, {.latency = time::milliseconds(5)}, 1, idle_config(idle));
  sc.app.close_when_done = false;
  h3::testing::exchange post = get("/open");
  post.method = "POST";
  post.body = "part";
  post.open_ended = true;
  sc.app.requests.push_back(post);
  sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  REQUIRE(sc.fx.run_until([&] { return sc.client.state() == quic::conn_state::established; }));
  sc.fx.ex.spawn(keep_alive(sc, time::milliseconds(500)));
  settle(sc, idle * 3);
  CHECK(sc.app.goaways.empty());
  CHECK_EQ(sc.stats.idle_closes, 0u);
  CHECK_EQ(sc.client.state(), quic::conn_state::established);
  CHECK(!sc.app.requests[0].done);
}

namespace {

// The same two handlers with times for their requests.
struct timed_buffered : buffered_handler {
  [[nodiscard]] h3::arrival_limits request_times() const noexcept {
    return {.head = time::seconds(1), .body = time::seconds(5)};
  }
};
struct timed_awaited : awaited_handler {
  [[nodiscard]] h3::arrival_limits request_times() const noexcept { return {}; }
};

} // namespace

TEST_CASE("http3 server: a handler with request_times has an unfinished body answered 408 in its "
          "time, though nothing else wakes the server") {
  timed_buffered h;
  scenario<timed_buffered> sc(h);
  h3::testing::exchange post = get("/open");
  post.method = "POST";
  post.body = "part";
  post.open_ended = true;
  sc.app.requests.push_back(post);
  const time::instant start = sc.fx.ex.now();
  REQUIRE(sc.run());
  CHECK_EQ(sc.app.requests[0].status, 408);
  CHECK(sc.fx.ex.now() - start >= time::seconds(5));
  CHECK(sc.fx.ex.now() - start < time::seconds(6));
}

TEST_CASE("http3 server: a handler with request_times may take longer than QUIC's idle timeout: "
          "the server asks its client meanwhile") {
  const auto status_from = [](auto handler) {
    scenario<decltype(handler)> sc(handler, {.latency = time::milliseconds(5)});
    handler.ex = &sc.fx.ex;
    sc.app.requests.push_back(get("/slow"));
    (void)sc.run();
    return sc.app.requests[0].status;
  };
  CHECK_EQ(status_from(timed_awaited{{nullptr, time::seconds(100)}}), 200);
  CHECK_EQ(status_from(awaited_handler{nullptr, time::seconds(100)}), 0); // its client went
}

TEST_CASE("http3 server: a slow download, part of it in QUIC's stream buffer for longer than "
          "the idle deadline, is never cut by it") {
  // Half a stream window a second against a one-second idle deadline: the last ring's worth
  // of the response waits in QUIC for two seconds with nothing queued in the server (without
  // a stall deadline its record has gone) and no handler running. The client's application
  // reads behind its QUIC stack, so the GOAWAY may come while it still reads what was
  // acknowledged: that is read whole too. With and without a stall deadline; once the
  // download is done the connection is idle, and is closed.
  for (const time::duration limit : {stall, time::duration{}}) {
    big_streamer h;
    h3::server_config cfg = stall_config(limit, true);
    cfg.idle_timeout = time::seconds(1);
    scenario<big_streamer> sc(h, {.latency = time::milliseconds(5)}, 1, cfg);
    sc.app.close_when_done = false;
    sc.app.read_budget = 0;
    sc.app.requests.push_back(get("/big"));
    sc.fx.ex.spawn(trickle(sc, stream_window / 4, time::milliseconds(500), 400));
    const time::instant start = sc.fx.ex.now();
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
    REQUIRE(sc.fx.run_until([&] { return sc.app.requests[0].done; }, time::seconds(120)));
    CHECK(sc.fx.ex.now() - start > cfg.idle_timeout * 8); // the whole, at its pace
    CHECK(!sc.app.requests[0].reset);
    CHECK_EQ(sc.app.requests[0].response_body.size(), h.pieces * h.size);
    CHECK_EQ(sc.stats.stall_timeouts, 0u);
    REQUIRE(sc.fx.run_until([&] { return sc.client.state() != quic::conn_state::established; },
                            time::seconds(5)));
    CHECK_EQ(sc.stats.idle_closes, 1u);
    CHECK_EQ(sc.client.close_reason().code, h3::code(h3::error_code::no_error));
  }
}

TEST_CASE("http3 server: valid refuses a negative idle deadline") {
  h3::server_config cfg;
  CHECK_EQ(cfg.idle_timeout, time::duration{}); // off unless set
  cfg.idle_timeout = time::seconds(1);
  CHECK(cfg.valid());
  cfg.idle_timeout = time::duration{} - time::milliseconds(1);
  CHECK(!cfg.valid());
}

namespace {

using three_slots = scenario<buffered_handler, alloc::default_pool, 3>;

h3::server_config per_address(std::size_t limit) {
  h3::server_config cfg;
  cfg.max_connections_per_address = limit;
  return cfg;
}

} // namespace

TEST_CASE("http3 server: a connection past its address's limit is closed at its handshake") {
  buffered_handler h;
  three_slots sc(h, {.latency = time::milliseconds(5)}, 1, per_address(1));
  peer a(sc.fx, at(2, 50001), 11), b(sc.fx, at(2, 50002), 12), c(sc.fx, at(3, 50003), 13);
  sc.fx.ex.spawn(dial(sc.fx, a));
  REQUIRE(sc.fx.run_until([&] { return a.app.requests[0].done; }));
  CHECK_EQ(a.app.requests[0].status, 200u);
  // A second from the same address, another port: closed once its handshake is done.
  sc.fx.ex.spawn(dial(sc.fx, b));
  REQUIRE(sc.fx.run_until([&] { return b.done; }));
  CHECK(b.conn.close_reason().app);
  CHECK(!b.conn.close_reason().local);
  CHECK_EQ(b.conn.close_reason().code, h3::code(h3::error_code::excessive_load));
  CHECK(!b.app.requests[0].done || b.app.requests[0].status == 0);
  CHECK_EQ(sc.stats.address_refusals, 1u);
  // Another address is served beside the first.
  sc.fx.ex.spawn(dial(sc.fx, c));
  REQUIRE(sc.fx.run_until([&] { return c.app.requests[0].done; }));
  CHECK_EQ(c.app.requests[0].status, 200u);
  CHECK_EQ(sc.stats.address_refusals, 1u);
  // Once the first has gone, its address may connect again.
  a.app.close_when_done = true;
  for (std::size_t i = 0; i < 3; ++i)
    poke(sc, i);
  REQUIRE(sc.fx.run_until([&] { return a.done && sc.server.sessions() == 1; }));
  peer d(sc.fx, at(2, 50004), 14);
  sc.fx.ex.spawn(dial(sc.fx, d));
  REQUIRE(sc.fx.run_until([&] { return d.app.requests[0].done; }));
  CHECK_EQ(d.app.requests[0].status, 200u);
  CHECK_EQ(sc.stats.address_refusals, 1u);
  for (peer* p : {&b, &c, &d})
    p->stop.request_cancel();
}

namespace {

// Awaited: answers after a second, deaf to its stop, so its connection's state outlives the
// connection.
struct lingering_handler {
  exec::executor* ex = nullptr;
  vtr::task<void> operator()(const http::request&, http::response& rs) {
    co_await io::pause_until(*ex, ex->now() + time::seconds(1), io::cancel_token{});
    (void)rs.write("late");
  }
};

} // namespace

TEST_CASE("http3 server: a connection that has ended does not count while its handler ends") {
  lingering_handler h;
  scenario<lingering_handler, alloc::default_pool, 3> sc(h, {.latency = time::milliseconds(5)}, 1,
                                                         per_address(1));
  h.ex = &sc.fx.ex;
  peer a(sc.fx, at(2, 50001), 11), d(sc.fx, at(2, 50002), 12);
  sc.fx.ex.spawn(dial(sc.fx, a));
  REQUIRE(sc.fx.run_until([&] { return sc.server.running() == 1; }));
  a.conn.close(h3::code(h3::error_code::no_error)); // its handler still waits
  REQUIRE(sc.fx.run_until([&] { return a.done; }));
  settle(sc);
  CHECK_EQ(sc.server.running(), 1u);  // the ended connection's state is still held
  CHECK_EQ(sc.server.sessions(), 1u); // as a session that has ended
  sc.fx.ex.spawn(dial(sc.fx, d));
  REQUIRE(sc.fx.run_until([&] { return d.app.requests[0].done || d.done; }));
  CHECK_EQ(d.app.requests[0].status, 200u);
  CHECK_EQ(sc.stats.address_refusals, 0u);
  CHECK_EQ(sc.stats.connections, 2u);
}

TEST_CASE("http3 server: a handshake never completed does not count against its address") {
  // A client that sends its Initial from an address and goes silent (as a forged source
  // does) holds a slot in handshake, not the address's share: a real client from the same
  // address is served.
  buffered_handler h;
  three_slots sc(h, {.latency = time::milliseconds(5)}, 1, per_address(1));
  peer forged(sc.fx, at(2, 50001), 11);
  sc.fx.ex.spawn(dial(sc.fx, forged));
  REQUIRE(sc.fx.run_until([&] { return sc.dstats.datagrams_in >= 1; }));
  forged.stop.request_cancel(); // it answers nothing more
  REQUIRE(sc.fx.run_until([&] { return forged.done; }));
  CHECK(!forged.conn.handshake_confirmed());
  peer real(sc.fx, at(2, 50002), 12);
  sc.fx.ex.spawn(dial(sc.fx, real));
  REQUIRE(sc.fx.run_until([&] { return real.app.requests[0].done; }));
  CHECK_EQ(real.app.requests[0].status, 200u);
  CHECK_EQ(sc.stats.address_refusals, 0u);
  CHECK_EQ(sc.stats.connections, 1u);
  real.stop.request_cancel();
}

namespace {

// How many turns the server's connections have for one request, with `others` quiet beside it.
template <class Handler>
std::uint64_t turns_of_a_request(std::uint8_t others) {
  Handler h{};
  scenario<Handler, alloc::default_pool, 3> sc(h);
  if constexpr (requires { h.ex; })
    h.ex = &sc.fx.ex;
  std::vector<std::unique_ptr<peer>> peers;
  for (std::uint8_t i = 0; i <= others; ++i) {
    peers.push_back(std::make_unique<peer>(sc.fx, at(2, static_cast<std::uint16_t>(50001 + i)),
                                           static_cast<std::uint8_t>(11 + i)));
    sc.fx.ex.spawn(dial(sc.fx, *peers.back()));
    REQUIRE(sc.fx.run_until([&] { return peers.back()->app.requests[0].done; }));
  }
  settle(sc);
  REQUIRE(sc.server.sessions() == others + 1u);
  const std::uint64_t before = sc.dstats.turns;
  auto& asked = peers.front()->app.requests;
  asked.push_back(get("/again"));
  poke(sc);
  REQUIRE(sc.fx.run_until([&] { return asked.back().done; }));
  settle(sc);
  CHECK_EQ(asked.back().status, 200u);
  return sc.dstats.turns - before;
}

} // namespace

namespace {

// A streaming handler that rests a second, and whose next head or piece the heap refuses. After
// a head it goes on for ten seconds, after a piece it returns.
struct refused_output {
  bool piece = false;
  exec::executor* ex = nullptr;
  heap_gate* gate = nullptr;
  bool went = true;
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head&, Body&, Out& out) {
    if (piece)
      (void)co_await out.write("the first");
    co_await io::pause_until(*ex, ex->now() + time::seconds(1), out.stop());
    gate->refuse_at = gate->takes;
    gate->refusals = 1000;
    if (piece) {
      went = co_await out.write(std::string(4096, 'p'));
      gate->refusals = 0;
      co_return;
    }
    went = co_await out.flush();
    gate->refusals = 0;
    co_await io::pause_until(*ex, ex->now() + time::seconds(10), out.stop());
  }
};

} // namespace

TEST_CASE("http3 server: a head that the heap refuses is a 503 once the handler has returned, a "
          "piece a reset") {
  for (const bool piece : {false, true}) {
    refused_output h{.piece = piece};
    heap_gate g; // before the scenario: what it holds goes back to it at the scenario's end
    scenario<refused_output> sc(h);
    h.ex = &sc.fx.ex;
    h.gate = &g;
    gate(sc, g);
    sc.app.close_when_done = false;
    sc.app.requests.push_back(get("/"));
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
    const time::duration longest = time::seconds(piece ? 2 : 12);
    REQUIRE(sc.fx.run_until([&] { return sc.app.requests[0].done; }, longest));
    CHECK(!h.went);
    CHECK(g.refused != 0u);
    CHECK_EQ(sc.app.requests[0].reset, piece);
    CHECK_EQ(sc.app.requests[0].status, piece ? 0u : 503u); // (the client reads whole answers)
    CHECK_EQ(sc.server.running(), 0u);
  }
}

TEST_CASE("http3 server: a request gives turns to its own connection and to no other") {
  CHECK_EQ(turns_of_a_request<buffered_handler>(2), turns_of_a_request<buffered_handler>(0));
  CHECK_EQ(turns_of_a_request<awaited>(2), turns_of_a_request<awaited>(0));
  CHECK_EQ(turns_of_a_request<big_streamer>(2), turns_of_a_request<big_streamer>(0));
}
