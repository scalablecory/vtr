// Random responses with rooms (vtr/http/room.hpp, decision 0294) over a random line: one to three
// writers of one response, each with slices and text of any size and level, flushes and pauses;
// windows down to a byte; a stop at any time, also after the handler has returned; a HEAD; a
// client that leaves; a connection that breaks. What must hold:
//   - what a flush or a level other than `more` asked for arrives, though nothing follows it;
//   - a handler that was told nothing is answered whole, whenever the stop came; one that was
//     told is reset, never ended short;
//   - each writer's bytes arrive in its order, a HEAD gets one head and no body;
//   - all buffers go back, and a handler whose client has gone ends without a time-out.
// Left out: refused memory (http2_rooms_test.cpp, http2_rooms_ends_test.cpp), the time-outs, reads
// into slices and a list of waiters longer than three (http2_rooms_ends_test.cpp), the marks
// (http_room_test.cpp).
#include "pumped_peer.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// How often the runs came to each case that a promise is about.
struct cells {
  int stop_in_tail = 0, stop_while_writing = 0, heads = 0, left = 0, broken = 0;
  int flush_behind_cut = 0; // a flush with bytes still to go that nobody had asked for
  int two_flush = 0;        // while another writer's flush waited
  int settled = 0;          // looks at what the client has after a flush or an asking write
  int told = 0, whole = 0, waited = 0;
};

enum class act_kind : std::uint8_t { slice, text, flush, pause, look };
struct act {
  act_kind kind{};
  std::size_t size = 0;
  io::write_level level = io::more;
  bool new_room = false;
  duration time{};
};

constexpr std::array<std::string_view, 3> alphabets{"abcdefghijklmnopqrstuvwxyz",
                                                    "ABCDEFGHIJKLMNOPQRSTUVWXYZ", "0123456789"};

std::string words(std::size_t writer, std::size_t from, std::size_t size) {
  const std::string_view letters = alphabets[writer];
  std::string made(size, ' ');
  for (std::size_t i = 0; i < size; ++i)
    made[i] = letters[(from + i) % letters.size()];
  return made;
}
// What the client has of a writer's bytes.
std::string of_writer(std::string_view got, std::size_t writer) {
  std::string found;
  std::ranges::copy_if(got, std::back_inserter(found),
                       [&](char c) { return alphabets[writer].find(c) != std::string_view::npos; });
  return found;
}

struct random_site {
  exec::executor* ex = nullptr;
  sim::trial* bench = nullptr;
  cells* seen = nullptr;
  std::vector<std::vector<act>> writers;
  std::array<std::size_t, 3> written{}, asked{};
  const peer_stream* client = nullptr;
  std::size_t window = 1;
  duration latency{};
  bool head = false, left = false, began = false, returned = false, told = false;
  int flushing = 0;

  std::size_t total() const { return written[0] + written[1] + written[2]; }

  task<void> writer(std::size_t me, http::room_stream auto& out) {
    http::room buf;
    for (const act& next : writers[me]) {
      switch (next.kind) {
      case act_kind::slice: {
        if (!buf || next.new_room || buf.size() < next.size) {
          buf = {};
          const instant before = ex->now();
          buf = co_await out.send_room();
          seen->waited += ex->now() != before;
        }
        if (!buf) {
          told = true;
          co_return;
        }
        http::slice piece = buf.slice(0, next.size);
        std::memcpy(piece.bytes().data(), words(me, written[me], next.size).data(), next.size);
        buf.consume(next.size);
        written[me] += next.size;
        out.write(std::move(piece), next.level);
        break;
      }
      case act_kind::text: {
        const std::string piece = words(me, written[me], next.size);
        written[me] += next.size;
        const bool taken = co_await out.write(piece, next.level);
        if (!taken) {
          told = true;
          co_return;
        }
        break;
      }
      case act_kind::flush: {
        const std::size_t mine = written[me];
        seen->two_flush += flushing != 0;
        seen->flush_behind_cut += !head && client->got.size() < total();
        ++flushing;
        const bool flushed = co_await out.flush();
        --flushing;
        if (!flushed) {
          told = true;
          co_return;
        }
        asked[me] = std::max(asked[me], mine);
        break;
      }
      case act_kind::pause:
        (void)co_await ex->sleep_for(next.time);
        break;
      case act_kind::look: { // long enough for all that was written when it begins
        const std::size_t want = asked[me];
        const auto turns = static_cast<std::int64_t>(total() / window + 4);
        (void)co_await ex->sleep_for((latency + microseconds(100)) * (8 * turns));
        if (head || left || told)
          break;
        ++seen->settled;
        const std::size_t has = of_writer(client->got, me).size();
        bench->must(has >= want, "writer {} asked for {} bytes, and the client has {}", me, want,
                    has);
        break;
      }
      }
      if (next.level != io::more)
        asked[me] = written[me];
    }
  }
  task<void> stream(const http::request_head&, auto&, http::room_stream auto& out) {
    began = true;
    if (writers.size() == 1)
      co_await writer(0, out);
    else if (writers.size() == 2)
      co_await when_all(writer(0, out), writer(1, out));
    else
      co_await when_all(writer(0, out), writer(1, out), writer(2, out));
    returned = true;
  }
};

