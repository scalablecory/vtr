// hello_web_events (tests/events_app.cpp) on the simulated web host: its event log seen end to end
// where hello.cpp does not reach it. An awaited route's answer and its throw, the fetcher's DNS
// answers, and the TLS handshakes, completed and failed; and on host events of their own, the mDNS
// address lines (every address, whole or not at all), the boot's address and clock steps (once
// each, however the lease and the clock go on) and a console line's time as it was when logged,
// across the RTC's time and NTP's. The site is events_twin.hpp's; the live log's cases are
// live_log_twin_test.cpp, in the same test binary.
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>
#include <vtr/log/console.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/log/sink.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web_host/application.hpp>
#include <vtr/web_host/boot_steps.hpp>
#include <vtr/web_host/event_log.hpp>

#include "events_twin.hpp"

using namespace hello_events;
using std::string_view_literals::operator""sv;

namespace {

std::string_view plain_selection() { return "plain"; }
std::string_view fetch_selection(web::fetcher&) { return "fetch"; }

} // namespace

TEST_CASE("hello-web events twin: the application names a fetcher only when a route binds it") {
  using bare_api = web::routes<web::get<"/", plain_selection>>;
  using selected_api = web::routes<web::get<"/", fetch_selection>>;
  using bare = web_host::application<bare_api, web::fetcher, web_host::no_clock, web_host::no_view>;
  using selected =
      web_host::application<selected_api, web::fetcher, web_host::no_clock, web_host::no_view>;
  CHECK((std::is_same_v<typename bare::fetcher_type, web_host::no_fetcher>));
  CHECK(!bare::fetches);
  CHECK((std::is_same_v<typename selected::fetcher_type, web::fetcher>));
  CHECK(selected::fetches);
}

TEST_CASE("hello-web events twin: an awaited route's answer is logged once, with its status") {
  twin t;
  REQUIRE(t.started == 0);
  const auto got = t.request("/fetch");
  CHECK_EQ(got.code, 200);
  CHECK_EQ(got.body, upstream_date);
  const auto answered = t.lines("I http 10.0.0.4 GET /fetch ");
  REQUIRE(answered.size() == 1u);
  CHECK(answered[0].starts_with("I http 10.0.0.4 GET /fetch HTTP/1.1 200 "));
  CHECK(t.lines("E http ").empty()); // not also as a throw
}

TEST_CASE("hello-web events twin: a request is an operation, and its upstream fetch and the "
          "fetch's lookup are operations of their own, the fetch under the request") {
  twin t;
  CHECK_EQ(t.request("/fetch").code, 200);
  (void)t.logged();
  const std::vector<hello_twin::logged_op> ops = hello_twin::logged_ops(t.env.log);
  // The record of `what` whose line starts with `line` (an end's has its time after it).
  const auto find = [&](log::kind what, std::string_view line) -> const hello_twin::logged_op* {
    for (const hello_twin::logged_op& op : ops)
      if (op.what == what && op.line.starts_with(line))
        return &op;
    return nullptr;
  };
  const auto* request = find(log::kind::start, "I http > 10.0.0.4 GET /fetch HTTP/1.1");
  const auto* fetch = find(log::kind::start, "I http > GET upstream.test/");
  const auto* lookup = find(log::kind::start, "I dns > A upstream.test");
  const auto* connected = find(log::kind::progress, "I http ~ connected");
  const auto* fetched = find(log::kind::done, "I http 200 ");
  const auto* found = find(log::kind::done, "I dns A upstream.test → 10.0.0.3 ");
  const auto* answered = find(log::kind::done, "I http 10.0.0.4 GET /fetch HTTP/1.1 200 ");
  const auto* connection = find(log::kind::start, "I net > HTTP client 10.0.0.4");
  const auto* closed = find(log::kind::done, "I net closed after 1 request ");
  REQUIRE(connection != nullptr);
  REQUIRE(closed != nullptr);
  CHECK_EQ(connection->parent, 0u);
  CHECK_EQ(closed->id, connection->id);
  REQUIRE(request != nullptr);
  REQUIRE(fetch != nullptr);
  REQUIRE(lookup != nullptr);
  REQUIRE(connected != nullptr);
  REQUIRE(fetched != nullptr);
  REQUIRE(found != nullptr);
  REQUIRE(answered != nullptr);
  CHECK(request->id != 0);
  CHECK_EQ(request->parent, connection->id); // a request is its connection's child
  CHECK(answered < closed);
  CHECK_EQ(fetch->parent, request->id); // the handler's web::cause
  CHECK(fetch->id != request->id);
  CHECK(lookup->id != fetch->id);
  CHECK(lookup->id != request->id);
  CHECK_EQ(lookup->parent, fetch->id); // the fetch's lookup is its child
  CHECK(fetch < lookup);
  CHECK_EQ(connected->id, fetch->id);
  CHECK_EQ(fetched->id, fetch->id);
  CHECK_EQ(fetched->parent, request->id);
  CHECK_EQ(found->id, lookup->id);
  CHECK_EQ(answered->id, request->id);
  // The fetch ends inside the request: its end before the request's.
  CHECK(fetched < answered);
  CHECK(request < fetch);
  // After the request's end, the connection's status (decision 0244 A2): its version and its
  // requests, on the connection's line.
  const auto* status = find(log::kind::progress, "I net ~ HTTP/1.1 · 1 request");
  REQUIRE(status != nullptr);
  CHECK_EQ(status->line, "I net ~ HTTP/1.1 · 1 request"); // the singular noun for one
  CHECK_EQ(status->id, connection->id);
  CHECK(status->quiet); // so the console prints no line for it
  CHECK(answered < status);
  CHECK(status < closed);
}

TEST_CASE("hello-web events twin: a fetch's connect tells its wait for the SYN-ACK once, on the "
          "fetch's operation, until the SYN's retransmission timer") {
  twin t;
  CHECK_EQ(t.request("/fetch").code, 200);
  (void)t.logged();
  const std::vector<hello_twin::logged_op> ops = hello_twin::logged_ops(t.env.log);
  const hello_twin::logged_op* fetch = nullptr;
  std::vector<const hello_twin::logged_op*> waits;
  for (const hello_twin::logged_op& op : ops) {
    if (op.what == log::kind::start && op.line.starts_with("I http > GET upstream.test/"))
      fetch = &op;
    else if (op.what == log::kind::progress && op.line.starts_with("I http = "))
      waits.push_back(&op);
  }
  REQUIRE(fetch != nullptr);
  REQUIRE(waits.size() == 1u);
  CHECK_EQ(waits[0]->id, fetch->id);
  // The SYN's timer is the initial RTO (tcp::config::rto_initial) from the connect's start.
  CHECK_EQ(waits[0]->line, "I http = SYN-ACK, 1.0 s left");
  CHECK(waits[0]->aside);
}

