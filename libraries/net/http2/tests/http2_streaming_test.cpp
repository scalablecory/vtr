// The HTTP/2 server's pulled bodies (server.hpp's header comment): a streaming handler
// (stream(head, body, out)) and a pulling awaited one (http::pulling_handler) read the
// request body as its DATA arrives, through at most body_buffers connection buffers; the
// stream's window reopens only as the handler reads, so a slow reader holds its sender
// back while the connection's other streams go on. Over simulated streams with a virtual
// clock, the client driven by hand (raw_peer) so its windows and frames are observable.
#include "adapter_fixture.hpp"
#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// The body byte at offset `i`: a pattern a reader checks, so a lost or repeated piece shows.
std::byte pattern(std::uint64_t i) { return static_cast<std::byte>((i * 7 + i / 251) & 0xff); }

struct streaming_h;

// What a streaming handler saw of one request.
struct seen {
  std::string path;
  std::uint64_t read = 0;
  bool intact = true; // every byte matched pattern()
  bool failed = false;
  io::error error{};
};

// A streaming handler. Every path reads the whole body, checking it against pattern(), then answers
// "read N" (a failed read ends the call, unanswered). /hold first waits until `released`;
// /read-hold reads its first piece, then waits until `released`; /late waits 50 ms first; /slow
// sleeps 2 ms per piece; /fast reads nothing (a GET); /big answers 200000 bytes in 1000-byte
// writes; /throw throws before writing, /throw-written after a write it did not flush, /throw-late
// after a flush; /abort aborts after a flush, /abort-throw aborts and throws before writing;
// /read-throw reads until its body ends or fails, then throws. `done` records the paths in the
// order they ended.
struct streaming_h {
  exec::executor* ex = nullptr;
  bool released = false;
  std::deque<seen> seen_; // a deque: each running handler holds a reference to its entry
  std::vector<std::string> done;
  int failures = 0;
  int trailers_added = 0, trailers_refused = 0; // the last /trailers* request's add_trailer calls
  int fields_added = 0;                         // the last /many-fields request's add_field calls
  // /many-fields's names: more than http::response_fields::inline_fields.
  static constexpr const char* many_names[] = {"x-f0", "x-f1", "x-f2", "x-f3", "x-f4",  "x-f5",
                                               "x-f6", "x-f7", "x-f8", "x-f9", "x-f10", "x-f11"};

  vtr::task<void> stream(const http::request_head& head, auto& body, auto& out) {
    seen& mine = seen_.emplace_back();
    mine.path = std::string(head.target);
    const std::string_view path = head.target;
    if (path == "/hold") {
      while (!released)
        (void)co_await ex->sleep_for(milliseconds(5));
    }
    if (path == "/late")
      (void)co_await ex->sleep_for(milliseconds(50));
    if (path == "/throw")
      throw std::runtime_error("early");
    if (path == "/throw-written") { // throws with what it wrote still in its response buffer
      out.status = 201;
      (void)out.add_field("x-leak", "1");
      (void)co_await out.write(std::string_view("secret"));
      throw std::runtime_error("written");
    }
    if (path == "/abort-throw") {
      out.abort();
      throw std::runtime_error("aborted");
    }
    if (path == "/read-throw") { // reads until the body ends or fails, then throws
      for (;;) {
        auto piece = co_await body.read();
        if (!piece || piece->empty())
          break;
      }
      throw std::runtime_error("read");
    }
    if (path == "/take-early" || path == "/take-throw" || path == "/take-late-throw") {
      // A take into a local released when the block ends or the throw unwinds it, the head
      // (in that arena) with it: at once for a request without a body, else at the body's
      // end (/take-late-throw reads it first).
      const bool late = path == "/take-late-throw";
      const bool throws = late || path == "/take-throw";
      {
        alloc::arena local(*body.arena().memory());
        body.take_arena(local);
        while (late) {
          auto piece = co_await body.read();
          if (!piece || piece->empty())
            break;
        }
        if (throws)
          throw std::runtime_error("taken");
      }
      out.content_type = "text/plain";
      (void)co_await out.write(std::string_view("abc"));
      (void)co_await out.finish();
      done.push_back(mine.path);
      co_return;
    }
    if (path == "/many-fields") { // more fields than inline_fields, then a trailer
      out.content_type = "text/plain";
      fields_added = 0;
      for (const char* name : many_names)
        fields_added += out.add_field(name, "v") ? 1 : 0;
      (void)co_await out.write(std::string_view("ok"));
      (void)out.add_trailer("x-after", "t");
      (void)co_await out.finish();
      done.push_back(mine.path);
      co_return;
    }
    if (path.starts_with("/trailers")) {
      // /trailers: 40,000 bytes, then six trailers; /trailers-flushed the same, its head and
      // first piece flushed (sent, the stream left open) before the rest; /trailers-only: no
      // body, then the six; /trailers-huge: one trailer of 5,000 octets, past response_room.
      // The names and values are locals gone before finish(): add_trailer copies them. Two
      // refused on the way.
      out.content_type = "text/plain";
      if (path == "/trailers" || path == "/trailers-flushed") {
        const std::string chunk(1000, 'b');
        for (int i = 0; i < 40; ++i) {
          (void)co_await out.write(std::string_view(chunk));
          if (i == 0 && path == "/trailers-flushed") {
            (void)co_await out.flush();
            (void)co_await ex->sleep_for(milliseconds(5));
          }
        }
      }
      trailers_added = 0;
      if (path == "/trailers-huge") {
        trailers_added += out.add_trailer("x-big", std::string(5000, 'v')) ? 1 : 0;
      } else {
        for (int i = 0; i < 6; ++i) {
          const std::string name = "X-Trailer-" + std::to_string(i);
          trailers_added += out.add_trailer(name, "value " + std::to_string(i)) ? 1 : 0;
        }
      }
      trailers_refused = (out.add_trailer("x-bad", "a\r\nb") ? 0 : 1) +
                         (out.add_trailer("Content-Length", "1") ? 0 : 1);
      (void)co_await out.finish();
      done.push_back(mine.path);
      co_return;
    }
    if (path == "/throw-late" || path == "/abort") {
      out.content_type = "text/plain";
      (void)co_await out.write(std::string_view("partial"));
      (void)co_await out.flush();
      if (path == "/abort") {
        out.abort();
        done.push_back(mine.path);
        co_return;
      }
      throw std::runtime_error("late");
    }
    for (;;) {
      auto piece = co_await body.read();
      if (!piece) {
        mine.failed = true;
        mine.error = piece.error();
        done.push_back(mine.path);
        co_return;
      }
      if (piece->empty())
        break;
      for (std::size_t i = 0; i < piece->size(); ++i)
        if ((*piece)[i] != pattern(mine.read + i))
          mine.intact = false;
      mine.read += piece->size();
      if (path == "/slow")
        (void)co_await ex->sleep_for(milliseconds(2));
      while (path == "/read-hold" && !released)
        (void)co_await ex->sleep_for(milliseconds(5));
    }
    out.content_type = "text/plain";
    if (path == "/big") {
      std::string chunk(1000, 'b');
      for (int i = 0; i < 200; ++i)
        if (!co_await out.write(std::string_view(chunk)))
          break;
    } else {
      const std::string answer = "read " + std::to_string(mine.read);
      (void)co_await out.write(std::string_view(answer));
    }
    (void)co_await out.finish();
    done.push_back(mine.path);
  }
  // The size of the target on_failure saw last (only its size: its bytes may be gone).
  std::size_t failed_target_size = SIZE_MAX;
  void on_failure(const http::request_head& head, const std::exception*) noexcept {
    ++failures;
    failed_target_size = head.target.size();
  }
};

constexpr auto retry_after =
    http2::prepare([] { return std::array{http::field{"Retry-After", "5"}}; });

