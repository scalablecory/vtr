// The connection over a quic::connection whose rings come from a pool
// (quic/connection_memory.hpp), when that pool is dry: every step of a response, one that
// waits for room, and our own streams. Nothing may wait for a ring that nobody announces.
#include <string>
#include <vector>

#include "http3_fixture.hpp"

using namespace http3_fixture;

namespace {

template <std::size_t SmallRings>
using pooled_with =
    qt::pooled_connection_storage<32, 8192, 4096, 64, std::size_t{1} << 24, SmallRings>;

template <class pooled>
struct fixture_over : basic_fixture<pooled> {
  using basic_fixture<pooled>::basic_fixture;

  using basic_fixture<pooled>::net, basic_fixture<pooled>::run, basic_fixture<pooled>::reset_code;

  typename pooled::pool& rings() { return net.ss.front().rings; }
  // No ring for the server from here on, until free_rings().
  void take_rings() {
    for (vtr::lease& one : pooled::take_all(rings()))
      held_.push_back(std::move(one));
  }
  void free_rings() { held_.clear(); }
  // The server's rings in use, but for those taken above.
  std::size_t in_use() { return rings().stats().live_bytes / 8192 - held_.size(); }
  [[nodiscard]] bool closed_by_memory() {
    return run([&] { return net.client.state() != vtr::quic::conn_state::established; }) &&
           net.client.close_reason().code == h3::code(h3::error_code::internal_error);
  }
  [[nodiscard]] bool reset_by_memory(stream_id id) {
    return run([&] { return reset_code.count(id) != 0; }) &&
           reset_code[id] == h3::code(h3::error_code::internal_error);
  }

private:
  std::vector<vtr::lease> held_;
};

using fixture_of_pools = fixture_over<pooled_with<3>>;

} // namespace

TEST_CASE("http3 memory: a request answered and acknowledged leaves no ring behind") {
  fixture_of_pools fx;
  REQUIRE(fx.start());
  fx.handler = [&](stream_id id) { CHECK(fx.server->respond(id, 200, {}, text("hello"))); };
  const stream_id id = fx.get("/");
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(fx.read_response(id).body, std::string("hello"));
  fx.settle();
  CHECK_EQ(fx.in_use(), 0u);
}

TEST_CASE("http3 memory: each step of a response that finds no ring resets its stream") {
  // The step at which the pool is dry: respond, the head, DATA, trailers.
  for (const int dry_at : {0, 1, 2, 3}) {
    fixture_of_pools fx;
    REQUIRE(fx.start());
    fx.settle();
    bool refused = false;
    // Until the peer has acknowledged a step its ring is still there for the next one.
    stream_id asked = 0;
    fx.handler = [&](stream_id id) { asked = id; };
    const stream_id id = fx.get("/");
    REQUIRE(fx.run([&] { return !fx.offered.empty(); }));
    const auto step = [&](int number, auto&& take) {
      if (refused)
        return;
      fx.settle();
      if (number == dry_at)
        fx.take_rings();
      refused = !take();
      CHECK_EQ(refused, number == dry_at);
    };
    if (dry_at == 0)
      step(0, [&] { return fx.server->respond(asked, 204, {}, {}); });
    step(1, [&] { return fx.server->respond_head(asked, 200, {}); });
    step(2, [&] { return fx.server->respond_data(asked, text("ab"), false); });
    step(3, [&] {
      const vtr::http::field trailers[] = {{"accept-ranges", "bytes"}}; // in the static table
      return fx.server->respond_trailers(asked, trailers);
    });
    CHECK(refused);
    fx.server->release(asked);
    CHECK(fx.reset_by_memory(id));
    // The connection goes on.
    fx.free_rings();
    fx.handler = [&](stream_id next) { CHECK(fx.server->respond(next, 204, {}, {})); };
    const stream_id next = fx.get("/");
    CHECK(fx.run([&] { return fx.fin[next]; }));
  }
}

