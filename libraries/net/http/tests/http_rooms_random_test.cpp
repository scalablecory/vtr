// Random streamed answers over a random HTTP/1.1 connection, with rooms (vtr/http/room.hpp,
// decision 0294) and with text alone: one to three pipelined requests, each answered by one to
// three writers (without rooms one: a text stream is one task's) with slices and text of any size
// and level, flushes and pauses, and a status that is set when the first has a room. HEAD,
// HTTP/1.0, trailers, a declared length, `Expect`, a request body read before, after or never;
// answers of a plain handler between them, which may be held; a handler that returns, calls
// finish(), throws or calls abort(). Buffers of 1, 4 and 16 KiB and a pool of one to six of them; a
// stream that holds what has more behind it, takes a part, or cuts. A stop at any time, a client
// that leaves or takes nothing more, one refused coroutine frame. Fewer runs over the native TCP
// stack and over TLS. What must hold:
//   - every answer that was begun arrives whole, and in its order, unless one of the reasons below
//     is there; what arrives instead is then an error page or an answer that the client can tell
//     is cut, and what came of it is the beginning of what each writer wrote;
//   - no answer has another status than its handler's, but for an error page;
//   - what was written arrives while its handler waits, whatever its level (text: what was written
//     or flushed without io::more);
//   - with rooms, an answer that misses for a refused frame or a body that failed is one that says
//     so or has a head, never nothing; but for a frame of the connection itself, which ends it
//     (server_stats::frame_refusals);
//   - finish() is true when the client has the whole answer, and false for one of the reasons;
//   - handler and connection end, and all buffers go back.
// The reasons: the handler threw, gave up, or heard of the stop from its body's read and then said
// nothing; a refused frame, from the first request's arrival on; a body that doesn't come, or later
// than body_timeout; a pool with fewer buffers than `enough()`; a write_timeout after the stop; a
// client that left or takes nothing.
// Left out: who is told what (http_rooms_ends_test.cpp), the bytes' framing in detail
// (http_rooms_test.cpp), reads into slices, and what a client has when a frame of the connection
// itself is refused (http_failure_test.cpp).
#include "rooms_below.hpp"
#include "rooms_twin.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/testing/testing.hpp>

namespace {

// How often the runs came to each case that a promise is about.
struct cells {
  int stop_while_writing = 0, stop_in_tail = 0, left = 0, stalled = 0;
  int whole = 0, cut = 0, error_page = 0, absent = 0;
  int heads = 0, old_version = 0, trailed = 0, declared = 0, with_length = 0, plain = 0;
  int body_first = 0, body_after = 0, body_never = 0, expected = 0, continued = 0;
  int threw = 0, gave_up = 0, finished = 0;
  int settled = 0;            // looks at what the client has
  int two_flush = 0;          // a flush while another writer's waited
  int waited = 0;             // for a room
  int refused = 0;            // runs with a refused frame
  int refused_page = 0;       // answers that say so, or were cut, for it
  int refused_outside = 0;    // runs in which it was the connection's own
  int chosen = 0;             // whole answers with a status of the handler's choice
  int flipped = 0;            // whole answers whose status changed between the writes
  int no_body = 0;            // answers to a request whose body failed
  int refused_whole = 0;      // whole answers in them
  std::array<int, 7> pools{}; // whole answers with a pool of so many buffers
};

enum class act_kind : std::uint8_t { slice, text, flush, pause, look };
struct act {
  act_kind kind{};
  std::size_t size = 0;
  io::write_level level = io::more;
  bool new_room = false;
  bool flips = false; // a slice written while the status is one without content, for that moment
  duration time{};
};
enum class ending : std::uint8_t { returns, finishes, throws, gives_up };
enum class reading : std::uint8_t { none, first, after, never };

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
  for (const char c : got)
    if (alphabets[writer].contains(c))
      found.push_back(c);
  return found;
}

struct world_of; // what a page asks its run

struct page {
  // Drawn before the run.
  std::vector<std::vector<act>> writers; // none: the plain handler's
  ending ends = ending::returns;
  reading reads = reading::none;
  std::size_t body = 0;
  bool head = false, old = false, trailer = false, declares = false, expects = false;
  bool comes = true; // the request's body
  std::uint16_t status = 200;
  // What came of it.
  std::array<std::size_t, 3> written{}, due{}; // begun, and promised to arrive
  bool began = false, over = false;
  bool silent = false;        // heard of the stop from its body, and said no word after it
  std::optional<bool> said{}; // finish()'s answer
  int flushing = 0;

