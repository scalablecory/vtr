// A connection's streams by dice. The tree that finds them by their ID against a plain map; and a
// served connection on which streams come, end, are taken back and time out while their handlers
// run on: its limit holds, whoever was not reset has its whole answer, and all memory comes back.
//
// What the runs leave out: PUSH_PROMISE (http2 sends and takes none), trailers and declared lengths
// (http2_streaming_test), which stream is next (http2_next_stream_test), and a client that breaks
// the protocol (http2_connection_test, http2_connection_fuzz).
#include "pumped_peer.hpp"
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/http2/detail/stream_tree.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/testing/testing.hpp>

namespace vtr::http2 {
// server.hpp's friend: the records that a server's connection holds.
struct server_test_access {
  struct held {
    std::uint32_t records = 0;  // of streams, and of handlers that outlived theirs
    std::uint32_t outlived = 0; // the latter
  };
  template <class Connection>
  static held look(const Connection& c) {
    held now{.records = c.streams_.size()};
    if (c.c_ != nullptr)
      c.streams_.for_each([&](const auto& s) { now.outlived += c.c_->find(s.id) == nullptr; });
    return now;
  }
};
} // namespace vtr::http2

namespace {

using namespace vtr;

// --- the tree ----------------------------------------------------------------------------------

struct leaf {
  std::uint32_t id = 0;
  leaf* below[2] = {};
};

struct tree_seen {
  std::uint64_t inner = 0; // one with others below it was taken out
  std::uint64_t many = 0;  // steps with more than 50 in
};

// IDs that follow each other, that share their low bits, or that come from anywhere.
void tree_is_the_map(sim::trial& t, tree_seen& seen) {
  const auto upto = [&](std::uint64_t n) { return static_cast<std::uint32_t>(t.dice().below(n)); };
  http2::detail::stream_tree<leaf> tree;
  std::map<std::uint32_t, std::unique_ptr<leaf>> plain;
  const std::uint32_t kind = upto(3), grows = 1 + upto(3);
  std::uint32_t next = 1;
  const auto some_id = [&]() -> std::uint32_t {
    if (kind == 2)
      return 1 + 2 * upto(1u << 30);
    next += kind == 0 ? 2 : 1u << 12;
    return next;
  };
  for (int i = 0; i < 400; ++i) {
    if (upto(4) < grows) {
      const std::uint32_t id = some_id();
      if (plain.contains(id))
        continue;
      auto& r = plain[id] = std::make_unique<leaf>(leaf{.id = id});
      tree.insert(*r);
    } else if (!plain.empty()) {
      const auto at = std::next(plain.begin(), upto(plain.size()));
      seen.inner += at->second->below[0] != nullptr || at->second->below[1] != nullptr;
      if (upto(2) == 0)
        (void)tree.find(at->first); // it is the last one found, or another is
      tree.erase(*at->second);
      t.must(tree.find(at->first) == nullptr, "{} is gone", at->first);
      plain.erase(at);
    }
    seen.many += plain.size() > 50;
    t.must(tree.size() == plain.size(), "{} are in, not {}", plain.size(), tree.size());
    for (const auto& [id, r] : plain) {
      t.must(tree.find(id) == r.get(), "{} is found", id);
      for (const std::uint32_t other : {id + 2, id ^ 1u}) // the latter would be the other side's
        if (!plain.contains(other))
          t.must(tree.find(other) == nullptr, "{} is not in", other);
    }
    std::uint64_t sum = 0, count = 0;
    tree.for_each([&](const leaf& r) { sum += r.id, ++count; });
    for (const auto& [id, r] : plain)
      sum -= id;
    t.must(sum == 0 && count == plain.size(), "each is visited once");
  }
  while (leaf* const r = tree.any()) {
    tree.erase(*r);
    t.must(plain.erase(r->id) == 1, "one that is in");
  }
  t.must(plain.empty(), "all of them");
}

} // namespace

TEST_CASE("h2 streams: a stream is found by its ID as in a map, whatever the IDs") {
  tree_seen seen;
  CHECK(sim::search(300, tree_is_the_map, std::ref(seen)));
  CHECK(seen.inner > 1000);
  CHECK(seen.many > 1000);
}