TEST_CASE("hello-web events twin: two fetches at once each have their own lookup as a child, "
          "the second started while the first's lookup waits") {
  twin t(1, sim::link_config{.latency = milliseconds(20)});
  REQUIRE(t.started == 0);
  reply first, second;
  t.sim.ex.spawn(get(t.sim.hosts[3]->net, t.client_pool, "/fetch", &first));
  t.sim.ex.spawn(get(t.sim.hosts[3]->net, t.client_pool, "/fetch", &second));
  REQUIRE(t.sim.run_until([&] { return first.code != 0 && second.code != 0; }, seconds(120)));
  CHECK_EQ(first.code, 200);
  CHECK_EQ(second.code, 200);
  (void)t.logged();
  const std::vector<hello_twin::logged_op> ops = hello_twin::logged_ops(t.env.log);
  std::vector<const hello_twin::logged_op*> fetches, lookups, found;
  for (const hello_twin::logged_op& op : ops) {
    if (op.what == log::kind::start && op.line.starts_with("I http > GET upstream.test/"))
      fetches.push_back(&op);
    if (op.what == log::kind::start && op.line.starts_with("I dns > A upstream.test"))
      lookups.push_back(&op);
    if (op.what == log::kind::done && op.line.starts_with("I dns A upstream.test → "))
      found.push_back(&op);
  }
  REQUIRE(fetches.size() == 2u);
  REQUIRE(lookups.size() == 2u);
  REQUIRE(found.size() == 2u);
  // The two overlap: the second fetch starts before the first lookup is answered.
  CHECK(fetches[1] < found[0]);
  CHECK(fetches[0]->id != fetches[1]->id);
  CHECK_EQ(lookups[0]->parent, fetches[0]->id);
  CHECK_EQ(lookups[1]->parent, fetches[1]->id);
}