  bool plain() const { return writers.empty(); }
  std::size_t planned() const {
    std::size_t bytes = 0;
    for (const auto& each : writers)
      for (const act& one : each)
        bytes += one.size;
    return bytes;
  }
  std::size_t total() const { return written[0] + written[1] + written[2]; }
};

// What a run has in common; the handler's pages and its client look here.
struct world_of {
  exec::executor* ex = nullptr;
  sim::trial* bench = nullptr;
  cells* seen = nullptr;
  std::vector<page> pages;
  std::size_t all_written = 0;
  std::uint32_t takes = 1;
  duration latency{}, settles{};
  std::function<void()> begins;                    // the first handler
  std::function<answer_bytes(std::size_t)> answer; // to the n-th request, as the client has it
  std::function<bool()> excused;                   // an answer may miss now
};

template <bool Rooms>
struct random_handler {
  world_of* of = nullptr;

  task<void> writer(page& me, std::size_t nth, auto& out) {
    [[maybe_unused]] http::room buf;
    for (const act& next : me.writers[nth]) {
      const auto wrote = [&] { // (rooms: whatever its level)
        if (Rooms || next.level != io::more)
          me.due[nth] = me.written[nth];
      };
      switch (next.kind) {
      case act_kind::slice:
        if constexpr (Rooms) {
          if (next.new_room)
            buf = {};
          for (std::size_t left = next.size; left != 0;) {
            if (!buf || buf.size() == 0) {
              buf = {};
              const instant before = of->ex->now();
              buf = co_await out.send_room();
              of->seen->waited += of->ex->now() != before;
            }
            if (!buf)
              co_return;
            const std::size_t size = std::min<std::size_t>(left, buf.size());
            http::slice piece = buf.slice(0, size);
            std::memcpy(piece.bytes().data(), words(nth, me.written[nth], size).data(), size);
            buf.consume(size);
            me.written[nth] += size;
            of->all_written += size;
            left -= size;
            if (next.flips)
              out.status = size % 2 == 0 ? 204 : 304;
            const bool taken = out.write(std::move(piece), left == 0 ? next.level : io::more);
            out.status = me.status; // (chosen only now, with the first room in hand)
            if (!taken)
              co_return;
          }
          wrote();
        }
        break;
      case act_kind::text: {
        const std::string piece = words(nth, me.written[nth], next.size);
        me.written[nth] += next.size;
        of->all_written += next.size;
        out.status = me.status;
        const bool taken = co_await out.write(piece, next.level);
        if (!taken)
          co_return;
        wrote();
        break;
      }
      case act_kind::flush: {
        of->seen->two_flush += me.flushing != 0;
        const std::size_t before = me.written[nth];
        ++me.flushing;
        out.status = me.status;
        const bool flushed = co_await out.flush();
        --me.flushing;
        if (!flushed)
          co_return;
        me.due[nth] = before;
        break;
      }
      case act_kind::pause:
        (void)co_await of->ex->sleep_for(next.time);
        break;
      case act_kind::look: { // long enough for all that was written when it begins
        const std::size_t want = me.due[nth];
        const std::size_t ahead = of->all_written + 2000 * of->pages.size();
        const auto turns = static_cast<std::int64_t>(ahead / of->takes + 4);
        (void)co_await of->ex->sleep_for(of->settles +
                                         (of->latency + microseconds(100)) * (12 * turns));
        if (me.head || of->excused() || (out.stop().requested()))
          break;
        ++of->seen->settled;
        const auto index = static_cast<std::size_t>(&me - of->pages.data());
        const std::size_t has = of_writer(of->answer(index).got, nth).size();
        of->bench->must(has >= want, "writer {} of page {} wrote {} bytes, and the client has {}",
                        nth, index, want, has);
        break;
      }
      }
    }
  }
  // Whether the stop ended it.
  static task<bool> read_all(auto& in) {
    for (;;) {
      const auto piece = co_await in.read();
      if (!piece || piece->empty())
        co_return !piece && piece.error() == io::error::canceled;
    }
  }
  task<void> all(page& me, auto& in, auto& out) {
    struct end {
      page& me;
      ~end() { me.over = true; }
    } const at_end{me};
    me.over = false;
    if (me.declares)
      out.content_length = me.planned();
    if (me.reads == reading::first)
      me.silent = co_await read_all(in);
    const std::size_t before = me.total();
    if (me.writers.size() == 1)
      co_await writer(me, 0, out);
    else if (me.writers.size() == 2)
      co_await when_all(writer(me, 0, out), writer(me, 1, out));
    else
      co_await when_all(writer(me, 0, out), writer(me, 1, out), writer(me, 2, out));
    out.status = me.status;
    if (me.trailer)
      (void)out.add_trailer("x-after", "all");
    if (me.reads == reading::after)
      me.silent = co_await read_all(in);
    else
      me.silent = me.silent && me.total() == before;
    me.silent = me.silent && me.ends == ending::returns;
    if (me.ends == ending::finishes)
      me.said = co_await out.finish();
    else if (me.ends == ending::gives_up)
      out.abort();
    else if (me.ends == ending::throws)
      throw std::runtime_error("the page's own");
  }
  page& begin(const http::request_head& head) {
    page& me = of->pages[static_cast<std::size_t>(head.target[1] - '0')];
    me.began = me.over = true; // over again from its first line on, when its frame is there
    if (of->begins)
      std::exchange(of->begins, {})();
    return me;
  }
  bool streams(const http::request_head& head) const noexcept {
    return !of->pages[static_cast<std::size_t>(head.target[1] - '0')].plain();
  }
  task<void> operator()(const http::request& rq, http::response& rs) {
    page& me = of->pages[static_cast<std::size_t>(rq.target()[1] - '0')];
    me.began = me.over = true;
    (void)rs.write("plain");
    co_return;
  }
};
// The handlers: with rooms or text, each as a mixed one and, without the plain pages, as one that
// only streams.
template <bool Rooms, bool Mixed>
struct random_site;
template <>
struct random_site<true, false> {
  random_handler<true> own;
  task<void> stream(const http::request_head& head, auto& in, http::room_stream auto& out) {
    return own.all(own.begin(head), in, out);
  }
};
template <>
struct random_site<false, false> {
  random_handler<false> own;
  task<void> stream(const http::request_head& head, auto& in, auto& out) {
    return own.all(own.begin(head), in, out);
  }
};
template <bool Rooms>
struct random_site<Rooms, true> : random_site<Rooms, false> {
  bool streams(const http::request_head& head) const noexcept { return this->own.streams(head); }
  task<void> operator()(const http::request& rq, http::response& rs) { return this->own(rq, rs); }
};

