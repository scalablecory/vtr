// A response's rooms over HTTP/2 (vtr/http/room.hpp, decision 0294): the shared suite over
// simulated streams and over the native TCP stack, and what only frames show: how much a client
// that reads nothing holds, time-outs, refused memory, resets, trailers, and a quiet connection.
#include "pumped_peer.hpp"
#include "rooms_over.hpp"
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// --- the shared suite -----------------------------------------------------------------------

struct simulated {
  explicit simulated(std::uint64_t seed, sim::legacy::stream_config config = {})
      : twin(config, seed) {}
  struct nobody {
    vtr::task<void> operator()(const http::request&, http::response&) { co_return; }
  };
  fixture_t<nobody> twin;
  exec::executor& timers() { return twin.ex; }
  void spawn(task<void> work) { twin.ex.spawn(std::move(work)); }
  task<std::pair<sim::legacy::stream, sim::legacy::stream>> connect() {
    co_return sim::legacy::make_stream_pair(twin.b, twin.stream_cfg);
  }
};

struct native {
  explicit native(std::uint64_t seed, sim::link_config link = {}) : network(seed, link) {
    network.add_host(1);
    network.add_host(2);
  }
  net::testing::sim_network network;
  std::uint16_t port = 7000;
  exec::executor& timers() { return network.ex; }
  void spawn(task<void> work) { network.ex.spawn(std::move(work)); }
  static task<void> accept(net::tcp_listener& at, net::tcp_stream* out) {
    auto got = co_await at.accept();
    VTR_ASSERT(got.has_value());
    *out = std::move(*got);
  }
  static task<void> dial(net::stack& from, io::ipv4_endpoint to, net::tcp_stream* out) {
    auto got = co_await from.tcp_connect(to);
    VTR_ASSERT(got.has_value());
    *out = std::move(*got);
  }
  using stream = io::legacy_stream<net::tcp_stream>;
  task<std::pair<stream, stream>> connect() {
    auto listener = network.hosts[1]->net.tcp_listen(++port);
    net::tcp_stream near, far;
    co_await when_all(accept(listener, &far),
                      dial(network.hosts[0]->net, {net::testing::addr(2), port}, &near));
    co_return std::pair<stream, stream>(std::move(near), std::move(far));
  }
};

} // namespace

TEST_CASE("rooms: the shared suite passes over HTTP/2 on simulated streams") {
  for (const std::uint64_t seed : {1u, 2u, 3u}) {
    sim::legacy::stream_config config;
    config.partial_write = seed == 1 ? 0.0 : 0.3;
    simulated net(seed, config);
    http2_rooms::over all(net);
    io::testing::report results;
    REQUIRE(net.twin.run(all.run(&results)));
    CHECK(http2_rooms::passed(results));
  }
}

TEST_CASE("rooms: the shared suite passes over HTTP/2 on the native TCP stack, with loss too") {
  for (const double loss : {0.0, 0.02}) {
    sim::link_config link;
    link.loss = loss;
    native net(5, link);
    http2_rooms::over all(net);
    io::testing::report results;
    REQUIRE(net.network.run(all.run(&results)));
    CHECK(http2_rooms::passed(results));
  }
}

namespace {

// Writes four bytes, lets the ready tasks run `rounds` times, and then a task that is ready behind
// all others flushes: as one does that an answer from elsewhere woke. So for some number the
// connection has passed the bytes on in this turn of the core, and TCP keeps them for its end. It
// counts the server's frames: who flushed may compute for long, and nothing leaves meanwhile.
struct same_turn {
  exec::executor* ex = nullptr;
  const net::stack* stack = nullptr;
  int rounds = 0;
  std::uint64_t at_start = 0, flushed = 0, again = 0;
  bool said = false;
  duration took{};