TEST_CASE("http3 memory: a response that waits for room keeps its ring until all is taken") {
  fixture_of_pools fx;
  REQUIRE(fx.start());
  fx.settle();
  const std::vector<std::byte> body(20'000, std::byte{'x'}); // more than a ring
  constexpr stream_id no_stream = ~stream_id{0};
  stream_id asked = no_stream;
  vtr::time::instant asked_at = vtr::time::instant::max();
  fx.handler = [&](stream_id id) {
    asked = id;
    asked_at = fx.net.now;
    CHECK(fx.server->respond_head(id, 200, {}));
    CHECK(fx.server->respond_data(id, body, true));
    fx.server->release(id);
  };
  // The ACKs that the client sends at once are lost; the one after its delay arrives and
  // acknowledges the whole ring, which is then empty.
  fx.net.tap = [&](qt::dir way, std::vector<std::byte>&) {
    return way == qt::dir::to_client || asked == no_stream ||
           fx.net.now - asked_at > vtr::time::milliseconds(20);
  };
  const stream_id id = fx.get("/");
  REQUIRE(fx.run([&] { return asked != no_stream; }));
  REQUIRE(fx.server->pending_output(asked) > 0);
  // Others would take a ring that goes back, before the connection hears that there is room.
  bool emptied = false;
  REQUIRE(fx.net.run_until([&] {
    fx.take_rings();
    emptied = emptied || (fx.net.server.writable(asked) == 8192 && fx.in_use() == 1);
    fx.pump();
    return fx.fin[id];
  }));
  CHECK(emptied);
  CHECK_EQ(fx.read_response(id).body.size(), body.size());
  fx.settle();
  CHECK_EQ(fx.in_use(), 0u);
}

TEST_CASE("http3 memory: our own streams need no ring of the pool, so the answers go on") {
  fixture_of_pools fx;
  REQUIRE(fx.net.handshake());
  fx.take_rings();
  fx.pump(); // SETTINGS go
  fx.free_rings();
  REQUIRE(fx.start());
  stream_id running = 0;
  fx.handler = [&](stream_id id) {
    running = id;
    CHECK(fx.server->respond_head(id, 200, {}));
    CHECK(fx.server->respond_data(id, text("ab"), false));
  };
  const stream_id first = fx.get("/");
  REQUIRE(fx.run([&] { return running == first && !fx.offered.empty(); }));
  fx.settle();
  // Another answer finds no ring for itself; what it adds to the encoder's table goes.
  const std::string value(700, 'v'); // more than one small ring
  const vtr::http::field fields[] = {{"x-new", value}};
  fx.handler = [&](stream_id id) {
    fx.take_rings();
    CHECK(!fx.server->respond(id, 204, fields, {}));
    fx.server->release(id);
  };
  const stream_id second = fx.get("/");
  CHECK(fx.reset_by_memory(second));
  fx.settle();
  fx.free_rings();
  CHECK(fx.server->respond_data(first, text("cd"), true));
  fx.server->release(first);
  CHECK(fx.run([&] { return fx.fin[first]; }));
  CHECK_EQ(fx.read_response(first).body, "abcd");
  // The client's table has the entry: an answer that names it is understood.
  fx.handler = [&](stream_id id) { CHECK(fx.server->respond(id, 204, fields, {})); };
  const stream_id third = fx.get("/");
  CHECK(fx.run([&] { return fx.fin[third]; }));
  CHECK(fx.read_response(third).fields["x-new"] == value);
  CHECK(fx.net.server.state() == vtr::quic::conn_state::established);
}

TEST_CASE("http3 memory: our own streams without a ring end the connection, and say why") {
  using without_small_rings = fixture_over<pooled_with<0>>;
  // At the start: SETTINGS cannot go.
  {
    without_small_rings fx;
    REQUIRE(fx.net.handshake());
    fx.take_rings();
    fx.pump();
    CHECK(fx.closed_by_memory());
  }
  // Later: what the encoder adds to its table.
  without_small_rings fx;
  REQUIRE(fx.start());
  fx.settle();
  fx.handler = [&](stream_id id) {
    fx.take_rings();
    const vtr::http::field fields[] = {{"x-new", "value"}};
    CHECK(!fx.server->respond(id, 204, fields, {}));
  };
  (void)fx.get("/");
  CHECK(fx.closed_by_memory());
}