namespace {
// The records of the last of `times` requests for `path`, one after another on one host, on
// a link of 40 ms each way: its start, its "sending" step (null without one), what its send
// then waits on (the wait aside after it), that wait's end (log's `waited`: "resumed") and
// its end, with how many waits and ends it wrote.
struct sent_request {
  hello_twin::logged_op request, sending, send_wait, send_resumed, answered, acked;
  bool waited = false, was_acked = false, send_waits = false;
  int wait_count = 0, resumed_count = 0;
};
constexpr duration one_way = milliseconds(40);

// One GET on `from`, whose client reads the answer and then says nothing for a while: the
// server's connection waits for the next request.
template <class Stream>
task<void> asks_and_stays(Stream& from, buffer_pool& pool, exec::executor& ex, std::string path) {
  const std::string text = "GET " + path + " HTTP/1.1\r\nHost: vtr.local\r\n\r\n";
  vtr::lease request = pool.try_acquire();
  std::memcpy(request.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  const auto asked = co_await from.write(std::move(request), io::cancel_token{}, io::flush);
  CHECK(asked.status);
  const auto answer = co_await from.read(pool.try_acquire(), {});
  CHECK(answer.status);
  (void)co_await ex.sleep_for(milliseconds(300));
}
enum class client : std::uint8_t { closes, stays, stays_secure };
task<void> stays(twin& t, std::string path, bool secure) {
  auto stream = co_await t.sim.hosts[3]->net.tcp_connect(
      {addr(2), static_cast<std::uint16_t>(secure ? 443 : 80)});
  REQUIRE(stream.has_value());
  if (!secure) {
    co_await asks_and_stays(*stream, t.client_pool, t.sim.ex, path);
    co_return;
  }
  auto& ours = *t.tls_side;
  using conn_type = client_tls::connection;
  conn_type conn(ours.cfg, ours.storage);
  tls::stream_state<conn_type, net::tcp_stream> state(
      conn, std::move(*stream),
      tls::stream_buffers{.in = ours.in, .out = ours.out, .plain = ours.plain});
  const bool shaken = co_await hello_tls::handshake(state);
  CHECK(shaken);
  auto handle = state.handle();
  co_await asks_and_stays(handle, t.client_pool, t.sim.ex, path);
  state.close();
  co_await state.quiesce();
}

// How request_over_slow_link asks: `loss` is the link's, both ways, on seed `seed`.
struct asking {
  int times = 1;
  double loss = 0;
  std::uint64_t seed = 1;
  client from = client::closes;
};
sent_request request_over_slow_link(std::string path, asking how = {}) {
  twin t(how.seed, sim::link_config{.latency = one_way, .loss = how.loss});
  for (int i = 0; i < how.times; ++i) {
    if (how.from == client::closes)
      CHECK_EQ(t.request(path).code, 200);
    else
      REQUIRE(t.sim.run(stays(t, path, how.from == client::stays_secure), seconds(120)));
    (void)t.sim.run_until([] { return false; }, milliseconds(400));
  }
  (void)t.logged();
  const std::vector<hello_twin::logged_op> ops = hello_twin::logged_ops(t.env.log);
  const std::string start = "I http > 10.0.0.4 GET " + path + " HTTP/1.1";
  sent_request out;
  std::uint32_t id = 0;
  bool ended = false;
  for (const hello_twin::logged_op& op : ops) {
    if (op.what == log::kind::start && op.line.starts_with(start)) {
      id = op.id;
      out = sent_request{};
      ended = false;
      out.request = op;
    } else if (id != 0 && op.id == id && op.what == log::kind::progress && ended) {
      out.acked = op;
      out.was_acked = true;
    } else if (id != 0 && op.id == id && op.what == log::kind::progress &&
               op.line == "I http = resumed") {
      out.send_resumed = op;
      ++out.resumed_count;
    } else if (id != 0 && op.id == id && op.what == log::kind::progress &&
               op.line.starts_with("I http = ")) {
      out.send_wait = op;
      out.send_waits = true;
      ++out.wait_count;
    } else if (id != 0 && op.id == id && op.what == log::kind::progress) {
      out.sending = op;
      out.waited = true;
    } else if (id != 0 && op.id == id && op.what == log::kind::done) {
      out.answered = op;
      ended = true;
    }
  }
  REQUIRE(id != 0);
  REQUIRE(ended);
  return out;
}
} // namespace

TEST_CASE("hello-web events twin: a request ends when its response's last byte is sent, not "
          "when the peer acknowledges it") {
  // The greeting goes in one segment as soon as it is written: the end is at once, though
  // the client's acknowledgment takes a round trip.
  const sent_request small = request_over_slow_link("/");
  CHECK(!small.waited);
  CHECK(small.answered.line.starts_with("I http 10.0.0.4 GET / HTTP/1.1 200 "));
  CHECK(small.answered.elapsed < milliseconds(5));
}

TEST_CASE("hello-web events twin: a small response on a connection that stays open ends in its "
          "own turn and is never said to be sending, over TCP and over TLS") {
  for (const client from : {client::stays, client::stays_secure}) {
    const sent_request small = request_over_slow_link("/", {.from = from});
    CHECK(!small.waited);
    CHECK(!small.send_waits);
    CHECK(small.answered.elapsed < milliseconds(5));
    REQUIRE(small.was_acked);
    CHECK(small.acked.elapsed >= small.answered.elapsed + one_way * 2);
  }
}

TEST_CASE("hello-web events twin: a sent request gets one more record, when the peer "
          "acknowledges its response's last byte") {
  // The greeting is sent at once; the client has it a one-way trip later and acknowledges it
  // at most its delayed-ACK bound after that (tcp::config::delayed_ack), so the
  // acknowledgment is back between one round trip and a round trip plus that bound.
  const sent_request small = request_over_slow_link("/");
  REQUIRE(small.was_acked);
  CHECK(small.acked.line.starts_with("I http ~ acked at "));
  CHECK(small.acked.aside); // so the console prints no line for it, and /log does
  CHECK(!small.acked.quiet);
  // The time it says is its record's own, since the request's start (to the microsecond:
  // three decimals of milliseconds, truncated).
  const std::string_view said = std::string_view(small.acked.line).substr(18);
  REQUIRE(said.ends_with(" ms"));
  const std::int64_t micros = small.acked.elapsed.ns / 1000;
  const std::string fraction = std::to_string(micros % 1000);
  CHECK_EQ(std::string(said), std::to_string(micros / 1000) + "." +
                                  std::string(3 - fraction.size(), '0') + fraction + " ms");
  const duration ack_bound = tcp::config{}.delayed_ack;
  CHECK(small.acked.elapsed >= small.answered.elapsed + one_way * 2);
  CHECK(small.acked.elapsed <= small.answered.elapsed + one_way * 2 + ack_bound);
  // A response that waited for the window: its acknowledgment after its end too.
  const sent_request large = request_over_slow_link("/big");
  REQUIRE(large.was_acked);
  CHECK(large.acked.elapsed >= large.answered.elapsed + one_way * 2);
  CHECK(large.acked.elapsed <= large.answered.elapsed + one_way * 2 + ack_bound);
}

TEST_CASE("hello-web events twin: a response larger than the congestion window says it is "
          "sending until its last byte is sent") {
  // /big's 32 KiB is more than the first window: its last segments wait for the client's
  // acknowledgments, at least one round trip.
  const sent_request large = request_over_slow_link("/big");
  REQUIRE(large.waited);
  CHECK(large.sending.line.starts_with("I http ~ sending 200"));
  CHECK(large.answered.line.starts_with("I http 10.0.0.4 GET /big HTTP/1.1 200 "));
  CHECK(large.answered.elapsed >= one_way + one_way);
  // Slow start with delayed acknowledgments sends the last segment four round trips in
  // (320 ms on this seed); an end held to the connection's close would come a round trip
  // later, when the client has it all and its FIN is back.
  CHECK(large.answered.elapsed < one_way * 9);
}

TEST_CASE("hello-web events twin: a response the transport holds unsent tells what it waits on "
          "once, after its sending step, and a response sent at once tells nothing") {
  const sent_request large = request_over_slow_link("/big");
  REQUIRE(large.waited);
  REQUIRE(large.send_waits);
  // The window is open (the client reads all): its last segments wait for acknowledgments,
  // until the retransmission timer that the segments in flight armed, its floor
  // (tcp::config::rto_min) on a round trip of 80 ms, less what has passed since.
  CHECK_EQ(large.send_wait.line, "I http = acknowledgment, 200 ms left");
  CHECK(large.send_wait.aside);
  CHECK(large.sending.elapsed <= large.send_wait.elapsed);
  CHECK_EQ(large.wait_count, 1);
  // The rest goes in the round its acknowledgments let out, and that send ends the response:
  // its end is the wait's (no "resumed" of its own).
  CHECK_EQ(large.resumed_count, 0);
  const sent_request small = request_over_slow_link("/");
  CHECK(!small.send_waits);
  CHECK_EQ(small.resumed_count, 0);
}

TEST_CASE("hello-web events twin: on a link that loses frames a held response still tells its "
          "send wait once, its deadline the retransmission timer armed") {
  // 20 % loss both ways, eight fixed seeds. A loss makes the wait one for the timer that a
  // retransmission armed (a backed-off RTO, or one already running): the deadline told is
  // that timer's, not the clean link's 200 ms, never unset; the wait is told once, and ends
  // at most once, before the response's end.
  int lost_round = 0;
  for (const std::uint64_t seed : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u}) {
    const sent_request large = request_over_slow_link("/big", {.loss = 0.2, .seed = seed});
    REQUIRE(large.send_waits);
    CHECK_EQ(large.wait_count, 1);
    CHECK(large.resumed_count <= 1);
    CHECK(large.send_wait.line.starts_with("I http = acknowledgment, "));
    CHECK(large.send_wait.line.ends_with(" left")); // a timer is armed: its time is shown
    CHECK(large.sending.elapsed <= large.send_wait.elapsed);
    if (large.resumed_count == 1) {
      CHECK(large.send_wait.elapsed < large.send_resumed.elapsed);
      CHECK(large.send_resumed.elapsed <= large.answered.elapsed);
    }
    if (large.send_wait.line != "I http = acknowledgment, 200 ms left")
      ++lost_round;
  }
  CHECK(lost_round > 0); // the control: a loss changed some wait's timer
}

namespace {
// One GET of `path` on port 80 whose client reads `first` bytes or more, then none for
// `pause`, then the rest until the server's close; the bytes it got in `out_got`.
task<void> read_with_pause(net::stack& client, buffer_pool& pool, exec::executor& ex,
                           std::string path, std::size_t first, duration pause,
                           std::size_t* out_got) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s)
    co_return;
  if (!(co_await io::write_all(*s, hello_tls::request_of(pool, path), {}, io::flush)).status)
    co_return;
  std::array<std::byte, 256> buffer{}; // small reads, so the pause starts within 256 bytes
  bool paused = false;
  for (;;) {
    if (!paused && *out_got >= first) {
      paused = true;
      (void)co_await ex.sleep_for(pause);
    }
    auto c = co_await s->read(vtr::lease::borrow(std::span(buffer)), {});
    if (!c.status || *c.status == 0)
      co_return;
    *out_got += *c.status;
  }
}
} // namespace