act random_act(sim::rng& dice, std::size_t largest) {
  const auto below = [&](std::uint64_t n) { return static_cast<std::size_t>(dice.below(n)); };
  act made;
  switch (below(10)) {
  case 0:
  case 1:
  case 2:
  case 3:
    made.kind = act_kind::slice;
    made.new_room = below(2) == 0;
    break;
  case 4:
  case 5:
    made.kind = act_kind::text;
    break;
  case 6:
    made.kind = act_kind::flush;
    return made;
  case 7:
    made.kind = act_kind::look;
    return made;
  default:
    made.kind = act_kind::pause;
    made.time = microseconds(static_cast<std::int64_t>(below(below(2) == 0 ? 1000 : 30'000)));
    return made;
  }
  made.size = 1 + below(largest);
  if (const std::size_t level = below(6); level < 2)
    made.level = level == 0 ? io::write : io::flush;
  return made;
}

struct random_twin : stream_fixture<random_site> {
  static task<void> after(exec::executor& on, duration time, std::function<void()> then) {
    (void)co_await on.sleep_for(time);
    then();
  }
  void pass(duration time) {
    bool over = false;
    ex.spawn(after(ex, time, [&over] { over = true; }));
    (void)until([&over] { return over; }, time + seconds(1));
  }
  peer_stream& ask(sim::trial& bench, cells& seen);
  void disturb(peer_stream& asked);
  void stop_it(const peer_stream& asked);
};

// What the client of a handler that has ended must have.
void judge(const random_site& site, const peer_stream& client, bool stopped) {
  sim::trial& bench = *site.bench;
  const std::size_t total = site.total();
  bench.must(site.returned, "the handler ends");
  for (std::size_t i = 0; i < site.writers.size(); ++i) {
    const std::string got = of_writer(client.got, i);
    bench.must(got == words(i, 0, got.size()), "the bytes of writer {} come in order", i);
  }
  if (site.head) {
    ++site.seen->heads;
    if (client.reset)
      bench.must(stopped && site.told, "a HEAD is not reset");
    else
      bench.must(client.status == 200 && client.heads == 1 && client.got.empty(),
                 "one head and no body");
  } else if (site.told) {
    ++site.seen->told;
    bench.must(client.reset, "a handler that was told has not ended its answer");
  } else {
    ++site.seen->whole;
    bench.must(!client.reset, "nobody told the handler, and {} of {} bytes came before a reset",
               client.got.size(), total);
    bench.must(client.got.size() == total, "the client has {} of {} bytes", client.got.size(),
               total);
    bench.must(client.length.empty() || client.length == std::to_string(total), "length {}",
               client.length);
  }
}

// Draws a page and a line, and asks for the page.
peer_stream& random_twin::ask(sim::trial& bench, cells& seen) {
  constexpr std::array<std::uint32_t, 5> windows{1, 12, 1000, 3000, 65535};
  constexpr std::array<int, 3> latencies{50, 1000, 10'000}; // microseconds
  sim::rng& dice = bench.dice();
  const std::uint32_t window = windows[dice.below(windows.size())];
  h.window = window;
  h.latency = microseconds(latencies[dice.below(latencies.size())]);
  h.bench = &bench;
  h.seen = &seen;
  h.head = dice.below(6) == 0;
  h.writers.resize(1 + dice.below(3));
  for (auto& each : h.writers)
    for (std::uint64_t n = 1 + dice.below(10); n != 0; --n) {
      each.push_back(random_act(dice, window < 1000 ? window * 3 : 3000));
      if (each.back().kind == act_kind::flush && dice.below(2) == 0)
        each.push_back({.kind = act_kind::look}); // nothing behind it helps the flush
      if (each.back().kind == act_kind::slice && each.back().level != io::more &&
          dice.below(3) == 0) { // `more` behind what a window cuts, and a flush when it has gone
        // The loop has asked for the first by then, and not for what comes now.
        each.push_back({.kind = act_kind::pause, .time = h.latency / 4});
        each.push_back({.kind = act_kind::slice, .size = 1 + dice.below(100)});
        each.push_back({.kind = act_kind::pause, .time = h.latency * 40});
        each.push_back({.kind = act_kind::flush});
        each.push_back({.kind = act_kind::look});
      }
    }
  std::size_t acts = 0, bytes = 0;
  for (const auto& each : h.writers)
    for (const act& one : each)
      ++acts, bytes += one.size;
  bench.note("window {}, latency {}, {} writers, {} acts, {} bytes, head {}", window, h.latency,
             h.writers.size(), acts, bytes, h.head);
  stream_cfg.latency = h.latency;
  scfg.write_timeout = scfg.window_timeout = seconds(100);
  connect();
  http2::config offers;
  offers.initial_window_size = window;
  peer.emplace(*client, http2::role::client, offers);
  st.peer = &*peer;
  start();
  peer_stream& asked = open(st, h.head ? "HEAD" : "GET", "/", 0);
  h.client = &asked;
  return asked;
}

void random_twin::stop_it(const peer_stream& asked) {
  if (asked.ended)
    return;
  (h.returned ? h.seen->stop_in_tail : h.seen->stop_while_writing) += 1;
  h.bench->note("stop, the handler has returned: {}", h.returned);
  stop.request_cancel();
}

// Of eight runs three are stopped at some time and two in the tail, one client leaves, and one
// connection breaks.
void random_twin::disturb(peer_stream& asked) {
  sim::rng& dice = h.bench->dice();
  const auto within = [&](std::uint64_t most) {
    return microseconds(static_cast<std::int64_t>(dice.below(most)));
  };
  const std::uint64_t event = dice.below(8);
  if (event <= 2) {
    ex.spawn(after(ex, within(100'000), [this, &asked] { stop_it(asked); }));
  } else if (event <= 4) {
    h.bench->must(until([&] { return h.returned || asked.ended; }, seconds(500)),
                  "the handler returns");
    stop_it(asked);
  } else if (event == 5) {
    ex.spawn(after(ex, within(50'000), [this, &asked] {
      if (asked.ended)
        return;
      ++h.seen->left;
      h.left = asked.ended = asked.reset = true;
      peer->c.reset(asked.id, http2::error_code::cancel);
      st.wake();
    }));
  } else if (event == 6) {
    ex.spawn(after(ex, within(50'000), [this, &asked] {
      if (asked.ended)
        return;
      ++h.seen->broken;
      h.left = asked.ended = asked.reset = true;
      pump_stop.request_cancel();
      client->close();
    }));
  }
}

void a_response(sim::trial& bench, std::reference_wrapper<cells> seen) {
  random_twin f;
  peer_stream& client = f.ask(bench, seen);
  f.disturb(client);
  const random_site& site = f.h;
  const auto unseen = [&] { return !site.began && f.stop.requested(); }; // refused: no handler
  const auto over = [&] { return client.ended && (site.returned || site.left || unseen()); };
  bench.must(f.until(over, seconds(500)), "the stream ends, and its handler: {}, {}, got {} of {}",
             client.ended, site.returned, client.got.size(), site.total());
  if (site.left) // its handler has less to do than write_timeout, so it waited for nobody
    bench.must(f.until([&] { return site.returned || !site.began; }, seconds(99)),
               "a handler ends when its client has gone");
  f.pass(milliseconds(50));
  bench.must(!site.returned || f.resp_pool.in_use() == 0, "{} buffers stay out",
             f.resp_pool.in_use());
  if (unseen())
    bench.must(client.reset && client.code == http2::error_code::refused_stream,
               "refused, to ask again");
  else if (!site.left)
    judge(site, client, f.stop.requested());
}

} // namespace

TEST_CASE("rooms: random writers over random lines, with a stop at any time") {
  cells seen;
  CHECK(sim::search(1500, a_response, std::ref(seen)));
  CHECK(seen.stop_in_tail > 20);
  CHECK(seen.stop_while_writing > 20);
  CHECK(seen.heads > 20);
  CHECK(seen.left > 20);
  CHECK(seen.broken > 20);
  CHECK(seen.flush_behind_cut > 20);
  CHECK(seen.two_flush > 20);
  CHECK(seen.settled > 20);
  CHECK(seen.told > 20);
  CHECK(seen.whole > 20);
  CHECK(seen.waited > 20);
}
