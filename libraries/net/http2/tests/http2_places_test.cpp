// The places for streams that a connection looks at: only those up to the last one that a stream
// is in, so that a connection with one stream at a time reads the memory of one place. For the
// connection core, marks are written into the places behind (nobody may read or change them); for
// the server, the count of its slots in use is read. And no stream is lost by it: not behind an
// empty place, and not when all places are full.
#include "harness.hpp"
#include "pumped_peer.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/testing/testing.hpp>

namespace vtr::http2 {
// server.hpp's friend: how many slots a server's connection looks at.
struct server_test_access {
  template <class Connection>
  static std::size_t slots_in_use(Connection& c) {
    return static_cast<std::size_t>(c.ctx_.end() - c.ctx_.begin());
  }
};
} // namespace vtr::http2

namespace {

using namespace vtr;

using eight = http2::connection_storage<8>;

// What a stream would look like that wants everything a connection does for one: bytes to send, a
// window to open again, an end.
http2::stream_slot marked(std::uint32_t id, http2::stream_state state) {
  http2::stream_slot s;
  s.id = id;
  s.state = state;
  s.prio.urgency = 0; // before all others
  s.send_window = 5000;
  s.recv_window = 7;
  s.recv_unacked = 1u << 20;
  s.pending = 100;
  return s;
}

// A server's connection whose places from `first` on hold marks: a request's, one of the server's
// own streams (which a GOAWAY ends) and one that has only a priority (which a later request ends).
struct watched {
  explicit watched(std::size_t first) { mark(first); }
  void mark(std::size_t first) {
    from = first;
    streams()[first] = marked(3001, http2::stream_state::open);
    streams()[first + 1] = marked(3002, http2::stream_state::open);
    streams()[first + 2] = marked(1, http2::stream_state::idle_prioritized);
  }
  std::span<http2::stream_slot> streams() { return srv.st.view().streams; }
  // The marks are as they were written.
  bool untouched() {
    const auto same = [&](std::size_t at, std::uint32_t id) {
      const http2::stream_slot& s = streams()[at];
      return s.id == id && s.send_window == 5000 && s.recv_window == 7 &&
             s.recv_unacked == 1u << 20 && s.pending == 100;
    };
    return same(from, 3001) && same(from + 1, 3002) && same(from + 2, 1);
  }
  static http2::config small_windows() {
    http2::config c = h2t::endpoint<eight>::make(http2::role::server);
    c.initial_window_size = 1000; // so the client's acknowledgement changes every stream's window
    return c;
  }
  h2t::endpoint<eight> srv{small_windows()};
  h2t::peer client;
  std::size_t from = 0;
};

} // namespace

TEST_CASE("h2 places: a connection with one stream neither reads nor changes the places behind") {
  watched w(1);
  w.client.preface();
  w.client.settings();
  w.srv.feed(w.client);
  w.srv.out();
  w.client.get(5, "/", false);
  w.srv.feed(w.client);
  REQUIRE(w.srv.heads.size() == 1u);
  CHECK_EQ(w.srv.c.active_streams(), 1u);
  CHECK(w.srv.c.find(5) != nullptr);
  CHECK(w.srv.c.find(3001) == nullptr);
  w.client.settings_ack(); // our window of 1,000 is every stream's from here on
  w.client.settings({{http2::setting_id::initial_window_size, 70000}});
  w.srv.feed(w.client);
  CHECK(w.untouched());
  w.srv.c.set_pending(5, 10, false);
  CHECK_EQ(w.srv.c.next_stream(), 5u);
  w.srv.c.set_pending(5, 0, false);
  CHECK_EQ(w.srv.c.next_stream(), 0u);
  // The stream's window opens again, and no other's.
  w.client.data(5, std::string(600, 'd'));
  w.srv.feed(w.client);
  w.srv.c.consume(5, 600);
  const std::vector<h2t::frame> out = w.srv.out();
  CHECK(h2t::has(out, http2::frame_type::window_update, 5));
  CHECK(!h2t::has(out, http2::frame_type::window_update, 3001));
  w.client.goaway(0, http2::error_code::no_error);
  w.srv.feed(w.client);
  CHECK(!w.srv.c.failed());
  CHECK(w.untouched());
}