TEST_CASE("hello-web events twin: a held response whose client pauses tells its send wait once "
          "and that wait's end at most once, when more of it goes, before the response's end") {
  // /big is 32 KiB; the client's receive ring and the server's send ring hold 8 KiB each. The
  // client reads `first` bytes, then none for two seconds, then the rest: over a sweep of
  // `first`, on a clean link and one losing 5 % both ways. The server's last write finds the
  // window open on every one (the wait is for acknowledgments); a wait for the peer's window
  // is delivery_test's, over a transport whose window opens.
  int resumed_early = 0;
  for (const double loss : {0.0, 0.05}) {
    for (std::size_t first = 16000; first <= 20000; first += 250) {
      twin t(1, sim::link_config{.latency = one_way, .loss = loss});
      std::size_t got = 0;
      REQUIRE(t.sim.run(read_with_pause(t.sim.hosts[3]->net, t.client_pool, t.sim.ex, "/big", first,
                                        seconds(2), &got),
                        seconds(120)));
      CHECK(got > 32768u);
      (void)t.logged();
      const std::vector<hello_twin::logged_op> ops = hello_twin::logged_ops(t.env.log);
      std::uint32_t id = 0;
      std::vector<hello_twin::logged_op> waits, ends;
      hello_twin::logged_op done;
      for (const hello_twin::logged_op& op : ops) {
        if (op.what == log::kind::start && op.line.starts_with("I http > 10.0.0.4 GET /big "))
          id = op.id;
        else if (id == 0 || op.id != id)
          continue;
        else if (op.what == log::kind::progress && op.line == "I http = resumed")
          ends.push_back(op);
        else if (op.what == log::kind::progress && op.line.starts_with("I http = "))
          waits.push_back(op);
        else if (op.what == log::kind::done)
          done = op;
      }
      REQUIRE(id != 0);
      CHECK(done.line.starts_with("I http 10.0.0.4 GET /big HTTP/1.1 200 "));
      CHECK(waits.size() <= 1u);
      CHECK(ends.size() <= waits.size());
      if (waits.empty())
        continue;
      CHECK(waits[0].line.ends_with(" left")); // a timer is armed: the persist or the RTO
      if (!ends.empty()) {
        CHECK(ends[0].aside);
        CHECK(waits[0].elapsed < ends[0].elapsed);
        CHECK(ends[0].elapsed <= done.elapsed); // the end's record comes after it
        if (ends[0].elapsed < done.elapsed)
          ++resumed_early;
      }
      if (waits[0].line.starts_with("I http = peer's window, ")) {
        // It ends when the client reads again, after its two seconds' pause, not before:
        // the persist timer's probes leave the window shut.
        REQUIRE(ends.size() == 1u);
        CHECK(ends[0].elapsed >= waits[0].elapsed + seconds(1));
      }
    }
  }
  CHECK(resumed_early > 0); // the control: some `first` makes a wait end before its response
}

TEST_CASE("hello-web events twin: a second response that waits for the window on the same "
          "host ends when sent too") {
  const sent_request second = request_over_slow_link("/big", {.times = 2});
  REQUIRE(second.waited);
  CHECK(second.answered.line.starts_with("I http 10.0.0.4 GET /big HTTP/1.1 200 "));
  CHECK(second.answered.elapsed >= one_way + one_way);
  CHECK(second.answered.elapsed < one_way * 9);
}

TEST_CASE("hello-web events twin: the event log's ring drops nothing while fetching requests "
          "come at once") {
  for (const std::size_t at_once : {1u, 4u, 8u}) {
    twin t;
    REQUIRE(t.env.log_peak != nullptr);
    std::vector<reply> got(at_once);
    for (reply& out : got)
      t.sim.ex.spawn(get(t.sim.hosts[3]->net, t.client_pool, "/fetch", &out));
    REQUIRE(t.sim.run_until(
        [&] { return std::ranges::all_of(got, [](const reply& r) { return r.code != 0; }); },
        seconds(120)));
    // A fetch the fetcher has no room for is a 503 at once (eight at once: two).
    for (const reply& r : got)
      CHECK((r.code == 200 || r.code == 503));
    (void)t.logged();
    CHECK_EQ(t.env.log_dropped(t.env.log_part), 0u);
    // Half the ring stays free: a burst twice the largest seen (18 records, eight at once)
    // still fits.
    CHECK(*t.env.log_peak <= log::config::ring_records / 2);
  }
}

TEST_CASE("hello-web events twin: an awaited route that throws is logged once, as an error") {
  twin t;
  CHECK_EQ(t.request("/fetch/fail").code, 500);
  const auto failed = t.lines("E http 10.0.0.4 GET /fetch/fail ");
  REQUIRE(failed.size() == 1u);
  CHECK(failed[0].starts_with("E http 10.0.0.4 GET /fetch/fail HTTP/1.1 threw: 500 "));
  CHECK(t.lines("I http 10.0.0.4 GET /fetch/fail ").empty());
  CHECK_EQ(t.request("/").code, 200); // and the next request as before
  CHECK_EQ(t.lines("I http 10.0.0.4 GET / ").size(), 1u);
}

TEST_CASE("hello-web events twin: an events route streams through the logged handler, and is "
          "logged when its stream ends") {
  twin t;
  const auto got = t.request("/ticks");
  CHECK_EQ(got.code, 200);
  // Each event one chunk (web::event_writer's send flushes it).
  const auto first = got.body.find("13\r\nevent:tick\ndata:1\n\n\r\n");
  const auto second = got.body.find("13\r\nevent:tick\ndata:2\n\n\r\n");
  const auto third = got.body.find("13\r\nevent:tick\ndata:3\n\n\r\n");
  REQUIRE(first != std::string::npos);
  CHECK(first < second);
  CHECK(second < third);
  CHECK(third != std::string::npos);
  std::vector<std::string> streamed;
  for (std::string& line : t.lines("I http "))
    if (line.find(" GET /ticks HTTP/1.1 200 ") != std::string::npos)
      streamed.push_back(std::move(line));
  CHECK_EQ(streamed.size(), 1u);
  CHECK(t.lines("E http ").empty()); // not also as a throw
}

TEST_CASE("hello-web events twin: a streamed request says it is streaming, a quiet status "
          "between its start and its end; a buffered one has none") {
  twin t;
  CHECK_EQ(t.request("/").code, 200);
  CHECK_EQ(t.request("/ticks").code, 200);
  std::vector<std::vector<hello_twin::logged_op>> requests;
  for (const hello_twin::logged_op& op : hello_twin::logged_ops(t.env.log)) {
    if (op.what == log::kind::start && op.line.find(" GET /") != std::string::npos)
      requests.push_back({op});
    else if (!requests.empty() && op.id == requests.back().front().id && !op.aside)
      requests.back().push_back(op); // not its acknowledgment
  }
  CHECK_EQ(requests.size(), 2u);
  REQUIRE(requests.size() == 2);
  CHECK_EQ(requests[0].size(), 2u); // the greeting: its start and its end
  CHECK(requests[0].back().what == log::kind::done);
  CHECK_EQ(requests[1].size(), 3u);
  REQUIRE(requests[1].size() == 3);
  CHECK(requests[1][1].what == log::kind::progress);
  CHECK(requests[1][1].quiet);
  CHECK(requests[1][1].line.ends_with(" streaming"));
  CHECK(requests[1][2].what == log::kind::done);
}