act random_act(sim::rng& dice, std::size_t largest, bool rooms) {
  act made;
  const std::uint64_t kind = dice.below(10);
  if (kind == 6 || kind == 7) {
    made.kind = kind == 6 ? act_kind::flush : act_kind::look;
    return made;
  }
  if (kind > 7) {
    made.kind = act_kind::pause;
    made.time =
        microseconds(static_cast<std::int64_t>(dice.below(dice.below(2) == 0 ? 1000 : 30'000)));
    return made;
  }
  made.kind = rooms && kind < 4 ? act_kind::slice : act_kind::text;
  made.new_room = dice.below(2) == 0;
  made.flips = dice.below(4) == 0;
  made.size = 1 + static_cast<std::size_t>(dice.below(largest));
  if (const std::uint64_t level = dice.below(6); level < 2)
    made.level = level == 0 ? io::write : io::flush;
  return made;
}

page random_page(sim::rng& dice, std::size_t largest, std::size_t body, bool rooms, bool mixed,
                 bool last) {
  page made;
  if (mixed && dice.below(3) == 0)
    return made;
  made.head = dice.below(6) == 0;
  made.old = last && dice.below(5) == 0;
  made.trailer = dice.below(4) == 0;
  made.declares = dice.below(4) == 0;
  made.status = dice.below(3) == 0 ? 404 : 200;
  if (const std::uint64_t how = dice.below(12); how < 3)
    made.ends = how == 0 ? ending::throws : how == 1 ? ending::gives_up : ending::finishes;
  if (!made.head && dice.below(2) == 0) {
    made.body = 1 + static_cast<std::size_t>(dice.below(body));
    made.reads = dice.below(3) == 0 ? reading::first : static_cast<reading>(1 + dice.below(3));
    made.expects = last && !made.old && dice.below(4) != 0;
    made.comes = !last || dice.below(5) != 0;
  }
  made.writers.resize(rooms ? 1 + dice.below(3) : 1); // text of several tasks is for rooms alone
  for (auto& each : made.writers)
    for (std::uint64_t n = 1 + dice.below(8); n != 0; --n) {
      each.push_back(random_act(dice, largest, rooms));
      if (each.back().kind == act_kind::flush && dice.below(2) == 0)
        each.push_back({.kind = act_kind::look}); // nothing behind it helps the flush
    }
  return made;
}

template <bool Rooms, bool Mixed, std::size_t Size, class Below>
struct random_run {
  using twin =
      typename over_http1_of<Size, 1, false, Below>::template twin<random_site<Rooms, Mixed>>;
  sim::trial& bench;
  cells& seen;
  sim::rng& dice;
  world_of common; // before the twin, whose tasks use it until they end
  std::uint32_t buffers = 0;
  bool left = false, stalled = false;
  instant stopped_at = instant::max(), ended_at = instant::max();
  std::uint64_t refuse_at = 0;
  bool arrives = false; // counted from the first request's arrival, not its handler's start
  std::optional<refused_frames::refuse_nth> refusal;
  std::optional<twin> site;
  typename twin::answer_type* client = nullptr;

  random_run(sim::trial& t, cells& c) : bench(t), seen(c), dice(t.dice()) {}
  random_run(const random_run&) = delete;
  ~random_run() { refusal.reset(); } // (the world's end takes frames)

  // The buffers with which no answer fails for want of one: a room for each writer, the text's or
  // the head's, and a held answer.
  std::uint32_t enough() const {
    std::size_t writers = 1;
    bool plain = false;
    for (const page& each : common.pages) {
      writers = std::max(writers, each.writers.size());
      plain = plain || each.plain();
    }
    return static_cast<std::uint32_t>(writers) + (Rooms ? 1 : 2) + plain;
  }
  // Whether the request's body may fail.
  bool no_body(const page& of) const {
    return of.body != 0 && (!of.comes || site->cfg.body_timeout < seconds(5000));
  }
  bool excused() const {
    return left || stalled || (refusal && refusal->refused() != 0) || buffers < enough();
  }

  std::string request_head(std::size_t nth) const {
    const page& of = common.pages[nth];
    std::string text = std::string(of.head        ? "HEAD"
                                   : of.body != 0 ? "POST"
                                                  : "GET") +
                       " /" + std::to_string(nth) + (of.old ? " HTTP/1.0" : " HTTP/1.1") +
                       "\r\nHost: a\r\n";
    if (of.body != 0)
      text += "Content-Length: " + std::to_string(of.body) + "\r\n";
    if (of.expects)
      text += "Expect: 100-continue\r\n";
    return text + "\r\n";
  }
  // The n-th answer, when those before it came whole.
  answer_bytes answer(std::size_t nth) const {
    std::string raw = client->raw;
    for (std::size_t i = 0;; ++i) {
      answer_bytes one;
      one.raw = std::move(raw);
      one.head = common.pages[i].head;
      one.closed = client->closed;
      one.broken = client->broken;
      one.look();
      if (i == nth)
        return one;
      if (!one.ended || one.reset)
        return {};
      raw = one.behind;
    }
  }

  void draw();
  task<void> asks();
  static task<void> after(random_run& run, duration time, void (random_run::*then)()) {
    (void)co_await run.site->ex.sleep_for(time);
    (run.*then)();
  }
  bool finished() const {
    for (const page& each : common.pages)
      if (!each.over)
        return false;
    return true;
  }
  bool answered() const { return answer(common.pages.size() - 1).ended; }
  void stop() {
    if (answered() || site->connections() == 0)
      return;
    (finished() ? seen.stop_in_tail : seen.stop_while_writing) += 1;
    bench.note("stop, the handlers have ended: {}", finished());
    stopped_at = site->now();
    site->stop();
  }
  void leave() {
    if (answered() || site->connections() == 0)
      return;
    ++seen.left;
    left = true;
    site->hangs_up();
  }
  void stall() {
    if (answered() || site->connections() == 0)
      return;
    ++seen.stalled;
    stalled = true;
    site->stops_reading();
  }
  bool ends_in(duration limit) {
    return site->until(
        [&] {
          if (site->connections() == 0 && ended_at == instant::max())
            ended_at = site->now();
          // What the server sent last may still be on its way.
          return (ended_at != instant::max() && (client->closed || left || stalled)) ||
                 (answered() && finished());
        },
        limit);
  }
  void disturb();
  void note_what_came();
  void judge(std::size_t nth, bool& open);
  void go();
};

template <bool Rooms, bool Mixed, std::size_t Size, class Below>
void random_run<Rooms, Mixed, Size, Below>::draw() {
  constexpr std::array<std::uint32_t, 4> takes{50, 1000, 3000, 65535};
  constexpr std::array<int, 3> latencies{50, 1000, 10'000}; // microseconds
  common.takes = takes[dice.below(takes.size())];
  common.latency = microseconds(latencies[dice.below(latencies.size())]);
  common.settles = Below::settles;
  site.emplace(ends::options{.takes = common.takes, .latency = common.latency});
  // A handler that looks may read its body long after.
  const bool short_wait = dice.below(8) == 0;
  site->cfg.body_timeout =
      short_wait ? milliseconds(1 + static_cast<std::int64_t>(dice.below(200))) : seconds(5000);
  site->pipe.holds_more = dice.below(2) == 0;
  site->pipe.partial_write = dice.below(4) == 0 ? 0.3 : 0.0;
  site->pipe.max_chunk = dice.below(4) == 0 ? 700 : 0;
  buffers = dice.below(2) == 0 ? 6 : 1 + static_cast<std::uint32_t>(dice.below(6));
  const std::size_t largest = std::min<std::size_t>(Size - 1, common.takes < 1000 ? 300 : 20'000);
  const std::size_t count = 1 + dice.below(3);
  const std::size_t body = common.takes < 1000 ? 2000 : Below::most_body;
  for (std::size_t i = 0; i < count; ++i)
    common.pages.push_back(random_page(dice, largest, body, Rooms, Mixed, i + 1 == count));
  if (!common.pages.back().comes && !short_wait)
    site->cfg.body_timeout = seconds(1);
  common.ex = &site->ex;
  common.bench = &bench;
  common.seen = &seen;
  common.answer = [this](std::size_t nth) { return answer(nth); };
  common.excused = [this] { return excused() || client->closed; };
  arrives = dice.below(2) == 0;
  if (dice.below(4) == 0) // (Clang takes fewer frames; the connection's own come first)
    refuse_at = 1 + dice.below(dice.below(2) == 0 ? (arrives ? 3 : 8) : 40);
  if (std::same_as<Below, secure_below>) // whose client takes frames too, and whose stream ends by
    refuse_at = 0;                       // one: http_rooms_short_test.cpp refuses each in turn
  refused_frames::set_refusal = nullptr; // a run that broke a rule stays as it is, with its own
  common.begins = [this] {
    if (refuse_at != 0 && !arrives)
      refusal.emplace(refuse_at);
  };
  site->h.own.of = &common;
  bench.note("{} pages, takes {}, latency {}, buffers {}, holds {}, partly {}, cut {}, refuses {}",
             count, common.takes, common.latency, buffers, site->pipe.holds_more,
             site->pipe.partial_write != 0, site->pipe.max_chunk != 0, refuse_at);
  for (const page& each : common.pages)
    bench.note("{} writers, {} bytes, head {}, old {}, trailer {}, length {}, body {} read {}, "
               "expects {}, ends {}",
               each.writers.size(), each.planned(), each.head, each.old, each.trailer,
               each.declares, each.body, static_cast<int>(each.reads), each.expects,
               static_cast<int>(each.ends));
}

// The client's requests, each behind the other; no frame is taken once the first is on its way. A
// body whose head said `Expect` waits for its answer, at most a second.
template <bool Rooms, bool Mixed, std::size_t Size, class Below>
task<void> random_run<Rooms, Mixed, Size, Below>::asks() {
  (void)co_await site->ex.sleep_for(microseconds(1)); // behind disturb(), which takes a frame
  for (std::size_t nth = 0; nth < common.pages.size(); ++nth) {
    const page& of = common.pages[nth];
    std::string text = request_head(nth);
    for (int part = 0; part < 2; ++part) {
      for (std::size_t at = 0; at < text.size();) {
        lease piece = site->client_pool.try_acquire();
        const std::size_t size = std::min<std::size_t>(text.size() - at, piece.tailroom());
        std::memcpy(piece.append(static_cast<std::uint32_t>(size)).data(), text.data() + at, size);
        while (!piece.empty() && piece.size() != 0) {
          auto went = co_await client->client.write(std::move(piece));
          if (!went.status)
            co_return;
          piece = std::move(went.buffer);
          if (*went.status >= piece.size())
            break;
          piece.trim_front(static_cast<std::uint32_t>(*went.status));
        }
        at += size;
      }
      if (nth == 0 && part == 0 && arrives && refuse_at != 0)
        refusal.emplace(refuse_at); // (the server hears of these bytes `latency` later)
      if (part == 0 && of.body == 0)
        break;
      text = std::string(of.comes ? of.body : of.body / 2, '#');
      for (int i = 0; part == 0 && of.expects && i < 1000; ++i) {
        const answer_bytes now = answer(nth);
        if (now.continues != 0 || now.ended)
          break;
        (void)co_await site->ex.sleep_for(milliseconds(1));
      }
    }
  }
}

// Of eight runs two are stopped at some time and one in the tail, one client leaves, and one takes
// nothing more.
template <bool Rooms, bool Mixed, std::size_t Size, class Below>
void random_run<Rooms, Mixed, Size, Below>::disturb() {
  const auto within = [&](std::uint64_t most) {
    return microseconds(static_cast<std::int64_t>(dice.below(most)));
  };
  const std::uint64_t event = dice.below(8);
  if (event <= 1)
    site->ex.spawn(after(*this, within(100'000), &random_run::stop));
  else if (event == 2) {
    bench.must(site->until([&] { return finished() || site->connections() == 0; }, seconds(5000)),
               "the handlers end");
    stop();
  } else if (event == 3)
    site->ex.spawn(after(*this, within(50'000), &random_run::leave));
  else if (event == 4)
    site->ex.spawn(after(*this, within(50'000), &random_run::stall));
}

// For the story of a seed that breaks a rule: each answer that the client has, and the end of its
// bytes as they came, a line's end as '|'.
template <bool Rooms, bool Mixed, std::size_t Size, class Below>
void random_run<Rooms, Mixed, Size, Below>::note_what_came() {
  std::string last =
      client->raw.substr(client->raw.size() - std::min<std::size_t>(client->raw.size(), 160));
  std::ranges::replace(last, '\n', '|');
  std::erase_if(last, [](char c) { return c < ' ' || c > '~'; });
  bench.note("the client has {} bytes, closed {}, reset {}, and they end: {}", client->raw.size(),
             client->closed, client->broken, last);
  for (std::size_t nth = 0; nth < common.pages.size(); ++nth) {
    const answer_bytes got = answer(nth);
    bench.note("answer {}: status {}, {} of {} bytes, ended {}, cut {}, {} times 100 Continue", nth,
               got.status, got.got.size(), common.pages[nth].planned(), got.ended, got.reset,
               got.continues);
  }
}

// The n-th answer. `open`: the connection had no reason to end before it.
template <bool Rooms, bool Mixed, std::size_t Size, class Below>
void random_run<Rooms, Mixed, Size, Below>::judge(std::size_t nth, bool& open) {
  const page& of = common.pages[nth];
  const answer_bytes got = answer(nth);
  const bool late =
      stopped_at != instant::max() && // (a client can see the end before the server's)
      std::min(ended_at, site->now()) - stopped_at >= site->cfg.write_timeout;
  const bool gives_up = of.ends == ending::throws || of.ends == ending::gives_up;
  const bool refused = refusal && refusal->refused() != 0;
  const bool outside = site->stats.frame_refusals != 0;
  const bool gone = left || stalled || late;
  const bool free = excused() || late || of.silent || no_body(of);
  // What is refused inside of an answer with rooms is said, or cuts a head's answer.
  const bool says = Rooms && of.began && !outside && !gone && !of.silent &&
                    of.ends != ending::gives_up && (refused || no_body(of)) &&
                    stopped_at == instant::max();
  bench.must(got.status == 0 || got.status == of.status || got.status == 408 || got.status >= 500,
             "page {}: status {}, and its handler said {}", nth, got.status, of.status);
  if (of.said && !gone && !outside)
    bench.must(*of.said ? got.status == of.status && got.ended && !got.reset : free || gives_up,
               "page {}: finish() said {}, status {}, reset {}", nth, *of.said, got.status,
               got.reset);
  if (got.raw.empty() && (!open || !of.began)) { // (a request that the stop found unread)
    bench.must(!open || free || stopped_at != instant::max(), "page {} has no answer", nth);
    bench.must(!open || !says, "page {} got no byte of an answer", nth);
    open = false;
    ++seen.absent;
    return;
  }
  seen.threw += of.ends == ending::throws;
  seen.gave_up += of.ends == ending::gives_up;
  bench.must(got.continues <= (of.expects && of.reads != reading::never ? 1 : 0),
             "{} times 100 Continue", got.continues);
  for (std::size_t i = 0; i < of.writers.size() && got.status == of.status; ++i) {
    const std::string part = of_writer(got.got, i);
    bench.must(part == words(i, 0, part.size()), "writer {} of page {}: bytes in order", i, nth);
  }
  if (got.ended && !got.reset && got.status == of.status) {
    if (of.plain()) {
      bench.must(got.got == "plain", "the plain answer");
      ++seen.plain;
      return;
    }
    // A handler that gives up when all its bytes have gone has a whole answer before that.
    bench.must(!gives_up || of.head || of.declares, "page {} was given up and looks whole", nth);
    bench.must(of.head ? got.got.empty() : got.got.size() == of.planned(),
               "page {}: {} bytes of {}", nth, got.got.size(), of.planned());
    bench.must(of.head || got.length.empty() || got.length == std::to_string(of.planned()),
               "length {}", got.length);
    bench.must(of.head || !of.declares || !got.length.empty(), "the declared length is said");
    const bool chunked = !of.head && !of.old && got.length.empty();
    bench.must(got.trailers == (chunked && of.trailer ? "x-after: all\n" : ""), "trailers {}",
               got.trailers);
    bench.must(!Rooms || !of.trailer || of.declares || of.head || of.old || chunked,
               "the trailers have no place");
    ++seen.whole;
    ++seen.pools[buffers];
    seen.chosen += of.status != 200;
    seen.heads += of.head;
    seen.old_version += of.old;
    seen.trailed += !got.trailers.empty();
    seen.declared += of.declares;
    seen.with_length += !of.declares && !got.length.empty();
    seen.body_first += of.reads == reading::first;
    seen.body_after += of.reads == reading::after;
    seen.body_never += of.reads == reading::never;
    seen.expected += of.expects;
    seen.continued += got.continues;
    seen.finished += of.ends == ending::finishes;
    seen.refused_whole += refused;
    for (const auto& each : of.writers)
      for (const act& one : each)
        if (one.flips && one.kind == act_kind::slice) {
          ++seen.flipped;
          break;
        }
    if (gives_up || (of.expects && of.reads == reading::never) || no_body(of))
      open = false; // (a whole answer, and then the connection ends)
    return;
  }
  open = false;
  bench.must(free || gives_up, "page {} is not whole: status {}, {} of {} bytes, broken {}", nth,
             got.status, got.got.size(), of.planned(), got.broken);
  bench.must(!says || got.status != 0, "page {} is cut before its head", nth);
  seen.refused_page += refused && !outside && got.status != 0;
  seen.no_body += no_body(of);
  if (got.ended && !got.reset) {
    bench.must(got.status == 500 || got.status == 503 || (no_body(of) && got.status == 408),
               "status {}", got.status);
    bench.must(!got.broken || nth + 1 != common.pages.size(), "no reset behind an error page");
    ++seen.error_page;
  } else {
    bench.must(got.got.size() <= of.total(), "no more than was written");
    ++seen.cut;
  }
}

template <bool Rooms, bool Mixed, std::size_t Size, class Below>
void random_run<Rooms, Mixed, Size, Below>::go() {
  draw();
  std::vector<lease> taken;
  for (std::uint32_t i = buffers; i < 8; ++i)
    taken.push_back(site->resp_pool.try_acquire());
  client = &site->send("");
  site->ex.spawn(asks());
  disturb();
  // (Sooner than the hour after which a lost wake is made good.)
  const bool ended = ends_in(seconds(3000));
  note_what_came();
  bench.must(ended, "the answers and their handlers end");
  const bool refused = refusal && refusal->refused() != 0;
  seen.refused += refused;
  seen.refused_outside += refused && site->stats.frame_refusals != 0;
  bool open = true;
  for (std::size_t nth = 0; nth < common.pages.size(); ++nth)
    judge(nth, open);
  // What is left ends with the server: nothing but the client's silence makes it wait.
  site->stop();
  bench.must(site->until([&] { return site->connections() == 0; },
                         site->cfg.write_timeout + site->cfg.linger + seconds(2)),
             "the connection ends");
  for (const page& each : common.pages)
    bench.must(each.over || !each.began, "a handler ends");
  site->hangs_up();
  bench.must(site->until([&] { return site->held() == taken.size(); }, seconds(1)),
             "{} buffers stay out", site->held() - taken.size());
}

template <bool Rooms, bool Mixed, std::size_t Size, class Below = simulated_below>
void one_run(sim::trial& bench, std::reference_wrapper<cells> seen) {
  random_run<Rooms, Mixed, Size, Below> run(bench, seen);
  run.go();
}
template <bool Rooms>
void a_connection(sim::trial& bench, std::reference_wrapper<cells> seen) {
  const bool mixed = bench.dice().below(2) == 0;
  switch (bench.dice().below(3)) {
  case 0:
    return mixed ? one_run<Rooms, true, 1024>(bench, seen)
                 : one_run<Rooms, false, 1024>(bench, seen);
  case 1:
    return mixed ? one_run<Rooms, true, 4096>(bench, seen)
                 : one_run<Rooms, false, 4096>(bench, seen);
  default:
    return mixed ? one_run<Rooms, true, 16384>(bench, seen)
                 : one_run<Rooms, false, 16384>(bench, seen);
  }
}

void check_cells(const cells& seen, bool rooms) {
  CHECK(seen.stop_while_writing > 20);
  CHECK(seen.stop_in_tail > 20);
  CHECK(seen.left > 20);
  CHECK(seen.stalled > 20);
  CHECK(seen.whole > 20);
  CHECK(seen.cut > 20);
  CHECK(seen.error_page > 20);
  CHECK(seen.absent > 20);
  CHECK(seen.chosen > 20);
  CHECK(seen.heads > 20);
  CHECK(seen.old_version > 20);
  CHECK(seen.trailed > 20);
  CHECK(seen.declared > 20);
  CHECK(seen.with_length > 20);
  CHECK(seen.plain > 20);
  CHECK(seen.body_first > 20);
  CHECK(seen.body_after > 20);
  CHECK(seen.body_never > 20);
  CHECK(seen.expected > 20);
  CHECK(seen.continued > 20);
  CHECK(seen.threw > 20);
  CHECK(seen.gave_up > 20);
  CHECK(seen.finished > 20);
  CHECK(seen.settled > 20);
  CHECK(seen.refused > 20);
  CHECK(seen.refused_whole > 20);
  CHECK(seen.refused_page > 20);
#ifndef __clang__ // (which takes none of these once a request has come)
  CHECK(seen.refused_outside > 20);
#endif
  CHECK(seen.no_body > 20);
  if (rooms) {
    CHECK(seen.flipped > 20);
    CHECK(seen.two_flush > 20);
    CHECK(seen.waited > 20);
  }
  for (std::size_t i = 1; i < seen.pools.size(); ++i)
    CHECK(seen.pools[i] > (i == 1 ? 0 : 20));
}
// Of fewer runs, what the stream below has a part in.
void check_few(const cells& seen) {
  CHECK(seen.stop_while_writing > 5);
  CHECK(seen.left > 5);
  CHECK(seen.stalled > 5);
  CHECK(seen.whole > 20);
  CHECK(seen.chosen > 5);
  CHECK(seen.cut > 5);
  CHECK(seen.error_page > 5);
  CHECK(seen.plain > 20);
  CHECK(seen.settled > 20);
  CHECK(seen.waited > 5);
  CHECK(seen.pools[2] > 0);
}

} // namespace

TEST_CASE("http rooms: random writers on random connections, with a stop, a refusal, a client that "
          "leaves") {
  cells seen;
  CHECK(sim::search(1500, a_connection<true>, std::ref(seen)));
  check_cells(seen, true);
}

TEST_CASE("http streaming: random writers of text on random connections, with a stop, a refusal, a "
          "client that leaves") {
  cells seen;
  CHECK(sim::search(1500, a_connection<false>, std::ref(seen)));
  check_cells(seen, false);
}

TEST_CASE("http rooms: random writers over the native TCP stack") {
  cells seen;
  CHECK(sim::search(200, one_run<true, true, 4096, native_below>, std::ref(seen)));
  check_few(seen);
  CHECK(seen.refused > 20);
}

TEST_CASE("http rooms: random writers over TLS") {
  cells seen;
  CHECK(sim::search(200, one_run<true, true, 4096, secure_below>, std::ref(seen)));
  check_few(seen);
}