// streaming_h answering its own failures (decision 0105), as http2_awaited_test's
// answering_h: 503 "sorry" with a field naming the target, and a prepared HPACK set
// (retry_after) through the http2::response it is given.
struct answering_streaming_h : streaming_h {
  int answered = 0;
  bool emptied = false; // whether failure_response was given an emptied 500
  void failure_response(const http::request_head& head, const std::exception*,
                        http2::response& rs) noexcept {
    ++answered;
    emptied = rs.status == 500 && rs.body_size() == 0;
    rs.status = 503;
    (void)rs.use(retry_after.view());
    (void)rs.add_field("x-failed", head.target);
    (void)rs.write("sorry");
  }
};

// A pulling awaited handler (http::pulling_handler): reads request::streamed_body() whole
// and answers "read N", or a failed read's error number.
struct pulling_h {
  static constexpr bool pulls_body = true;
  exec::executor* ex = nullptr;
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    std::uint64_t n = 0;
    bool intact = true;
    if (http::body_stream* b = rq.streamed_body(); b != nullptr) {
      for (;;) {
        auto piece = co_await b->read();
        if (!piece) {
          rs.status = 299;
          co_return;
        }
        if (piece->empty())
          break;
        for (std::size_t i = 0; i < piece->size(); ++i)
          if ((*piece)[i] != pattern(n + i))
            intact = false;
        n += piece->size();
      }
    }
    (void)rs.write(intact ? "read " : "garbled ");
    (void)rs.write(std::to_string(n));
  }
};

// One stream of the raw client: its request body to send, and what came back.
struct peer_stream {
  std::uint32_t id = 0;
  std::uint64_t size = 0, sent = 0;          // the body's length, and the bytes sent so far
  std::uint64_t stop_at = ~std::uint64_t{0}; // send no more than this (a body cut off)
  bool end_sent = false;
  std::uint16_t status = 0;
  std::string got;
  http2::error_code code{};
  bool ended = false, reset = false;
  int order = 0;                  // when it ended, counted from 1 over the connection's streams
  std::string length;             // the response's content-length, when it had one
  std::string fields;             // the response's other fields, each "name: value\n"
  std::string trailers;           // its trailer fields, each "name: value\n"
  int heads = 0;                  // HEADERS frames (sections) received, trailers included
  bool ended_by_trailers = false; // END_STREAM came on the trailer section
};

// The raw client's side: its streams, and the cancel that makes it write what the test
// queued since its last read.
struct pump_state {
  raw_peer* peer;
  std::deque<peer_stream> streams;
  io::cancel_source* poke = nullptr;
  int ended = 0;
  bool closed = false;
  void wake() {
    if (poke != nullptr)
      poke->request_cancel();
  }
};

// Opens a stream: `method` `path`, with a body of `size` pattern() bytes sent as the
// windows allow (none: END_STREAM on the HEADERS), declaring content-length when `declare`.
peer_stream& open(pump_state& st, std::string_view method, std::string_view path,
                  std::uint64_t size, bool declare = false) {
  raw_peer& p = *st.peer;
  const http::field pseudo[] = {
      {":method", method}, {":scheme", "http"}, {":path", path}, {":authority", "h"}};
  const std::string length = std::to_string(size);
  const http::field fields[] = {{"content-length", length}};
  std::uint32_t id = 0;
  const std::span<const http::field> declared(fields, declare ? 1u : 0u);
  auto w = p.c.write_request({pseudo, {}, declared}, size == 0, p.spare(), id);
  CHECK(w.has_value());
  p.used += w.value_or(0);
  peer_stream& s = st.streams.emplace_back();
  s.id = id;
  s.size = size;
  s.end_sent = size == 0;
  st.wake();
  return s;
}

void write_some(pump_state& st);

// Writes DATA for every stream while its window, the connection's and the output allow.
void write_bodies(pump_state& st) {
  for (std::size_t before = st.peer->used + 1; st.peer->used != before;) {
    before = st.peer->used;
    write_some(st);
  }
}

void write_some(pump_state& st) {
  raw_peer& p = *st.peer;
  std::vector<std::byte> piece;
  for (auto& s : st.streams) {
    if (s.end_sent || s.reset || s.ended)
      continue;
    const std::uint64_t limit = std::min(s.size, s.stop_at);
    if (s.sent >= limit)
      continue;
    piece.resize(std::min<std::uint64_t>(limit - s.sent, 16384));
    for (std::size_t i = 0; i < piece.size(); ++i)
      piece[i] = pattern(s.sent + i);
    const bool last = s.sent + piece.size() == s.size;
    const http2::data_written w = p.c.write_data(s.id, piece, last, p.spare());
    p.used += w.written;
    s.sent += w.taken;
    if (w.ended)
      s.end_sent = true;
  }
}

// Records a response's HEADERS in `s`.
void note_head(peer_stream& s, const http2::event& ev) {
  s.status = ev.status;
  for (const http::field& field : ev.fields) {
    if (field.name == "content-length")
      s.length = std::string(field.value);
    else
      s.fields += std::string(field.name) + ": " + std::string(field.value) + "\n";
  }
}

// A HEADERS section: the response's head, or its trailers.
void note_section(peer_stream& s, const http2::event& ev) {
  ++s.heads;
  if (!ev.trailers) {
    note_head(s, ev);
    return;
  }
  for (const http::field& field : ev.fields)
    s.trailers += std::string(field.name) + ": " + std::string(field.value) + "\n";
  s.ended_by_trailers = ev.end_stream;
}

void take_events(pump_state& st) {
  raw_peer& p = *st.peer;
  for (;;) {
    const http2::receive_result r = p.c.receive(std::span(p.in.data(), p.have));
    if (r.ev.kind == http2::event_kind::none) {
      p.take(r.consumed);
      return;
    }
    for (auto& s : st.streams) {
      if (s.id != r.ev.stream || s.ended)
        continue;
      if (r.ev.kind == http2::event_kind::headers)
        note_section(s, r.ev);
      if (r.ev.kind == http2::event_kind::data) {
        s.got.append(reinterpret_cast<const char*>(r.ev.data.data()), r.ev.data.size());
        p.c.consume(s.id, r.ev.data.size());
      }
      if (r.ev.kind == http2::event_kind::reset || r.ev.kind == http2::event_kind::stream_error) {
        s.reset = true;
        s.code = r.ev.code;
      }
      if (r.ev.end_stream || s.reset) {
        s.ended = true;
        s.order = ++st.ended;
      }
    }
    p.take(r.consumed);
  }
}

// Runs the raw client until `stop`: sends what the windows allow, reads, answers.
task<void> pump(pump_state& st, io::cancel_token stop) {
  raw_peer& p = *st.peer;
  p.used += p.c.write_control(p.spare()); // the preface and SETTINGS
  while (!stop.requested()) {
    write_bodies(st);
    if (!co_await flush(p))
      break;
    io::linked_cancel_source poke(stop);
    st.poke = &poke.source();
    const bool more = co_await read_some(p, poke.token());
    st.poke = nullptr;
    if (!more) {
      if (poke.source().requested() && !stop.requested())
        continue; // poked: the test queued frames
      break;
    }
    take_events(st);
  }
  st.closed = true;
}