TEST_CASE("hello-web events twin: the fetcher's lookup is logged with the address it found") {
  twin t;
  CHECK_EQ(t.request("/fetch").code, 200);
  CHECK_EQ(t.lines("I dns > A upstream.test").size(), 1u);
  const auto found = t.lines("I dns A upstream.test →");
  REQUIRE(found.size() == 1u);
  CHECK(found[0].starts_with("I dns A upstream.test → 10.0.0.3 "));
}

TEST_CASE("hello-web events twin: the fetcher's resolver follows the lease's DNS server") {
  twin t;
  REQUIRE(t.started == 0);
  t.env.dns_server = {}; // the lease given up: no DNS server
  t.env.address_changed();
  CHECK_EQ(t.request("/fetch").code, 502);
  t.env.dns_server = addr(1); // bound again
  t.env.address_changed();
  CHECK_EQ(t.request("/fetch").code, 200);
  CHECK_EQ(t.lines("I dns A upstream.test → 10.0.0.3").size(), 1u);
}

TEST_CASE("hello-web events twin: an HTTPS handshake is logged with its ALPN") {
  twin t;
  // Given credentials, the host made no self-signed identity: the client's chain is the test
  // root's, which a self-signed leaf would fail.
  CHECK(t.env.identity == nullptr);
  const auto secure = t.request_secure("/");
  CHECK(secure.handshake);
  CHECK_EQ(secure.code, 200);
  CHECK_EQ(t.lines("I tls > handshake from 10.0.0.4").size(), 1u);
  const auto shaken = t.lines("I tls handshake,");
  REQUIRE(shaken.size() == 1u);
  CHECK(shaken[0].starts_with("I tls handshake, ALPN (none) "));
  CHECK_EQ(t.lines("I http 10.0.0.4 GET / HTTP/1.1 TLS 200 ").size(), 1u);
}

TEST_CASE("hello-web events twin: a handshake tells its wait for the client's flights once, with "
          "the handshake's deadline, and a request in one record gives no record wait") {
  twin t;
  CHECK_EQ(t.request_secure("/").code, 200);
  std::string waits;
  for (const auto& line : t.logged())
    if (line.find(" = ") != std::string::npos)
      waits += line + "\n";
  CHECK_EQ(waits, "I tls = client's flight, 10.0 s left\n");
}

TEST_CASE("hello-web events twin: a request whose TLS record comes in several segments tells "
          "the connection's wait for its rest once, and that wait's end") {
  // Each frame delayed by up to 10 ms more: the record's three segments come one by one.
  twin t(1, sim::link_config{.jitter = milliseconds(10)});
  // A record over two segments' size, in one of the client's 4096-byte leases.
  const std::string path = "/" + std::string(3000, 'a');
  (void)t.request_secure(path);
  std::string waits;
  for (const auto& line : t.logged())
    if (line.starts_with("I net = "))
      waits += line + "\n";
  CHECK_EQ(waits, "I net = rest of a TLS record\nI net = resumed\n");
}

TEST_CASE("hello-web events twin: a line of HTTP/1.1 says TLS on the HTTPS port alone, a throw's "
          "too") {
  twin t;
  CHECK_EQ(t.request_secure("/").code, 200);
  CHECK_EQ(t.request_secure("/fetch/fail").code, 500);
  CHECK_EQ(t.lines("I http > 10.0.0.4 GET / HTTP/1.1 TLS").size(), 1u);
  CHECK_EQ(t.lines("I http 10.0.0.4 GET / HTTP/1.1 TLS 200 ").size(), 1u);
  CHECK_EQ(t.lines("E http 10.0.0.4 GET /fetch/fail HTTP/1.1 TLS threw: 500 ").size(), 1u);
  // The connection's line says HTTPS already; the request that threw updates none.
  CHECK_EQ(t.lines("I net > HTTPS client 10.0.0.4").size(), 2u);
  CHECK_EQ(t.lines("I net ~ HTTP/1.1 · 1 request").size(), 1u);
  CHECK_EQ(t.request("/").code, 200);
  CHECK_EQ(t.request("/fetch/fail").code, 500);
  CHECK_EQ(t.lines("I http > 10.0.0.4 GET / HTTP/1.1").size(), 2u); // both, one of them TLS
  CHECK_EQ(t.lines("I http > 10.0.0.4 GET / HTTP/1.1 TLS").size(), 1u);
  CHECK_EQ(t.lines("I http 10.0.0.4 GET / HTTP/1.1 200 ").size(), 1u);
  CHECK_EQ(t.lines("E http 10.0.0.4 GET /fetch/fail HTTP/1.1 threw: 500 ").size(), 1u);
  CHECK_EQ(t.lines("I net ~ HTTP/1.1 · 1 request").size(), 2u);
  // A target too long for a line gives way to the longer name: both lines end at one column.
  const std::string path = "/" + std::string(120, 'a');
  CHECK_EQ(t.request_secure(path).code, 404);
  CHECK_EQ(t.request(path).code, 404);
  const auto cut = t.lines("I http > 10.0.0.4 GET /aaa");
  REQUIRE(cut.size() == 2u);
  CHECK(cut[0].ends_with(" HTTP/1.1 TLS"));
  CHECK_EQ(cut[0].size(), cut[1].size());
}

TEST_CASE("hello-web events twin: an HTTPS connection is the parent of its handshake and of the "
          "requests on it, the handshake ending before the first request starts") {
  twin t;
  CHECK_EQ(t.request_secure("/").code, 200);
  CHECK_EQ(t.request("/").code, 200); // a plain connection beside it: another parent
  (void)t.logged();
  const std::vector<hello_twin::logged_op> ops = hello_twin::logged_ops(t.env.log);
  const auto find = [&](log::kind what, std::string_view line) -> const hello_twin::logged_op* {
    for (const hello_twin::logged_op& op : ops)
      if (op.what == what && op.line.starts_with(line))
        return &op;
    return nullptr;
  };
  const auto* secure = find(log::kind::start, "I net > HTTPS client 10.0.0.4");
  const auto* plain = find(log::kind::start, "I net > HTTP client 10.0.0.4");
  const auto* shake = find(log::kind::start, "I tls > handshake from 10.0.0.4");
  const auto* shaken = find(log::kind::done, "I tls handshake, ALPN");
  REQUIRE(secure != nullptr);
  REQUIRE(plain != nullptr);
  REQUIRE(shake != nullptr);
  REQUIRE(shaken != nullptr);
  std::vector<const hello_twin::logged_op*> requests;
  for (const hello_twin::logged_op& op : ops)
    if (op.what == log::kind::start && op.line.starts_with("I http > 10.0.0.4 GET / HTTP/1.1"))
      requests.push_back(&op);
  REQUIRE(requests.size() == 2u);
  CHECK(secure->id != plain->id);
  CHECK_EQ(secure->parent, 0u);
  CHECK_EQ(shake->parent, secure->id);
  CHECK_EQ(shaken->id, shake->id);
  CHECK_EQ(requests[0]->parent, secure->id);
  CHECK_EQ(requests[1]->parent, plain->id);
  CHECK(shaken < requests[0]); // the handshake precedes the request it carries
}

