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
// Makes the quiet client take a turn (and send what was queued since): the server's
// connection in slot `slot` sends it a PING.
template <class Scenario>
void poke(Scenario& sc, std::size_t slot = 0) {
  (void)sc.srv->conn[slot].ping();
  sc.server.datagram_driver().wake();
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
    scenario<Handler, Frames> sc(h);
    if constexpr (requires { h.ex; })
      h.ex = &sc.fx.ex;
    heap_gate g;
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
