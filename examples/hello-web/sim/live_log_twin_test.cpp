// hello_web_events (tests/events_app.cpp) on the simulated web host, its live log
// (web::live_log at /log, a ring of 16 lines): records streamed in order as the console
// colours them, ids and Last-Event-ID's resumption, a stalled reader's dropped lines, a
// client that goes, and readers stalled at the TCP level (over HTTP and HTTPS, and one that
// stops acknowledging) while other connections are served. The site is events_twin.hpp's;
// the rest of the events twin is events_twin_test.cpp, in the same test binary.
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/io/stream_util.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/operation.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls_stream/stream.hpp>
#include <vtr/web/live_log.hpp>
#include <vtr/web_host/log_feed_sink.hpp>

#include "events_twin.hpp"

using namespace hello_events;

namespace {

// Connects to port 80 and asks for /log; the stream into `out` (none when either fails).
task<void> open_log(net::stack& client, buffer_pool& pool,
                    std::optional<net::legacy::tcp_stream>* out, std::string last_id = {}) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s)
    co_return;
  vtr::lease request;
  if (last_id.empty()) {
    request = request_of(pool, "/log");
  } else { // a reconnecting EventSource's request
    const std::string text = "GET /log HTTP/1.1\r\nHost: vtr.local\r\nLast-Event-ID: " + last_id +
                             "\r\nConnection: close\r\n\r\n";
    request = pool.try_acquire();
    std::memcpy(request.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
                text.size());
  }
  if ((co_await io::write_all(*s, std::move(request), {}, io::flush)).status)
    out->emplace(std::move(*s));
}

// Reads `s` into `text` until it holds `marker` (`found` set) or the stream ends.
task<void> read_until(net::legacy::tcp_stream& s, buffer_pool& pool, std::string* text,
                      std::string marker, bool* found) {
  while (text->find(marker) == std::string::npos) {
    auto c = co_await s.read(pool.try_acquire(), {});
    if (!c.status || *c.status == 0)
      co_return;
    const auto b = c.buffer.bytes();
    text->append(reinterpret_cast<const char*>(b.data()), b.size());
  }
  *found = true;
}

} // namespace

TEST_CASE("hello-web events twin: the live log streams each record in order, as the console "
          "colours it, named by its level") {
  twin site;
  std::optional<net::legacy::tcp_stream> log;
  REQUIRE(site.sim.run(open_log(site.sim.hosts[3]->net, site.client_pool, &log), seconds(10)));
  REQUIRE(log.has_value());
  CHECK_EQ(site.request("/a").code, 404);
  CHECK_EQ(site.request("/b").code, 404);
  CHECK_EQ(site.request("/c").code, 404);
  CHECK_EQ(site.request("/fetch/fail").code, 500);
  std::string text;
  bool found = false;
  REQUIRE(
      site.sim.run(read_until(*log, site.client_pool, &text, "threw: 500", &found), seconds(10)));
  REQUIRE(found);
  // Each request's end (its start's line comes first, an info).
  const auto a = text.find("GET /a HTTP/1.1 404");
  const auto b = text.find("GET /b HTTP/1.1 404");
  const auto c = text.find("GET /c HTTP/1.1 404");
  const auto threw = text.find("GET /fetch/fail HTTP/1.1 threw: 500");
  REQUIRE(a != std::string::npos);
  CHECK(a < b);
  CHECK(b < c);
  CHECK(c < threw);
  // Each a notice (404), its line the console's: the level's letter and the category in
  // their colours.
  const auto line = text.rfind("event:notice\nid:", c);
  REQUIRE(line != std::string::npos);
  CHECK(text.find("\x1b[96mN\x1b[0m", line) < c);
  // The throw an error, its event "err" (amendment A4), never "error", which a browser's
  // EventSource would also hand to onerror.
  const auto error_line = text.rfind("event:", threw);
  REQUIRE(error_line != std::string::npos);
  CHECK_EQ(text.substr(error_line, 13), "event:err\nid:");
  CHECK_EQ(text.find("event:error"), std::string::npos);
  CHECK_EQ(site.env.live_log->streams(), 1u);
  CHECK_EQ(site.env.live_log->dropped(), 0u);
  // A connection's status after each request (decision 0244 A2) has no console line, so
  // the stream has no entry for it: no empty line, and no status text.
  CHECK_EQ(text.find("data:\n"), std::string::npos);
  CHECK_EQ(text.find("HTTP/1.1 · "), std::string::npos);
}

