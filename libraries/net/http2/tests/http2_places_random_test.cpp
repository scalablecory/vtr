// The places for streams that a connection looks at, against the plain way: each run draws its
// steps from a seed and takes them twice, once by a connection as it is and once by one that is
// made to look at every place it has before each step. Both must do the same, to the byte and at
// the same time. After each step nothing may stand behind the places that the first one looks at.
//
// What the runs leave out: PUSH_PROMISE (http2 sends and takes none), trailers and declared lengths
// (http2_streaming_test), refused memory (http2_refused_frame_test), and a client that breaks the
// protocol (http2_connection_test, http2_connection_fuzz).
#include "harness.hpp"
#include "pumped_peer.hpp"
#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/testing/testing.hpp>

namespace vtr::http2 {
// connection.hpp's friend: the places that a connection looks at.
struct connection_test_access {
  static std::uint32_t looked_at(const connection& c) { return c.places_used_; }
  static void look_at_all(connection& c) {
    c.places_used_ = static_cast<std::uint32_t>(c.st_.streams.size());
  }
};
// server.hpp's friend: the same of a server's slots.
struct server_test_access {
  template <class Connection>
  static std::size_t looked_at(const Connection& c) {
    return c.ctx_.used;
  }
  template <class Connection>
  static void look_at_all(Connection& c) {
    c.ctx_.used = c.ctx_.count;
  }
  // The stream that each slot is held for, zero where it is empty.
  template <class Connection>
  static std::vector<std::uint32_t> held(const Connection& c) {
    std::vector<std::uint32_t> out;
    for (std::size_t i = 0; i < c.ctx_.count; ++i)
      out.push_back(c.ctx_.begin()[i].id);
    return out;
  }
  // Nothing of a request is left in slot `i`.
  template <class Connection>
  static bool empty(const Connection& c, std::size_t i) {
    const auto& s = c.ctx_.begin()[i];
    return s.id == 0 && s.arena.used() == 0 && s.req.empty() && s.resp.empty() && !s.run.task;
  }
  // The stream is still there for the protocol (its handler may run on without it).
  template <class Connection>
  static bool open(const Connection& c, std::uint32_t id) {
    return c.c_ != nullptr && c.c_->find(id) != nullptr;
  }
};
} // namespace vtr::http2

namespace {

using namespace vtr;

// --- the core: a connection of either side, fed frames ---------------------------------------

using eight = http2::connection_storage<8>;
using core_access = http2::connection_test_access;

// How often all runs together were where a mistake could show.
struct core_seen {
  std::uint64_t refused = 0;    // requests that found every place taken
  std::uint64_t empty_seen = 0; // steps with an empty place before one in use
  std::uint64_t fewer = 0;      // steps after which it looks at fewer places than before
  std::uint64_t priorities = 0; // steps with a place that has only a priority
  std::uint64_t runs = 0;
  std::uint64_t failed = 0; // runs that the connection ended for an error
};

struct core_twins {
  explicit core_twins(const http2::config& c) : is(c), plain(c) {}
  h2t::endpoint<eight> is, plain;
  std::vector<std::byte> is_out = std::vector<std::byte>(1 << 16);
  std::vector<std::byte> plain_out = std::vector<std::byte>(1 << 16);

