// A response held back by flow control (server_config::window_timeout; RFC 9113 5.2, 6.9):
// a client that never reopens a stream's window has that stream reset (RST_STREAM CANCEL)
// once the response has waited window_timeout with no DATA sent, its buffers given back,
// the connection's other streams going on; a client that reopens the window before each
// deadline gets a response of any length; unset, nothing is reset. A buffered and a
// streaming handler, over simulated streams with a virtual clock, the client driven by hand
// (raw_peer) so that its windows are the test's.
#include "adapter_fixture.hpp"
#include <deque>
#include <string>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// /big answers 10000 bytes, /empty a 204 (no DATA); any other path "ok".
struct buffered_h {
  void operator()(const http::request& rq, http::response& rs) {
    if (rq.path() == "/empty") {
      rs.status = 204;
      return;
    }
    if (rq.path() == "/big" || rq.path() == "/huge") { // /huge: past the connection's window
      const std::string body(rq.path() == "/big" ? 10000 : 100000, 'b');
      (void)rs.write(body);
      return;
    }
    (void)rs.write("ok");
  }
};

// Writes 200000 bytes in writes of 1000, stopping at the first refused, then lingers
// `linger` on `ex` before it returns; `refused` counts those, `ended` the calls that
// returned.
struct streaming_h {
  exec::executor* ex = nullptr;
  duration linger{};
  int refused = 0, ended = 0;
  vtr::task<void> stream(const http::request_head&, auto&, auto& out) {
    const std::string piece(1000, 's');
    for (int i = 0; i < 200; ++i) {
      const bool wrote = co_await out.write(piece);
      if (!wrote) {
        ++refused;
        break;
      }
    }
    if (linger != duration{})
      (void)co_await ex->sleep_for(linger);
    ++ended;
  }
};

// What the raw client saw of one stream.
struct seen {
  std::uint32_t id = 0;
  std::uint16_t status = 0;
  std::size_t got = 0, unconsumed = 0; // DATA received; not yet returned to the windows
  bool ended = false, reset = false;
  http2::error_code code{};
  instant at{}; // when it ended or was reset
};

// The raw client: its streams, and the cancel that makes it write what the test queued.
struct client_state {
  raw_peer* peer = nullptr;
  std::deque<seen> streams;
  io::cancel_source* poke = nullptr;
  bool hold_connection = false; // received DATA is not returned to the connection's window
  std::vector<http2::frame_header> frames; // every frame received, in order
  bool closed = false;
  void wake() {
    if (poke != nullptr)
      poke->request_cancel();
  }
};

seen& get(client_state& st, std::string_view path) {
  raw_peer& p = *st.peer;
  const http::field pseudo[] = {
      {":method", "GET"}, {":scheme", "http"}, {":path", path}, {":authority", "h"}};
  std::uint32_t id = 0;
  auto w = p.c.write_request({pseudo, {}, {}}, true, p.spare(), id);
  CHECK(w.has_value());
  p.used += w.value_or(0);
  seen& s = st.streams.emplace_back();
  s.id = id;
  st.wake();
  return s;
}

// Returns what each stream received to its window (WINDOW_UPDATE), as a reader would.
void reopen(client_state& st) {
  for (seen& s : st.streams) {
    if (s.unconsumed != 0 && !s.ended && !s.reset)
      st.peer->c.consume_stream(s.id, std::exchange(s.unconsumed, 0));
  }
  st.wake();
}

// Records the whole frames received, in order (take_events then takes each whole one).
void note_frames(client_state& st) {
  const raw_peer& peer = *st.peer;
  for (std::size_t at = 0; at + http2::frame_header_size <= peer.have;) {
    const http2::frame_header h = http2::read_frame_header(peer.in.data() + at);
    if (at + http2::frame_header_size + h.length > peer.have)
      break;
    st.frames.push_back(h);
    at += http2::frame_header_size + h.length;
  }
}

void take_events(client_state& st, instant now) {
  note_frames(st);
  raw_peer& p = *st.peer;
  for (;;) {
    const http2::receive_result r = p.c.receive(std::span(p.in.data(), p.have));
    if (r.ev.kind == http2::event_kind::none) {
      p.take(r.consumed);
      return;
    }
    for (seen& s : st.streams) {
      if (s.id != r.ev.stream)
        continue;
      if (r.ev.kind == http2::event_kind::headers)
        s.status = r.ev.status;
      if (r.ev.kind == http2::event_kind::data) {
        s.got += r.ev.data.size();
        s.unconsumed += r.ev.data.size();
        if (!st.hold_connection)
          p.c.consume_connection(r.ev.data.size()); // the connection's window stays open
      }
      if (r.ev.kind == http2::event_kind::reset) {
        s.reset = true;
        s.code = r.ev.code;
        s.at = now;
      }
      if (r.ev.end_stream) {
        s.ended = true;
        s.at = now;
      }
    }
    p.take(r.consumed);
  }
}