// A served connection with the raw client on it (`st`, `p`), torn down before its members:
// the pump and the server's tasks end in the destructor's body.
template <class H, std::size_t ConnBuffer = 16384>
struct stream_fixture : fixture_t<H, ConnBuffer> {
  stream_fixture() {
    this->h.ex = &this->ex;
    this->scfg.limits.max_body = 2 << 20;
  }
  stream_fixture(const stream_fixture&) = delete;
  std::optional<sim::legacy::stream> client; // the client's end of the served connection
  std::optional<raw_peer> peer;
  pump_state st;
  io::cancel_source pump_stop;
  // The connection's arena memory when set before connect() (else the server's own).
  alloc::arena_memory* memory = nullptr;
  // Serves a connection (with scfg as the test set it) and puts the raw client on it.
  raw_peer& connect() {
    if (memory != nullptr) {
      auto [ours, server] = sim::legacy::make_stream_pair(this->b, this->stream_cfg);
      this->ex.spawn(http2::serve_connection(std::move(server), this->ex, this->conn_pool,
                                             this->resp_pool, this->h, this->scfg, this->sstats,
                                             this->stop.token(), *memory));
      client.emplace(std::move(ours));
    } else {
      client.emplace(this->serve());
    }
    peer.emplace(*client, http2::role::client);
    st.peer = &*peer;
    return *peer;
  }
  // Starts the raw client's pump, connecting first if the test has not.
  raw_peer& start() {
    if (!peer)
      connect();
    this->ex.spawn(pump(st, pump_stop.token()));
    return *peer;
  }
  bool until(auto&& done, duration limit = seconds(10)) { return this->run_until(done, limit); }
  ~stream_fixture() {
    pump_stop.request_cancel();
    this->stop.request_cancel();
    this->run_until([this] { return this->ex.stats().live_tasks == 0; }, seconds(60));
  }
};

std::string text(const peer_stream& s) { return s.got; }

} // namespace

TEST_CASE("h2 streaming: a body many times the connection buffer streams through the handler") {
  stream_fixture<streaming_h> f;
  f.start();
  pump_state& st = f.st;
  peer_stream& post = open(st, "POST", "/count", 300000);
  REQUIRE(f.until([&] { return post.ended; }));
  CHECK_EQ(post.status, 200);
  CHECK_EQ(text(post), "read 300000");
  CHECK_EQ(post.length, "11"); // finished before anything was flushed: a declared length
  REQUIRE(f.h.seen_.size() == 1u);
  CHECK(f.h.seen_[0].intact);
  // Never more than the stream's buffers, in_ and out_ at once.
  CHECK(f.sstats.buffers_peak <= 2u + 5u);
  CHECK_EQ(f.sstats.parked, 0u);
}

TEST_CASE("h2 streaming: a stream's window is at most four connection buffers") {
  stream_fixture<streaming_h, 8192> f; // a window of 32 KB, not the default 65,535
  f.start();
  pump_state& st = f.st;
  raw_peer& p = *f.peer;
  REQUIRE(f.until([] { return false; }, milliseconds(50)) == false); // SETTINGS exchanged
  peer_stream& held = open(st, "POST", "/hold", 100000);
  REQUIRE(f.until([&] { return held.sent > 0 && p.c.send_window(held.id) <= 0; }));
  CHECK_EQ(held.sent, 4u * 8192u);
  CHECK_EQ(f.sstats.parked, 0u);
  f.h.released = true;
  REQUIRE(f.until([&] { return held.ended; }));
  CHECK_EQ(text(held), "read 100000");
}

TEST_CASE("h2 streaming: unread bodies on several streams hold at most their windows' "
          "buffers each, and max_request_buffers refuses none") {
  // Two held streams, past a max_request_buffers of 1, which counts buffered bodies alone:
  // each fills its window and holds what it was given, the connection at most
  // streams x (body_buffers + 1) beside its input and output buffers (12 in the pool).
  stream_fixture<streaming_h, 8192> f; // a window of 32 KB, under the default 65,535
  f.scfg.max_request_buffers = 1;
  f.start();
  pump_state& st = f.st;
  raw_peer& p = *f.peer;
  constexpr std::uint32_t streams = 2;
  REQUIRE(streams > f.scfg.max_request_buffers);
  std::vector<peer_stream*> held;
  for (std::uint32_t i = 0; i < streams; ++i)
    held.push_back(&open(st, "POST", "/hold", 100000));
  REQUIRE(f.until([&] {
    for (const peer_stream* s : held)
      if (s->sent == 0 || p.c.send_window(s->id) > 0)
        return false;
    return true;
  }));
  CHECK_EQ(f.sstats.refused_no_buffer, 0u);
  for (const peer_stream* s : held)
    CHECK(s->sent <= 4u * 8192u); // each stream's window: body_buffers of 8 KB
  CHECK_EQ(f.sstats.parked, 0u);
  // More than one stream's buffers at once: the bound is the connection's, not a stream's.
  CHECK(f.sstats.buffers_peak > 2u + 5u);
  CHECK(f.sstats.buffers_peak <= 2u + streams * 5u);
  f.h.released = true;
  REQUIRE(f.until([&] {
    for (const peer_stream* s : held)
      if (!s->ended)
        return false;
    return true;
  }));
  for (const peer_stream* s : held)
    CHECK_EQ(text(*s), "read 100000");
}

TEST_CASE("h2 streaming: a slow reader's window stays closed while another stream on the "
          "connection completes") {
  stream_fixture<streaming_h> f;
  f.start();
  pump_state& st = f.st;
  raw_peer& p = *f.peer;
  peer_stream& held = open(st, "POST", "/hold", 300000);
  // The held stream's window (four 16 KB buffers) fills, and nothing reopens it.
  REQUIRE(f.until([&] { return held.sent > 0 && p.c.send_window(held.id) <= 0; }));
  REQUIRE(f.until([] { return false; }, milliseconds(200)) == false);
  CHECK(p.c.send_window(held.id) <= 0);
  CHECK(held.sent <= 4u * 16384u);
  peer_stream& fast = open(st, "GET", "/fast", 0);
  // More than the connection's 1 MiB window: it reopens as DATA arrives, the held stream's
  // unread bytes included.
  peer_stream& posted = open(st, "POST", "/count", 1200000);
  REQUIRE(f.until([&] { return fast.ended && posted.ended; }));
  CHECK_EQ(text(fast), "read 0");
  CHECK_EQ(text(posted), "read 1200000");
  CHECK(!held.ended);
  CHECK(held.sent <= 4u * 16384u);
  f.h.released = true;
  REQUIRE(f.until([&] { return held.ended; }));
  CHECK_EQ(text(held), "read 300000");
  // Completion order pinned: the fast streams before the held one.
  CHECK_EQ(fast.order, 1);
  CHECK_EQ(posted.order, 2);
  CHECK_EQ(held.order, 3);
}

TEST_CASE("h2 streaming: a slow reader is fed in order, every byte intact") {
  stream_fixture<streaming_h> f;
  f.start();
  pump_state& st = f.st;
  peer_stream& post = open(st, "POST", "/slow", 200000, true);
  REQUIRE(f.until([&] { return post.ended; }, seconds(60)));
  CHECK_EQ(text(post), "read 200000");
  CHECK(f.h.seen_[0].intact);
}

TEST_CASE("h2 streaming: a body over max_body mid-stream is answered 413") {
  stream_fixture<streaming_h> f;
  f.scfg.limits.max_body = 100000;
  f.start();
  pump_state& st = f.st;
  peer_stream& post = open(st, "POST", "/count", 300000); // no content-length
  REQUIRE(f.until([&] { return post.ended; }));
  CHECK_EQ(post.status, 413);
  CHECK_EQ(f.sstats.body_too_large, 1u);
  REQUIRE(f.h.seen_.size() == 1u);
  CHECK(f.h.seen_[0].failed);
  CHECK(f.h.seen_[0].error == io::error::invalid_argument);
  CHECK(f.h.seen_[0].read <= 100000u);
  // The connection goes on.
  peer_stream& next = open(st, "POST", "/count", 1000);
  REQUIRE(f.until([&] { return next.ended; }));
  CHECK_EQ(text(next), "read 1000");
}