  std::uint64_t frames() const { return stack->stats().tx_frames; }
  task<void> flush(auto& out, io::cancel_source& done) {
    const instant before = ex->now();
    said = co_await out.flush();
    flushed = frames();
    const bool twice = co_await out.flush();
    said = said && twice;
    again = frames();
    took = ex->now() - before;
    done.request_cancel();
  }
  task<void> stream(const http::request_head&, auto&, auto& out) {
    (void)co_await ex->sleep_for(milliseconds(5)); // behind the acknowledgments of the request
    at_start = frames();
    (void)co_await out.write(std::string_view("tail"));
    for (int i = 0; i < rounds; ++i)
      co_await ex->yield();
    io::cancel_source done;
    ex->spawn(flush(out, done));
    (void)co_await ex->sleep_for(seconds(1), done.token());
  }
};

task<void> ask_once(native* net, same_turn* site) {
  auto [near, far] = co_await net->connect();
  fixed_buffer_pool<32768, 4> buffers;
  fixed_buffer_pool<4096, 4> answers;
  http2::server_config cfg;
  http2::server_stats stats;
  io::cancel_source stop;
  const auto ask = [](auto& stream, native& on, buffer_pool& pool) -> task<void> {
    http2::client_stats counts;
    const http2::client_config asks; // the client keeps a reference
    http2::client client(stream, on.timers(), pool, asks, counts);
    const http2::client_request request{.authority = "h", .path = "/"};
    std::vector<std::byte> body(100), room(alloc::arena::header_bytes + 4096);
    alloc::arena arena(room);
    http2::client_response response;
    response.body_storage = body;
    response.arena = &arena;
    (void)co_await client.exchange({&request, 1}, {&response, 1});
    CHECK(response.result == http2::outcome::complete);
    CHECK_EQ(response.body_size, 4u);
    co_await client.close();
  };
  co_await when_all(http2::serve_connection(std::move(far), net->timers(), buffers, answers, *site,
                                            cfg, stats, stop.token()),
                    ask(near, *net, buffers));
}

} // namespace

TEST_CASE("h2 streaming: on the native TCP stack a flush sends the tail that waits for the turn's "
          "end, before it returns") {
  for (int rounds = 0; rounds < 24; ++rounds) {
    native net(5);
    same_turn site{.ex = &net.network.ex, .stack = &net.network.hosts[1]->net, .rounds = rounds};
    REQUIRE(net.network.run(ask_once(&net, &site)));
    CHECK(site.said);
    CHECK_EQ(site.flushed - site.at_start, 1u);
    CHECK_EQ(site.again - site.at_start, 1u);
    CHECK_EQ(site.took, duration{});
  }
}

// --- what only frames show ------------------------------------------------------------------

namespace {

struct frames_site {
  exec::executor* ex = nullptr;
  int rooms = 0, refused = 0;  // rooms had, and those that were not given
  int waiting = 0;             // writers in send_room
  bool finished = false;       // what finish() said
  instant ended{};             // when the last handler ended
  buffer_pool* pool = nullptr; // emptied by /dry
  std::vector<lease> taken;

  static http::slice filled(http::room& of, std::string_view text) {
    http::slice piece = of.slice(0, text.size());
    std::memcpy(piece.bytes().data(), text.data(), text.size());
    return piece;
  }
  // Pieces of 12 bytes, a new room for each: the way to hold most with least.
  template <class Out>
  vtr::task<void> crumbs(Out& out, int count) {
    for (int i = 0; i < count; ++i) {
      ++waiting;
      auto buf = co_await out.send_room();
      --waiting;
      if (!buf) {
        ++refused;
        co_return;
      }
      ++rooms;
      out.write(filled(buf, "twelve bytes"));
    }
  }
  // Waits for a room and writes nothing into it.
  template <class Out>
  vtr::task<void> drops(Out& out) {
    const http::room unused = co_await out.send_room();
    rooms += unused ? 1 : 0;
  }
  void drain() {
    for (lease each = pool->try_acquire(); !each.empty(); each = pool->try_acquire())
      taken.push_back(std::move(each));
  }