// Runs the raw client until `stop`: writes what is queued, reads, records.
template <class F>
task<void> pump(F& f, client_state& st, io::cancel_token stop) {
  raw_peer& p = *st.peer;
  p.used += p.c.write_control(p.spare()); // the preface and SETTINGS
  while (!stop.requested()) {
    if (!co_await flush(p))
      break;
    io::linked_cancel_source poke(stop);
    st.poke = &poke.source();
    const bool more = co_await read_some(p, poke.token());
    st.poke = nullptr;
    if (!more) {
      if (poke.source().requested() && !stop.requested())
        continue;
      break;
    }
    take_events(st, f.w.now());
  }
  st.closed = true;
}

// Asks for /empty every `every`, `times` times: traffic on the connection while a response
// waits.
template <class F>
task<void> asker(F& f, client_state& st, duration every, int times) {
  for (int i = 0; i < times; ++i) {
    (void)co_await f.ex.sleep_for(every);
    (void)get(st, "/empty");
  }
}

// Asks for `path` once, `after` from now.
template <class F>
task<void> later(F& f, client_state& st, duration after, std::string_view path) {
  (void)co_await f.ex.sleep_for(after);
  (void)get(st, path);
}

// Reopens the client's windows every `every`, `times` times.
template <class F>
task<void> reader(F& f, client_state& st, duration every, int times) {
  for (int i = 0; i < times; ++i) {
    (void)co_await f.ex.sleep_for(every);
    reopen(st);
  }
}

// The client's settings: SETTINGS_INITIAL_WINDOW_SIZE `window`, and its connection window
// `connection` (the default 65,535 when it is not larger).
http2::config windows(std::uint32_t window, std::uint32_t connection = 1u << 20) {
  http2::config c;
  c.initial_window_size = window;
  c.connection_window = connection;
  return c;
}

// A served connection with the raw client on it, its windows `client_cfg`'s; torn down
// before its members.
template <class H>
struct window_fixture : fixture_t<H> {
  explicit window_fixture(const http2::config& client_cfg) {
    this->scfg.window_timeout = seconds(2);
    this->scfg.read_timeout = seconds(60); // the client sends nothing while it waits
    this->scfg.write_timeout = seconds(60);
    client.emplace(this->serve());
    peer.emplace(*client, http2::role::client, client_cfg);
    st.peer = &*peer;
    this->ex.spawn(pump(*this, st, pump_stop.token()));
  }
  window_fixture(const window_fixture&) = delete;
  std::optional<sim::legacy::stream> client;
  std::optional<raw_peer> peer;
  client_state st;
  io::cancel_source pump_stop;
  bool until(auto&& done, duration limit) { return this->run_until(done, limit); }
  ~window_fixture() {
    pump_stop.request_cancel();
    this->stop.request_cancel();
    this->run_until([this] { return this->ex.stats().live_tasks == 0; }, seconds(60));
  }
};

} // namespace

TEST_CASE("h2 window: a response whose window the client keeps closed is reset at "
          "window_timeout, its buffers back, and the connection's other streams go on") {
  window_fixture<buffered_h> f(windows(0));
  const instant start = f.w.now();
  seen& big = get(f.st, "/big");
  f.ex.spawn(asker(f, f.st, milliseconds(400), 4)); // answered meanwhile: the deadline holds
  REQUIRE(f.until([&] { return big.reset || big.ended; }, seconds(10)));
  REQUIRE(f.st.streams.size() == 5u);
  for (std::size_t i = 1; i < 5; ++i) {
    CHECK(f.st.streams[i].ended);
    CHECK_EQ(f.st.streams[i].status, 204);
  }
  CHECK(big.reset);
  CHECK(big.code == http2::error_code::cancel);
  CHECK_EQ(big.status, 200); // its head went out; no DATA could
  CHECK_EQ(big.got, 0u);
  CHECK(big.at - start >= seconds(2));
  CHECK(big.at - start < milliseconds(2100));
  CHECK_EQ(f.sstats.window_timeouts, 1u);
  CHECK_EQ(f.resp_pool.stats().live_bytes, 0u);
  seen& empty = get(f.st, "/empty"); // no DATA: the closed window does not hold it
  REQUIRE(f.until([&] { return empty.ended || empty.reset; }, seconds(10)));
  CHECK(empty.ended);
  CHECK_EQ(empty.status, 204);
  CHECK(!f.st.closed);
  CHECK_EQ(f.sstats.timeouts, 0u);
}

