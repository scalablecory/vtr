// Random streamed responses over a random line, with rooms (vtr/http/room.hpp, decision 0294) and
// with text alone: one to three streams of a connection, each with one to three writers, each of
// these with slices and text of any size and level, flushes and pauses; windows down to a byte; a
// stop at any time, also after the handlers have returned; a HEAD; a request body read before or
// after; trailers; a declared length; a client that leaves; a connection that breaks; a layer below
// that holds what it may, takes half, or fails in a write with io::more (holding_stream.hpp). What
// must hold:
//   - what was written arrives, whatever its level, though nothing follows it;
//   - the server never waits while it owes the layer below the end of an io::more;
//   - when a flush says true, what the layer below was given before it is on the wire;
//   - every response arrives whole, whenever the stop came, but for those that are reset a
//     write_timeout after the stop, each of them counted; none is ended short;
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
  int flush_behind_cut = 0;           // a flush with bytes still to go
  int two_flush = 0;                  // while another writer's flush waited
  int tail_below = 0;                 // a flush when the layer may keep bytes
  int settled = 0;                    // looks at what the client has after a flush or a write
  int cut = 0, whole = 0, waited = 0; // cut: reset a write_timeout after the stop
  int promised = 0;                   // writes with io::more to a layer that held them
  int several = 0, bodies = 0, trailed = 0, declared = 0;
  int halved = 0, refused = 0; // runs whose layer took half, or failed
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

template <bool Rooms>
struct random_writers {
  exec::executor* ex = nullptr;
  sim::trial* bench = nullptr;
  cells* seen = nullptr;
  std::vector<std::vector<act>> writers;
  std::array<std::size_t, 3> written{}, given{}; // begun, and taken
  peer_stream* client = nullptr;
  std::size_t* of_all = nullptr;    // the bytes that all streams wrote
  const bool* gone = nullptr;       // the connection has ended
  const layer_log* layer = nullptr; // counts nothing in the runs without that layer
  std::size_t window = 1;
  duration latency{};
  bool head = false, left = false, began = false, returned = false, told = false;
  bool trailer = false, declares = false, reads_first = false;
  std::uint64_t body = 0, received = 0; // the request's
  int flushing = 0;

  std::size_t total() const { return written[0] + written[1] + written[2]; }
  std::size_t planned() const {
    std::size_t bytes = 0;
    for (const auto& each : writers)
      for (const act& one : each)
        bytes += one.size;
    return bytes;
  }

  task<void> writer(std::size_t me, auto& out) {
    [[maybe_unused]] http::room buf;
    for (const act& next : writers[me]) {
      switch (next.kind) {
      case act_kind::slice:
        if constexpr (Rooms) {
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
          *of_all += next.size;
          out.write(std::move(piece), next.level);
          given[me] = written[me];
        }
        break;
      case act_kind::text: {
        const std::string piece = words(me, written[me], next.size);
        written[me] += next.size;
        *of_all += next.size;
        const instant before = ex->now();
        const bool taken = co_await out.write(piece, next.level);
        seen->waited += !Rooms && ex->now() != before;
        if (!taken) {
          told = true;
          co_return;
        }
        given[me] = written[me];
        break;
      }
      case act_kind::flush: {
        seen->two_flush += flushing != 0;
        seen->flush_behind_cut += !head && client->got.size() < total();
        ++flushing;
        const std::uint64_t before = layer->given;
        seen->tail_below += !layer->on_the_wire();
        const bool flushed = co_await out.flush();
        --flushing;
        bench->must(!flushed || layer->flushed >= before,
                    "a flush says true, and of {} bytes given below before it {} are on the wire",
                    before, layer->flushed);
        if (!flushed) {
          told = true;
          co_return;
        }
        break;
      }
      case act_kind::pause:
        (void)co_await ex->sleep_for(next.time);
        break;
      case act_kind::look: { // long enough for all that was written when it begins
        const std::size_t want = given[me];
        // Small windows never fill the connection's, which the streams share.
        const std::size_t ahead = window < 1000 ? total() : *of_all;
        const auto turns = static_cast<std::int64_t>(ahead / window + 4);
        (void)co_await ex->sleep_for((latency + microseconds(100)) * (8 * turns));
        if (head || left || told || client->reset || *gone)
          break;
        ++seen->settled;
        const std::size_t has = of_writer(client->got, me).size();
        bench->must(has >= want, "writer {} wrote {} bytes, and the client has {}", me, want, has);
        break;
      }
      }
    }
  }
  task<void> read_all(auto& in) {
    for (;;) {
      const auto piece = co_await in.read();
      if (!piece || piece->empty())
        co_return;
      received += piece->size();
    }
  }
  task<void> all(auto& in, auto& out) {
    began = true;
    if (declares)
      out.content_length = planned();
    if (body != 0 && reads_first)
      co_await read_all(in);
    if (writers.size() == 1)
      co_await writer(0, out);
    else if (writers.size() == 2)
      co_await when_all(writer(0, out), writer(1, out));
    else
      co_await when_all(writer(0, out), writer(1, out), writer(2, out));
    if (trailer)
      (void)out.add_trailer("x-after", "all");
    if (body != 0 && !reads_first)
      co_await read_all(in);
    returned = true;
  }
};