TEST_CASE("h2 streaming: a stream reset mid-body fails the handler's read, and the "
          "connection goes on") {
  stream_fixture<streaming_h> f;
  f.start();
  pump_state& st = f.st;
  peer_stream& post = open(st, "POST", "/count", 300000);
  post.stop_at = 20000;
  REQUIRE(f.until([&] { return post.sent == 20000 && f.h.seen_.size() == 1; }));
  REQUIRE(f.until([] { return false; }, milliseconds(50)) == false);
  f.peer->c.reset(post.id, http2::error_code::cancel);
  post.reset = true;
  st.wake();
  REQUIRE(f.until([&] { return f.h.done.size() == 1; }));
  CHECK(f.h.seen_[0].failed);
  CHECK(f.h.seen_[0].error == io::error::connection_reset);
  peer_stream& next = open(st, "GET", "/fast", 0);
  REQUIRE(f.until([&] { return next.ended; }));
  CHECK_EQ(text(next), "read 0");
  CHECK_EQ(f.sstats.protocol.resets_sent, 0u); // nothing answered the reset stream
}

TEST_CASE("h2 streaming: the peer closing mid-body ends the handler's read") {
  stream_fixture<streaming_h> f;
  f.start();
  pump_state& st = f.st;
  peer_stream& post = open(st, "POST", "/count", 300000);
  post.stop_at = 20000;
  REQUIRE(f.until([&] { return post.sent == 20000 && f.h.seen_.size() == 1; }));
  f.pump_stop.request_cancel();
  REQUIRE(f.until([&] { return st.closed; }));
  f.client->close();
  REQUIRE(f.until([&] { return f.h.done.size() == 1; }));
  CHECK(f.h.seen_[0].failed);
  REQUIRE(f.until([&] { return f.ex.stats().live_tasks == 0; }));
}

TEST_CASE("h2 streaming: a body that stops arriving is answered 408 after read_timeout") {
  stream_fixture<streaming_h> f;
  f.scfg.read_timeout = milliseconds(500);
  f.start();
  pump_state& st = f.st;
  peer_stream& post = open(st, "POST", "/count", 300000);
  post.stop_at = 20000;
  REQUIRE(f.until([&] { return post.ended; }));
  CHECK_EQ(post.status, 408);
  CHECK(f.h.seen_[0].error == io::error::timed_out);
}

TEST_CASE("h2 streaming: a body that finds the pool dry is answered 503 at once, and the "
          "connection goes on") {
  stream_fixture<streaming_h> f;
  f.start();
  pump_state& st = f.st;
  REQUIRE(f.until([&] { return f.conn_pool.stats().live_bytes != 0; })); // in_ taken
  // Every buffer but one, which the loop takes for its output after the next read: the
  // body's first DATA then finds none.
  std::vector<lease> held;
  for (lease l = f.conn_pool.try_acquire(); !l.empty(); l = f.conn_pool.try_acquire())
    held.push_back(std::move(l));
  REQUIRE(held.size() >= 1u);
  REQUIRE(held.size() < 64u);
  held.pop_back();
  const instant start = f.w.now();
  peer_stream& post = open(st, "POST", "/count", 20000);
  REQUIRE(f.until([&] { return post.ended; }));
  CHECK(f.w.now() - start < milliseconds(100)); // no wait for a buffer to come back
  CHECK_EQ(post.status, 503);
  CHECK_EQ(f.sstats.refused_no_buffer, 1u);
  CHECK_EQ(f.sstats.parked, 0u);
  REQUIRE(f.h.seen_.size() == 1u);
  CHECK(f.h.seen_[0].failed);
  CHECK(f.h.seen_[0].error == io::error::no_buffer_space);
  held.clear();
  peer_stream& next = open(st, "POST", "/count", 1000);
  REQUIRE(f.until([&] { return next.ended; }));
  CHECK_EQ(text(next), "read 1000");
}

TEST_CASE("h2 streaming: DATA past the stream's buffers before our SETTINGS are acknowledged "
          "is parked until the reader takes room") {
  // 8 KB buffers: the window advertised is 32 KB and five buffers hold 40 KB, but the peer
  // may send 65535 octets before it has our SETTINGS (60000 fit the raw client's output).
  stream_fixture<streaming_h, 8192> f;
  raw_peer& p = f.connect();
  pump_state& st = f.st;
  p.used += p.c.write_control(p.spare());
  peer_stream& post = open(st, "POST", "/slow", 60000);
  write_bodies(st); // all of it, before reading the server's SETTINGS
  CHECK(post.end_sent);
  f.start();
  REQUIRE(f.until([&] { return post.ended; }, seconds(60)));
  CHECK_EQ(text(post), "read 60000");
  CHECK(f.sstats.parked >= 1u);
  CHECK_EQ(f.sstats.parked_resets, 0u);
  CHECK(f.h.seen_[0].intact);
}

TEST_CASE("h2 streaming: parked DATA whose reader never takes room resets its stream after "
          "read_timeout") {
  stream_fixture<streaming_h, 8192> f;
  f.scfg.read_timeout = milliseconds(300);
  raw_peer& p = f.connect();
  pump_state& st = f.st;
  p.used += p.c.write_control(p.spare());
  peer_stream& post = open(st, "POST", "/hold", 60000);
  write_bodies(st);
  CHECK(post.end_sent);
  f.start();
  REQUIRE(f.until([&] { return post.ended; }));
  CHECK(post.reset);
  CHECK(post.code == http2::error_code::cancel);
  CHECK_EQ(f.sstats.parked_resets, 1u);
  f.h.released = true;
  peer_stream& next = open(st, "GET", "/fast", 0);
  REQUIRE(f.until([&] { return next.ended; }));
  CHECK_EQ(text(next), "read 0");
}

TEST_CASE("h2 streaming: a response written while another stream's DATA is parked reaches the "
          "peer during the park") {
  // As the parked case above: /read-hold's DATA past its buffers is parked once its reader
  // holds, and nothing more is read until it takes room. /late answers 50 ms in, inside
  // the park: its response is flushed then, not when the park ends (at the release, or at
  // read_timeout's reset).
  stream_fixture<streaming_h, 8192> f;
  f.scfg.read_timeout = seconds(5);
  raw_peer& p = f.connect();
  pump_state& st = f.st;
  p.used += p.c.write_control(p.spare());
  peer_stream& late = open(st, "GET", "/late", 0);
  peer_stream& post = open(st, "POST", "/read-hold", 60000);
  write_bodies(st);
  CHECK(post.end_sent);
  f.start();
  REQUIRE(f.until([&] { return late.ended; }, seconds(1)));
  CHECK_EQ(late.status, 200);
  CHECK_EQ(text(late), "read 0");
  CHECK(f.sstats.parked >= 1u); // the park did happen, and still holds
  CHECK(!post.ended);
  CHECK(f.h.seen_.size() == 2u && f.h.seen_[1].read < 60000u);
  f.h.released = true;
  REQUIRE(f.until([&] { return post.ended; }, seconds(60)));
  CHECK_EQ(text(post), "read 60000");
  CHECK_EQ(f.sstats.parked_resets, 0u);
  CHECK(f.h.seen_[1].intact);
}

TEST_CASE("h2 streaming: a response longer than a response buffer streams in pieces") {
  stream_fixture<streaming_h> f;
  f.start();
  pump_state& st = f.st;
  peer_stream& get = open(st, "GET", "/big", 0);
  REQUIRE(f.until([&] { return get.ended; }));
  CHECK_EQ(get.status, 200);
  CHECK_EQ(get.got.size(), 200000u);
  CHECK_EQ(get.length, ""); // flushed before its end: no length declared
  CHECK_EQ(get.got, std::string(200000, 'b'));
}