namespace {

// A stream's response as a client that stops reading sees it: writes collect into `text`;
// one that sends them waits while `stalled` until release() (the client reads again) or the stop.
struct stalled_out {
  explicit stalled_out(exec::executor& ex) : resumed(ex) {}
  vtr::task<bool> write(std::string_view piece) {
    text.append(piece);
    co_return true;
  }
  vtr::task<bool> write(std::string_view piece, io::write_level) {
    text.append(piece);
    ++sends;
    if (stalled)
      (void)co_await resumed.wait(stop_source.token());
    co_return !stop_source.token().requested();
  }
  vtr::task<bool> flush() { return write({}, io::flush); }
  [[nodiscard]] io::cancel_token stop() const noexcept {
    return const_cast<io::cancel_source&>(stop_source).token();
  }
  void release() noexcept {
    stalled = false;
    resumed.set();
  }
  std::string text;
  bool stalled = true;
  unsigned sends = 0;
  sync::event resumed;
  io::cancel_source stop_source;
};

// Logs line `n` into `feed` as the sink does: begin, the text, commit.
void log_line(web::log_feed& feed, unsigned n) {
  feed.begin();
  const std::string text = "line " + std::to_string(n) + "\n";
  feed.write(text);
  feed.commit(log::level::info);
}

// log_stream over `out` and `view`, as the router runs it, for a request with `head`
// (whose fields must outlive the stream).
task<void> stream_to(stalled_out& out, web::host_view& view, http::request_head head = {}) {
  web::event_writer writer(out);
  co_await web::log_stream(writer, view, head);
}

// A head with Last-Event-ID `id`, its field in `field`.
http::request_head with_last_id(http::field& field, std::string_view id) {
  field = {"Last-Event-ID", id};
  http::request_head head;
  head.method = "GET";
  head.target = "/log";
  head.fields = &field;
  head.field_count = 1;
  return head;
}

// The text a live-log stream sends for line `n` of log_line, its id `n`.
std::string line_event(unsigned n) {
  return "event:info\nid:" + std::to_string(n) + "\ndata:line " + std::to_string(n) + "\n\n";
}

// What a stream from a client whose Last-Event-ID is `id` sends first, on a feed of
// `records` lines holding lines 0 to `last`: the text once the stream has sent everything
// it has (its first send), and the feed's dropped count.
struct resumed {
  std::string text;
  std::uint64_t dropped;
};
resumed resume_with(std::string_view id, std::uint32_t records, unsigned last) {
  twin t;
  web::log_feed feed(t.sim.ex, records);
  web::host_view view;
  view.show_live_log(feed);
  for (unsigned n = 0; n <= last; ++n)
    log_line(feed, n);
  stalled_out out(t.sim.ex);
  out.stalled = false;
  http::field field;
  t.sim.ex.spawn(stream_to(out, view, with_last_id(field, id)));
  (void)t.sim.run_until([&] { return out.sends >= 1 && feed.streams() == 1; }, seconds(1));
  (void)t.sim.run_until([] { return false; }, milliseconds(1));
  resumed got{out.text, feed.dropped()};
  out.stop_source.request_cancel();
  (void)t.sim.run_until([&] { return feed.streams() == 0; }, seconds(1));
  CHECK_EQ(feed.streams(), 0u);
  return got;
}

} // namespace

TEST_CASE("hello-web events twin: each live-log line carries its sequence number as its id, "
          "and Last-Event-ID resumes after it while the ring holds it") {
  // Lines 0 to 3 in a ring of 4; the client last read line 1.
  const resumed after1 = resume_with("1", 4, 3);
  CHECK_EQ(after1.text, line_event(2) + line_event(3));
  CHECK_EQ(after1.dropped, 0u);
  // The oldest line the ring holds is 0: an id of 0 resumes at 1, nothing dropped.
  CHECK_EQ(resume_with("0", 4, 3).text, line_event(1) + line_event(2) + line_event(3));
}