namespace {
// buffered_h, told each response that starts to wait for window (http2::window_wait), and
// each such wait's end.
struct window_told_h : buffered_h {
  std::vector<std::pair<std::uint32_t, http2::window_wait>> told;
  std::vector<std::uint32_t> resumed; // the stream of each wait's end, in order
  void window_waiting(std::uint32_t stream, const http2::window_wait& wait) noexcept {
    told.emplace_back(stream, wait);
  }
  void window_waited(std::uint32_t stream) noexcept { resumed.push_back(stream); }
};
} // namespace

TEST_CASE("h2 window: a response whose window reopens is told its wait's end once each time, "
          "before its next DATA, and none when its stream is reset") {
  window_fixture<window_told_h> f(windows(4000)); // /big: 10000 bytes, three windows
  seen& big = get(f.st, "/big");
  REQUIRE(f.until([&] { return big.got == 4000 && f.h.told.size() == 1; }, seconds(1)));
  CHECK(f.h.resumed.empty()); // waiting: nothing sent since
  reopen(f.st);
  REQUIRE(f.until([&] { return big.got == 8000 && f.h.told.size() == 2; }, seconds(1)));
  CHECK(f.h.resumed == std::vector<std::uint32_t>{big.id}); // once, as the DATA went again
  reopen(f.st);
  REQUIRE(f.until([&] { return big.ended; }, seconds(1)));
  CHECK_EQ(big.got, 10000u);
  CHECK(f.h.resumed == (std::vector<std::uint32_t>{big.id, big.id}));
  CHECK_EQ(f.h.told.size(), 2u); // the last window took the rest: no third wait
  // A response that waits until its reset is told no end.
  window_fixture<window_told_h> held(windows(0));
  seen& reset = get(held.st, "/big");
  REQUIRE(held.until([&] { return reset.reset || reset.ended; }, seconds(10)));
  CHECK(reset.reset);
  CHECK_EQ(held.h.told.size(), 1u);
  CHECK(held.h.resumed.empty());
}

TEST_CASE("h2 window: a response that starts to wait for the stream's window is told once, with "
          "the bytes it holds and the deadline at which it is reset") {
  window_fixture<window_told_h> f(windows(0));
  seen& big = get(f.st, "/big");
  REQUIRE(f.until([&] { return big.reset || big.ended; }, seconds(10)));
  CHECK(big.reset);
  REQUIRE(f.h.told.size() == 1u);
  const auto& [stream, wait] = f.h.told[0];
  CHECK_EQ(stream, big.id);
  CHECK(!wait.connection);
  CHECK_EQ(wait.window, 0);
  CHECK_EQ(wait.pending, 10000u);
  // The stream is reset at the deadline it was told, window_timeout after the wait began.
  CHECK(wait.until <= big.at);
  CHECK(big.at - wait.until < milliseconds(10));
  // A response the window takes at once is told nothing.
  window_fixture<window_told_h> open(windows(1u << 20));
  seen& small = get(open.st, "/big");
  REQUIRE(open.until([&] { return small.reset || small.ended; }, seconds(10)));
  CHECK(small.ended);
  CHECK(open.h.told.empty());
}

TEST_CASE("h2 window: a response held back by the connection's window says so") {
  window_fixture<window_told_h> f(windows(1u << 20, http2::default_window));
  f.st.hold_connection = true;
  seen& huge = get(f.st, "/huge");
  REQUIRE(f.until([&] { return huge.reset || huge.ended; }, seconds(10)));
  REQUIRE(!f.h.told.empty());
  CHECK(f.h.told[0].second.connection);
  CHECK(f.h.told[0].second.window <= 0);
  CHECK(f.h.told[0].second.pending > 0u);
}

TEST_CASE("h2 window: responses held back from different times are each reset at their own "
          "deadline") {
  window_fixture<buffered_h> f(windows(0));
  const instant start = f.w.now();
  seen& first = get(f.st, "/big");
  f.ex.spawn(later(f, f.st, seconds(1), "/big"));
  REQUIRE(f.until([&] { return f.st.streams.size() == 2 && f.st.streams[1].reset; }, seconds(10)));
  const seen& second = f.st.streams[1];
  CHECK(first.reset);
  CHECK(first.at - start < milliseconds(2100));
  CHECK(second.at - start >= seconds(3));
  CHECK(second.at - start < milliseconds(3100));
  CHECK_EQ(f.sstats.window_timeouts, 2u);
}

TEST_CASE("h2 window: a response held back by the connection's window, its stream's open, is "
          "reset at window_timeout") {
  window_fixture<buffered_h> f(windows(1u << 20, http2::default_window));
  f.st.hold_connection = true;
  seen& huge = get(f.st, "/huge");
  REQUIRE(f.until([&] { return huge.reset || huge.ended; }, seconds(10)));
  CHECK(huge.reset);
  CHECK(huge.code == http2::error_code::cancel);
  CHECK_EQ(huge.got, std::size_t{http2::default_window}); // all the connection's window
  CHECK_EQ(f.sstats.window_timeouts, 1u);
  CHECK_EQ(f.resp_pool.stats().live_bytes, 0u);
}