TEST_CASE("h2 streaming: a handler that throws before its head is answered 500; after it, "
          "the stream is reset") {
  stream_fixture<streaming_h> f;
  f.start();
  pump_state& st = f.st;
  peer_stream& early = open(st, "GET", "/throw", 0);
  peer_stream& late = open(st, "GET", "/throw-late", 0);
  peer_stream& aborted = open(st, "GET", "/abort", 0);
  REQUIRE(f.until([&] { return early.ended && late.ended && aborted.ended; }));
  CHECK_EQ(early.status, 500);
  CHECK_EQ(late.status, 200);
  CHECK(late.reset);
  CHECK(late.code == http2::error_code::internal_error);
  CHECK(aborted.reset);
  CHECK(aborted.code == http2::error_code::internal_error);
  CHECK_EQ(f.h.failures, 2);
  CHECK_EQ(f.sstats.handler_failures, 2u);
}

TEST_CASE("h2 streaming: a streamed response's trailers follow its body in a HEADERS frame that "
          "ends the stream") {
  // /trailers finishes before its head goes out (its length declared); /trailers-flushed
  // sends its head and first piece, then the rest (no length).
  for (const char* path : {"/trailers", "/trailers-flushed"}) {
    stream_fixture<streaming_h> f;
    f.start();
    peer_stream& s = open(f.st, "GET", path, 0);
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK_EQ(s.status, 200);
    CHECK(!s.reset);
    REQUIRE(s.got.size() == 40000u); // past a response buffer: trailers wait for every piece
    CHECK_EQ(s.got, std::string(40000, 'b'));
    CHECK_EQ(f.h.trailers_added, 6); // more than http's inline_trailers: no fixed count
    CHECK_EQ(f.h.trailers_refused, 2);
    CHECK_EQ(s.trailers, "x-trailer-0: value 0\nx-trailer-1: value 1\nx-trailer-2: value 2\n"
                         "x-trailer-3: value 3\nx-trailer-4: value 4\nx-trailer-5: value 5\n");
    CHECK_EQ(s.heads, 2);
    CHECK(s.ended_by_trailers);
    CHECK_EQ(s.length, std::string_view(path) == "/trailers" ? "40000" : "");
    CHECK_EQ(f.sstats.oversized_heads, 0u);
  }
}

TEST_CASE("h2 streaming: a streamed response with no body sends its head, then its trailers "
          "with END_STREAM") {
  stream_fixture<streaming_h> f;
  f.start();
  peer_stream& s = open(f.st, "GET", "/trailers-only", 0);
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK_EQ(s.status, 200);
  CHECK_EQ(s.got, "");
  CHECK_EQ(s.heads, 2); // the head did not end the stream
  CHECK(s.ended_by_trailers);
  CHECK(s.trailers.find("x-trailer-5: value 5\n") != std::string::npos);
}

TEST_CASE("h2 streaming: a HEAD request's streamed response drops its trailers with its body") {
  stream_fixture<streaming_h> f;
  f.start();
  peer_stream& s = open(f.st, "HEAD", "/trailers", 0);
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK_EQ(s.status, 200);
  CHECK_EQ(s.got, "");
  CHECK_EQ(s.heads, 1);
  CHECK_EQ(s.trailers, "");
  CHECK(!s.reset);
}

TEST_CASE("h2 streaming: trailers over the response room reset the stream, counted, and the "
          "connection goes on") {
  stream_fixture<streaming_h> f;
  f.start();
  // More rounds than the connection has stream slots: each reset stream's slot comes back.
  constexpr std::size_t rounds = http2::connection_storage<>::max_streams + 2;
  for (std::size_t i = 0; i < rounds; ++i) {
    peer_stream& s = open(f.st, "GET", "/trailers-huge", 0);
    REQUIRE(f.until([&] { return s.ended; }));
    CHECK_EQ(f.h.trailers_added, 1); // kept: the bound is the trailer section's, at its end
    CHECK(s.reset);
    CHECK(s.code == http2::error_code::internal_error);
    CHECK_EQ(s.trailers, "");
    CHECK_EQ(f.sstats.oversized_heads, i + 1);
  }
  peer_stream& next = open(f.st, "GET", "/fast", 0);
  REQUIRE(f.until([&] { return next.ended; }));
  CHECK_EQ(text(next), "read 0");
}

TEST_CASE("h2 streaming: a handler's failure_response answers its throw before its head, with "
          "a content-length and none of what it wrote; after its head the stream is reset") {
  stream_fixture<answering_streaming_h> f;
  f.start();
  pump_state& st = f.st;
  peer_stream& early = open(st, "GET", "/throw", 0);
  peer_stream& written = open(st, "GET", "/throw-written", 0);
  peer_stream& late = open(st, "GET", "/throw-late", 0);
  peer_stream& aborted = open(st, "GET", "/abort-throw", 0);
  REQUIRE(f.until([&] { return early.ended && written.ended && late.ended && aborted.ended; }));
  for (const peer_stream* s : {&early, &written}) {
    CHECK_EQ(s->status, 503);
    CHECK_EQ(s->got, "sorry");
    CHECK_EQ(s->length, "5");
    CHECK(!s->reset);
    CHECK(s->fields.find("retry-after: 5\n") != std::string::npos);
    CHECK(s->fields.find("x-leak") == std::string::npos);
  }
  CHECK(early.fields.find("x-failed: /throw\n") != std::string::npos);
  CHECK(written.fields.find("x-failed: /throw-written\n") != std::string::npos);
  CHECK_EQ(written.got.find("secret"), std::string::npos);
  CHECK(late.reset);
  CHECK(late.code == http2::error_code::internal_error);
  CHECK_EQ(late.got.find("sorry"), std::string::npos);
  CHECK(aborted.reset); // abort() then a throw: reset, failure_response not asked
  CHECK(aborted.code == http2::error_code::internal_error);
  CHECK_EQ(f.h.answered, 2);
  CHECK(f.h.emptied);
  CHECK_EQ(f.h.failures, 4);
  CHECK_EQ(f.sstats.handler_failures, 4u);
  // The connection goes on.
  peer_stream& next = open(st, "GET", "/fast", 0);
  REQUIRE(f.until([&] { return next.ended; }));
  CHECK_EQ(text(next), "read 0");
}

TEST_CASE("h2 streaming: a handler that throws after its body failed is answered by its "
          "failure_response, not the body's status") {
  stream_fixture<answering_streaming_h> f;
  f.scfg.limits.max_body = 100000;
  f.start();
  peer_stream& post = open(f.st, "POST", "/read-throw", 300000); // no content-length
  REQUIRE(f.until([&] { return post.ended; }));
  CHECK_EQ(post.status, 503);
  CHECK_EQ(post.got, "sorry");
  CHECK_EQ(f.sstats.body_too_large, 1u);
  CHECK_EQ(f.h.answered, 1);
}

TEST_CASE("h2 streaming: a HEAD whose handler throws gets failure_response's head, its "
          "content-length that of the body, and no body") {
  stream_fixture<answering_streaming_h> f;
  f.start();
  peer_stream& head = open(f.st, "HEAD", "/throw", 0);
  REQUIRE(f.until([&] { return head.ended; }));
  CHECK_EQ(head.status, 503);
  CHECK_EQ(head.length, "5");
  CHECK_EQ(head.got, "");
  CHECK(!head.reset);
  CHECK_EQ(f.h.answered, 1);
}

TEST_CASE("h2 streaming: a failure answer takes the buffer the handler's unsent response held "
          "when every other response buffer is in use") {
  stream_fixture<answering_streaming_h> f;
  std::vector<lease> held;
  for (int i = 0; i < 5; ++i)
    held.push_back(f.resp_pool.try_acquire());
  REQUIRE(!held.back().empty());
  f.start();
  peer_stream& written = open(f.st, "GET", "/throw-written", 0);
  REQUIRE(f.until([&] { return written.ended; }));
  CHECK_EQ(written.status, 503);
  CHECK_EQ(written.got, "sorry");
  CHECK_EQ(f.h.answered, 1);
  CHECK_EQ(f.sstats.no_response_buffer, 0u);
}