  vtr::task<void> stream(const http::request_head& head, auto&, http::room_stream auto& out) {
    const std::string_view path = head.target;
    if (path == "/crumbs") {
      co_await crumbs(out, 1366);
    } else if (path == "/three-writers") {
      co_await when_all(crumbs(out, 500), crumbs(out, 500), crumbs(out, 500));
    } else if (path == "/dry" || path == "/dry-late") {
      http::room buf = co_await out.send_room();
      if (path == "/dry-late") {
        out.write(filled(buf, "begun, "), io::flush);
        buf.consume(7);
        co_await out.flush();
      }
      drain();
      out.write(filled(buf, "and no more"));
      const http::room none = co_await out.send_room();
      refused += none ? 0 : 1;
      http::slice late = buf.slice(20, 1);
      refused += out.write(std::move(late), io::flush) ? 0 : 1;
      taken.clear();
    } else if (path == "/changes-its-mind") { // more in line than buffers will come free
      co_await crumbs(out, 4);
      co_await when_all(drops(out), drops(out), drops(out), drops(out), drops(out), drops(out));
    } else if (path == "/gaps") { // 200 bytes, none beside another: a place in the list for each
      auto buf = co_await out.send_room();
      for (std::size_t i = 0; buf && i < 200; ++i) {
        http::slice one = buf.slice(1, 1);
        one.bytes()[0] = std::byte{'g'};
        if (!out.write(std::move(one)))
          break;
        buf.consume(2);
      }
    } else if (path == "/three-full") {
      for (int i = 0; i < 3; ++i) {
        auto buf = co_await out.send_room();
        out.write(filled(buf, std::string(3000, 'f')));
      }
    } else if (path == "/no-frame") {
      co_await crumbs(out, 4);
      const refused_frames::refuse_nth none(1);
      try {
        (void)co_await out.send_room();
      } catch (const vtr::out_of_space&) {
        ++refused;
        throw;
      }
    } else if (path == "/trailers") {
      auto buf = co_await out.send_room();
      out.write(filled(buf, "body"));
      CHECK(out.add_trailer("x-sum", "17"));
    } else if (path == "/bad-status") {
      out.status = 600;
      auto buf = co_await out.send_room();
      out.write(filled(buf, "never"), io::flush);
      (void)co_await ex->sleep_for(milliseconds(5));
      buf.consume(5);
      refused += out.write(filled(buf, "nor this")) ? 0 : 1;
    } else if (path == "/more") {
      auto buf = co_await out.send_room();
      out.write(filled(buf, "asked"), io::write);
      buf.consume(5);
      (void)co_await ex->sleep_for(milliseconds(10));
      out.write(filled(buf, " held")); // more: it goes when this handler waits
      (void)co_await ex->sleep_for(milliseconds(10));
    } else if (path == "/quiet") {
      auto buf = co_await out.send_room();
      out.write(filled(buf, "now"), io::flush);
      buf = {};
      (void)co_await ex->sleep_for(seconds(1));
    }
    finished = co_await out.finish();
    ended = ex->now();
  }
};

// A served connection and its raw client, which gives each stream a window of `window` bytes.
struct rooms_twin : stream_fixture<frames_site> {
  explicit rooms_twin(std::uint32_t window = 65535) : offered(window) {
    h.pool = &resp_pool;
    scfg.write_timeout = seconds(5);
  }
  std::uint32_t offered;
  peer_stream& ask(const char* path) {
    if (!peer) {
      connect();
      http2::config offers;
      offers.initial_window_size = offered;
      peer.emplace(*client, http2::role::client, offers);
      st.peer = &*peer;
      start();
    }
    return open(st, "GET", path, 0);
  }
  void pass(duration time) {
    const instant end = w.now() + time;
    ex.spawn(sleep(ex, time));
    (void)until([&] { return w.now() >= end; }, time + seconds(1));
  }
  static task<void> sleep(exec::executor& on, duration time) { (void)co_await on.sleep_for(time); }
};

} // namespace