namespace {

// --- the server --------------------------------------------------------------------------------

using namespace http2_twin;
using server_access = http2::server_test_access;

// "/<milliseconds>/<bytes>/<flags>": what a handler does before and after its answer. Flags: d is
// deaf to its stop, x throws at its end, a gives its streamed answer up.
struct wish {
  explicit wish(std::string_view path) {
    const auto number = [&] {
      int n = 0;
      for (path.remove_prefix(1); path.front() != '/'; path.remove_prefix(1))
        n = n * 10 + (path.front() - '0');
      return n;
    };
    ms = number();
    bytes = number();
    deaf = path.contains('d');
    throws = path.contains('x');
    aborts = path.contains('a');
  }
  int ms = 0, bytes = 0;
  bool deaf = false, throws = false, aborts = false;
};

struct counted { // the handlers that run
  explicit counted(int& n) : running(&n) { ++*running; }
  counted(const counted&) = delete;
  ~counted() { --*running; }
  int* running;
};

task<void> pause(exec::executor& ex, int ms, bool deaf, io::cancel_token stop) {
  if (deaf)
    (void)co_await ex.sleep_for(milliseconds(ms));
  else
    (void)co_await ex.sleep_for(milliseconds(ms), stop);
}

struct buffered_h {
  exec::executor* ex = nullptr;
  int running = 0;
  task<void> operator()(const http::request& rq, http::response& rs) {
    const counted here(running);
    const wish w(rq.path());
    co_await pause(*ex, w.ms, w.deaf, rq.stop());
    if (w.throws)
      throw state_conflict(errc::closed);
    (void)rs.write(std::string(static_cast<std::size_t>(w.bytes), 'b'));
  }
  static bool right(const peer_stream& s, const wish& w) {
    return w.throws
               ? s.status == 500
               : s.status == 200 && s.got == std::string(static_cast<std::size_t>(w.bytes), 'b');
  }
};

// Its answer is over before it is: the client asks again while it still runs.
struct streamed_h {
  exec::executor* ex = nullptr;
  int running = 0;
  task<void> stream(const http::request_head& head, auto&, auto& out) {
    const counted here(running);
    const wish w(head.target);
    co_await pause(*ex, w.ms / 4, w.deaf, out.stop());
    const std::string piece(static_cast<std::size_t>(w.bytes / 2), 's');
    if (co_await out.write(std::string_view(piece)))
      (void)co_await out.write(std::string_view(piece));
    if (w.aborts)
      out.abort();
    else
      (void)co_await out.finish();
    co_await pause(*ex, w.ms, w.deaf, out.stop());
    if (w.throws)
      throw state_conflict(errc::closed);
  }
  static bool right(const peer_stream& s, const wish& w) {
    return !w.aborts && s.status == 200 &&
           s.got == std::string(static_cast<std::size_t>(w.bytes / 2 * 2), 's');
  }
};

struct server_seen {
  std::uint64_t outlived = 0; // looks at which a handler runs on without its stream
  std::uint64_t full = 0;     // looks at which the limit is reached
  std::uint64_t answered = 0, refused = 0, timed_out = 0, whole = 0;
};

// One served connection with four streams at once at most, its memory counted.
template <class Handler>
struct served : stream_fixture<Handler> {
  using server = http2::server_connection<sim::legacy::stream, exec::executor, Handler>;

  served(sim::trial& t, server_seen& s) : checks(t), seen(s) {
    this->scfg.protocol.max_concurrent_streams = most;
  }
  static constexpr std::uint32_t most = 4;
  sim::trial& checks;
  server_seen& seen;
  alloc::testing::test_memory counted_memory;
  server* now = nullptr;
  std::vector<std::string> paths; // of each stream that was asked for