TEST_CASE("h2 streaming: with no response buffer, a throw before the head is not handed to "
          "failure_response but answered 500, and counted") {
  stream_fixture<answering_streaming_h> f;
  std::vector<lease> held;
  for (lease l = f.resp_pool.try_acquire(); !l.empty(); l = f.resp_pool.try_acquire()) {
    REQUIRE(held.size() < 6u);
    held.push_back(std::move(l));
  }
  f.start();
  peer_stream& early = open(f.st, "GET", "/throw", 0);
  REQUIRE(f.until([&] { return early.ended; }));
  CHECK_EQ(early.status, 500);
  CHECK_EQ(early.got, "");
  CHECK_EQ(f.h.answered, 0);
  CHECK_EQ(f.h.failures, 1);
  CHECK_EQ(f.sstats.no_response_buffer, 1u);
}

TEST_CASE("h2 streaming: a HEAD request whose handler took the arena into a local and freed "
          "it is answered without content") {
  // The head is in the arena the handler freed (the test memory overwrites a block given
  // back): whether writes are dropped is known without it.
  alloc::testing::test_memory memory;
  stream_fixture<streaming_h> f;
  f.memory = &memory.memory();
  f.start();
  pump_state& st = f.st;
  peer_stream& head = open(st, "HEAD", "/take-early", 0);
  peer_stream& get = open(st, "GET", "/take-early", 0);
  REQUIRE(f.until([&] { return head.ended && get.ended; }));
  CHECK_EQ(head.status, 200);
  CHECK_EQ(head.got, "");
  CHECK_EQ(get.got, "abc");
}

TEST_CASE("h2 streaming: a handler that took the arena into a local and threw gives "
          "on_failure an empty head") {
  alloc::testing::test_memory memory;
  stream_fixture<streaming_h> f;
  f.memory = &memory.memory();
  f.start();
  pump_state& st = f.st;
  peer_stream& thrower = open(st, "GET", "/take-throw", 0);
  REQUIRE(f.until([&] { return thrower.ended; }));
  CHECK_EQ(thrower.status, 500);
  CHECK_EQ(f.h.failures, 1);
  CHECK_EQ(f.h.failed_target_size, 0u);
  f.h.failed_target_size = SIZE_MAX;
  peer_stream& late = open(st, "POST", "/take-late-throw", 1000); // taken at the body's end
  REQUIRE(f.until([&] { return late.ended; }));
  CHECK_EQ(late.status, 500);
  CHECK_EQ(f.h.failures, 2);
  CHECK_EQ(f.h.failed_target_size, 0u);
}

TEST_CASE("h2 pulling: an awaited handler that pulls the body reads one many times the "
          "connection buffer") {
  stream_fixture<pulling_h> f;
  f.start();
  pump_state& st = f.st;
  peer_stream& post = open(st, "POST", "/p", 300000);
  peer_stream& get = open(st, "GET", "/g", 0);
  REQUIRE(f.until([&] { return post.ended && get.ended; }));
  CHECK_EQ(text(post), "read 300000");
  CHECK_EQ(text(get), "read 0");
}

TEST_CASE("h2 pulling: a body over max_body is answered 413 instead of the handler's response") {
  stream_fixture<pulling_h> f;
  f.scfg.limits.max_body = 100000;
  f.start();
  pump_state& st = f.st;
  peer_stream& post = open(st, "POST", "/p", 300000);
  REQUIRE(f.until([&] { return post.ended; }));
  CHECK_EQ(post.status, 413);
}

namespace {

// A handler that picks its kind per request (http::mixed_handler): paths under /s/ stream,
// the others are awaited and answer "awaited <path> <body bytes>" (the body buffered, or,
// with `Pulls`, pulled). /s/now writes "streamed"; /s/wait writes "a", flushes, sleeps a
// minute unless its stop comes first, then writes "b".
template <bool Pulls>
struct mixed_t {
  static constexpr bool pulls_body = Pulls;
  exec::executor* ex = nullptr;
  int awaited_calls = 0, streamed_calls = 0;
  bool stopped = false, ended = false;
  bool streams(const http::request_head& head) const noexcept {
    return head.target.starts_with("/s/");
  }
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    ++awaited_calls;
    std::uint64_t n = rq.body.size();
    if (http::body_stream* b = rq.streamed_body(); b != nullptr) {
      for (;;) {
        auto piece = co_await b->read();
        if (!piece || piece->empty())
          break;
        n += piece->size();
      }
    }
    (void)rs.write("awaited ");
    (void)rs.write(rq.path());
    (void)rs.write(" ");
    (void)rs.write_number(n);
  }
  vtr::task<void> stream(const http::request_head& head, auto& body, auto& out) {
    ++streamed_calls;
    for (;;) {
      auto piece = co_await body.read();
      if (!piece || piece->empty())
        break;
    }
    if (head.target == "/s/now") {
      (void)co_await out.write(std::string_view("streamed"));
    } else {
      (void)co_await out.write(std::string_view("a"));
      (void)co_await out.flush();
      const auto slept = co_await ex->sleep_for(seconds(60), out.stop());
      stopped = !slept.has_value();
      (void)co_await out.write(std::string_view("b"));
    }
    ended = true;
  }
};
using mixed_h = mixed_t<false>;

} // namespace

TEST_CASE("h2 mixed: a mixed handler streams the requests it claims and buffers the others") {
  CHECK(http::mixed_handler<mixed_h>);
  CHECK(!http::mixed_handler<streaming_h>);
  stream_fixture<mixed_h> f;
  f.start();
  pump_state& st = f.st;
  peer_stream& post = open(st, "POST", "/a", 100);
  peer_stream& now = open(st, "GET", "/s/now", 0);
  REQUIRE(f.until([&] { return post.ended && now.ended; }));
  CHECK_EQ(text(post), "awaited /a 100");
  CHECK_EQ(text(now), "streamed");
  CHECK_EQ(f.h.awaited_calls, 1);
  CHECK_EQ(f.h.streamed_calls, 1);
}

TEST_CASE("h2 mixed: a mixed handler that pulls bodies streams the requests it claims and pulls "
          "the others' bodies") {
  stream_fixture<mixed_t<true>> f;
  f.start();
  pump_state& st = f.st;
  peer_stream& post = open(st, "POST", "/a", 300000);
  peer_stream& now = open(st, "GET", "/s/now", 0);
  REQUIRE(f.until([&] { return post.ended && now.ended; }));
  CHECK_EQ(text(post), "awaited /a 300000");
  CHECK_EQ(text(now), "streamed");
  CHECK_EQ(f.h.streamed_calls, 1);
}

TEST_CASE("h2 mixed: a streamed request's stop is requested at its RST_STREAM") {
  stream_fixture<mixed_h> f;
  f.start();
  pump_state& st = f.st;
  peer_stream& wait = open(st, "GET", "/s/wait", 0);
  REQUIRE(f.until([&] { return wait.got == "a"; }));
  CHECK(!f.h.stopped);
  const instant reset_at = f.w.now();
  f.peer->c.reset(wait.id, http2::error_code::cancel);
  wait.reset = true;
  st.wake();
  REQUIRE(f.until([&] { return f.h.ended; }));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - reset_at < seconds(1));
  peer_stream& next = open(st, "GET", "/x", 0); // the connection goes on
  REQUIRE(f.until([&] { return next.ended; }));
  CHECK_EQ(text(next), "awaited /x 0");
}

TEST_CASE("h2 mixed: a streamed request's stop is requested when the peer closes") {
  stream_fixture<mixed_h> f;
  f.start();
  pump_state& st = f.st;
  peer_stream& wait = open(st, "GET", "/s/wait", 0);
  REQUIRE(f.until([&] { return wait.got == "a"; }));
  const instant closed_at = f.w.now();
  f.pump_stop.request_cancel();
  REQUIRE(f.until([&] { return st.closed; }));
  f.client->close();
  REQUIRE(f.until([&] { return f.h.ended; }));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - closed_at < seconds(1));
}

