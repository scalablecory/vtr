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
  // `pipe`: what the transport takes before the peer has read it; 0: everything.
  explicit both_ends(std::uint32_t pipe) : world(3), backend(world) {
    auto [x, y] = sim::make_stream_pair(backend, {.capacity = pipe});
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
  bool ended = false, connected = false;
  int refused = 0;
  std::size_t got = 0;
  std::size_t taken = 0; // by the write ahead, when that one failed and the stream goes on
};

// Closes as an owner does whose operation failed: a write that was refused its own frame never
// began, so the stream goes on, and who stops it after io::more calls abort(). A broken stream
// has ended its output itself: close() is enough.
template <class State>
void end(State& s) {
  bool broken = false;
  try {
    s.shutdown_write();
  } catch (const vtr::failure&) {
    broken = true;
  }
  if (broken)
    s.close();
  else
    s.abort();
}

// Handshake, a message each way with a flush, the shutdown, the peer's end. `ahead` bytes go
// before the message with io::more. A side that failed closes, as an owner does, so that the
// other one learns of it.
template <class State>
task<void> talk(State& s, outcome* o, std::size_t ahead) {
  bool is_ahead = false;
  try {
    o->connected = co_await s.handshake();
    if (ahead != 0) {
      bytes first(ahead, std::byte{'a'});
      auto piece = lease::borrow(first);
      piece.set_region(0, static_cast<std::uint32_t>(ahead));
      is_ahead = true;
      (void)co_await s.write(std::move(piece), {}, io::more);
      is_ahead = false;
    }
    bytes text(3000, std::byte{'t'});
    auto out = lease::borrow(text);
    out.set_region(0, 3000);
    (void)co_await s.write(std::move(out), {}, io::flush | io::end);
    bytes room(4096);
    for (;;) {
      auto c = co_await s.read(lease::borrow(room), {});
      if (!c.status || *c.status == 0)
        break;
      o->got += *c.status;
    }
  } catch (const vtr::failure& f) {
    if (f.code() == vtr::errc::no_space)
      ++o->refused;
    o->taken = is_ahead ? s.held_plaintext() : 0;
    end(s);
  }
  o->ended = true;
}

// A side whose own frames are refused fails before it has begun.
template <class State>
task<void> begun(State& s, outcome* o, std::size_t ahead) {
  try {
    co_await talk(s, o, ahead);
  } catch (const vtr::out_of_space&) {
    ++o->refused;
    s.close();
    o->ended = true;
  }
}

// `threw`: a frame around both ends was refused, which is no matter of theirs.
task<void> both(both_ends& d, outcome* c, outcome* s, bool* threw, std::size_t ahead) {
  try {
    co_await when_all(begun(d.client->state, c, ahead), begun(d.server->state, s, 0));
  } catch (const vtr::out_of_space&) {
    *threw = true;
  }
}

// The client sends `ahead` bytes first. Refuses each frame in its turn; how many of them were each
// side's.
struct told {
  std::size_t of_client = 0, of_server = 0;
};
told each_refused(std::size_t ahead) {
  std::size_t of_client = 0, of_server = 0;
  for (std::size_t n = 1;; ++n) {
    REQUIRE(n < 1000);
    both_ends d(ahead == 0 ? 0 : 20'000);
    outcome c, s;
    bool ran = false, threw = false;
    std::size_t refused = 0;
    {
      const refused_frames::refuse_nth refusal(n);
      try {
        ran = d.world.run(both(d, &c, &s, &threw, ahead));
      } catch (const vtr::out_of_space&) {
        threw = true;
      }
      refused = refusal.refused();
    }
    if (refused == 0) {
      CHECK(ran);
      CHECK_EQ(c.got, 3000u);
      CHECK_EQ(s.got, ahead + 3000);
      break;
    }
    if (threw)
      continue;
    CHECK(ran);
    CHECK(c.ended);
    CHECK(s.ended);
    CHECK_EQ(c.refused + s.refused, 1);
    CHECK_EQ(c.taken + s.taken, 0u); // nobody could say how many bytes to send again
    (c.refused != 0 ? of_client : of_server) += 1;
  }
  return {of_client, of_server};
}

} // namespace

TEST_CASE("tls stream: whichever frame is refused, both ends come to their end, and one is told") {
  const told of = each_refused(0);
  // The pumps' of the flights and the message, and the operations'.
  CHECK(of.of_client >= 8);
  CHECK(of.of_server >= 8);
}

TEST_CASE("tls stream: a frame refused after io::more leaves no promise open below") {
  // Thrice what `plain` holds: records have gone below with io::more, and the write waits with
  // `plain` full.
  const told of = each_refused(50'000);
  CHECK(of.of_client >= 9); // one more at least than without it
  CHECK(of.of_server >= 8);
}
