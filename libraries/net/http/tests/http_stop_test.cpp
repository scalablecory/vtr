// What a stopped server still sends, and until when: a handler's last word, an answer that the stop
// finds in the middle of a send, a request body that is not all there, a client that reads slowly
// or nothing, and how long the connection stays afterwards. Over simulated streams with a virtual
// clock, for every kind of handler: streaming, mixed, pulling, awaited and buffered.
#include "http_fixture.hpp"
#include <stdexcept>
#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>

namespace {

// What the pages saw, and how they write.
struct seen {
  exec::executor* ex = nullptr;
  io::write_level level = io::write;
  int returned = 0, turns = 0;
  bool said = true;            // what the last write answered
  bool canceled = false;       // the body's read said that the server stops
  std::size_t read = 0;        // bytes of the body
  frame_set* frames = nullptr; // the connection's, for the page that has some refused
};

// An answer with the calls of a streamed response, so that each page is written once.
struct whole_answer {
  http::response* rs;
  std::uint16_t& status = rs->status;
  task<bool> write(std::string_view text, io::write_level = io::write) {
    co_return rs->write(text);
  }
  task<bool> write_borrowed(std::span<const std::byte> data) {
    co_return rs->write({reinterpret_cast<const char*>(data.data()), data.size()});
  }
  bool add_field(std::string_view name, std::string_view value) {
    return rs->add_field(name, value);
  }
};

// The pages that answer piece by piece while they read, and end when a read fails.
constexpr bool echoes(std::string_view path) { return path.starts_with("/echo"); }

// The pages. What each does stands beside its path.
template <class Body, class Out>
task<void> page(seen& h, std::string_view path, io::cancel_token stop, Body* body, Out& out) {
  if (path == "/last-word") { // one when it is stopped
    (void)co_await out.write(std::string(3000, '#'), io::flush);
    (void)co_await h.ex->sleep_for(seconds(600), stop);
    h.said = co_await out.write("bye", h.level);
  } else if (path == "/late-word") { // the same, 40 s after that
    (void)co_await out.write(std::string(3000, '#'), io::flush);
    (void)co_await h.ex->sleep_for(seconds(600), stop);
    (void)co_await h.ex->sleep_for(seconds(40));
    h.said = co_await out.write("bye", h.level);
  } else if (path == "/late-lent") { // the same behind more lent text than a buffer holds
    const std::string before(20'000, '#');
    (void)co_await out.write_borrowed(std::as_bytes(std::span(before)));
    (void)co_await h.ex->sleep_for(seconds(600), stop);
    (void)co_await h.ex->sleep_for(seconds(40));
    h.said = co_await out.write("bye", h.level);
  } else if (path == "/long") { // more than a buffer, at once
    h.said = co_await out.write(std::string(60'000, '#'), h.level);
  } else if (path == "/three" || path == "/three-now") { // three long words when it is stopped
    if (path == "/three")
      (void)co_await h.ex->sleep_for(seconds(600), stop);
    for (int i = 0; i < 3 && h.said; ++i) {
      h.said = co_await out.write(std::string(40'000, '#'), h.level);
      h.turns += h.said;
    }
  } else if (path == "/endless") { // does not listen to its stop
    while (h.said && h.turns < 100'000) {
      h.said = co_await out.write(std::string(1000, 'e'), h.level);
      ++h.turns;
      (void)co_await h.ex->sleep_for(milliseconds(10));
    }
  } else if (path == "/unread") { // answers, and leaves the body where it is
    h.said = co_await out.write("not today");
  } else if (path == "/waits") { // nothing before its stop
    (void)co_await h.ex->sleep_for(seconds(600), stop);
    h.said = co_await out.write("bye", h.level);
  } else if (path == "/quick") {
    h.said = co_await out.write("quick", h.level);
  } else if (path == "/refused") { // a flush with one of its frames refused, then as /late-word
    (void)co_await out.write("#", io::flush);
    h.frames->refuse_after = static_cast<std::size_t>(h.turns);
    h.frames->refusals = 1;
    try {
      (void)co_await out.write("#", io::flush);
    } catch (const vtr::out_of_space&) {
    }
    h.frames->refusals = 0;
    (void)co_await h.ex->sleep_for(seconds(600), stop);
    (void)co_await h.ex->sleep_for(seconds(40));
    h.said = co_await out.write("bye", h.level);
  } else { // /reads, /quiet, /status-alone, /throws, /echo: what came of the body
    if (path == "/waits-first")
      (void)co_await h.ex->sleep_for(seconds(600), stop);
    if (path == "/created") // both before anything is read
      out.status = 201;
    if (path == "/fielded")
      (void)out.add_field("Cache-Control", "no-store");
    for (;;) {
      const auto piece = co_await body->read();
      if (!piece) {
        h.canceled = piece.error() == io::error::canceled;
        break;
      }
      if (piece->empty())
        break;
      h.read += piece->size();
      if (echoes(path)) // (/echo-kept leaves it in the response's buffer)
        h.said = co_await out.write(
            std::string_view(reinterpret_cast<const char*>(piece->data()), piece->size()),
            path == "/echo-kept" ? io::more : io::flush);
    }
    if constexpr (requires { out.finish(); })
      if (path == "/echo-finishes")
        h.said = co_await out.finish();
    if (path == "/throws")
      throw std::runtime_error("planted");
    if (path == "/twice") { // asks once more after its answer
      h.said = co_await out.write("read twice");
      (void)co_await body->read();
    } else if (path == "/status-alone")
      out.status = 409;
    else if (path == "/echo-status") // whose head has gone
      out.status = 500;
    else if (path != "/quiet" && path != "/fielded" && path != "/created" && !echoes(path))
      h.said = co_await out.write("read " + std::to_string(h.read));
  }
  ++h.returned;
}

struct streams : seen {
  task<void> stream(const http::request_head& head, auto& body, auto& out) {
    co_await page(*this, head.target, out.stop(), &body, out);
  }
};
struct awaits : seen {
  task<void> operator()(const http::request& rq, http::response& rs) {
    whole_answer out{&rs};
    co_await page(*this, rq.path(), rq.stop(), rq.streamed_body(), out);
  }
};
struct pulls : awaits {
  static constexpr bool pulls_body = true;
};
struct mixes : awaits {
  bool streams(const http::request_head& head) const noexcept { return head.target != "/awaited"; }
  task<void> stream(const http::request_head& head, auto& body, auto& out) {
    co_await page(*this, head.target, out.stop(), &body, out);
  }
};
struct plain : seen {
  void operator()(const http::request&, http::response& rs) {
    said = rs.write(std::string(60'000, '#'));
    ++returned;
  }
};

std::string get(std::string_view path) {
  return "GET " + std::string(path) + " HTTP/1.1\r\nHost: a\r\n\r\n";
}
// 4 of the 100 bytes that a head declares.
std::string half(std::string_view path, std::string_view field = {}) {
  return "POST " + std::string(path) + " HTTP/1.1\r\nHost: a\r\nContent-Length: 100\r\n" +
         std::string(field) + "\r\n" + (field.empty() ? "half" : "");
}

// A connection and its client, which reads what the pipe holds every `gap`; the server stops
// `stop_after` the request.
template <class Handler>
struct stop_twin : fixture_t<Handler, 16384> {
  sim::legacy::stream_config wire;
  duration stop_after = seconds(1), gap{};
  bool reads = true;
  std::string got;
  frame_set own_frames;
  instant last{};             // when the client read the last piece
  instant stopped{}, ended{}; // the connection's end, at the server
  bool served = false, was_reset = false;
  io::cancel_source cut;
  duration cut_after{}; // server_config::cut is requested then; never when 0
  instant cut_at{};

  stop_twin() {
    this->h.ex = &this->ex;
    this->h.frames = &own_frames;
    // The handler's own limits are not what a case is about.
    this->cfg.body_timeout = seconds(3600);
  }
  static task<void> serves(stop_twin* f, sim::legacy::stream server) {
    co_await http::serve_connection(std::move(server), f->ex, f->conn_pool, f->resp_pool, f->h,
                                    f->cfg, f->stats, f->stop.token(), f->own_frames);
    f->ended = f->ex.now();
    f->served = true;
  }
  static task<void> stops(stop_twin* f) {
    (void)co_await f->ex.sleep_for(f->stop_after);
    f->stopped = f->ex.now();
    f->stop.request_cancel();
  }
  static task<void> cuts(stop_twin* f) {
    (void)co_await f->ex.sleep_for(f->cut_after);
    f->cut_at = f->ex.now();
    f->cut.request_cancel();
  }
  task<void> talk(std::string text) {
    if (cut_after.ns != 0) {
      this->cfg.cut = cut.token();
      this->ex.spawn(cuts(this));
    }
    auto [client, server] = sim::legacy::make_stream_pair(this->b, wire);
    this->ex.spawn(serves(this, std::move(server)));
    this->ex.spawn(stops(this));
    co_await send_text(client, this->client_pool.try_acquire(), text);
    while (reads) {
      if (gap.ns != 0)
        (void)co_await this->ex.sleep_for(gap);
      auto piece = co_await client.read(this->client_pool.try_acquire());
      if (!piece.status || *piece.status == 0) {
        was_reset = !piece.status;
        break;
      }
      got.append(reinterpret_cast<const char*>(piece.buffer.bytes().data()), piece.buffer.size());
      last = this->ex.now();
    }
    // The client stays, without a word, until the server has left.
    while (!served)
      (void)co_await this->ex.sleep_for(milliseconds(10));
  }
  void ask(const std::string& text) { REQUIRE(this->run(talk(text), seconds(7200))); }
  duration after_stop() const { return ended - stopped; }
  bool whole() const { return got.ends_with("\r\n0\r\n\r\n"); } // a chunked answer with its end
};

template <class Handler>
void last_word_arrives() {
  for (const io::write_level level : {io::more, io::write, io::flush}) {
    stop_twin<Handler> f;
    f.h.level = level;
    f.ask(get("/last-word"));
    CHECK(f.h.said);
    CHECK_EQ(count(f.got, "#"), 3000u);
    CHECK_EQ(count(f.got, "bye"), 1u);
    CHECK(f.whole());
  }
}

// 60,000 bytes over a pipe that lets 20,000 through in a second, when the server stops after one.
template <class Handler>
void send_is_not_cut(const char* path) {
  for (const io::write_level level : {io::more, io::write, io::flush}) {
    stop_twin<Handler> f;
    f.h.level = level;
    f.wire.capacity = 1000;
    f.gap = milliseconds(50);
    f.ask(get(path));
    CHECK(f.h.said);
    CHECK_EQ(f.h.returned, 1);
    CHECK_EQ(count(f.got, "#"), 60'000u);
    CHECK(f.after_stop() > seconds(1)); // it was under way
  }
}

// A head that goes out after the stop, whose connection ends with its answer.
template <class Handler>
void says_close() {
  stop_twin<Handler> f;
  f.ask(get("/waits"));
  CHECK_EQ(count(f.got, "bye"), 1u);
  CHECK_EQ(count(f.got, "Connection: close\r\n"), 1u);
}

// An answer whose head went before the stop, over a pipe in which the rest is under way then.
template <class Handler>
void lingers_behind(const char* path) {
  stop_twin<Handler> f;
  f.wire.capacity = 1000;
  f.gap = milliseconds(50);
  f.ask(get(path));
  CHECK_EQ(count(f.got, "Connection: close\r\n"), 0u);
  CHECK(f.ended > f.stopped);
  CHECK(f.ended - f.last >= f.cfg.linger - milliseconds(100));
  CHECK(f.ended - f.last <= f.cfg.linger + milliseconds(100));
}

// server_config::cut while an answer goes to a client that reads nothing.
template <class Handler>
void cut_ends_a_send() {
  stop_twin<Handler> f;
  f.wire.capacity = 1000;
  f.reads = false;
  f.cut_after = seconds(5);
  f.ask(get("/long"));
  CHECK_EQ(f.h.returned, 1);
  CHECK_EQ(f.ended, f.cut_at);
}

// A page that answers as it reads, whose body the stop ends: the client has a part of the answer,
// and can tell. Without chunks (HTTP/1.0) only a reset tells it.
template <class Handler>
void echo_is_cut(const std::string& path) {
  for (const char* version : {"1.1", "1.0"}) {
    stop_twin<Handler> f;
    f.ask("POST " + path + " HTTP/" + std::string(version) +
          "\r\nHost: a\r\nContent-Length: 100\r\n\r\nhalf");
    CHECK(f.h.canceled);
    CHECK_EQ(count(f.got, "HTTP/1.1 200 OK\r\n"), 1u);
    CHECK_EQ(count(f.got, "half"), 1u);
    CHECK(!f.whole());
    const bool without_chunks = version == std::string_view("1.0");
    CHECK_EQ(f.was_reset, without_chunks);
  }
}

// A body that is not all there when the server stops, and `answer` in what the client reads.
template <class Handler>
void body_is_stopped(const std::string& request, std::string_view answer, std::size_t read = 4) {
  stop_twin<Handler> f;
  f.ask(request);
  CHECK(f.h.canceled);
  CHECK_EQ(f.h.read, read);
  CHECK_EQ(f.stats.bad_requests, 0u);
  CHECK_EQ(f.resp_pool.in_use(), 0u);
  CHECK(f.got.find("100 Continue") == std::string::npos);
  CHECK(answer.starts_with("503") || f.got.find("503") == std::string::npos);
  CHECK_EQ(count(f.got, "HTTP/1.1 "), 1u);
  CHECK(f.got.find(answer) != std::string::npos);
  CHECK_EQ(count(f.got, "Connection: close\r\n"), 1u);
}

// An answer that leaves its request's body unread, which the server is still reading when it
// stops.
template <class Handler>
void unread_body_keeps_the_answer() {
  stop_twin<Handler> f;
  f.ask(half("/unread"));
  CHECK(f.h.said);
  CHECK_EQ(count(f.got, "HTTP/1.1 200 OK\r\n"), 1u);
  CHECK(f.got.find("not today") != std::string::npos);
  CHECK_EQ(count(f.got, "Connection: close\r\n"), 1u);
  // What the client still sends must not turn the close into a reset, which drops the answer.
  CHECK_EQ(f.after_stop(), f.cfg.linger);
}

} // namespace

TEST_CASE("http stop: what a handler writes after its stop arrives, with every level") {
  last_word_arrives<streams>();
  last_word_arrives<mixes>();
}

TEST_CASE("http stop: a stop in the middle of a send cuts nothing of it") {
  send_is_not_cut<streams>("/long");
  send_is_not_cut<mixes>("/long");
  send_is_not_cut<awaits>("/long");
  send_is_not_cut<pulls>("/long");
  send_is_not_cut<plain>("/long");
}

TEST_CASE("http stop: a client that reads nothing holds a stopped server for what is left of the "
          "send's own write_timeout") {
  stop_twin<streams> f;
  f.wire.capacity = 1000;
  f.reads = false;
  f.stop_after = seconds(10);
  f.ask(get("/long"));
  CHECK(!f.h.said);
  CHECK(f.after_stop() >= seconds(19));
  CHECK(f.after_stop() <= seconds(20) + f.cfg.linger + milliseconds(20));
}

TEST_CASE("http stop: all that is sent after the stop has one write_timeout together") {
  stop_twin<streams> f; // 2,000 bytes in a second: 20 s for each of three
  f.wire.capacity = 1000;
  f.gap = milliseconds(500);
  f.ask(get("/three"));
  CHECK(!f.h.said);
  CHECK_EQ(f.h.turns, 1);
  CHECK(f.after_stop() >= seconds(30));
  CHECK(f.after_stop() <= seconds(30) + f.cfg.linger);
}

TEST_CASE("http stop: a send that the stop finds under way leaves the others the time from the "
          "stop on") {
  stop_twin<streams> f; // 60,000 bytes take 30 s less the pipe's; then the end is still to go
  f.wire.capacity = 1000;
  f.gap = milliseconds(400); // 24 s
  f.stop_after = seconds(20);
  f.ask(get("/long"));
  CHECK(f.h.said);
  CHECK_EQ(count(f.got, "#"), 60'000u);
  CHECK(f.whole());
}

TEST_CASE("http stop: what follows a send that the stop finds under way ends a write_timeout after "
          "the stop") {
  stop_twin<streams> f; // 2,000 bytes in a second: the first of three is under way
  f.wire.capacity = 1000;
  f.gap = milliseconds(500);
  f.stop_after = seconds(10);
  f.ask(get("/three-now"));
  CHECK(!f.h.said);
  CHECK(f.after_stop() >= seconds(30));
  CHECK(f.after_stop() <= seconds(30) + f.cfg.linger + milliseconds(20));
}

TEST_CASE("http stop: a writer without an end is cut a write_timeout after the stop") {
  stop_twin<streams> f;
  f.ask(get("/endless"));
  CHECK(!f.h.said);
  CHECK(!f.whole());
  CHECK(f.after_stop() >= seconds(30));
  CHECK(f.after_stop() <= seconds(30) + f.cfg.linger + milliseconds(20));
}

TEST_CASE("http stop: a first word long after the stop has a write_timeout from then") {
  stop_twin<streams> f;
  f.ask(get("/late-word"));
  CHECK(f.h.said);
  CHECK_EQ(count(f.got, "bye"), 1u);
  CHECK(f.whole());
}

TEST_CASE("http stop: a first word long after the stop arrives behind lent text too") {
  // In chunks (one gathered send), and until the close (a send of the lent bytes alone).
  for (const char* version : {"1.1", "1.0"}) {
    stop_twin<streams> f;
    f.ask("GET /late-lent HTTP/" + std::string(version) + "\r\nHost: a\r\n\r\n");
    CHECK_EQ(count(f.got, "#"), 20'000u);
    CHECK_EQ(count(f.got, "bye"), 1u);
  }
}

TEST_CASE("http stop: a handler that reads its body hears of the stop, and its answer arrives") {
  body_is_stopped<streams>(half("/reads"), "read 4");
  body_is_stopped<mixes>(half("/reads"), "read 4");
  body_is_stopped<pulls>(half("/reads"), "read 4");
}

TEST_CASE("http stop: a handler that hears of the stop and adds nothing is answered with a 503") {
  // What it said before it heard doesn't count: an added field, a status, text not yet sent.
  for (const char* path : {"/quiet", "/fielded", "/created", "/echo-kept"}) {
    body_is_stopped<streams>(half(path), "503 Service Unavailable");
    body_is_stopped<mixes>(half(path), "503 Service Unavailable");
    body_is_stopped<pulls>(half(path), "503 Service Unavailable");
  }
  body_is_stopped<pulls>(half("/echo"),
                         "503 Service Unavailable"); // whose text is never sent early
}

TEST_CASE("http stop: a streamed answer that the stop leaves without its rest is cut, not ended") {
  for (const char* path : {"/echo", "/echo-status"}) { // a status can't say it any more
    echo_is_cut<streams>(path);
    echo_is_cut<mixes>(path);
  }
}

TEST_CASE("http stop: a handler that finishes its streamed answer after the stop has it whole") {
  for (const char* version : {"1.1", "1.0"}) {
    stop_twin<streams> f;
    f.ask("POST /echo-finishes HTTP/" + std::string(version) +
          "\r\nHost: a\r\nContent-Length: 100\r\n\r\nhalf");
    CHECK(f.h.canceled);
    CHECK(f.h.said);
    CHECK_EQ(count(f.got, "half"), 1u);
    const bool in_chunks = version == std::string_view("1.1");
    CHECK_EQ(f.whole(), in_chunks);
    CHECK(!f.was_reset);
  }
}

TEST_CASE("http stop: an answer given after the stop stands though the body is asked for again") {
  body_is_stopped<streams>(half("/twice"), "read twice");
  body_is_stopped<mixes>(half("/twice"), "read twice");
  body_is_stopped<pulls>(half("/twice"), "read twice");
}

TEST_CASE("http stop: a head that goes after the stop says that the connection ends") {
  says_close<streams>();
  says_close<mixes>();
  says_close<awaits>();
  says_close<pulls>();
}

TEST_CASE("http stop: a close after an answer that the stop found under way waits for the client, "
          "which may have asked again") {
  // The heads said keep-alive: these went before the stop.
  lingers_behind<streams>("/last-word");
  lingers_behind<mixes>("/last-word");
  lingers_behind<awaits>("/long");
  lingers_behind<pulls>("/long");
  lingers_behind<plain>("/long");
}

TEST_CASE("http stop: an answer that was held for the next one goes too") {
  stop_twin<awaits> f;
  f.wire.capacity = 100; // both requests in one write; the stop finds the held answer under way
  f.gap = milliseconds(600);
  f.ask(get("/quick") + get("/waits"));
  CHECK_EQ(f.stats.batched, 1u);
  CHECK_EQ(count(f.got, "HTTP/1.1 200 OK\r\n"), 2u);
  CHECK(f.got.find("quick") < f.got.find("bye"));
  CHECK_EQ(count(f.got, "Connection: close\r\n"), 1u);
}

TEST_CASE("http stop: a send without a frame leaves the later ones their time") {
  std::size_t refused = 0;
  for (int which = 0; which < 12; ++which) {
    stop_twin<streams> f;
    f.h.turns = which;
    f.ask(get("/refused"));
    refused += f.own_frames.refused;
    CHECK(f.h.said);
    CHECK_EQ(count(f.got, "bye"), 1u);
  }
  // An optimizing Clang keeps the sends in the connection's frame: none to refuse.
  CHECK_EQ(refused > 0u, !vtr::testing::elides_awaited_frames);
}

TEST_CASE("http stop: a handler that hears of the stop and sets a status alone is answered so") {
  body_is_stopped<streams>(half("/status-alone"), "409 Conflict");
  body_is_stopped<mixes>(half("/status-alone"), "409 Conflict");
  body_is_stopped<pulls>(half("/status-alone"), "409 Conflict");
}

TEST_CASE("http stop: a handler that throws when its body is stopped is answered with a 500") {
  body_is_stopped<streams>(half("/throws"), "500 Internal Server Error");
  body_is_stopped<mixes>(half("/throws"), "500 Internal Server Error");
  body_is_stopped<pulls>(half("/throws"), "500 Internal Server Error");
}

TEST_CASE("http stop: a first read after the stop asks for no body") {
  const std::string asks = half("/waits-first", "Expect: 100-continue\r\n");
  body_is_stopped<streams>(asks, "read 0", 0);
  body_is_stopped<mixes>(asks, "read 0", 0);
  body_is_stopped<pulls>(asks, "read 0", 0);
}

TEST_CASE("http stop: what of a body was there before the stop is still read after it") {
  body_is_stopped<streams>(half("/waits-first"), "read 4");
  body_is_stopped<mixes>(half("/waits-first"), "read 4");
  body_is_stopped<pulls>(half("/waits-first"), "read 4");
}

TEST_CASE("http stop: an answer whose body the server was still discarding arrives, and the close "
          "waits for the client") {
  unread_body_keeps_the_answer<streams>();
  unread_body_keeps_the_answer<mixes>();
  unread_body_keeps_the_answer<pulls>();
}

TEST_CASE("http stop: a connection without a request ends with the stop") {
  stop_twin<plain> f;
  f.ask("");
  CHECK_EQ(f.got, "");
  CHECK_EQ(f.after_stop(), duration{});
  stop_twin<plain> kept; // one that was answered, and is idle again
  kept.ask(get("/"));
  CHECK_EQ(count(kept.got, "#"), 60'000u);
  CHECK_EQ(kept.after_stop(), duration{});
}

TEST_CASE("http stop: server_config::cut ends a send that is under way, and nothing is drained") {
  cut_ends_a_send<streams>();
  cut_ends_a_send<mixes>();
  cut_ends_a_send<awaits>();
  cut_ends_a_send<pulls>();
  cut_ends_a_send<plain>();
}

TEST_CASE(
    "http stop: a send that begins after server_config::cut sends nothing, and the connection "
    "ends with it") {
  stop_twin<streams> f;
  f.cut_after = seconds(5);
  f.ask(get("/late-word")); // 40 s after the stop
  CHECK(!f.h.said);
  CHECK_EQ(count(f.got, "#"), 3000u);
  CHECK_EQ(count(f.got, "bye"), 0u);
  CHECK(!f.whole());
  CHECK_EQ(f.after_stop(), seconds(40));
}

TEST_CASE("http stop: server_config::cut ends a connection that lingers after its answer") {
  stop_twin<streams> f;
  f.cut_after = milliseconds(1500);
  f.ask(half("/unread"));
  CHECK(f.got.find("not today") != std::string::npos);
  CHECK_EQ(f.ended, f.cut_at);
  CHECK(f.after_stop() < f.cfg.linger);
}

TEST_CASE("http stop: server_config::cut wakes no connection that waits for a request: the stop "
          "does, also at the same moment") {
  stop_twin<plain> together;
  together.cut_after = together.stop_after;
  together.ask("");
  CHECK_EQ(together.after_stop(), duration{});
  stop_twin<plain> before;
  before.cut_after = seconds(1);
  before.stop_after = seconds(5);
  before.ask("");
  CHECK_EQ(before.after_stop(), duration{});
  CHECK_EQ(before.ended - before.cut_at, seconds(4));
}