TEST_CASE("rooms: a client that reads nothing holds four buffers, however short the slices are, "
          "until write_timeout") {
  rooms_twin f(0);
  peer_stream& s = f.ask("/crumbs");
  f.pass(seconds(4));
  CHECK_EQ(f.h.rooms, 4);
  CHECK_EQ(f.h.waiting, 1);
  CHECK_EQ(f.resp_pool.in_use(), 4u);
  CHECK(!s.ended);
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK(s.reset);
  CHECK_EQ(f.h.refused, 1);
  CHECK(!f.h.finished);
  CHECK(f.w.now() - instant{} < seconds(6));
  f.pass(milliseconds(1));
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: writers in line wait for the same four buffers, and all are told the end") {
  rooms_twin f(0);
  peer_stream& s = f.ask("/three-writers");
  f.pass(seconds(1));
  CHECK_EQ(f.h.rooms, 4);
  CHECK_EQ(f.h.waiting, 3);
  REQUIRE(f.until([&] { return s.ended; }));
  f.pass(milliseconds(1));
  CHECK_EQ(f.h.refused, 3);
  CHECK_EQ(f.resp_pool.in_use(), 0u);

  rooms_twin g;
  peer_stream& all = g.ask("/three-writers");
  REQUIRE(g.until([&] { return all.ended; }));
  CHECK(!all.reset);
  CHECK_EQ(all.got.size(), 1500u * 12);
  CHECK_EQ(g.h.refused, 0);
}

TEST_CASE("rooms: writers in line that do not use their turn pass it on") {
  rooms_twin f;
  peer_stream& s = f.ask("/changes-its-mind");
  REQUIRE(f.until([&] { return s.ended; }, seconds(1)));
  CHECK(!s.reset);
  CHECK_EQ(s.got.size(), 4u * 12);
  CHECK_EQ(f.h.rooms, 4 + 6);
}

TEST_CASE("rooms: a client that takes back its request frees all at once, and its other streams "
          "go on") {
  rooms_twin f(0);
  for (int round = 0; round < 5; ++round) {
    peer_stream& s = f.ask("/crumbs");
    f.pass(milliseconds(100));
    CHECK_EQ(f.resp_pool.in_use(), 4u);
    f.peer->c.reset(s.id, http2::error_code::cancel);
    f.st.wake();
    s.ended = true;
    f.pass(milliseconds(5));
    CHECK_EQ(f.h.refused, round + 1);
    CHECK_EQ(f.resp_pool.in_use(), 0u);
  }
  peer_stream& head = open(f.st, "HEAD", "/crumbs", 0);
  REQUIRE(f.until([&] { return head.ended; }));
  CHECK_EQ(head.status, 200);
}

TEST_CASE("rooms: refused memory answers 503 before the head and resets after it, and takes "
          "nothing more") {
  for (const bool late : {false, true}) {
    rooms_twin f;
    peer_stream& s = f.ask(late ? "/dry-late" : "/dry");
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK_EQ(s.reset, late);
    CHECK_EQ(s.status, late ? 200 : 503);
    CHECK_EQ(s.got, late ? "begun, " : "");
    CHECK_EQ(f.h.refused, 2);
    CHECK(!f.h.finished);
    f.pass(milliseconds(1));
    CHECK_EQ(f.resp_pool.in_use(), 0u);
  }
}

namespace {
// The general heap behind a connection's arenas, refusing from the `from`th block on.
struct dry_heap {
  int taken = 0, held = 0, from = 1 << 30;
  alloc::arena_memory memory{
      .take = [](void* ctx, std::size_t bytes, std::size_t) noexcept -> void* {
        auto& of = *static_cast<dry_heap*>(ctx);
        if (++of.taken >= of.from)
          return nullptr;
        ++of.held;
        return std::malloc(bytes);
      },
      .give =
          [](void* ctx, void* at, std::size_t, std::size_t) noexcept {
            --static_cast<dry_heap*>(ctx)->held;
            std::free(at);
          },
      .ctx = this,
      .keep_spare = false};
};
} // namespace