TEST_CASE("hello-web events twin: a handshake the client refuses is logged as a warning with "
          "its alert") {
  twin t;
  // The certificate is for vtr.local: the client refuses it with an alert.
  t.tls_side->cfg.server_name = "other.local";
  const auto refused = t.request_secure("/");
  CHECK(!refused.handshake);
  REQUIRE(t.sim.run_until([&] { return t.env.https->handshake_failures == 1; }, seconds(15)));
  const auto failed = t.lines("W tls ");
  REQUIRE(failed.size() == 1u);
  CHECK(failed[0].starts_with("W tls handshake failed: the client's alert "));
  CHECK(t.lines("I tls handshake,").empty());
}

// --- the mDNS address line, on host_events of its own ---------------------------------------

namespace {
// An mdns::address_change's shape (host_events takes any): the lists now, gained and lost.
struct listed {
  io::ipv4_address v4{};
  std::span<const io::ipv6_address> v6{};
};
struct changed {
  listed now, added, lost;
};
struct still_clock {
  [[nodiscard]] instant now() const noexcept { return {}; }
};
using address_sinks = log::sinks<log::recording_sink<80>>;
using address_events = web_host::host_events<web::event_log, address_sinks>;
// The lines host_events writes for `change` to `hostname`, each as "LEVEL CATEGORY MESSAGE",
// joined by newlines; `before` records logged first (link lines), which the result leaves
// out.
std::string address_lines_of(const changed& change, std::string_view hostname = "vtr"sv,
                             std::size_t before = 0) {
  still_clock clock;
  address_events events(clock_ref(clock), address_sinks(log::recording_sink<80>{}));
  for (std::size_t i = 0; i < before; ++i)
    events.link(true);
  events.mdns_addresses(change, hostname);
  (void)events.logger().drain_some(80);
  const auto& recording = events.logger().sinks().get<0>();
  std::string out;
  const std::vector<std::string> lines = hello_twin::logged_lines(&recording);
  for (std::size_t i = before; i < lines.size(); ++i)
    out += lines[i] + "\n";
  return out;
}
// 2001:db8:1111:2222:3333:4444:5555:666<last>, 38 columns.
io::ipv6_address long_v6(std::uint16_t last) {
  return io::ipv6_address::from_groups(0x2001, 0xdb8, 0x1111, 0x2222, 0x3333, 0x4444, 0x5555,
                                       static_cast<std::uint16_t>(0x6660 + last));
}
// long_v6(last)'s text.
std::string long_text(std::uint16_t last) {
  return "2001:db8:1111:2222:3333:4444:5555:666" + std::to_string(last);
}
// The lines in `lines` that name `address` as a whole field: followed by " (", or ending.
std::size_t naming(const std::string& lines, const std::string& address) {
  std::size_t count = 0;
  for (std::size_t at = lines.find(address); at != std::string::npos;
       at = lines.find(address, at + 1)) {
    const std::string_view after = std::string_view(lines).substr(at + address.size());
    count += after.starts_with(" (") || after.starts_with("\n") ? 1 : 0;
  }
  return count;
}
} // namespace

TEST_CASE("hello-web events twin: after a gain the mDNS address lines name every address "
          "advertised, four long IPv6 ones included, each gained one marked") {
  const std::array<io::ipv6_address, 4> four = {long_v6(1), long_v6(2), long_v6(3), long_v6(4)};
  changed c;
  c.now = {addr(79), four};
  c.added = {{}, std::span(four).subspan(3)};
  std::string lines = address_lines_of(c);
  CHECK_EQ(lines, "I mdns vtr.local advertises 10.0.0.79 (1 of 5)\n"
                  "I mdns vtr.local advertises " +
                      long_text(1) +
                      " (2 of 5)\n"
                      "I mdns vtr.local advertises " +
                      long_text(2) +
                      " (3 of 5)\n"
                      "I mdns vtr.local advertises " +
                      long_text(3) +
                      " (4 of 5)\n"
                      "I mdns vtr.local advertises " +
                      long_text(4) + " (5 of 5, added)\n");
  for (std::uint16_t k = 1; k <= 4; ++k)
    CHECK_EQ(naming(lines, long_text(k)), 1u);
  // All four gained at once: each named, each marked.
  c.now = {{}, four};
  c.added = {{}, four};
  lines = address_lines_of(c);
  std::string expected;
  for (std::uint16_t k = 1; k <= 4; ++k) {
    CHECK_EQ(naming(lines, long_text(k)), 1u);
    expected += "I mdns vtr.local advertises " + long_text(k) + " (" + std::to_string(k) +
                " of 4, added)\n";
  }
  CHECK_EQ(lines, expected);
}

TEST_CASE("hello-web events twin: after a loss the mDNS address lines are warnings naming every "
          "address still advertised and each one lost, four long IPv6 ones included") {
  const std::array<io::ipv6_address, 4> four = {long_v6(1), long_v6(2), long_v6(3), long_v6(4)};
  changed c;
  c.now = {addr(2), std::span(four).first(2)};
  c.lost = {{}, std::span(four).subspan(2)};
  std::string lines = address_lines_of(c);
  CHECK_EQ(lines, "W mdns vtr.local advertises 10.0.0.2 (1 of 3)\n"
                  "W mdns vtr.local advertises " +
                      long_text(1) +
                      " (2 of 3)\n"
                      "W mdns vtr.local advertises " +
                      long_text(2) +
                      " (3 of 3)\n"
                      "W mdns vtr.local no longer advertises " +
                      long_text(3) +
                      "\n"
                      "W mdns vtr.local no longer advertises " +
                      long_text(4) + "\n");
  for (std::uint16_t k = 1; k <= 4; ++k)
    CHECK_EQ(naming(lines, long_text(k)), 1u);
  // The IPv4 address lost with all four IPv6 ones kept.
  c.now = {{}, four};
  c.lost = {addr(1), {}};
  lines = address_lines_of(c);
  CHECK_EQ(lines, "W mdns vtr.local advertises " + long_text(1) +
                      " (1 of 4)\n"
                      "W mdns vtr.local advertises " +
                      long_text(2) +
                      " (2 of 4)\n"
                      "W mdns vtr.local advertises " +
                      long_text(3) +
                      " (3 of 4)\n"
                      "W mdns vtr.local advertises " +
                      long_text(4) +
                      " (4 of 4)\n"
                      "W mdns vtr.local no longer advertises 10.0.0.1\n");
}