  void begin(const http2::config& offers) {
    auto [ours, theirs] = sim::legacy::make_stream_pair(this->b, this->stream_cfg);
    this->ex.spawn(serve_it(std::move(theirs), *this));
    this->client.emplace(std::move(ours));
    this->peer.emplace(*this->client, http2::role::client, offers);
    this->st.peer = &*this->peer;
    this->start();
  }
  static task<void> serve_it(sim::legacy::stream s, served& f) {
    {
      server c(s, f.ex, f.conn_pool, f.resp_pool, f.h, f.scfg, f.sstats, f.counted_memory.memory());
      f.now = &c;
      co_await c.run(f.stop.token());
      f.now = nullptr;
    }
    f.checks.must(f.counted_memory.live == 0, "{} blocks are not back", f.counted_memory.live);
  }
  void look() {
    if (now == nullptr)
      return;
    const auto held = server_access::look(*now);
    checks.must(held.records <= most, "{} streams at once", held.records);
    seen.full += held.records == most;
    seen.outlived += held.outlived != 0;
  }
  // Goes on for `limit`, or until `done()`, with a look after every turn.
  bool goes_on(duration limit, auto done) {
    return this->run_until(
        [&] {
          look();
          return done();
        },
        limit);
  }
};

// A client that asks, takes back and waits, all by the dice.
template <class Handler>
void evening(sim::trial& t, server_seen& seen) {
  const auto upto = [&](std::uint32_t n) { return static_cast<std::uint32_t>(t.dice().below(n)); };
  const auto world = std::make_unique<served<Handler>>(t, seen);
  world->scfg.protocol.reset_budget = 1000;
  if (upto(3) == 0) {
    world->scfg.window_timeout = milliseconds(20 + upto(200));
    world->st.keeps_shut = upto(2) == 0; // an answer over its first window ends by that
  }
  http2::config client;
  if (upto(2) == 0)
    client.initial_window_size = 500 + upto(6000);
  world->begin(client);
  auto& asked = world->st;
  for (std::uint32_t steps = 20 + upto(60); steps != 0 && !asked.closed; --steps) {
    const auto& peer = *world->peer;
    if (upto(3) != 0) {
      if (peer.c.active_streams() >= peer.c.peer_max_concurrent_streams() ||
          world->peer->spare().size() < 1000)
        continue;
      std::string path = "/" + std::to_string(upto(upto(3) == 0 ? 300 : 30)) + "/" +
                         std::to_string(upto(upto(4) == 0 ? 40000 : 2000)) + "/";
      for (const auto& [flag, seldom] :
           {std::pair('d', 2u), std::pair('x', 8u), std::pair('a', 8u)})
        if (upto(seldom) == 0)
          path += flag;
      open(asked, "GET", path, 0);
      world->paths.push_back(path);
    } else if (!asked.streams.empty()) {
      const std::size_t back =
          upto(std::min<std::uint32_t>(4, static_cast<std::uint32_t>(asked.streams.size())));
      peer_stream& s = asked.streams[asked.streams.size() - 1 - back];
      if (!s.ended) {
        world->peer->c.reset(s.id, http2::error_code::cancel);
        s.reset = s.ended = true;
        ++asked.ended;
        asked.wake();
      }
    }
    if (upto(2) == 0) {
      const instant until = world->w.now() + milliseconds(upto(3) == 0 ? upto(120) : upto(8));
      world->goes_on(until - world->w.now(), [&] { return world->w.now() >= until; });
    }
  }
  const auto all_ended = [&] { return asked.ended == static_cast<int>(asked.streams.size()); };
  if (upto(2) == 0)
    t.must(world->goes_on(seconds(400), all_ended), "every stream ends");
  if (upto(2) == 0)
    world->stop.request_cancel();
  else
    world->client->close();
  t.must(world->goes_on(seconds(400), [&] { return world->now == nullptr; }),
         "the connection ends");
  t.must(world->h.running == 0, "no handler is left, {} are", world->h.running);
  t.must(world->conn_pool.in_use() == 0 && world->resp_pool.in_use() == 0, "every buffer is back");
  for (std::size_t i = 0; i < asked.streams.size(); ++i) {
    const peer_stream& s = asked.streams[i];
    if (!s.ended || s.reset)
      continue;
    t.must(Handler::right(s, wish(world->paths[i])), "stream {} has its answer: {}, {} bytes", s.id,
           s.status, s.got.size());
    ++seen.whole;
  }
  seen.answered += world->sstats.responses;
  seen.refused += world->sstats.refused_no_slot;
  seen.timed_out += world->sstats.window_timeouts;
}

void check(const server_seen& seen) {
  CHECK(seen.outlived > 1000);
  CHECK(seen.full > 1000);
  CHECK(seen.answered > 1000);
  CHECK(seen.whole > 1000);
  CHECK(seen.refused > 50);
  CHECK(seen.timed_out > 10);
}

} // namespace

TEST_CASE("h2 streams: whose handler runs on after a reset counts as a stream until its end") {
  server_seen seen;
  CHECK(sim::search(300, evening<buffered_h>, std::ref(seen)));
  check(seen);
}

TEST_CASE("h2 streams: whose handler runs on after its answer counts as a stream until its end") {
  server_seen seen;
  CHECK(sim::search(300, evening<streamed_h>, std::ref(seen)));
  check(seen);
}
