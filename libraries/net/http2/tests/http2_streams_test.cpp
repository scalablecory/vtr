// A connection's streams, however many: each has its record from the connection's memory for as
// long as it lives, so an idle connection has none, and ten thousand at once are served. The same
// of the streams that were reset, of a field block in pieces and of the decoded list.
#include "harness.hpp"
#include "pumped_peer.hpp"
#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/http2/detail/stream_tree.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using alloc::testing::test_memory;

namespace {

constexpr std::uint32_t many = 10'000;
constexpr std::uint32_t id_of(std::uint32_t k) { return 2 * k + 1; }

// The protocol alone: a server's connection with no limit on streams, its memory counted.
struct unlimited {
  test_memory memory;
  http2::config cfg;
  h2t::endpoint srv{cfg, &memory.memory()};
  h2t::peer client;
  explicit unlimited(const http2::config& with = {}) : cfg(with) {
    client.preface();
    client.settings();
    client.settings_ack();
    srv.feed(client);
  }
};

} // namespace

TEST_CASE("h2 streams: without a configured limit the SETTINGS name none, and with one they do") {
  for (const bool limited : {false, true}) {
    http2::config cfg;
    if (limited)
      cfg.max_concurrent_streams = 250;
    h2t::endpoint srv(cfg);
    const std::vector<h2t::frame> out = srv.out();
    const h2t::frame* const settings = h2t::find(out, http2::frame_type::settings);
    REQUIRE(settings != nullptr);
    std::vector<std::uint32_t> limits;
    for (std::size_t at = 0; at < settings->payload.size(); at += 6)
      if (settings->payload[at + 1] == std::byte{3}) // MAX_CONCURRENT_STREAMS
        limits.push_back(http2::read_u32(settings->payload.data() + at + 2));
    CHECK(limits == (limited ? std::vector<std::uint32_t>{250} : std::vector<std::uint32_t>{}));
  }
}

TEST_CASE("h2 streams: a connection takes one block for each open stream and gives it back at the "
          "stream's end") {
  unlimited u;
  CHECK_EQ(u.memory.live, 0u);
  for (const std::uint32_t first : {0u, many}) { // and again after they were gone
    for (std::uint32_t k = 0; k < many; ++k)
      u.client.get(id_of(first + k), "/", false);
    CHECK_EQ(u.srv.feed(u.client).size(), many);
    u.srv.c.release_fields();
    CHECK_EQ(u.srv.c.active_streams(), many);
    CHECK_EQ(u.memory.live, many);
    CHECK_EQ(u.memory.live_bytes, many * sizeof(http2::stream_record));
    for (std::uint32_t k = 0; k < many; ++k) {
      const http2::stream_record* const s = u.srv.c.find(id_of(first + k));
      REQUIRE(s != nullptr);
      REQUIRE(s->id == id_of(first + k));
    }
    CHECK(u.srv.c.find(id_of(first + many)) == nullptr);
    std::vector<std::byte> out(64);
    const http::field status[] = {{":status", "204"}};
    for (std::uint32_t k = 0; k < many; ++k) {
      u.client.data(id_of(first + k), "", true);
      REQUIRE(u.srv.c.write_headers(id_of(first + k), {status, {}, {}}, true, out).has_value());
    }
    u.srv.feed(u.client);
    CHECK(!u.srv.c.failed());
    CHECK_EQ(u.srv.c.active_streams(), 0u);
    CHECK_EQ(u.memory.live, 0u);
  }
}

TEST_CASE("h2 streams: each of ten thousand streams that the server reset at once is remembered, "
          "until the client has answered a PING that went after them") {
  unlimited u;
  for (std::uint32_t k = 0; k < many; ++k)
    u.client.get(id_of(k), "/", false);
  u.srv.feed(u.client);
  u.srv.c.release_fields();
  for (std::uint32_t k = 0; k < many; ++k)
    u.srv.c.reset(id_of(k), http2::error_code::cancel);
  CHECK_EQ(u.srv.c.active_streams(), 0u);
  std::vector<h2t::frame> out;
  for (;;) {
    std::vector<h2t::frame> part = u.srv.out();
    if (part.empty())
      break;
    std::ranges::move(part, std::back_inserter(out));
  }
  CHECK_EQ(std::ranges::count_if(
               out, [](const auto& f) { return f.h.type == http2::frame_type::rst_stream; }),
           many);
  for (std::uint32_t k = 0; k < many; ++k) // sent before the client saw it
    u.client.data(id_of(k), "x", true);
  u.srv.feed(u.client);
  CHECK(!u.srv.c.failed());
  CHECK_EQ(u.srv.counts.ignored_frames, many);
  CHECK_EQ(u.memory.live, many);
  const h2t::frame* const ping = h2t::find(out, http2::frame_type::ping);
  REQUIRE(ping != nullptr);
  u.client.frame_of(http2::frame_type::ping, http2::flags::ack, 0, ping->payload);
  u.srv.feed(u.client);
  CHECK_EQ(u.memory.live, http2::resets_kept);
}