TEST_CASE("h2 places: after all places were full, a connection with one stream looks at one") {
  watched w(1);
  w.srv.st.view().streams[1] = {};
  w.srv.st.view().streams[2] = {};
  w.srv.st.view().streams[3] = {};
  w.client.preface();
  w.client.settings();
  w.client.settings_ack();
  for (std::uint32_t id = 1; id <= 17; id += 2) // nine requests for eight places
    w.client.get(id);
  w.srv.feed(w.client);
  CHECK_EQ(w.srv.c.active_streams(), 8u);
  CHECK_EQ(w.srv.counts.streams_refused, 1u);
  // The first ends: the next request takes its place, and the seven behind go on.
  w.client.rst(1, http2::error_code::cancel);
  w.client.get(19);
  w.srv.feed(w.client);
  CHECK_EQ(w.srv.c.active_streams(), 8u);
  CHECK(w.srv.c.find(15) != nullptr);
  CHECK(w.srv.c.find(19) != nullptr);
  CHECK_EQ(w.streams()[0].id, 19u);
  for (std::uint32_t id = 3; id <= 19; id += 2)
    if (id != 17) // refused
      w.client.rst(id, http2::error_code::cancel);
  w.client.get(21);
  w.srv.feed(w.client);
  CHECK(!w.srv.c.failed());
  w.mark(1);
  CHECK_EQ(w.srv.c.active_streams(), 1u);
  CHECK(w.srv.c.find(21) != nullptr);
  CHECK_EQ(w.srv.c.next_stream(), 0u);
  CHECK(w.untouched());
}

namespace {

using namespace http2_twin;

// /long answers after half a second, every other path after 50 ms.
struct sleeping_h {
  exec::executor* ex = nullptr;
  int running = 0;
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    ++running;
    (void)co_await ex->sleep_for(milliseconds(rq.path() == "/long" ? 500 : 50));
    (void)rs.write(rq.path());
    --running;
  }
};

// A served connection with four slots, whose slots in use a test reads.
struct slots_fixture : stream_fixture<sleeping_h> {
  using storage = http2::connection_storage<4>;
  using server = http2::server_connection<sim::legacy::stream, exec::executor, sleeping_h, storage>;
  server* served = nullptr;

  slots_fixture() {
    auto [ours, theirs] = sim::legacy::make_stream_pair(b, stream_cfg);
    ex.spawn(serve_four(std::move(theirs), *this));
    client.emplace(std::move(ours));
    peer.emplace(*client, http2::role::client);
    st.peer = &*peer;
    start();
  }
  static task<void> serve_four(sim::legacy::stream s, slots_fixture& f) {
    alloc::arena_memory memory{};
    server c(s, f.ex, f.conn_pool, f.resp_pool, f.h, f.scfg, f.sstats, memory);
    f.served = &c;
    co_await c.run(f.stop.token());
    f.served = nullptr;
  }
  std::size_t in_use() const { return http2::server_test_access::slots_in_use(*served); }
  // Asks for `path` and waits for the whole answer; the slots in use while it ran.
  std::size_t one(std::string_view path) {
    peer_stream& s = open(st, "GET", path, 0);
    const int before = h.running;
    REQUIRE(until([&] { return h.running == before + 1; }));
    const std::size_t used = in_use();
    REQUIRE(until([&] { return s.ended; }));
    CHECK_EQ(s.got, path);
    return used;
  }
};

} // namespace

TEST_CASE("h2 places: a server's connection asked one request at a time has one slot in use") {
  slots_fixture f;
  REQUIRE(f.until([&] { return f.served != nullptr; }));
  CHECK_EQ(f.in_use(), 0u);
  for (int i = 0; i < 6; ++i)
    CHECK_EQ(f.one("/short"), 1u);
}

TEST_CASE("h2 places: four requests at once are all answered, and one after them has one slot") {
  slots_fixture f;
  for (int round = 0; round < 3; ++round) {
    for (int i = 0; i < 4; ++i)
      open(f.st, "GET", "/short", 0);
    REQUIRE(f.until([&] { return f.h.running == 4; }));
    CHECK_EQ(f.in_use(), 4u);
    REQUIRE(f.until([&] { return f.st.ended == round * 5 + 4; }));
    for (const peer_stream& s : f.st.streams)
      CHECK_EQ(s.got, "/short");
    CHECK_EQ(f.one("/short"), 1u);
  }
  CHECK_EQ(f.sstats.refused_no_slot, 0u);
}

TEST_CASE("h2 places: a request in a slot behind empty ones is answered, and those are used") {
  slots_fixture f;
  open(f.st, "GET", "/short", 0);
  open(f.st, "GET", "/short", 0);
  peer_stream& slow = open(f.st, "GET", "/long", 0);
  REQUIRE(f.until([&] { return f.st.ended == 2; }));
  CHECK(!slow.ended);
  for (int i = 0; i < 4; ++i)
    CHECK_EQ(f.one("/short"), 3u); // in the first slot: the slow one keeps the third
  CHECK(!slow.ended);
  REQUIRE(f.until([&] { return slow.ended; }));
  CHECK_EQ(slow.got, "/long");
  CHECK_EQ(f.one("/short"), 1u);
}