  // Does `step(endpoint, room for output)` with both; its answers must be equal.
  template <class Step>
  auto both(sim::trial& t, Step step) {
    core_access::look_at_all(plain.c);
    const auto expected = step(plain, std::span(plain_out));
    const auto got = step(is, std::span(is_out));
    t.must(got == expected, "a step answers as with a look at every place");
    return got;
  }
  // Feeds what `client` has written to both.
  void feed(sim::trial& t, h2t::peer& client) {
    both(t, [&](h2t::endpoint<eight>& e, std::span<std::byte>) {
      std::vector<std::uint64_t> told;
      for (const http2::event& ev : e.feed(client.bytes))
        for (const std::uint64_t part :
             {std::uint64_t(ev.kind), std::uint64_t{ev.stream}, std::uint64_t(ev.code),
              std::uint64_t{ev.end_stream}, std::uint64_t{ev.last_stream}})
          told.push_back(part);
      return told;
    });
    client.bytes.clear();
  }
  // Writes the control frames of both, which must be equal to the byte.
  void write_control(sim::trial& t) {
    const std::size_t size = both(t, [](h2t::endpoint<eight>& e, std::span<std::byte> out) {
      return e.c.write_control(out);
    });
    t.must(std::ranges::equal(std::span(is_out).first(size), std::span(plain_out).first(size)),
           "the same control frames");
  }
  std::span<http2::stream_slot> places() { return is.st.view().streams; }
};

// What must be true after each step.
void look(sim::trial& t, core_twins& twins, core_seen& seen) {
  const std::size_t looked_at = core_access::looked_at(twins.is.c);
  const auto places = twins.places(), plain = twins.plain.st.view().streams;
  std::uint32_t open = 0;
  bool empty = false, empty_before = false, priority = false;
  for (std::size_t i = 0; i < places.size(); ++i) {
    const http2::stream_slot &s = places[i], &p = plain[i];
    t.must(s.id == p.id && s.state == p.state && s.send_window == p.send_window &&
               s.recv_window == p.recv_window && s.recv_unacked == p.recv_unacked &&
               s.pending == p.pending && s.served == p.served,
           "place {} is as with a look at every place", i);
    if (s.id == 0) {
      empty = true;
      continue;
    }
    t.must(i < looked_at, "stream {} in place {} is looked at, of {} places", s.id, i, looked_at);
    empty_before |= empty;
    if (s.state == http2::stream_state::idle_prioritized) {
      priority = true;
      continue;
    }
    ++open;
    t.must(twins.is.c.find(s.id) == &s, "stream {} is found", s.id);
  }
  t.must(twins.is.c.active_streams() == open, "{} streams are counted", open);
  seen.empty_seen += empty_before;
  seen.priorities += priority;
}

// The dice of one run, and what they need to know.
struct core_run {
  sim::trial& checks;
  core_twins& twins;
  h2t::peer client{};
  bool server = true;
  std::uint32_t limit = 8; // the streams that the connection allows at once
  std::uint32_t next = 1;  // the stream that opens next

  std::uint32_t upto(std::uint32_t n) { return static_cast<std::uint32_t>(checks.dice().below(n)); }
  bool one_in(std::uint32_t n) { return upto(n) == 0; }
  // A stream that has a place, or now and then any that has been. One that never was is an error
  // that ends the connection, so it is seldom.
  std::uint32_t some() {
    if (!one_in(5))
      for (int tries = 0; tries < 12; ++tries)
        if (const std::uint32_t id = twins.places()[upto(8)].id; id != 0 && id < next)
          return id;
    return 1 + 2 * upto(one_in(100) ? next / 2 + 3 : std::max(next / 2, 1u));
  }