TEST_CASE("h2 streaming: a streamed response takes more added fields than inline_fields") {
  stream_fixture<streaming_h> f;
  f.start();
  peer_stream& s = open(f.st, "GET", "/many-fields", 0);
  REQUIRE(f.until([&] { return s.ended; }));
  CHECK(std::size(streaming_h::many_names) > http::response_fields::inline_fields);
  CHECK_EQ(f.h.fields_added, static_cast<int>(std::size(streaming_h::many_names)));
  CHECK_EQ(s.status, 200);
  CHECK_EQ(s.got, "ok");
  std::string want = "content-type: text/plain\nserver: vtr\n";
  for (const char* name : streaming_h::many_names)
    want += std::string(name) + ": v\n";
  CHECK_EQ(s.fields, want);
  CHECK_EQ(s.trailers, "x-after: t\n");
  CHECK_EQ(f.sstats.oversized_heads, 0u);
}

// --- the whole-request deadline (server_config::request_timeout) -----------------------

namespace {

// A buffered handler: answers "got N" with the body's size.
struct buffered_h {
  exec::executor* ex = nullptr;
  void operator()(const http::request& rq, http::response& rs) {
    rs.write("got ");
    rs.write_number(rq.body.size());
  }
};

// Lets `s`'s body out `step` bytes at a time, one every `every`, at most `rounds` times or
// until it ends: a client that sends a frame before each read_timeout and never finishes.
task<void> trickle(exec::executor& ex, pump_state& st, peer_stream& s, std::uint64_t step,
                   duration every, int rounds) {
  s.stop_at = 0;
  for (int i = 0; i < rounds && !s.ended; ++i) {
    (void)co_await ex.sleep_for(every);
    s.stop_at += step;
    st.wake();
  }
}

// Sets `passed` after `wait`: virtual time moves on with no other event due.
task<void> after(exec::executor& ex, duration wait, bool& passed) {
  (void)co_await ex.sleep_for(wait);
  passed = true;
}

// A request trickled in before each read_timeout under a request_timeout, beside a request
// answered in full before it and one opened after: the trickled one is answered 408 at its
// deadline, the others as usual (`other_text`: a GET of `path`), the connection not timed out.
template <class H>
void trickled_past_deadline(std::string_view path, std::string_view other_text) {
  stream_fixture<H> f;
  f.scfg.read_timeout = milliseconds(500);
  f.scfg.request_timeout = seconds(2);
  f.start();
  pump_state& st = f.st;
  peer_stream& slow = open(st, "POST", path, 100000);
  const instant opened = f.w.now();
  f.ex.spawn(trickle(f.ex, st, slow, 100, milliseconds(200), 100));
  peer_stream& quick = open(st, "POST", path, 1000);
  REQUIRE(f.until([&] { return quick.ended; }));
  CHECK_EQ(quick.status, 200);
  REQUIRE(f.until([&] { return slow.ended; }));
  const duration took = f.w.now() - opened;
  CHECK_EQ(slow.status, 408);
  CHECK(took >= seconds(2));
  CHECK(took < seconds(2) + milliseconds(300));
  CHECK(slow.sent > 0u);
  CHECK(slow.sent < slow.size);
  CHECK_EQ(f.sstats.request_timeouts, 1u);
  CHECK_EQ(f.sstats.timeouts, 0u);
  peer_stream& after = open(st, "GET", path, 0); // the connection goes on
  REQUIRE(f.until([&] { return after.ended; }));
  CHECK_EQ(after.status, 200);
  CHECK_EQ(text(after), other_text);
  CHECK_EQ(f.sstats.request_timeouts, 1u);
}

} // namespace

TEST_CASE("h2 deadline: a buffered body trickled in before each read_timeout is answered 408 at "
          "request_timeout, and the connection goes on") {
  trickled_past_deadline<buffered_h>("/count", "got 0");
}

TEST_CASE("h2 deadline: a streamed body trickled in before each read_timeout fails its reader "
          "at request_timeout, answered 408") {
  trickled_past_deadline<streaming_h>("/count", "read 0");
}

TEST_CASE("h2 deadline: a mixed handler's buffered request trickled in is answered 408 at "
          "request_timeout") {
  trickled_past_deadline<mixed_h>("/a", "awaited /a 0");
}

TEST_CASE("h2 deadline: with no request_timeout a request trickled in for longer still "
          "completes") {
  stream_fixture<buffered_h> f;
  f.scfg.read_timeout = milliseconds(500);
  CHECK(f.scfg.request_timeout == duration{}); // none by default
  f.start();
  pump_state& st = f.st;
  peer_stream& slow = open(st, "POST", "/count", 3000);
  const instant opened = f.w.now();
  f.ex.spawn(trickle(f.ex, st, slow, 100, milliseconds(200), 100));
  REQUIRE(f.until([&] { return slow.ended; }, seconds(30)));
  CHECK(f.w.now() - opened >= seconds(6)); // 30 steps of 200 ms
  CHECK_EQ(slow.status, 200);
  CHECK_EQ(text(slow), "got 3000");
  CHECK_EQ(f.sstats.request_timeouts, 0u);
}

TEST_CASE("h2 deadline: a request ended before request_timeout is answered as usual, and the "
          "deadline does not end the connection after") {
  stream_fixture<buffered_h> f;
  f.scfg.read_timeout = seconds(5);
  f.scfg.request_timeout = seconds(1);
  f.start();
  pump_state& st = f.st;
  peer_stream& post = open(st, "POST", "/count", 500);
  REQUIRE(f.until([&] { return post.ended; }));
  CHECK_EQ(text(post), "got 500");
  // The stale deadline passes while the connection is idle: it goes on.
  REQUIRE(!f.until([&] { return st.closed; }, seconds(3)));
  peer_stream& next = open(st, "GET", "/count", 0);
  REQUIRE(f.until([&] { return next.ended; }));
  CHECK_EQ(text(next), "got 0");
  CHECK_EQ(f.sstats.request_timeouts, 0u);
}

TEST_CASE("h2 deadline: a streamed body that stops arriving is answered 408 at request_timeout, "
          "before read_timeout") {
  // The handler runs (no read deadline of the connection's own) and its reader waits up to
  // read_timeout: the request's deadline comes first.
  stream_fixture<streaming_h> f;
  f.scfg.read_timeout = seconds(10);
  f.scfg.request_timeout = seconds(1);
  f.start();
  peer_stream& post = open(f.st, "POST", "/count", 100000);
  post.stop_at = 1000;
  const instant opened = f.w.now();
  REQUIRE(f.until([&] { return post.ended; }, seconds(30)));
  CHECK_EQ(post.status, 408);
  CHECK(f.w.now() - opened < seconds(1) + milliseconds(100));
  REQUIRE(f.h.seen_.size() == 1u);
  CHECK(f.h.seen_[0].error == io::error::timed_out);
  CHECK_EQ(f.sstats.request_timeouts, 1u);
}

TEST_CASE("h2 deadline: a buffered body that stops arriving is answered 408 at request_timeout, "
          "before read_timeout, and the connection goes on") {
  stream_fixture<buffered_h> f;
  f.scfg.read_timeout = seconds(10);
  f.scfg.request_timeout = seconds(1);
  f.start();
  peer_stream& post = open(f.st, "POST", "/count", 100000);
  post.stop_at = 1000;
  const instant opened = f.w.now();
  REQUIRE(f.until([&] { return post.ended; }, seconds(30)));
  CHECK_EQ(post.status, 408);
  CHECK(f.w.now() - opened < seconds(1) + milliseconds(100));
  peer_stream& next = open(f.st, "GET", "/count", 0);
  REQUIRE(f.until([&] { return next.ended; }));
  CHECK_EQ(text(next), "got 0");
  CHECK_EQ(f.sstats.timeouts, 0u);
}