TEST_CASE("h2 streams: priorities for streams that are not open take memory for "
          "only_prioritized_most of them, and go when a later stream opens") {
  unlimited u({.control_frame_budget = 10 * http2::only_prioritized_most});
  constexpr std::uint32_t asked = 2 * http2::only_prioritized_most;
  for (std::uint32_t k = 0; k < asked; ++k)
    u.client.priority_update(0, id_of(k), "u=1");
  u.srv.feed(u.client);
  CHECK(!u.srv.c.failed());
  CHECK_EQ(u.memory.live, http2::only_prioritized_most);
  CHECK_EQ(u.srv.c.active_streams(), 0u);
  u.client.get(id_of(asked), "/", false);
  CHECK_EQ(u.srv.feed(u.client).size(), 1u);
  u.srv.c.release_fields();
  CHECK_EQ(u.srv.c.active_streams(), 1u);
  CHECK_EQ(u.memory.live, 1u);
}

TEST_CASE(
    "h2 streams: a SETTINGS frame that names the initial window twice is refused for a stream "
    "whose window the larger one takes past 2^31-1") {
  for (const std::uint32_t more : {65'535u, 65'536u}) {
    unlimited u;
    u.client.get(1, "/", false);
    u.client.window_update(1, http2::max_window - 65'535);
    u.client.settings({{http2::setting_id::initial_window_size, more},
                       {http2::setting_id::initial_window_size, 65'535}});
    u.srv.feed(u.client);
    u.srv.c.release_fields();
    CHECK_EQ(u.srv.c.failed(), more == 65'536);
  }
}

namespace {
// Changes the initial window from 0 to 1 and back, `most` times or until it is refused, with a
// request before each, which is progress. Says how many changes went through.
std::uint32_t window_changes(unlimited& u, std::uint32_t& next, std::uint32_t most,
                             bool requests = true) {
  for (std::uint32_t k = 0; k < most; ++k) {
    if (requests)
      u.client.get(id_of(next++), "/", false);
    u.client.settings({{http2::setting_id::initial_window_size, k % 2}});
    u.srv.feed(u.client);
    u.srv.c.release_fields();
    if (u.srv.c.failed())
      return k;
    u.srv.out();
  }
  return most;
}
// Opens `count` requests, each with a body still to come.
void open_more(unlimited& u, std::uint32_t& next, std::uint32_t count) {
  for (std::uint32_t k = 0; k < count; ++k)
    u.client.get(id_of(next++), "/", false);
  u.srv.feed(u.client);
  u.srv.c.release_fields();
}
// Answers the requests from `first` on, which end.
void answer(unlimited& u, std::uint32_t first, std::uint32_t count) {
  std::vector<std::byte> out(64);
  const http::field status[] = {{":status", "204"}};
  for (std::uint32_t k = first; k < first + count; ++k) {
    u.client.data(id_of(k), "", true);
    REQUIRE(u.srv.c.write_headers(id_of(k), {status, {}, {}}, true, out).has_value());
  }
  u.srv.feed(u.client);
}
} // namespace

TEST_CASE("h2 streams: a client that changes its initial window again and again with many streams "
          "open is ended after walks_free of these walks, whatever it asks between") {
  unlimited u;
  std::uint32_t next = 0;
  open_more(u, next, many);
  CHECK_EQ(window_changes(u, next, 10 * http2::walks_free), http2::walks_free);
  CHECK_EQ(u.srv.counts.walk_floods, 1u);
  const std::vector<h2t::frame> out = u.srv.out();
  const h2t::frame* const goaway = h2t::find(out, http2::frame_type::goaway);
  REQUIRE(goaway != nullptr);
  CHECK_EQ(http2::read_u32(goaway->payload.data() + 4),
           static_cast<std::uint32_t>(http2::error_code::enhance_your_calm));
}

TEST_CASE("h2 streams: a client pays for a change of its initial window with as many answered "
          "requests as it has open, and with walk_unpaid of them it pays nothing") {
  for (const bool enough : {false, true}) {
    unlimited u;
    std::uint32_t next = 0;
    open_more(u, next, 1000);
    CHECK_EQ(window_changes(u, next, http2::walks_free, false), http2::walks_free);
    open_more(u, next, 1000);
    answer(u, 0, enough ? 1000 : 999);
    REQUIRE(!u.srv.c.failed());
    REQUIRE(u.srv.c.active_streams() == (enough ? 1000u : 1001u));
    CHECK_EQ(window_changes(u, next, 2, false), enough ? 1u : 0u);
  }
  unlimited few;
  std::uint32_t next = 0;
  open_more(few, next, http2::walk_unpaid);
  CHECK_EQ(window_changes(few, next, 20 * http2::walks_free, false), 20 * http2::walks_free);
  open_more(few, next, 1);
  CHECK_EQ(window_changes(few, next, 20 * http2::walks_free, false), http2::walks_free);
}

TEST_CASE("h2 streams: a server whose GOAWAYs name one stream fewer each time, with many of the "
          "client's open, is ended after walks_free of them") {
  http2::config cfg;
  cfg.side = http2::role::client;
  h2t::endpoint cl(cfg);
  std::vector<std::byte> b(65536);
  cl.c.write_control(b);
  h2t::peer server;
  server.settings();
  cl.feed(server);
  const http::field pseudo[] = {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}};
  std::uint32_t id = 0;
  for (std::uint32_t k = 0; k < 1000; ++k)
    REQUIRE(cl.c.write_request({pseudo, {}, {}}, false, b, id).has_value());
  std::uint32_t walks = 0;
  for (; walks < 10 * http2::walks_free; ++walks) {
    server.goaway(http2::max_window - 1 - walks, http2::error_code::no_error);
    cl.feed(server);
    if (cl.c.failed())
      break;
  }
  CHECK_EQ(walks, http2::walks_free);
  CHECK_EQ(cl.counts.walk_floods, 1u);
}

TEST_CASE("h2 streams: a field block in pieces has a block of memory until its end, and one in a "
          "single frame has none") {
  unlimited u;
  const std::vector<std::byte> block = u.client.block(
      {{":method", "GET"}, {":scheme", "http"}, {":path", "/pieces"}, {":authority", "h"}});
  const std::span<const std::byte> all(block);
  for (const std::uint32_t stream : {1u, 3u}) {
    const std::size_t before = u.memory.live;
    u.client.frame_of(http2::frame_type::headers, http2::flags::end_stream, stream, all.first(5));
    u.srv.feed(u.client);
    CHECK_EQ(u.memory.live, before + 1);
    u.client.frame_of(http2::frame_type::continuation, 0, stream, all.subspan(5, 4));
    u.srv.feed(u.client);
    CHECK_EQ(u.memory.live, before + 1);
    u.client.frame_of(http2::frame_type::continuation, http2::flags::end_headers, stream,
                      all.subspan(9));
    REQUIRE(u.srv.feed(u.client).size() == 1u);
    CHECK_EQ(u.srv.heads.back()[1], "/pieces");
    CHECK(u.srv.c.holds_fields());
    CHECK_EQ(u.memory.live, before + 2); // the stream, and the list that the event shows
    u.srv.c.release_fields();
    CHECK_EQ(u.memory.live, before + 1);
  }
  const std::size_t takes = u.memory.takes;
  u.client.get(5, "/whole");
  u.srv.feed(u.client);
  CHECK_EQ(u.memory.takes, takes + 2); // the stream and the list
}

TEST_CASE("h2 streams: a field block that outgrows its room has one block of memory all the same") {
  unlimited u;
  const std::string long_value(6000, '#'); // '#' is longer in Huffman's code: sent as it is
  const std::vector<std::byte> block = u.client.block({{":method", "GET"},
                                                       {":scheme", "http"},
                                                       {":path", "/long"},
                                                       {":authority", "h"},
                                                       {"x", long_value}});
  const std::span<const std::byte> all(block);
  REQUIRE(all.size() > 5000u);
  const std::size_t before = u.memory.live, taken = u.memory.takes;
  u.client.frame_of(http2::frame_type::headers, http2::flags::end_stream, 1, all.first(1000));
  for (std::size_t at = 1000; at < 5000; at += 1000) {
    u.client.frame_of(http2::frame_type::continuation, 0, 1, all.subspan(at, 1000));
    u.srv.feed(u.client);
    CHECK_EQ(u.memory.live, before + 1);
  }
  CHECK(u.memory.takes >= taken + 3u); // it did grow
  u.client.frame_of(http2::frame_type::continuation, http2::flags::end_headers, 1,
                    all.subspan(5000));
  REQUIRE(u.srv.feed(u.client).size() == 1u);
  u.srv.c.release_fields();
  CHECK_EQ(u.memory.live, before + 1); // the stream
}

namespace {

// --- the tree -----------------------------------------------------------------------------------

struct leaf {
  std::uint32_t id = 0;
  leaf* below[2] = {};
};

// How many steps down `r` is, and the deepest below it.
int depth(const leaf* r) {
  return r == nullptr ? 0 : 1 + std::max(depth(r->below[0]), depth(r->below[1]));
}

} // namespace

TEST_CASE("h2 streams: a stream is found in a few steps, of ten thousand in a row and whatever "
          "their numbers") {
  std::vector<leaf> leaves(many);
  for (const std::uint32_t apart : {2u, 128u, 1u << 17}) {
    http2::detail::stream_tree<leaf> tree;
    for (std::uint32_t k = 0; k < many; ++k) {
      leaves[k].id = 1 + k * apart;
      tree.insert(leaves[k]);
    }
    CHECK(depth(tree.any()) <= (apart == 2 ? 15 : 31));
    while (leaf* const some = tree.any())
      tree.erase(*some);
    CHECK_EQ(tree.size(), 0u);
  }
}

namespace {

using namespace http2_twin;

// Each answers with its path after a second, so all that came in that time run at once.
struct slow_echo {
  exec::executor* ex = nullptr;
  std::uint32_t running = 0, most = 0;
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    most = std::max(most, ++running);
    (void)co_await ex->sleep_for(seconds(1));
    (void)rs.write(rq.path());
    --running;
  }
};

struct crowd {
  explicit crowd(std::uint32_t size)
      : paths(size), bodies(size * body), rooms(supply), requests(size), answers(size) {
    for (std::uint32_t k = 0; k < size; ++k) {
      paths[k] = "/" + std::to_string(k);
      requests[k] = {.authority = "h", .path = paths[k]};
      answers[k].body_storage = std::span(bodies).subspan(k * body, body);
      answers[k].arena = &rooms;
    }
  }
  [[nodiscard]] std::uint32_t right() const {
    std::uint32_t n = 0;
    for (std::size_t k = 0; k < answers.size(); ++k) {
      const http2::client_response& r = answers[k];
      n += r.result == http2::outcome::complete && r.status == 200 &&
           std::string_view(reinterpret_cast<const char*>(r.body_storage.data()), r.body_size) ==
               paths[k];
    }
    return n;
  }
  static constexpr std::size_t body = 16;
  std::vector<std::string> paths;
  std::vector<std::byte> bodies;
  alloc::arena_memory supply{};
  alloc::arena rooms; // the answers' fields
  std::vector<http2::client_request> requests;
  std::vector<http2::client_response> answers;
};

} // namespace

TEST_CASE("h2 streams: a server runs ten thousand requests of one connection at once, and holds "
          "no stream's memory before and after them") {
  test_memory memory;
  paged_buffer_pool<> answers{1024}; // one for each answer
  {
    fixture_t<slow_echo> f;
    f.h.ex = &f.ex;
    auto [near, far] = sim::legacy::make_stream_pair(f.b, f.stream_cfg);
    f.ex.spawn(http2::serve_connection(std::move(far), f.ex, f.conn_pool, answers, f.h, f.scfg,
                                       f.sstats, f.stop.token(), memory.memory()));
    client_t c(near, f.ex, f.client_pool, f.ccfg, f.cstats);
    const auto asks = [&](std::uint32_t at_once) {
      const auto all = std::make_unique<crowd>(at_once);
      bool ok = false;
      REQUIRE(f.run(exchange(c, all->requests, all->answers, &ok)));
      CHECK(ok);
      CHECK_EQ(all->right(), at_once);
    };
    CHECK_EQ(memory.live, 0u);
    asks(1);
    // What an idle connection keeps: at most the two blocks of the peer's HPACK table.
    CHECK(memory.live <= 2u);
    CHECK_EQ(f.h.most, 1u);
    asks(many);
    CHECK_EQ(f.h.most, many);
    CHECK(memory.live <= 2u);
    CHECK_EQ(f.sstats.refused_no_slot, 0u);
    CHECK_EQ(answers.in_use(), 0u);
    REQUIRE(f.run(close(c)));
  }
  CHECK_EQ(memory.live, 0u);
}

namespace {

struct big_head { // its head fills a good part of an output buffer
  void operator()(const http::request&, http::response& rs) {
    static const std::string value(300, 'v');
    for (const std::string_view name : {"x-a", "x-b", "x-c"})
      (void)rs.add_field(name, value);
    (void)rs.write("ok");
  }
};

} // namespace

TEST_CASE("h2 streams: where the output fills between two requests that came together, the room "
          "that heads are decoded in is not held meanwhile") {
  // The server checks that itself before each wait: a panic here.
  fixture_t<big_head, 4608, 60> f; // little more than the room that the server wants for a head
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const auto all = std::make_unique<crowd>(40);
  bool ok = false;
  REQUIRE(f.run(exchange(c, all->requests, all->answers, &ok)));
  CHECK(ok);
  for (const http2::client_response& r : all->answers)
    CHECK_EQ(r.status, 200);
  CHECK_EQ(f.cstats.responses, 40u);
  REQUIRE(f.run(close(c)));
}