TEST_CASE("h2 window: responses held back on every slot are each reset, round after round, "
          "and the slots serve again") {
  window_fixture<buffered_h> f(windows(0));
  for (std::uint64_t round = 1; round <= 3; ++round) {
    std::vector<seen*> held;
    for (int i = 0; i < 6; ++i) // as many as resp_pool has buffers
      held.push_back(&get(f.st, "/big"));
    REQUIRE(f.until(
        [&] {
          for (const seen* s : held)
            if (!s->reset)
              return false;
          return true;
        },
        seconds(10)));
    CHECK_EQ(f.sstats.window_timeouts, round * 6);
    CHECK_EQ(f.resp_pool.stats().live_bytes, 0u);
  }
  CHECK(!f.st.closed);
}

TEST_CASE("h2 window: a response whose window reopens before each deadline is sent whole, "
          "however long it takes") {
  window_fixture<buffered_h> f(windows(1000)); // ten windows' worth: 10000 bytes
  const instant start = f.w.now();
  seen& big = get(f.st, "/big");
  f.ex.spawn(reader(f, f.st, milliseconds(1500), 12));
  REQUIRE(f.until([&] { return big.reset || big.ended; }, seconds(30)));
  CHECK(big.ended);
  CHECK(!big.reset);
  CHECK_EQ(big.got, 10000u);
  CHECK(big.at - start > seconds(10)); // past five window_timeouts in all
  CHECK_EQ(f.sstats.window_timeouts, 0u);
}

TEST_CASE("h2 window: a PING answer goes before the DATA its window update lets out") {
  window_fixture<buffered_h> f(windows(1000));
  seen& big = get(f.st, "/big");
  REQUIRE(f.until([&] { return big.got == 1000; }, seconds(1))); // its window spent
  const std::size_t before = f.st.frames.size();
  const std::byte opaque[8] = {};
  raw_peer& p = *f.st.peer;
  p.used += http2::write_ping(p.spare().data(), opaque, false); // then the WINDOW_UPDATE
  reopen(f.st);
  REQUIRE(f.until([&] { return big.got > 1000; }, seconds(1)));
  std::size_t ack = 0, data = 0;
  for (std::size_t i = f.st.frames.size(); i-- > before;) {
    const http2::frame_header& h = f.st.frames[i];
    if (h.type == http2::frame_type::ping && (h.flags & http2::flags::ack))
      ack = i;
    if (h.type == http2::frame_type::data)
      data = i;
  }
  REQUIRE(ack != 0);
  REQUIRE(data != 0);
  CHECK(ack < data);
}

TEST_CASE("h2 window: without window_timeout a closed window holds the response") {
  window_fixture<buffered_h> f(windows(0));
  f.scfg.window_timeout = {};
  seen& big = get(f.st, "/big");
  CHECK(!f.until([&] { return big.reset || big.ended; }, seconds(50)));
  CHECK_EQ(f.sstats.window_timeouts, 0u);
  CHECK(f.resp_pool.stats().live_bytes > 0u);
}

TEST_CASE("h2 window: a streaming handler whose window stays closed is reset at "
          "window_timeout once, its write refused, and its task ends") {
  window_fixture<streaming_h> f(windows(0));
  f.h.ex = &f.ex;
  // Its stream orphaned for as long, while the second's deadline passes: not expired again.
  f.h.linger = seconds(3);
  const instant start = f.w.now();
  seen& s = get(f.st, "/stream");
  f.ex.spawn(later(f, f.st, seconds(1), "/stream"));
  REQUIRE(f.until([&] { return s.reset || s.ended; }, seconds(10)));
  CHECK(s.reset);
  CHECK(s.code == http2::error_code::cancel);
  CHECK(s.at - start < milliseconds(2100)); // not write_timeout's 60 s
  REQUIRE(f.until([&] { return f.h.ended == 2; }, seconds(10)));
  REQUIRE(f.st.streams.size() == 2u);
  CHECK(f.st.streams[1].reset);
  CHECK_EQ(f.h.refused, 2);
  CHECK_EQ(f.sstats.window_timeouts, 2u);
  REQUIRE(f.until([&] { return f.resp_pool.stats().live_bytes == 0; }, seconds(5)));
}

TEST_CASE("h2 window: a negative window_timeout is not a valid config") {
  http2::server_config cfg;
  CHECK(cfg.valid());
  cfg.window_timeout = seconds(-1);
  CHECK(!cfg.valid());
  cfg.window_timeout = seconds(1);
  CHECK(cfg.valid());
}