TEST_CASE("rooms: a block refused at any place never ends as a shorter answer that looks whole") {
  int whole = 0, refused = 0, needed = 1 << 30;
  for (int from = 1; from <= needed; ++from) {
    dry_heap heap;
    {
      rooms_twin f;
      f.memory = &heap.memory;
      heap.from = from;
      peer_stream& s = f.ask("/gaps");
      REQUIRE(f.until([&] { return s.ended || f.st.closed; }));
      if (s.status == 200 && s.ended && !s.reset) {
        CHECK_EQ(s.got.size(), 200u);
        needed = from; // it had all that it asked for
        ++whole;
      } else {
        CHECK(s.status != 200); // no head of a page that isn't there
        CHECK(s.reset || s.status == 503 || s.status == 500 || f.st.closed);
        ++refused;
      }
      f.pass(milliseconds(1));
      CHECK_EQ(f.resp_pool.in_use(), 0u);
    }
    CHECK_EQ(heap.held, 0);
    REQUIRE(from < 100);
  }
  CHECK_EQ(whole, 1);
  CHECK(refused >= 4); // the list's table grows to 256 places
}

TEST_CASE("rooms: a refused frame of the wait is out_of_space to the handler, whose answer is "
          "a 500") {
  rooms_twin f(0);
  peer_stream& s = f.ask("/no-frame");
  REQUIRE(f.until([&] { return s.ended; }, seconds(1)));
  CHECK_EQ(s.status, 500);
  CHECK_EQ(s.got, "");
  CHECK_EQ(f.h.refused, 1);
  f.pass(milliseconds(1));
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: a slow client gets all when each buffer's worth takes less than write_timeout, "
          "and the whole more") {
  sim::legacy::stream_config slow;
  slow.latency = milliseconds(100);
  rooms_twin f(1000);
  f.stream_cfg = slow;
  f.scfg.write_timeout = seconds(1);
  peer_stream& s = f.ask("/three-full");
  const instant asked = f.w.now();
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK(!s.reset);
  CHECK_EQ(s.got.size(), 9000u);
  CHECK(f.w.now() - asked > milliseconds(1500));
  CHECK(f.h.finished);
}

TEST_CASE("rooms: trailers follow the last slice") {
  rooms_twin f;
  peer_stream& s = f.ask("/trailers");
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK_EQ(s.got, "body");
  CHECK_EQ(s.trailers, "x-sum: 17\n");
  CHECK(s.ended_by_trailers);
  CHECK(f.h.finished);
}

TEST_CASE("rooms: an answer with a status that HTTP refuses is a 500, and takes no more slices") {
  rooms_twin f;
  peer_stream& s = f.ask("/bad-status");
  REQUIRE(f.until([&] { return s.ended && f.h.ended != instant{}; }));
  CHECK_EQ(s.status, 500);
  CHECK_EQ(s.got, "");
  CHECK_EQ(f.h.refused, 1);
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

TEST_CASE("rooms: a slice goes when it is asked for, and one written with more when its handler "
          "waits") {
  rooms_twin f;
  peer_stream& s = f.ask("/more");
  f.pass(milliseconds(9));
  CHECK_EQ(s.got, "asked");
  f.pass(milliseconds(10));
  CHECK_EQ(s.got, "asked held");
  CHECK(!s.ended);
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK_EQ(s.got, "asked held");
}

TEST_CASE("rooms: a stream that is quiet after its room is written holds no buffer") {
  rooms_twin f;
  peer_stream& s = f.ask("/quiet");
  f.pass(milliseconds(100));
  CHECK_EQ(s.got, "now");
  CHECK(!s.ended);
  CHECK_EQ(f.resp_pool.in_use(), 0u);
  REQUIRE(f.until([&] { return s.ended; }));
}