// The page of each stream: the path of the n-th is "/n".
template <bool Rooms>
struct random_pages {
  exec::executor* ex = nullptr;
  std::vector<random_writers<Rooms>> pages;
  std::size_t written = 0;
  random_writers<Rooms>& page(const http::request_head& head) {
    return pages[static_cast<std::size_t>(head.target[1] - '0')];
  }
};
template <bool Rooms>
struct random_site : random_pages<Rooms> {
  task<void> stream(const http::request_head& head, auto& in, http::room_stream auto& out) {
    return this->page(head).all(in, out);
  }
};
template <>
struct random_site<false> : random_pages<false> {
  task<void> stream(const http::request_head& head, auto& in, auto& out) {
    return page(head).all(in, out);
  }
};

act random_act(sim::rng& dice, std::size_t largest, bool rooms) {
  const auto below = [&](std::uint64_t n) { return static_cast<std::size_t>(dice.below(n)); };
  act made;
  switch (below(10)) {
  case 0:
  case 1:
  case 2:
  case 3:
    made.kind = rooms ? act_kind::slice : act_kind::text;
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

template <bool Rooms>
struct random_twin : stream_fixture<random_site<Rooms>, 16384, 30> {
  static task<void> after(exec::executor& on, duration time, std::function<void()> then) {
    (void)co_await on.sleep_for(time);
    then();
  }
  void pass(duration time) {
    bool over = false;
    this->ex.spawn(after(this->ex, time, [&over] { over = true; }));
    (void)this->until([&over] { return over; }, time + seconds(1));
  }
  void ask(sim::trial& bench, cells& seen);
  void disturb(sim::trial& bench, cells& seen);
  void stop_it(sim::trial& bench, cells& seen);
  void leave(random_writers<Rooms>& page);
  // Every page is over for its client.
  bool answered() const {
    return std::ranges::all_of(this->h.pages, [](const auto& page) { return page.client->ended; });
  }
  bool returned() const {
    return std::ranges::all_of(this->h.pages, [](const auto& page) { return page.returned; });
  }
  instant stopped_at{}, first_cut{};
};

// What the client of a handler that has ended must have. `cut`: how many responses may be reset.
template <bool Rooms>
void judge(const random_writers<Rooms>& site, std::uint64_t& cut) {
  sim::trial& bench = *site.bench;
  const peer_stream& client = *site.client;
  const std::size_t total = site.total();
  bench.must(site.returned, "the handler ends");
  for (std::size_t i = 0; i < site.writers.size(); ++i) {
    const std::string got = of_writer(client.got, i);
    bench.must(got == words(i, 0, got.size()), "the bytes of writer {} come in order", i);
  }
  if (client.reset) {
    bench.must(cut != 0, "{} of {} bytes came before a reset that is not the stop's",
               client.got.size(), total);
    --cut;
    ++site.seen->cut;
  } else if (site.head) {
    ++site.seen->heads;
    bench.must(client.status == 200 && client.heads == 1 && client.got.empty(),
               "one head and no body");
  } else {
    ++site.seen->whole;
    bench.must(!site.told, "a handler that was told has not ended its answer");
    bench.must(client.got.size() == total, "the client has {} of {} bytes", client.got.size(),
               total);
    bench.must(client.length.empty() || client.length == std::to_string(total), "length {}",
               client.length);
    bench.must(client.trailers == (site.trailer ? "x-after: all\n" : ""), "trailers {}",
               client.trailers);
    site.seen->trailed += site.trailer;
    site.seen->declared += site.declares;
    site.seen->bodies += site.received != 0;
  }
}

// Draws a page, for a line whose window and latency stand in it.
template <bool Rooms>
void draw(random_writers<Rooms>& site, sim::rng& dice) {
  const std::size_t window = site.window;
  // With the widest window more than the server's output buffer holds.
  const std::size_t largest = window < 1000 ? window * 3 : (window < 65535 ? 3000 : 20'000);
  site.head = dice.below(6) == 0;
  site.trailer = dice.below(4) == 0;
  site.declares = dice.below(4) == 0;
  site.reads_first = dice.below(2) == 0;
  if (!site.head && dice.below(4) == 0)
    site.body = 1 + dice.below(40'000);
  site.writers.resize(1 + dice.below(3));
  for (auto& each : site.writers)
    for (std::uint64_t n = 1 + dice.below(10); n != 0; --n) {
      each.push_back(random_act(dice, largest, Rooms));
      const act_kind kind = each.back().kind;
      if (kind == act_kind::flush && dice.below(2) == 0)
        each.push_back({.kind = act_kind::look}); // nothing behind it helps the flush
      if (kind == (Rooms ? act_kind::slice : act_kind::text) && dice.below(4) == 0) {
        // `more` behind what a window cuts, which nothing helps, and a flush when it has gone. The
        // loop has taken the first by then, and not what comes now.
        each.push_back({.kind = act_kind::pause, .time = site.latency / 4});
        each.push_back({.kind = kind, .size = 1 + dice.below(100)});
        each.push_back({.kind = act_kind::look});
        each.push_back({.kind = act_kind::flush});
        each.push_back({.kind = act_kind::look});
      }
    }
}

// Draws the pages and a line, and asks for them.
template <bool Rooms>
void random_twin<Rooms>::ask(sim::trial& bench, cells& seen) {
  constexpr std::array<std::uint32_t, 5> windows{1, 12, 1000, 3000, 65535};
  constexpr std::array<int, 3> latencies{50, 1000, 10'000}; // microseconds
  sim::rng& dice = bench.dice();
  const std::uint32_t window = windows[dice.below(windows.size())];
  const duration latency = microseconds(latencies[dice.below(latencies.size())]);
  this->holds = dice.below(2) == 0;
  this->layer.halves = dice.below(4) == 0;
  if (dice.below(8) == 0) {
    this->holds = true;
    this->layer.refuses_at = static_cast<int>(dice.below(3));
  }
  this->stream_cfg.latency = latency;
  this->scfg.write_timeout = this->scfg.window_timeout = seconds(100);
  if (window >= 1000 && dice.below(2) == 0) // longer than any write waits, not than the looks
    this->scfg.write_timeout = seconds(3);
  this->h.pages.resize(1 + dice.below(3));
  bench.note("{} streams, window {}, latency {}, holds {}, halves {}, refuses at {}, write_timeout "
             "{}",
             this->h.pages.size(), window, latency, this->holds, this->layer.halves,
             this->layer.refuses_at, this->scfg.write_timeout);
  for (auto& page : this->h.pages) {
    page.ex = &this->ex;
    page.bench = &bench;
    page.seen = &seen;
    page.of_all = &this->h.written;
    page.gone = &this->st.closed;
    page.layer = &this->layer;
    page.window = window;
    page.latency = latency;
    draw(page, dice);
    bench.note("{} writers, {} bytes, head {}, trailer {}, length {}, body {}", page.writers.size(),
               page.planned(), page.head, page.trailer, page.declares, page.body);
  }
  this->connect();
  http2::config offers;
  offers.initial_window_size = window;
  this->peer.emplace(*this->client, http2::role::client, offers);
  this->st.peer = &*this->peer;
  this->start();
  for (std::size_t n = 0; n < this->h.pages.size(); ++n) {
    random_writers<Rooms>& page = this->h.pages[n];
    page.client = &open(this->st, page.head ? "HEAD" : "POST", "/" + std::to_string(n), page.body);
  }
}

template <bool Rooms>
void random_twin<Rooms>::stop_it(sim::trial& bench, cells& seen) {
  if (answered())
    return;
  (returned() ? seen.stop_in_tail : seen.stop_while_writing) += 1;
  bench.note("stop, the handlers have returned: {}", returned());
  stopped_at = this->w.now();
  this->stop.request_cancel();
}

template <bool Rooms>
void random_twin<Rooms>::leave(random_writers<Rooms>& page) {
  page.left = page.client->ended = page.client->reset = true;
}

// Of eight runs three are stopped at some time and two in the tail, one client leaves a stream, and
// one connection breaks.
template <bool Rooms>
void random_twin<Rooms>::disturb(sim::trial& bench, cells& seen) {
  sim::rng& dice = bench.dice();
  const auto within = [&](std::uint64_t most) {
    return microseconds(static_cast<std::int64_t>(dice.below(most)));
  };
  const std::uint64_t event = dice.below(8);
  if (event <= 2) {
    this->ex.spawn(
        after(this->ex, within(100'000), [this, &bench, &seen] { stop_it(bench, seen); }));
  } else if (event <= 4) {
    bench.must(
        this->until([&] { return returned() || answered() || this->st.closed; }, seconds(5000)),
        "the handlers return");
    stop_it(bench, seen);
  } else if (event == 5) {
    auto& page = this->h.pages[dice.below(this->h.pages.size())];
    this->ex.spawn(after(this->ex, within(50'000), [this, &page, &seen] {
      if (page.client->ended)
        return;
      ++seen.left;
      leave(page);
      this->peer->c.reset(page.client->id, http2::error_code::cancel);
      this->st.wake();
    }));
  } else if (event == 6) {
    this->ex.spawn(after(this->ex, within(50'000), [this, &seen] {
      if (answered())
        return;
      ++seen.broken;
      for (auto& page : this->h.pages)
        leave(page);
      this->pump_stop.request_cancel();
      this->client->close();
    }));
  }
}

// What a run came to, when all of it is over.
template <bool Rooms>
void judge_all(sim::trial& bench, random_twin<Rooms>& f, bool refused, cells& count) {
  bench.must(f.resp_pool.in_use() == 0, "{} buffers stay out; {} tasks live, {} were cut",
             f.resp_pool.in_use(), f.ex.stats().live_tasks, f.sstats.stop_timeouts);
  bench.must(f.layer.waits_while_owed == 0 && f.layer.ends_while_owed == 0,
             "the server waits for its client, or ends, and owes the layer below a write");
  std::uint64_t cut = f.sstats.stop_timeouts;
  bench.must(cut == 0 || f.first_cut - f.stopped_at >= f.scfg.write_timeout,
             "a response is reset {} after the stop", f.first_cut - f.stopped_at);
  count.promised +=
      static_cast<int>(std::ranges::count(f.layer.writes, io::more, &layer_log::one_write::level));
  count.several += f.h.pages.size() > 1;
  count.halved += f.holds && f.layer.halves;
  count.refused += refused;
  for (const auto& page : f.h.pages) {
    if (page.left)
      continue;
    if (page.began)
      judge(page, cut);
    else
      bench.must(page.client->reset && page.client->code == http2::error_code::refused_stream,
                 "refused, to ask again");
  }
}

// For the story of a seed that breaks a rule.
template <bool Rooms>
void note_what_came(sim::trial& bench, const random_writers<Rooms>& page) {
  const peer_stream& client = *page.client;
  bench.note("the client has {} of {} bytes in {} frames, status {}, heads {}, ended {}, reset {} "
             "(code {}), trailers {}",
             client.got.size(), page.total(), client.frames, client.status, client.heads,
             client.ended, client.reset, static_cast<std::uint32_t>(client.code), client.trailers);
}

template <bool Rooms>
void a_connection(sim::trial& bench, std::reference_wrapper<cells> seen) {
  random_twin<Rooms> f;
  f.ask(bench, seen);
  const bool may_refuse = f.holds && f.layer.refuses_at >= 0;
  f.disturb(bench, seen);
  const auto refused = [&] { return may_refuse && f.layer.refuses_at < 0; };
  const auto unseen = [&](const auto& page) { return !page.began && f.stop.requested(); };
  const auto over = [&] {
    if (f.first_cut == instant{} && f.sstats.stop_timeouts != 0)
      f.first_cut = f.w.now();
    if (refused() && f.st.closed)
      for (auto& page : f.h.pages)
        f.leave(page);
    return std::ranges::all_of(f.h.pages, [&](const auto& page) {
      return page.client->ended && (page.returned || page.left || unseen(page));
    });
  };
  const bool ended = f.until(over, seconds(5000));
  for (const auto& page : f.h.pages)
    note_what_came(bench, page);
  bench.must(ended, "the streams end, and their handlers");
  const auto gone = [&] {
    return std::ranges::all_of(
        f.h.pages, [](const auto& page) { return !page.left || page.returned || !page.began; });
  };
  f.pass(milliseconds(50)); // its request may still be on the way
  // Such a handler has less to do than write_timeout, so it waited for nobody.
  bench.must(f.until(gone, seconds(99)), "a handler ends when its client has gone");
  f.pass(refused() ? f.scfg.linger + seconds(1) : milliseconds(50)); // it lingers with its slots
  judge_all(bench, f, refused(), seen.get());
}

void check_cells(const cells& seen) {
  CHECK(seen.stop_in_tail > 20);
  CHECK(seen.stop_while_writing > 20);
  CHECK(seen.heads > 20);
  CHECK(seen.left > 20);
  CHECK(seen.broken > 20);
  CHECK(seen.flush_behind_cut > 20);
  CHECK(seen.two_flush > 20);
  CHECK(seen.tail_below > 20);
  CHECK(seen.settled > 20);
  CHECK(seen.cut > 20);
  CHECK(seen.several > 20);
  CHECK(seen.bodies > 20);
  CHECK(seen.trailed > 20);
  CHECK(seen.declared > 20);
  CHECK(seen.halved > 20);
  CHECK(seen.refused > 20);
  CHECK(seen.whole > 20);
  CHECK(seen.waited > 20);
  CHECK(seen.promised > 20);
}

} // namespace

TEST_CASE("rooms: random writers over random lines, with a stop at any time") {
  cells seen;
  CHECK(sim::search(1500, a_connection<true>, std::ref(seen)));
  check_cells(seen);
}

TEST_CASE("h2 streaming: random writers of text over random lines, with a stop at any time") {
  cells seen;
  CHECK(sim::search(1500, a_connection<false>, std::ref(seen)));
  check_cells(seen);
}