TEST_CASE("h2 deadline: requests opened at different times are each answered at their own "
          "deadline") {
  stream_fixture<buffered_h> f;
  f.scfg.read_timeout = seconds(10);
  f.scfg.request_timeout = seconds(2);
  f.start();
  pump_state& st = f.st;
  // A request that ends at once leaves the earliest deadline behind it; the two after it
  // are still arriving when it passes.
  peer_stream& quick = open(st, "POST", "/count", 100);
  REQUIRE(f.until([&] { return quick.ended; }));
  const instant start = f.w.now();
  bool passed = false;
  f.ex.spawn(after(f.ex, milliseconds(500), passed));
  REQUIRE(f.until([&] { return passed; }));
  peer_stream& first = open(st, "POST", "/count", 100000);
  first.stop_at = 1000;
  const instant first_opened = f.w.now();
  passed = false;
  f.ex.spawn(after(f.ex, milliseconds(500), passed));
  REQUIRE(f.until([&] { return passed; }));
  peer_stream& second = open(st, "POST", "/count", 100000);
  second.stop_at = 1000;
  const instant second_opened = f.w.now();
  CHECK(second_opened - start >= seconds(1));
  REQUIRE(f.until([&] { return first.ended; }, seconds(30)));
  CHECK(f.w.now() - first_opened < seconds(2) + milliseconds(100));
  REQUIRE(f.until([&] { return second.ended; }, seconds(30)));
  CHECK(f.w.now() - second_opened < seconds(2) + milliseconds(100));
  CHECK_EQ(first.status, 408);
  CHECK_EQ(second.status, 408);
  CHECK_EQ(f.sstats.request_timeouts, 2u);
}

TEST_CASE("h2 deadline: a request whose body ended in time is not cut off while its handler "
          "runs past request_timeout") {
  stream_fixture<streaming_h> f;
  f.scfg.request_timeout = seconds(1);
  f.start();
  peer_stream& hold = open(f.st, "POST", "/hold", 1000);
  REQUIRE(f.until([&] { return hold.end_sent; }));
  REQUIRE(!f.until([&] { return hold.ended; }, seconds(3))); // held past the deadline
  f.h.released = true;
  REQUIRE(f.until([&] { return hold.ended; }));
  CHECK_EQ(hold.status, 200);
  CHECK_EQ(text(hold), "read 1000");
  CHECK_EQ(f.sstats.request_timeouts, 0u);
}

TEST_CASE("h2 deadline: server_config refuses a negative request_timeout") {
  http2::server_config cfg;
  CHECK(cfg.valid());
  cfg.request_timeout = milliseconds(1);
  CHECK(cfg.valid());
  cfg.request_timeout = duration{} - milliseconds(1);
  CHECK(!cfg.valid());
}

// --- answers to a request still arriving --------------------------------------------------

namespace {

// A buffered handler whose GET /0 and /1 responses each carry an x-long field of 3900
// octets, a different one each (the second not indexed by the first), so two heads leave
// an 8 KB output buffer a few hundred octets; any other path answers "got N".
struct long_heads_h {
  exec::executor* ex = nullptr;
  std::array<std::string, 2> values; // borrowed by add_field until the head is written
  long_heads_h() {
    for (std::size_t i = 0; i < values.size(); ++i) // Z: 8 bits in Huffman, sent as a literal
      values[i] = std::string(1, static_cast<char>('a' + i)) + std::string(3899, 'Z');
  }
  void operator()(const http::request& rq, http::response& rs) {
    const std::string_view path = rq.head.target;
    if (path.size() == 2 && (path[1] == '0' || path[1] == '1'))
      (void)rs.add_field("x-long", values[static_cast<std::size_t>(path[1] - '0')]);
    rs.write("got ");
    rs.write_number(rq.body.size());
  }
};

} // namespace

TEST_CASE("h2 answers: 431s to requests still arriving, after heads that nearly filled the "
          "output, are each answered, not reset") {
  // In one write: two GETs whose heads (each made room for: they end their requests) leave
  // the 8 KB output buffer a few hundred octets, then POSTs whose fields are over
  // max_header_list_size, each answered 431 as its HEADERS is read, before its body: more
  // than that room before the pass ends (at resets_owed_bound owed resets), so each makes
  // room first.
  stream_fixture<long_heads_h, 8192> f;
  f.scfg.protocol.max_header_list_size = 200; // the GETs' fields fit, the POSTs' do not
  f.start();
  pump_state& st = f.st;
  std::vector<peer_stream*> gets;
  for (int i = 0; i < 2; ++i)
    gets.push_back(&open(st, "GET", std::string("/") + static_cast<char>('0' + i), 0));
  std::vector<peer_stream*> posts;
  for (int i = 0; i < 96; ++i)
    posts.push_back(&open(st, "POST", "/upload-of-a-rather-long-name-to-pass-the-limit", 20));
  REQUIRE(f.until([&] {
    for (const peer_stream* s : gets)
      if (!s->ended)
        return false;
    return true;
  }));
  for (const peer_stream* s : gets) {
    CHECK_EQ(s->status, 200);
    CHECK(s->fields.find("x-long: ") != std::string::npos);
  }
  REQUIRE(f.until([&] {
    for (const peer_stream* s : posts)
      if (!s->ended)
        return false;
    return true;
  }));
  CHECK_EQ(f.sstats.too_large, 96u);
  std::size_t answered = 0, internal = 0;
  for (const peer_stream* s : posts) {
    answered += s->status == 431 ? 1 : 0;
    internal += s->reset && s->code == http2::error_code::internal_error ? 1 : 0;
  }
  CHECK_EQ(answered, 96u);
  CHECK_EQ(internal, 0u);
}

// --- a graceful stop (RFC 9113 6.8) --------------------------------------------------------

TEST_CASE("h2 stop: a stream in flight at the server's stop is refused, retryable, and the "
          "connection closes at the PING's ACK") {
  stream_fixture<buffered_h> f;
  f.scfg.linger = seconds(2);
  f.start();
  pump_state& st = f.st;
  peer_stream& first = open(st, "GET", "/a", 0);
  REQUIRE(f.until([&] { return first.ended; }));
  CHECK_EQ(first.status, 200);
  f.stop.request_cancel(); // the first GOAWAY (2^31-1) and a PING go before the next arrives
  const instant stopped = f.w.now();
  peer_stream& late = open(st, "GET", "/b", 0);
  REQUIRE(f.until([&] { return late.ended && f.sstats.active == 0; }));
  CHECK(late.reset);
  CHECK(late.code == http2::error_code::refused_stream); // not processed: the client retries
  CHECK_EQ(f.sstats.refused_stopping, 1u);
  CHECK_EQ(f.sstats.requests, 1u);
  CHECK(f.peer->c.peer_going_away());
  // At the ACK, then the close's drain of linger (2 s): not a second linger for the ACK.
  CHECK(f.w.now() - stopped < seconds(3));
  CHECK_EQ(f.sstats.timeouts, 0u);
}

TEST_CASE("h2 stop: a client that never acknowledges the PING gets the final GOAWAY after "
          "linger") {
  stream_fixture<buffered_h> f;
  f.scfg.linger = seconds(2);
  f.start();
  pump_state& st = f.st;
  peer_stream& first = open(st, "GET", "/a", 0);
  REQUIRE(f.until([&] { return first.ended; }));
  f.pump_stop.request_cancel(); // nothing more is read: no ACK
  REQUIRE(f.until([&] { return st.closed; }));
  const instant stopped = f.w.now();
  f.stop.request_cancel();
  REQUIRE(f.until([&] { return f.sstats.active == 0; }, seconds(30)));
  const duration took = f.w.now() - stopped;
  // linger (2 s) for the ACK, then the close's drain of linger: not idle_timeout.
  CHECK(took >= seconds(4));
  CHECK(took < seconds(6));
  CHECK_EQ(f.sstats.timeouts, 0u);
}