TEST_CASE("hello-web events twin: after a mixed change the mDNS address lines name every "
          "address advertised, those gained marked, and every address lost") {
  const std::array<io::ipv6_address, 4> now = {long_v6(1), long_v6(2), long_v6(3), long_v6(4)};
  const std::array<io::ipv6_address, 2> gone = {long_v6(5), long_v6(6)};
  changed c;
  c.now = {addr(2), now};
  c.added = {addr(2), std::span(now).subspan(2)};
  c.lost = {addr(1), gone};
  const std::string lines = address_lines_of(c);
  CHECK_EQ(lines, "W mdns vtr.local advertises 10.0.0.2 (1 of 5, added)\n"
                  "W mdns vtr.local advertises " +
                      long_text(1) +
                      " (2 of 5)\n"
                      "W mdns vtr.local advertises " +
                      long_text(2) +
                      " (3 of 5)\n"
                      "W mdns vtr.local advertises " +
                      long_text(3) +
                      " (4 of 5, added)\n"
                      "W mdns vtr.local advertises " +
                      long_text(4) +
                      " (5 of 5, added)\n"
                      "W mdns vtr.local no longer advertises 10.0.0.1\n"
                      "W mdns vtr.local no longer advertises " +
                      long_text(5) +
                      "\n"
                      "W mdns vtr.local no longer advertises " +
                      long_text(6) + "\n");
  for (std::uint16_t k = 1; k <= 6; ++k)
    CHECK_EQ(naming(lines, long_text(k)), 1u);
}

TEST_CASE("hello-web events twin: the mDNS address lines are logged whole or not at all when the "
          "log's ring is nearly full") {
  const std::array<io::ipv6_address, 4> four = {long_v6(1), long_v6(2), long_v6(3), long_v6(4)};
  changed c;
  c.now = {addr(2), four};
  c.added = {addr(2), {}};
  // The ring holds 64 records: with 59 before, the five lines still fit; with 60, none is
  // logged and the five are counted as drops.
  REQUIRE(address_events::logger_type::config_type::ring_records == 64u);
  std::string lines = address_lines_of(c, "vtr"sv, 59);
  CHECK_EQ(lines, "I mdns vtr.local advertises 10.0.0.2 (1 of 5, added)\n"
                  "I mdns vtr.local advertises " +
                      long_text(1) +
                      " (2 of 5)\n"
                      "I mdns vtr.local advertises " +
                      long_text(2) +
                      " (3 of 5)\n"
                      "I mdns vtr.local advertises " +
                      long_text(3) +
                      " (4 of 5)\n"
                      "I mdns vtr.local advertises " +
                      long_text(4) + " (5 of 5)\n");
  lines = address_lines_of(c, "vtr"sv, 60);
  CHECK_EQ(lines, "W log dropped 5 records on core 0\n");
}

TEST_CASE("hello-web events twin: an mDNS address line names its address in full whatever the "
          "hostname's length") {
  const std::array<io::ipv6_address, 1> one = {long_v6(1)};
  changed c;
  c.now = {{}, one};
  c.added = {{}, one};
  const std::string label(63, 'v'); // the longest DNS label
  CHECK_EQ(address_lines_of(c, label),
           "I mdns " + label + ".local advertises " + long_text(1) + " (1 of 1, added)\n");
}

TEST_CASE("hello-web events twin: the mDNS address lines say when no address is left, and "
          "name each one lost") {
  const std::array<io::ipv6_address, 1> link_local = {
      io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 1)};
  changed c;
  c.lost = {addr(1), link_local};
  CHECK_EQ(address_lines_of(c), "W mdns vtr.local advertises no address\n"
                                "W mdns vtr.local no longer advertises 10.0.0.1\n"
                                "W mdns vtr.local no longer advertises fe80::1\n");
}

// --- the lines' times and the status line's marks over the host's NTP events --------------

namespace {
// A clock the test sets.
struct set_clock {
  instant at{};
  [[nodiscard]] instant now() const noexcept { return at; }
};
// A console output that keeps what it is given.
struct kept_text {
  std::string* text;
  void write(std::string_view s) noexcept { text->append(s); }
};
} // namespace

