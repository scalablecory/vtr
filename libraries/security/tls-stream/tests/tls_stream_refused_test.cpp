// tls::stream when memory is out: each frame that a connection asks of the default pool is
// refused in its turn (vtr/allocators/testing/refuse_nth.hpp), the pump's and its starter's
// among them. The connection it belongs to fails, and nothing else does: no panic, nobody waits
// for ever.
#include "rig.hpp"
#include <memory>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using rig::bytes;

namespace {

using client_side = rig::side<rig::client_t, sim::stream>;
using server_side = rig::side<rig::server_t, sim::stream>;

struct both_ends {
  both_ends() : world(3), backend(world) {
    auto [x, y] = sim::make_stream_pair(backend, {});
    client = std::make_unique<client_side>(keys.client_config(), std::move(x));
    server = std::make_unique<server_side>(keys.server_config(), std::move(y));
  }
  ~both_ends() { (void)world.run(stop()); }
  task<void> stop() {
    client->state.close();
    server->state.close();
    co_await client->state.quiesce();
    co_await server->state.quiesce();
  }
  sim::world world;
  sim::io_backend backend;
  rig::credentials keys;
  std::unique_ptr<client_side> client;
  std::unique_ptr<server_side> server;
};

// How one side's life went. `refused` counts what it was told of (no_space).
struct outcome {
  bool ended = false, connected = false, got_all = false;
  int refused = 0;
};

// Handshake, a message each way with a flush, the shutdown, the peer's end. A side that failed
// closes, as an owner does, so that the other one learns of it.
template <class State>
task<void> talk(State& s, outcome* o) {
  try {
    o->connected = co_await s.handshake();
    bytes text(3000, std::byte{'t'});
    auto out = lease::borrow(text);
    out.set_region(0, 3000);
    (void)co_await s.write(std::move(out), {}, io::write_option::flush_and_shutdown_write);
    bytes room(4096);
    std::size_t got = 0;
    for (;;) {
      auto c = co_await s.read(lease::borrow(room), {});
      if (!c.status || *c.status == 0)
        break;
      got += *c.status;
    }
    o->got_all = got == 3000;
  } catch (const vtr::failure& f) {
    if (f.code() == vtr::errc::no_space)
      ++o->refused;
    s.close();
  }
  o->ended = true;
}

// A side whose own frames are refused fails before it has begun.
template <class State>
task<void> begun(State& s, outcome* o) {
  try {
    co_await talk(s, o);
  } catch (const vtr::out_of_space&) {
    ++o->refused;
    s.close();
    o->ended = true;
  }
}

// `threw`: a frame around both ends was refused, which is no matter of theirs.
task<void> both(both_ends& d, outcome* c, outcome* s, bool* threw) {
  try {
    co_await when_all(begun(d.client->state, c), begun(d.server->state, s));
  } catch (const vtr::out_of_space&) {
    *threw = true;
  }
}

} // namespace

TEST_CASE("tls stream: whichever frame is refused, both ends come to their end, and one is told") {
  std::size_t of_client = 0, of_server = 0;
  for (std::size_t n = 1;; ++n) {
    REQUIRE(n < 1000);
    both_ends d;
    outcome c, s;
    bool ran = false, threw = false;
    std::size_t refused = 0;
    {
      const refused_frames::refuse_nth refusal(n);
      try {
        ran = d.world.run(both(d, &c, &s, &threw));
      } catch (const vtr::out_of_space&) {
        threw = true;
      }
      refused = refusal.refused();
    }
    if (refused == 0) {
      CHECK(ran && c.got_all && s.got_all);
      break;
    }
    if (threw)
      continue;
    CHECK(ran);
    CHECK(c.ended);
    CHECK(s.ended);
    CHECK_EQ(c.refused + s.refused, 1);
    (c.refused != 0 ? of_client : of_server) += 1;
  }
  // The pumps' of the flights and the message, and the operations'.
  CHECK(of_client >= 8);
  CHECK(of_server >= 8);
}