  void opens() {
    const bool end = one_in(2);
    if (server) {
      next += one_in(6) ? 2 * upto(4) : 0; // over some that never open
      client.get(next, "/", end);
      next += 2;
      return;
    }
    const http::field request[] = {
        {":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":authority", "x"}};
    const std::uint32_t id = twins.both(checks, [&](auto& e, std::span<std::byte> out) {
      std::uint32_t opened = 0;
      (void)e.c.write_request({request, {}, {}}, end, out, opened);
      return opened;
    });
    if (id != 0)
      next = id + 2;
  }
  void hears_of() { // what a client sends for a stream that it has, or a server answers
    const std::uint32_t id = some();
    const bool end = one_in(3);
    const http2::stream_slot* s = twins.is.c.find(id);
    if (s == nullptr || s->state == http2::stream_state::half_closed_remote)
      return; // the peer has ended it: more would end the connection
    if (!server && one_in(2))
      client.headers(id, {{":status", "200"}}, end);
    else
      client.data(id, std::string(upto(500), 'x'), end);
  }
  // A priority for a stream that has not begun takes a place, and one without a place is an error
  // that ends the connection.
  void prioritizes() {
    const auto usable = twins.places().first(std::min<std::size_t>(8, limit));
    if (server && std::ranges::count(usable, 0u, &http2::stream_slot::id) > 1)
      client.priority_update(0, next + 2 * upto(6), one_in(2) ? "u=1" : "u=5, i");
  }
  void answers() {
    const std::uint32_t id = some(), size = upto(3000);
    const bool end = one_in(3), ends = !one_in(4);
    if (server && twins.is.c.find(id) == nullptr)
      return;
    twins.both(checks, [&](auto& e, std::span<std::byte> out) {
      if (server) {
        const http::field head[] = {{":status", "200"}};
        const bool wrote = e.c.write_headers(id, {head, {}, {}}, end, out).has_value();
        if (!wrote || end)
          return wrote;
      }
      e.c.set_pending(id, size, ends);
      return true;
    });
  }
  void sends() { // as an adapter does: the next stream's piece, a few times
    static const std::string body(700, 'b');
    for (int i = 0; i < 4; ++i) {
      const std::uint32_t id =
          twins.both(checks, [](auto& e, std::span<std::byte>) { return e.c.next_stream(); });
      if (id == 0)
        return;
      twins.both(checks, [&](auto& e, std::span<std::byte> out) {
        const http2::stream_slot* s = e.c.find(id);
        const std::size_t size = std::min<std::size_t>(s->pending, body.size());
        const auto w = e.c.write_data(id, std::as_bytes(std::span(body.data(), size)),
                                      s->want_end && size == s->pending, out);
        return std::pair(std::size_t(w.written), std::size_t(w.taken));
      });
    }
  }
  void settings() {
    if (one_in(2))
      client.settings({{http2::setting_id::initial_window_size, one_in(3) ? 0 : upto(70000)}});
    else if (one_in(2))
      client.settings_ack();
    else
      client.window_update(one_in(2) ? 0 : some(), 1 + upto(5000));
  }
  void ends_something() {
    const std::uint32_t id = some();
    if (one_in(2))
      client.rst(id, http2::error_code::cancel);
    else
      twins.both(checks, [&](auto& e, std::span<std::byte>) {
        e.c.reset(id, http2::error_code::cancel);
        return true;
      });
  }
  void says_goodbye() {
    if (!one_in(12))
      return;
    if (one_in(2))
      client.goaway(upto(next + 2), http2::error_code::no_error);
    else
      twins.both(checks, [](auto& e, std::span<std::byte>) {
        e.c.shutdown();
        return true;
      });
  }
  void step() {
    switch (upto(12)) {
    case 0:
    case 1:
    case 2:
      return opens();
    case 3:
    case 4:
      return hears_of();
    case 5:
      return answers();
    case 6:
    case 7:
      return sends();
    case 8:
      return settings();
    case 9:
      return ends_something();
    case 10:
      return prioritizes();
    default: {
      const std::uint32_t id = some(), size = upto(900);
      twins.both(checks, [&](auto& e, std::span<std::byte>) {
        e.c.consume(id, size);
        return true;
      });
      return says_goodbye();
    }
    }
  }
};

void core_does_the_same(sim::trial& t, core_seen& seen) {
  const bool server = t.dice().below(4) != 0;
  http2::config c = h2t::endpoint<eight>::make(server ? http2::role::server : http2::role::client);
  if (t.dice().below(2) == 0)
    c.initial_window_size = static_cast<std::uint32_t>(1000 + t.dice().below(3000));
  if (t.dice().below(4) == 0)
    c.max_concurrent_streams = static_cast<std::uint32_t>(1 + t.dice().below(12));
  c.reset_budget = 10'000; // the client takes back more than an honest one
  const auto twins = std::make_unique<core_twins>(c);
  const auto run = std::make_unique<core_run>(t, *twins);
  run->server = server;
  run->limit = c.max_concurrent_streams;
  if (server)
    run->client.preface();
  run->client.settings();
  twins->feed(t, run->client);
  std::uint32_t before = 0;
  for (int i = 0; i < 300 && !twins->is.c.failed(); ++i) {
    run->step();
    if (!run->one_in(3))
      twins->feed(t, run->client);
    if (run->one_in(4))
      twins->write_control(t);
    look(t, *twins, seen);
    const std::uint32_t now = core_access::looked_at(twins->is.c);
    seen.fewer += now < before;
    before = now;
  }
  seen.refused += twins->is.counts.streams_refused;
  ++seen.runs;
  seen.failed += twins->is.c.failed();
}

} // namespace

TEST_CASE("h2 places: whatever comes, a connection does what one does that looks at every place") {
  core_seen seen;
  CHECK(sim::search(1500, core_does_the_same, std::ref(seen)));
  CHECK(seen.refused > 1000);
  CHECK(seen.empty_seen > 1000);
  CHECK(seen.fewer > 1000);
  CHECK(seen.priorities > 1000);
  CHECK(seen.failed < seen.runs / 2); // most go on to their end
}

namespace {

// --- the table of IDs --------------------------------------------------------------------------

struct plain_slot {
  std::uint32_t id = 0;
  std::uint16_t next = 0;
};

struct ids_seen {
  std::uint64_t chains = 0; // steps with more streams than one in an entry
  std::uint64_t full = 0;   // steps with each slot taken
};

// A row of slots as its two users keep it, against a look at each slot. The IDs follow each other,
// or are `apart` from each other, so that they share an entry of the table or a few.
void ids_find_the_same(sim::trial& t, ids_seen& seen) {
  const auto upto = [&](std::uint64_t n) { return static_cast<std::uint32_t>(t.dice().below(n)); };
  std::vector<plain_slot> slots(1 + upto(100));
  const std::uint32_t apart = upto(2) == 0 ? 2 : 2u << (4 + upto(4));
  http2::detail::stream_places ids;
  std::uint32_t next = 1, taken = 0;
  for (int i = 0; i < 400; ++i) {
    const auto first = std::ranges::find(slots, 0u, &plain_slot::id) - slots.begin();
    const auto at = static_cast<std::ptrdiff_t>(ids.first_free(slots.data(), slots.size()));
    t.must(at == first, "slot {} is the first free one, not {}", first, at);
    plain_slot& some = slots[upto(slots.size())];
    if (upto(2) == 0 && at != std::ssize(slots)) {
      ids.take(slots.data(), slots[static_cast<std::size_t>(at)], next);
      next += apart;
      ++taken;
    } else {
      taken -= some.id != 0;
      ids.leave(slots.data(), some);
      some = {};
    }
    t.must(ids.taken() == taken, "{} slots are taken, not {}", taken, ids.taken());
    seen.full += taken == slots.size();
    seen.chains += taken > 1 && apart % 128 == 0;
    for (std::uint32_t id = upto(2) == 0 ? 0 : 1; id < next + apart; id += apart) {
      const auto plain = id == 0 ? slots.end() : std::ranges::find(slots, id, &plain_slot::id);
      const plain_slot* const got = ids.find(slots.data(), id);
      t.must(got == (plain == slots.end() ? nullptr : &*plain), "stream {} is found", id);
      if (id % 2 == 1) // the other side's stream beside it, which is not open
        t.must(ids.find(slots.data(), id - 1) == nullptr, "stream {} is taken for {}", id, id - 1);
    }
  }
}

} // namespace

TEST_CASE("h2 places: a stream is found by its ID as by a look at each place, whatever the IDs") {
  ids_seen seen;
  CHECK(sim::search(300, ids_find_the_same, std::ref(seen)));
  CHECK(seen.chains > 1000);
  CHECK(seen.full > 1000);
}

TEST_CASE("h2 places: a connection with room for more streams than it can count says so") {
  using most = http2::connection_storage<65'540>;
  const auto storage = std::make_unique<most>();
  http2::stats stats;
  const http2::config c = h2t::endpoint<eight>::make(http2::role::server);
  const http2::connection connection(c, storage->view(), stats);
  CHECK_EQ(connection.stream_limit(), 65'534u);
}

namespace {

// --- the server: handlers that outlive their streams -----------------------------------------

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
};

struct server_seen {
  std::uint64_t outlived = 0;      // looks at which a handler without its stream holds a slot
  std::uint64_t last_outlived = 0; // the same of the last slot, with a later stream before it
  std::uint64_t full = 0;          // looks at which every slot is held
  std::uint64_t answered = 0, refused = 0;
};

// One served connection with four slots. `plain`: made to look at all of them, again and again.
template <class Handler>
struct served : stream_fixture<Handler> {
  using storage = http2::connection_storage<4>;
  using server = http2::server_connection<sim::legacy::stream, exec::executor, Handler, storage>;

  served(sim::trial& t, bool all, server_seen& s) : checks(t), plain(all), seen(s) {}
  sim::trial& checks;
  bool plain;
  server_seen& seen;
  server* now = nullptr;
  std::vector<std::uint64_t> story; // what the two ways are compared by

  void begin(const http2::config& offers) {
    auto [ours, theirs] = sim::legacy::make_stream_pair(this->b, this->stream_cfg);
    this->ex.spawn(serve_it(std::move(theirs), *this));
    this->client.emplace(std::move(ours));
    this->peer.emplace(*this->client, http2::role::client, offers);
    this->st.peer = &*this->peer;
    this->start();
  }
  static task<void> serve_it(sim::legacy::stream s, served& f) {
    alloc::arena_memory memory{};
    server c(s, f.ex, f.conn_pool, f.resp_pool, f.h, f.scfg, f.sstats, memory);
    f.now = &c;
    co_await c.run(f.stop.token());
    f.look();
    f.now = nullptr;
  }
  void look() {
    if (now == nullptr)
      return;
    const std::vector<std::uint32_t> held = server_access::held(*now);
    for (std::size_t i = server_access::looked_at(*now); i < held.size(); ++i)
      checks.must(server_access::empty(*now, i), "slot {}, which nobody looks at, is empty", i);
    if (held != last) {
      story.push_back(static_cast<std::uint64_t>((this->w.now() - instant{}).count_ms()));
      story.insert(story.end(), held.begin(), held.end());
      last = held;
    }
    if (plain)
      server_access::look_at_all(*now);
    else
      count(held);
  }
  void count(const std::vector<std::uint32_t>& held) {
    std::size_t end = held.size();
    while (end != 0 && held[end - 1] == 0)
      --end;
    seen.full += std::ranges::count(held, 0u) == 0;
    for (std::size_t i = 0; i < end; ++i) {
      if (held[i] == 0 || server_access::open(*now, held[i]))
        continue;
      ++seen.outlived;
      seen.last_outlived += i + 1 == end && std::ranges::max(held) > held[i];
    }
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
  std::vector<std::uint32_t> last;
};

// A client that asks, takes back and waits, all by `t`'s dice; what it saw, and when.
template <class Handler>
std::vector<std::uint64_t> evening(sim::trial& t, sim::rng dice, bool plain, server_seen& seen) {
  const auto upto = [&](std::uint32_t n) { return static_cast<std::uint32_t>(dice.below(n)); };
  const auto world = std::make_unique<served<Handler>>(t, plain, seen);
  world->scfg.protocol.reset_budget = 1000;
  if (upto(3) == 0)
    world->scfg.window_timeout = milliseconds(20 + upto(200));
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
  if (upto(2) == 0)
    world->stop.request_cancel();
  else
    world->client->close();
  t.must(world->goes_on(seconds(400), [&] { return world->now == nullptr; }),
         "the connection ends");
  t.must(world->h.running == 0, "no handler is left, {} are", world->h.running);
  t.must(world->conn_pool.in_use() == 0 && world->resp_pool.in_use() == 0, "every buffer is back");
  std::vector<std::uint64_t> story = std::move(world->story);
  for (const peer_stream& s : asked.streams)
    for (const std::uint64_t part :
         {std::uint64_t{s.id}, std::uint64_t{s.status}, std::uint64_t{s.got.size()},
          std::uint64_t(s.code), std::uint64_t{s.reset}, std::uint64_t(s.order)})
      story.push_back(part);
  const auto& stats = world->sstats;
  for (const std::uint64_t part :
       {stats.requests, stats.responses, stats.refused_no_slot, stats.handler_failures,
        stats.window_timeouts, static_cast<std::uint64_t>((world->w.now() - instant{}).count_ms())})
    story.push_back(part);
  if (!plain) {
    seen.answered += stats.responses;
    seen.refused += stats.refused_no_slot;
  }
  return story;
}

template <class Handler>
void server_does_the_same(sim::trial& t, server_seen& seen) {
  const sim::rng dice = t.dice();
  const std::vector<std::uint64_t> is = evening<Handler>(t, dice, false, seen);
  const std::vector<std::uint64_t> plain = evening<Handler>(t, dice, true, seen);
  t.must(is == plain, "slots, answers and times are as with a look at every slot");
}

void check(const server_seen& seen) {
  CHECK(seen.outlived > 1000);
  CHECK(seen.last_outlived > 1000);
  CHECK(seen.full > 1000);
  CHECK(seen.answered > 1000);
  CHECK(seen.refused > 100);
}

} // namespace

TEST_CASE("h2 places: a slot whose handler runs on after a reset is kept while others come") {
  server_seen seen;
  CHECK(sim::search(200, server_does_the_same<buffered_h>, std::ref(seen)));
  check(seen);
}

TEST_CASE("h2 places: a slot whose handler runs on after its answer is kept while others come") {
  server_seen seen;
  CHECK(sim::search(200, server_does_the_same<streamed_h>, std::ref(seen)));
  check(seen);
}