namespace {
struct still_clock {
  time::instant now() const noexcept { return time::instant{1'000'000'000}; }
};
} // namespace

TEST_CASE("hello-web events twin: the live log's sink writes an aside the console leaves out, "
          "and no status") {
  twin t;
  web::log_feed feed(t.sim.ex, 4);
  web::host_view view;
  view.show_live_log(feed);
  still_clock clock;
  using sink = web_host::log_feed_sink<false>;
  log::logger<log::config, log::sinks<sink>> lg{time::clock_ref(clock),
                                                log::sinks<sink>(sink(feed, time::instant{}))};
  auto request = lg.start<log::cat::http, "GET /">();
  request.status<"streaming">();
  request.aside<"acked at {t}">(milliseconds(82));
  request.done<"200">();
  (void)lg.drain_some(8);
  stalled_out out(t.sim.ex);
  out.stalled = false;
  t.sim.ex.spawn(stream_to(out, view));
  (void)t.sim.run_until([&] { return out.sends >= 1 && feed.streams() == 1; }, seconds(1));
  (void)t.sim.run_until([] { return false; }, milliseconds(1));
  const std::string text = out.text;
  out.stop_source.request_cancel();
  (void)t.sim.run_until([&] { return feed.streams() == 0; }, seconds(1));
  // Three lines: the start, the aside and the end; the status is none.
  CHECK_EQ(feed.next(), 3u);
  CHECK(text.find("acked at 82.000 ms") != std::string::npos);
  CHECK(text.find("streaming") == std::string::npos);
}

TEST_CASE("hello-web events twin: the live log's sink writes a wait, and no line and no ring "
          "slot for the wait's end") {
  twin t;
  web::log_feed feed(t.sim.ex, 4);
  web::host_view view;
  view.show_live_log(feed);
  still_clock clock;
  using sink = web_host::log_feed_sink<false>;
  log::logger<log::config, log::sinks<sink>> lg{time::clock_ref(clock),
                                                log::sinks<sink>(sink(feed, time::instant{}))};
  auto request = lg.start<log::cat::http, "GET /">();
  request.wait<"peer's window">(time::instant{1'200'000'000});
  request.waited();
  request.done<"200">();
  (void)lg.drain_some(8);
  stalled_out out(t.sim.ex);
  out.stalled = false;
  t.sim.ex.spawn(stream_to(out, view));
  (void)t.sim.run_until([&] { return out.sends >= 1 && feed.streams() == 1; }, seconds(1));
  (void)t.sim.run_until([] { return false; }, milliseconds(1));
  const std::string text = out.text;
  out.stop_source.request_cancel();
  (void)t.sim.run_until([&] { return feed.streams() == 0; }, seconds(1));
  // Three lines: the start, the wait and the end; the wait's end is none.
  CHECK_EQ(feed.next(), 3u);
  CHECK(text.find("peer's window, 200 ms left") != std::string::npos);
  CHECK(text.find("resumed") == std::string::npos);
}

TEST_CASE("hello-web events twin: a Last-Event-ID of the feed's last line sends nothing until "
          "the next line") {
  twin t;
  web::log_feed feed(t.sim.ex, 4);
  web::host_view view;
  view.show_live_log(feed);
  for (unsigned n = 0; n <= 3; ++n)
    log_line(feed, n);
  stalled_out out(t.sim.ex);
  out.stalled = false;
  http::field field;
  t.sim.ex.spawn(stream_to(out, view, with_last_id(field, "3")));
  (void)t.sim.run_until([&] { return feed.streams() == 1; }, seconds(1));
  (void)t.sim.run_until([] { return false; }, milliseconds(1));
  CHECK_EQ(out.text, std::string{});
  log_line(feed, 4);
  (void)t.sim.run_until([&] { return !out.text.empty(); }, seconds(1));
  CHECK_EQ(out.text, line_event(4));
  out.stop_source.request_cancel();
  (void)t.sim.run_until([&] { return feed.streams() == 0; }, seconds(1));
}

TEST_CASE("hello-web events twin: a Last-Event-ID the ring no longer holds gets dropped N, "
          "then the lines it holds") {
  // Lines 0 to 9 in a ring of 4 (it holds 6 to 9); the client last read line 2, so 3, 4
  // and 5 are lost.
  const resumed got = resume_with("2", 4, 9);
  CHECK_EQ(got.text, "event:dropped\ndata:3\n\n" + line_event(6) + line_event(7) + line_event(8) +
                         line_event(9));
  CHECK_EQ(got.dropped, 3u);
  // Line 5 is the last lost: an id of 5 resumes at the oldest held, nothing dropped.
  const resumed at_oldest = resume_with("5", 4, 9);
  CHECK_EQ(at_oldest.text, line_event(6) + line_event(7) + line_event(8) + line_event(9));
  CHECK_EQ(at_oldest.dropped, 0u);
}

TEST_CASE("hello-web events twin: a Last-Event-ID the feed never wrote gets dropped unknown, "
          "then the ring from its oldest line") {
  const std::string unknown_then_all = "event:dropped\ndata:unknown\n\n" + line_event(0) +
                                       line_event(1) + line_event(2) + line_event(3);
  // Lines 0 to 3 written: 4 is the next line's, an id the client cannot have read.
  CHECK_EQ(resume_with("4", 4, 3).text, unknown_then_all);
  CHECK_EQ(resume_with("50", 4, 3).text, unknown_then_all);
  CHECK_EQ(resume_with("18446744073709551615", 4, 3).text, unknown_then_all); // 2^64 - 1
  CHECK_EQ(resume_with("18446744073709551616", 4, 3).text, unknown_then_all); // past 64 bits
  CHECK_EQ(resume_with("1x", 4, 3).text, unknown_then_all);
  CHECK_EQ(resume_with("-1", 4, 3).text, unknown_then_all);
  CHECK_EQ(resume_with("4", 4, 3).dropped, 0u); // not counted: no line was lost here
  // On a feed of 31 lines, ':' and '/' (one past each end of the digits) are not read as
  // 10 or 2^64 - 1, which a feed that long would place at line 10, or past it.
  std::string unknown_then_31 = "event:dropped\ndata:unknown\n\n";
  for (unsigned n = 0; n <= 30; ++n)
    unknown_then_31 += line_event(n);
  CHECK_EQ(resume_with(":", 64, 30).text, unknown_then_31);
  CHECK_EQ(resume_with("/", 64, 30).text, unknown_then_31);
}

TEST_CASE("hello-web events twin: a live-log request with Last-Event-ID resumes after it over "
          "HTTP") {
  twin t;
  // Two requests, so the ring holds their lines; the first stream reads their ids.
  CHECK_EQ(t.request("/a").code, 404);
  CHECK_EQ(t.request("/b").code, 404);
  std::optional<net::legacy::tcp_stream> first;
  REQUIRE(t.sim.run(open_log(t.sim.hosts[3]->net, t.client_pool, &first), seconds(10)));
  REQUIRE(first.has_value());
  std::string text;
  bool found = false;
  REQUIRE(t.sim.run(read_until(*first, t.client_pool, &text, "GET /b ", &found), seconds(10)));
  REQUIRE(found);
  // The id of /a's last line (its end; its start came before it), read back from the stream.
  const auto a = text.find("GET /a HTTP/1.1 404");
  REQUIRE(a != std::string::npos);
  const auto id_at = text.rfind("\nid:", a);
  REQUIRE(id_at != std::string::npos);
  const std::string id = text.substr(id_at + 4, text.find('\n', id_at + 1) - id_at - 4);
  first.reset();
  (void)t.sim.run_until([&] { return t.env.live_log->streams() == 0; }, seconds(10));
  // Reconnecting with /a's id: /b's line comes again, /a's does not.
  std::optional<net::legacy::tcp_stream> again;
  REQUIRE(t.sim.run(open_log(t.sim.hosts[3]->net, t.client_pool, &again, id), seconds(10)));
  REQUIRE(again.has_value());
  std::string resumed_text;
  found = false;
  REQUIRE(
      t.sim.run(read_until(*again, t.client_pool, &resumed_text, "GET /b ", &found), seconds(10)));
  REQUIRE(found);
  CHECK_EQ(resumed_text.find("GET /a "), std::string::npos);
  CHECK_EQ(resumed_text.find("event:dropped"), std::string::npos);
}

TEST_CASE("hello-web events twin: a stalled live-log reader gets dropped N while the logger "
          "keeps logging") {
  twin t;
  web::log_feed feed(t.sim.ex, 4);
  web::host_view view;
  view.show_live_log(feed);
  stalled_out out(t.sim.ex);
  log_line(feed, 0);
  t.sim.ex.spawn(stream_to(out, view));
  // The stream stalls as it sends line 0; meanwhile the logger writes 20 more.
  (void)t.sim.run_until([&] { return out.sends == 1; }, seconds(1));
  REQUIRE(out.sends == 1u);
  for (unsigned n = 1; n <= 20; ++n)
    log_line(feed, n); // never waits: the ring takes each over the oldest
  CHECK_EQ(feed.next(), 21u);
  out.release();
  (void)t.sim.run_until([&] { return out.text.find("data:line 20\n") != std::string::npos; },
                        seconds(1));
  // Line 0, then the 16 lines the ring lost as one event, then the four it holds, in order.
  CHECK_EQ(out.text, line_event(0) + "event:dropped\ndata:16\n\n" + line_event(17) +
                         line_event(18) + line_event(19) + line_event(20));
  CHECK_EQ(feed.dropped(), 16u);
  CHECK_EQ(out.sends, 2u); // the dropped event and four lines in one send
  CHECK_EQ(feed.streams(), 1u);
  out.stop_source.request_cancel();
  (void)t.sim.run_until([&] { return feed.streams() == 0; }, seconds(1));
  CHECK_EQ(feed.streams(), 0u);
}

TEST_CASE("hello-web events twin: a live-log stream whose client goes frees its slot") {
  twin t;
  std::optional<net::legacy::tcp_stream> log;
  REQUIRE(t.sim.run(open_log(t.sim.hosts[3]->net, t.client_pool, &log), seconds(10)));
  REQUIRE(log.has_value());
  CHECK_EQ(t.request("/a").code, 404); // a line to read
  std::string text;
  bool found = false;
  REQUIRE(t.sim.run(read_until(*log, t.client_pool, &text, "GET /a ", &found), seconds(10)));
  REQUIRE(found);
  CHECK_EQ(t.env.live_log->streams(), 1u);
  log.reset(); // the client goes while the stream waits for a line
  (void)t.sim.run_until([&] { return t.env.live_log->streams() == 0; }, seconds(10));
  CHECK_EQ(t.env.live_log->streams(), 0u);
  // The stream's request is logged once it ends, from the client's address.
  CHECK_EQ(t.lines("I http 10.0.0.4 GET /log HTTP/1.1 200 ").size(), 1u);
  CHECK(t.lines("I http :: ").empty());
}

namespace {

// How often `needle` occurs in `text`.
std::size_t occurrences(const std::string& text, std::string_view needle) {
  std::size_t n = 0;
  for (auto at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1))
    ++n;
  return n;
}

// GET /a and GET /b pipelined on one connection from `client`, the answers read to the
// server's close into `text`.
task<void> pipelined(net::stack& client, buffer_pool& pool, std::string* text) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s)
    co_return;
  constexpr std::string_view both =
      "GET /a HTTP/1.1\r\nHost: vtr.local\r\n\r\n"
      "GET /b HTTP/1.1\r\nHost: vtr.local\r\nConnection: close\r\n\r\n";
  vtr::lease out = pool.try_acquire();
  std::memcpy(out.append(static_cast<std::uint32_t>(both.size())).data(), both.data(), both.size());
  if ((co_await io::write_all(*s, std::move(out), {}, io::flush)).status)
    co_await read_all(*s, pool, text);
}

// /log over HTTPS from `client`, its own TLS state `tls_side`: the handshake and the
// request, then nothing read until `stop` (the client's TCP window closes). `shaken` once
// the request went.
task<void> stalled_secure_log(net::stack& client, client_tls& tls_side, buffer_pool& pool,
                              io::cancel_token stop, sync::event& done, bool* shaken) {
  auto s = co_await hello_tls::connect_to(client, io::ipv4_endpoint{addr(2), 443});
  if (s) {
    client_tls::connection conn(tls_side.cfg, tls_side.storage);
    tls::stream_state<client_tls::connection, net::tcp_stream> state(
        conn, std::move(*s),
        tls::stream_buffers{.in = tls_side.in, .out = tls_side.out, .plain = tls_side.plain});
    if (co_await hello_tls::handshake(state)) {
      io::legacy_stream<decltype(state.handle())> hs(state.handle());
      *shaken = (co_await hs.write(request_of(pool, "/log"), io::cancel_token{}, io::flush))
                    .status.has_value();
      (void)co_await done.wait(stop);
    }
    state.close();
    co_await state.quiesce();
  }
}

// Requests "/a" `count` times from host 4, one connection each: how many were not 404s.
unsigned refused_of(twin& site, unsigned count) {
  unsigned refused = 0;
  for (unsigned i = 0; i < count; ++i)
    refused += site.request("/a").code != 404 ? 1u : 0u;
  return refused;
}

} // namespace

TEST_CASE("hello-web events twin: a live-log reader stalled at the TCP level holds one response "
          "buffer, and other connections are served meanwhile") {
  twin site;
  std::optional<net::legacy::tcp_stream> log;
  REQUIRE(site.sim.run(open_log(site.sim.hosts[3]->net, site.client_pool, &log), seconds(10)));
  REQUIRE(log.has_value());
  // The client does not read /log. Each request below logs a line the stream sends with a
  // write of its own: one response buffer each, ACKed later than the next comes. The
  // client's window (8 KiB) and the server's send ring (8 KiB) fill after about 180 lines
  // (about 90 bytes each); then the stream waits on the peer. A stream that kept each
  // write's buffer until its ACK took the twin's eight response buffers within a few
  // requests, and its next write failed, ending it.
  const time::instant start = site.sim.ex.now();
  CHECK_EQ(refused_of(site, 300), 0u);
  std::string text;
  REQUIRE(site.sim.run(pipelined(site.sim.hosts[3]->net, site.client_pool, &text), seconds(10)));
  CHECK_EQ(occurrences(text, "HTTP/1.1 404 "), 2u); // neither a 503 "no response buffer"
  // Within the server's write_timeout, which ends a stream stalled that long: the client
  // reads again, and the stream goes on past the lines its ring lost meanwhile.
  REQUIRE(site.sim.ex.now() - start < seconds(20));
  CHECK_EQ(site.env.live_log->streams(), 1u);
  std::string seen;
  bool found = false;
  REQUIRE(site.sim.run(read_until(*log, site.client_pool, &seen, "event:dropped", &found),
                       seconds(10)));
  CHECK(found);
  CHECK(site.env.live_log->dropped() > 0u);
}

TEST_CASE("hello-web events twin: a live-log client that stops acknowledging holds its stream "
          "until the write timeout, and other connections are served meanwhile") {
  twin site;
  auto& gone = site.sim.add_host(5); // the client whose ACKs stop reaching the server
  std::optional<net::legacy::tcp_stream> log;
  REQUIRE(site.sim.run(open_log(gone.net, site.client_pool, &log), seconds(10)));
  REQUIRE(log.has_value());
  (void)site.sim.run_until([&] { return site.env.live_log->streams() == 1; }, seconds(1));
  REQUIRE(site.env.live_log->streams() == 1u);
  gone.port.set_egress_delay(seconds(86'400)); // a black hole: nothing it sends arrives
  const time::instant start = site.sim.ex.now();
  // Lines the stream sends and never sees acknowledged: copied into the send ring (each
  // shorter than a segment), so no response buffer stays with them.
  CHECK_EQ(refused_of(site, 300), 0u);
  std::string text;
  REQUIRE(site.sim.run(pipelined(site.sim.hosts[3]->net, site.client_pool, &text), seconds(10)));
  CHECK_EQ(occurrences(text, "HTTP/1.1 404 "), 2u); // neither a 503 "no response buffer"
  CHECK_EQ(site.env.live_log->streams(), 1u);
  // The stream's write waits on the peer until the server's write_timeout (30 s) ends it;
  // its connection's buffers go back with it, and the server goes on serving.
  (void)site.sim.run_until([&] { return site.env.live_log->streams() == 0; }, seconds(120));
  const time::duration held = site.sim.ex.now() - start;
  CHECK_EQ(site.env.live_log->streams(), 0u);
  CHECK(held >= seconds(30));
  CHECK(held < seconds(40)); // the write timeout's, long before TCP's retransmissions give up
  CHECK_EQ(refused_of(site, 10), 0u);
  CHECK_EQ(site.env.server->response_refusals, 0u);
}

TEST_CASE("hello-web events twin: a live-log reader stalled at the TCP level over HTTPS holds "
          "no more, and other connections are served meanwhile") {
  twin site;
  client_tls stalled_tls(site.sim.ex, authenticator{test_root()});
  io::cancel_source stop;
  sync::event done(site.sim.ex);
  bool shaken = false;
  site.sim.ex.spawn(stalled_secure_log(site.sim.hosts[3]->net, stalled_tls, site.client_pool,
                                       stop.token(), done, &shaken));
  (void)site.sim.run_until([&] { return site.env.live_log->streams() == 1; }, seconds(10));
  REQUIRE(shaken);
  REQUIRE(site.env.live_log->streams() == 1u);
  const time::instant start = site.sim.ex.now();
  CHECK_EQ(refused_of(site, 300), 0u);
  CHECK_EQ(site.request_secure("/a").code, 404);
  std::string text;
  REQUIRE(site.sim.run(pipelined(site.sim.hosts[3]->net, site.client_pool, &text), seconds(10)));
  CHECK_EQ(occurrences(text, "HTTP/1.1 404 "), 2u); // neither a 503 "no response buffer"
  // Still stalled (within write_timeout), never having been ended for want of a buffer.
  REQUIRE(site.sim.ex.now() - start < seconds(20));
  CHECK_EQ(site.env.live_log->streams(), 1u);
  stop.request_cancel();
  (void)site.sim.run_until([&] { return site.env.live_log->streams() == 0; }, seconds(10));
}