TEST_CASE("hello-web events twin: a line logged with the RTC's time keeps its mark when NTP's "
          "time comes before the console prints it") {
  // The UEFI host's console, paced by its UART, prints a line seconds after it was logged;
  // NTP's time may come in between (hello_web_qemu's GET /now answered with the RTC's time).
  using console = log::console_sink<kept_text, true>;
  using sinks_type = log::sinks<console>;
  set_clock clock;
  std::string text;
  web_host::host_events<web::event_log, sinks_type, true> events(
      clock_ref(clock), sinks_type(console(kept_text{&text}, {.colors = false})));
  constexpr std::int64_t noon_ns = 1'797'249'600'000'000'000; // 2026-12-14T12:00:00Z
  clock.at = instant{} + milliseconds(500);
  events.address(addr(4), addr(1)); // before any wall clock: the uptime
  clock.at = instant{} + seconds(1);
  events.ntp_rtc_time(noon_ns);
  (void)events.logger().drain_some(1); // a sink keeps one change back (log::line_clock)
  clock.at = instant{} + seconds(2);
  events.address(addr(2), addr(1));
  clock.at = instant{} + seconds(3);
  events.ntp_wall_time(noon_ns + 2'000'000'000 + 500'000'000); // the RTC was 0.5 s slow
  clock.at = instant{} + seconds(4);
  events.address(addr(3), addr(1));
  (void)events.logger().drain_some(4);
  CHECK_EQ(text, std::string("+0.500 I dhcp address 10.0.0.4, DNS server 10.0.0.1\n"
                             "~12:00:01.00 I dhcp address 10.0.0.2, DNS server 10.0.0.1\n"
                             "12:00:03.500 I dhcp address 10.0.0.3, DNS server 10.0.0.1\n"));
}

namespace {
// A machine whose time before NTP's is not its RTC's.
struct from_host {
  static std::string_view name() noexcept { return "the host"; }
};
} // namespace

namespace {
using boot_sinks = log::sinks<log::recording_sink<16>>;
using boot_events = web_host::host_events<web::event_log, boot_sinks>;
// The UEFI host's address hook (host_log.hpp's address_changed) at `at`: the lease's line, or
// its loss, then the boot's step.
void address_changed(set_clock& clock, boot_events& events, web_host::boot_steps& boot, instant at,
                     io::ipv4_address address) {
  clock.at = at;
  if (address == io::ipv4_address{})
    events.address_lost();
  else
    events.address(address, addr(1));
  boot.address(events.logger(), at, address);
}
// The boot records `events` logged: each as "MESSAGE at NS".
std::vector<std::string> boot_records(boot_events& events) {
  (void)events.logger().drain_some(16);
  const auto& said = events.logger().sinks().get<0>();
  std::vector<std::string> out;
  char text[128];
  for (std::size_t i = 0; i < said.size(); ++i)
    if (said[i].cat().id == log::cat::boot.id)
      out.push_back(std::string(said.message(i, text)) + " at " + std::to_string(said[i].at.ns));
  return out;
}
} // namespace

TEST_CASE("hello-web events twin: the address's boot step is recorded once when the lease is "
          "renewed, lost and bound again") {
  set_clock clock;
  boot_events events(clock_ref(clock), boot_sinks(log::recording_sink<16>{}));
  web_host::boot_steps boot;
  address_changed(clock, events, boot, instant{} + seconds(3), addr(4));
  address_changed(clock, events, boot, instant{} + seconds(60), addr(4)); // renewed
  address_changed(clock, events, boot, instant{} + seconds(90), io::ipv4_address{});
  address_changed(clock, events, boot, instant{} + seconds(95), addr(5));
  const std::vector<std::string> said = boot_records(events);
  CHECK_EQ(said.size(), std::size_t{1});
  REQUIRE(said.size() == 1u);
  CHECK_EQ(said[0], "address 10.0.0.4 at 3000000000");
}

TEST_CASE("hello-web events twin: a lease lost before the first address records no step until "
          "an address is bound") {
  set_clock clock;
  boot_events events(clock_ref(clock), boot_sinks(log::recording_sink<16>{}));
  web_host::boot_steps boot;
  address_changed(clock, events, boot, instant{} + seconds(2), io::ipv4_address{});
  CHECK(boot_records(events).empty());
  address_changed(clock, events, boot, instant{} + seconds(9), addr(6));
  address_changed(clock, events, boot, instant{} + seconds(70), addr(6)); // renewed
  const std::vector<std::string> said = boot_records(events);
  CHECK_EQ(said.size(), std::size_t{1});
  REQUIRE(said.size() == 1u);
  CHECK_EQ(said[0], "address 10.0.0.6 at 9000000000");
}

TEST_CASE("hello-web events twin: the clock's boot step is recorded once, at its first "
          "synchronization") {
  set_clock clock;
  boot_events events(clock_ref(clock), boot_sinks(log::recording_sink<16>{}));
  web_host::boot_steps boot;
  // The UEFI host's refresh sees the clock synchronized each second (host_log.hpp).
  boot.clock(events.logger(), instant{} + seconds(4), 2);
  boot.clock(events.logger(), instant{} + seconds(4), 2);
  boot.clock(events.logger(), instant{} + seconds(68), 3); // a later adjustment
  const std::vector<std::string> said = boot_records(events);
  CHECK_EQ(said.size(), std::size_t{1});
  REQUIRE(said.size() == 1u);
  CHECK_EQ(said[0], "clock synchronized by NTP, stratum 2 at 4000000000");
}

TEST_CASE("hello-web events twin: the lines about the time before NTP's name the source that the "
          "host found at boot") {
  using sinks_type = log::sinks<log::recording_sink<8>>;
  set_clock clock;
  web_host::host_events<web::event_log, sinks_type, true, from_host> events(
      clock_ref(clock), sinks_type(log::recording_sink<8>{}));
  using web_host::rtc_seed;
  events.ntp_seeded({.what = rtc_seed::outcome::unreadable, .why = "it has none"});
  events.ntp_seeded({.what = rtc_seed::outcome::implausible, .unix_s = 946'684'800});
  events.ntp_seeded({.what = rtc_seed::outcome::seeded, .unix_s = 1'797'249'600});
  events.ntp_rtc_time(1'797'249'600'000'000'000);
  events.ntp_adjusted({.what = ntp::adjustment::kind::stepped, .step = 0.5}, 0.0, 2);
  (void)events.logger().drain_some(8);
  const auto& said = events.logger().sinks().template get<0>();
  const std::string_view lines[] = {
      "no time from the host (it has none): no time until NTP's",
      "the host's 2000-01-01T00:00:00Z is implausible: no time until NTP's",
      "time from the host: 2026-12-14T12:00:00Z, not synchronized",
      "clock moved from the host's time to NTP's by 500.000 ms",
  };
  REQUIRE(said.size() == std::size(lines));
  char text[128];
  for (std::size_t i = 0; i < std::size(lines); ++i)
    CHECK_EQ(said.message(i, text), lines[i]);
}

TEST_CASE("hello-web events twin: the status line's kiss stays while not synchronized, then for "
          "status_kiss_shown after it came, timed from when it came") {
  using sinks_type = log::sinks<log::recording_sink<8>>;
  set_clock clock{.at = instant{} + seconds(1000)};
  web_host::host_events<web::event_log, sinks_type, true> events(
      clock_ref(clock), sinks_type(log::recording_sink<8>{}));
  const io::ipv6_endpoint server(io::ipv4_endpoint(addr(10), 123));
  const auto kiss = [&](std::uint32_t code) {
    events.ntp_association(
        {.what = ntp::association_event::kind::kiss, .association = 0, .kiss_code = code}, server);
  };
  const auto shown = [&] { return events.ntp_marks_at(clock.at, seconds(86'400)).kiss_code; };
  kiss(ntp::deny_code);
  CHECK_EQ(shown(), ntp::deny_code);
  CHECK(events.ntp_marks_at(clock.at, seconds(86'400)).kiss_from ==
        io::ipv6_address::mapped(addr(10)));
  // Not synchronized: however old, it stays.
  clock.at = clock.at + web_host::status_kiss_shown * 6;
  CHECK_EQ(shown(), ntp::deny_code);
  // Synchronized: an old kiss is gone; a new one stays for status_kiss_shown from its
  // arrival (not from the clock's origin), then goes.
  events.ntp_adjusted({.what = ntp::adjustment::kind::slewed}, 0.001, 2);
  CHECK_EQ(shown(), 0u);
  kiss(ntp::rate_code);
  const instant came = clock.at;
  clock.at = came + web_host::status_kiss_shown - seconds(1);
  CHECK_EQ(shown(), ntp::rate_code);
  clock.at = came + web_host::status_kiss_shown;
  CHECK_EQ(shown(), 0u);
  (void)events.logger().drain_some(8);
}
