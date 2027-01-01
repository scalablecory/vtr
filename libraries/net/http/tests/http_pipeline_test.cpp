// http::pipelined_client (decision 0052): the note's validation list over a scripted
// stream that holds, partly completes, fails and releases each write; the peer's
// behaviours (100 Continue accepted, refused, late, twice, never; early, malformed and
// closing responses); exhaustion and cancellation; and a simulated twin against the vtr
// server.
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>
#include <vtr/exec/executor.hpp>
#include <vtr/http/pipeline.hpp>
#include <vtr/http/server.hpp>
#include <vtr/http/testing/entries.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/io/testing/scripted_stream.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;

namespace {

using sstream = io::legacy_stream<io::testing::scripted_stream<false, 32768>>;
using ostream = io::legacy_stream<io::testing::scripted_stream<true, 32768>>;
template <class S = sstream, std::size_t N = 8, class Clock = void>
using pclient = http::pipelined_client<S, exec::executor, sync::wait_list, N, Clock>;

struct env {
  env() : clock(w), ex(clock_ref(clock)) {}
  sim::world w;
  sim::virtual_clock clock;
  exec::executor ex;
  fixed_buffer_pool<4096, 8> pool;
  http::pipeline_config cfg;
  http::pipeline_stats st;

  // Runs until nothing moves without time passing.
  template <class S>
  void settle(S& s) {
    for (int i = 0; i < 100000; ++i) {
      bool p = ex.fire_timers() > 0;
      p |= ex.run_ready(64) > 0;
      p |= s.poll();
      if (!p)
        return;
    }
    vtr::panic("settle: no quiescence (a spin?)");
  }
  // Runs until `done`, advancing virtual time to the next timer when idle, within `limit`.
  template <class S, class Done>
  bool run(S& s, Done&& done, duration limit = seconds(120)) {
    const instant end = w.now() + limit;
    for (int i = 0; i < 100000; ++i) {
      settle(s);
      if (done())
        return true;
      const instant d = ex.next_timer();
      if (d == instant::max() || d > end)
        return done();
      w.wait(d);
    }
    return done();
  }
  void advance(duration d) { w.wait(w.now() + d); }
};

// A final response that arrives in wait_continue() goes here (it outlives every request).
http::testing::entries<> continue_arena;

std::string text(std::span<const std::byte> b) {
  return {reinterpret_cast<const char*>(b.data()), b.size()};
}

struct outcome {
  int status = 0;
  std::string body;
  bool done = false, sent = false;
  io::error err{};
  bool retry_safe = false;
};

// Reads a response to its end into `o`.
template <class R>
task<void> collect(R& r, outcome* o) {
  auto arena = std::make_unique<http::testing::entries<>>(); // this response's own
  auto h = co_await r.receive(*arena);
  if (!h) {
    o->err = h.error();
    o->retry_safe = r.retry_safe();
    o->done = true;
    co_return;
  }
  o->status = (*h)->status;
  for (;;) {
    auto p = co_await r.read();
    if (!p) {
      o->err = p.error();
      o->retry_safe = r.retry_safe();
      break;
    }
    if (p->empty())
      break;
    o->body += text(*p);
  }
  o->done = true;
}

// begin, (wait for `gate` while owning the connection), finish, receive.
template <class C>
task<void> get(C& c, std::string target, outcome* o, sync::event* gate = nullptr) {
  auto r = co_await c.begin("GET", target, "h");
  if (!r) {
    o->err = r.error();
    o->done = true;
    co_return;
  }
  if (gate)
    (void)co_await gate->wait();
  if (!co_await r->finish()) {
    o->err = c.error();
    o->done = true;
    co_return;
  }
  o->sent = true;
  co_await collect(*r, o);
}

std::string ok(std::string_view body) {
  return "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" +
         std::string(body);
}

// A bodiless POST (not idempotent): begin, finish, receive; retry_safe kept on failure.
template <class C>
task<void> post(C& c, std::string target, outcome* o) {
  auto r = co_await c.begin("POST", target, "h");
  if (!r) {
    o->err = r.error();
    o->done = true;
    co_return;
  }
  if (!co_await r->finish()) {
    o->err = c.error();
    o->retry_safe = r->retry_safe();
    o->done = true;
    co_return;
  }
  o->sent = true;
  co_await collect(*r, o);
}

} // namespace

// --- pay-for-use ---------------------------------------------------------------------------

TEST_CASE("http pipeline: Clock = void adds nothing to the slot, the request or the client") {
  using plain = pclient<>;
  using timed = pclient<sstream, 8, sim::virtual_clock>;
  static_assert(std::is_empty_v<http::detail::clock_holder<void>>);
  static_assert(std::is_empty_v<http::detail::timing_store<void>>);
  static_assert(sizeof(plain::slot) == sizeof(http::detail::pipeline_slot_base));
  static_assert(sizeof(plain::request) == sizeof(void*) + 2 * sizeof(std::uint32_t));
  static_assert(sizeof(timed::request) >= sizeof(plain::request) + sizeof(http::request_timing));
  static_assert(sizeof(timed) > sizeof(plain));
  CHECK(true);
}

// --- sending ---------------------------------------------------------------------------------

TEST_CASE("http pipeline: a lone request is sent at once, alone, with flush") {
  env e;
  sstream s;
  pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  outcome a;
  e.ex.spawn(get(c, "/a", &a));
  e.settle(s);
  REQUIRE(s.pending_writes() == 1u);
  CHECK(s.pending_bytes() == "GET /a HTTP/1.1\r\nHost: h\r\n\r\n");
  CHECK(s.pending_mode() == io::flush);
  s.complete_write();
  s.feed(ok("hi"));
  REQUIRE(e.run(s, [&] { return a.done; }));
  CHECK_EQ(a.status, 200);
  CHECK(a.body == "hi");
  CHECK_EQ(e.st.sends, 1u);
  CHECK_EQ(e.st.handoffs, 0u);
}

TEST_CASE("http pipeline_config: valid refuses what client_config refuses, no batch or send "
          "rounds, and drain or continue timeouts that are not positive") {
  CHECK(http::pipeline_config{}.valid());
  const auto with = [](auto set) {
    http::pipeline_config c;
    set(c);
    return c.valid();
  };
  CHECK(!with([](auto& c) { c.read_timeout = duration{}; })); // client_config's
  CHECK(!with([](auto& c) { c.batch_target = 0; }));
  CHECK(!with([](auto& c) { c.send_rounds = 0; }));
  CHECK(!with([](auto& c) { c.drain_timeout = duration{}; }));
  CHECK(!with([](auto& c) { c.continue_timeout = seconds(-1); }));
  CHECK(with([](auto& c) { c.handoff_budget = 0; })); // never hand off
  CHECK(with([](auto& c) { c.max_drain = 0; }));      // retire instead of draining
}

TEST_CASE("http pipeline: with an invalid config begin fails with invalid_argument and nothing "
          "is sent") {
  env e;
  e.cfg.send_rounds = 0;
  sstream s;
  pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  outcome a;
  e.ex.spawn(get(c, "/a", &a));
  e.settle(s);
  REQUIRE(a.done);
  CHECK(a.err == io::error::invalid_argument);
  CHECK_EQ(s.pending_writes(), 0u);
  CHECK_EQ(e.st.requests, 0u);
}

TEST_CASE("http pipeline: writers already queued fill one buffer, one send, no copy between") {
  env e;
  sstream s;
  pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  sync::event gate(e.ex);
  outcome a, b, d;
  e.ex.spawn(get(c, "/a", &a, &gate)); // owns the connection until the gate opens
  e.ex.spawn(get(c, "/b", &b));
  e.ex.spawn(get(c, "/c", &d));
  e.settle(s);
  CHECK_EQ(s.pending_writes(), 0u); // nothing finished yet
  CHECK(!b.done && !d.done);
  CHECK_EQ(e.st.requests, 1u);
  gate.set();
  e.settle(s);
  // A handed off to B, B to C; C found no writer waiting and sent all three.
  REQUIRE(s.pending_writes() == 1u);
  CHECK_EQ(s.pending_bytes(), std::string_view("GET /a HTTP/1.1\r\nHost: h\r\n\r\nGET /b "
                                               "HTTP/1.1\r\nHost: h\r\n\r\nGET /c "
                                               "HTTP/1.1\r\nHost: h\r\n\r\n"));
  CHECK_EQ(e.st.handoffs, 2u);
  CHECK_EQ(e.st.sends, 1u);
  s.complete_write();
  s.feed(ok("a") + ok("bb") + ok("ccc"));
  REQUIRE(e.run(s, [&] { return a.done && b.done && d.done; }));
  CHECK(a.body == "a");
  CHECK(b.body == "bb");
  CHECK(d.body == "ccc");
  CHECK_EQ(e.st.responses, 3u);
}

TEST_CASE("http pipeline: batch_target and handoff_budget send although writers wait") {
  for (int which : {0, 1}) {
    env e;
    if (which == 0)
      e.cfg.batch_target = 20; // one head is over it
    else
      e.cfg.handoff_budget = 1;
    sstream s;
    pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
    sync::event gate(e.ex);
    outcome a, b, d;
    e.ex.spawn(get(c, "/a", &a, &gate));
    e.ex.spawn(get(c, "/b", &b));
    e.ex.spawn(get(c, "/c", &d));
    e.settle(s);
    gate.set();
    e.settle(s);
    REQUIRE(s.pending_writes() == 1u);
    if (which == 0)
      CHECK(s.pending_bytes() == "GET /a HTTP/1.1\r\nHost: h\r\n\r\n"); // over the target
    else
      CHECK(s.pending_bytes() ==
            "GET /a HTTP/1.1\r\nHost: h\r\n\r\nGET /b HTTP/1.1\r\nHost: h\r\n\r\n");
    s.auto_writes = true;
    s.feed(ok("a") + ok("b") + ok("c"));
    REQUIRE(e.run(s, [&] { return a.done && b.done && d.done; }));
    CHECK(d.body == "c");
  }
}

TEST_CASE("http pipeline: the second buffer fills while the first is in flight and goes at once "
          "on completion") {
  env e;
  sstream s;
  pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  sync::event gate(e.ex);
  outcome a, b, d;
  e.ex.spawn(get(c, "/a", &a));
  e.settle(s);
  REQUIRE(s.pending_writes() == 1u); // A in flight, held
  e.ex.spawn(get(c, "/b", &b, &gate));
  e.ex.spawn(get(c, "/c", &d));
  e.settle(s);
  gate.set();
  e.settle(s);
  // B handed off to C; C waits for the send in flight (one at a time).
  CHECK_EQ(s.pending_writes(), 1u);
  CHECK(s.pending_bytes() == "GET /a HTTP/1.1\r\nHost: h\r\n\r\n");
  CHECK(e.st.send_waits >= 1u);
  s.complete_write();
  s.poll(); // resumes only the coroutine whose send completed, not the executor's queue
  // The completing send sent the second buffer itself, before C (waiting for the send in
  // flight) ran again: B and C together.
  REQUIRE(s.pending_writes() == 1u);
  CHECK(s.pending_bytes() ==
        "GET /b HTTP/1.1\r\nHost: h\r\n\r\nGET /c HTTP/1.1\r\nHost: h\r\n\r\n");
  e.settle(s);
  CHECK_EQ(s.pending_writes(), 1u);
  CHECK_EQ(e.st.sends, 2u);
  s.complete_write();
  s.feed(ok("a") + ok("b") + ok("c"));
  REQUIRE(e.run(s, [&] { return a.done && b.done && d.done; }));
  CHECK(b.body == "b");
}

namespace {
const std::string big(6000, 'z');
template <class C>
task<void> put_borrowed(C& c, bool* wrote, bool* finished) {
  auto r = co_await c.begin("PUT", "/big", "h");
  REQUIRE(r.has_value());
  REQUIRE(r->set_content_length(big.size()));
  *wrote = co_await r->write_borrowed(std::as_bytes(std::span(big)));
  *finished = co_await r->finish();
  outcome o;
  co_await collect(*r, &o);
}
} // namespace

TEST_CASE("http pipeline: borrowed memory is sent in place and used until the write completes") {
  env e;
  sstream s;
  pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  bool wrote = false, finished = false;
  e.ex.spawn(put_borrowed(c, &wrote, &finished));
  e.settle(s);
  // The stream has no write_gather: the table goes range by range (head, then the bytes).
  REQUIRE(s.pending_writes() == 1u);
  CHECK(s.pending_bytes() == "PUT /big HTTP/1.1\r\nHost: h\r\nContent-Length: 6000\r\n\r\n");
  s.complete_write();
  e.settle(s);
  REQUIRE(s.pending_writes() == 1u);
  // The caller's memory itself, not a copy.
  CHECK(s.pending_bytes().data() == big.data());
  CHECK(!wrote);          // still in use
  s.complete_write(1000); // part of it
  e.settle(s);
  CHECK(!wrote);
  REQUIRE(s.pending_writes() == 1u);
  CHECK(s.pending_bytes().data() == big.data() + 1000);
  s.complete_write();
  e.settle(s);
  CHECK(wrote);
  CHECK(finished);
  CHECK_EQ(s.pending_writes(), 0u); // the length was met: nothing more to send
  s.feed(ok(""));
  e.settle(s);
  CHECK_EQ(e.st.sends, 1u);
}

namespace {
template <class C>
task<void> put_copied(C& c, std::string target, std::size_t n, outcome* o) {
  auto r = co_await c.begin("PUT", target, "h");
  REQUIRE(r.has_value());
  REQUIRE(r->set_content_length(n));
  const std::string body(n, 'q');
  bool ok = co_await r->write(body);
  if (ok)
    ok = co_await r->finish();
  if (!ok) {
    o->err = c.error();
    o->done = true;
    co_return;
  }
  co_await collect(*r, o);
}
} // namespace

TEST_CASE("http pipeline: backpressure keeps to two send buffers and one send in flight") {
  env e;
  ostream s; // owned writes: buffers held until released (acknowledged)
  pclient<ostream> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  outcome o[5];
  for (int i = 0; i < 5; ++i)
    e.ex.spawn(put_copied(c, "/" + std::to_string(i), 3000, &o[i]));
  std::size_t most_live = 0;
  std::string replies;
  for (int i = 0; i < 5; ++i)
    replies += ok("");
  s.feed(replies);
  for (int step = 0; step < 200; ++step) {
    e.settle(s);
    CHECK(s.pending_writes() <= 1u);
    most_live = std::max(most_live, e.pool.stats().live_bytes);
    // Two client buffers and the response buffer, plus what the stream still holds.
    CHECK(e.pool.stats().live_bytes <= (3 + s.held()) * 4096u);
    if (s.pending_writes())
      s.complete_write();
    else if (s.held())
      s.release_owned();
    else if (o[0].done && o[1].done && o[2].done && o[3].done && o[4].done)
      break;
  }
  for (auto& x : o)
    CHECK(x.done && x.status == 200);
  CHECK(e.st.send_waits > 0u);
  CHECK(most_live <= 5u * 4096u);
}

namespace {
struct reserve_state {
  bool reserved = false, flushed = false, finished = false, canceled = false;
};
template <class C>
task<void> reserver(C& c, reserve_state* st, io::cancel_token t, sync::event* hold = nullptr) {
  auto r = co_await c.begin("PUT", "/r", "h");
  REQUIRE(r.has_value());
  st->reserved = co_await r->wait_for_flush_ready(t);
  st->canceled = !st->reserved;
  if (hold)
    (void)co_await hold->wait(); // holding the reservation (and ownership)
  REQUIRE(co_await r->write("x"));
  st->flushed = co_await r->flush();
  st->finished = co_await r->finish();
  outcome o;
  co_await collect(*r, &o);
}
// Finishes (handing off to the reserver), then waits for its bytes to be sent.
template <class C>
task<void> finisher(C& c, sync::event* gate, bool* sent) {
  auto r = co_await c.begin("GET", "/y", "h");
  REQUIRE(r.has_value());
  (void)co_await gate->wait();
  REQUIRE(co_await r->finish());
  *sent = co_await r->wait_for_sent();
  outcome o;
  co_await collect(*r, &o);
}
// Reserves, waits for `gate`, then finishes a GET.
template <class C>
task<void> reserve_then_finish(C& c, sync::event* gate, reserve_state* st, outcome* o) {
  auto r = co_await c.begin("GET", "/rf", "h");
  REQUIRE(r.has_value());
  st->reserved = co_await r->wait_for_flush_ready({});
  (void)co_await gate->wait();
  st->finished = co_await r->finish();
  co_await collect(*r, o);
}
} // namespace

TEST_CASE("http pipeline: a reserved finish sends at once, though writers wait") {
  env e;
  sstream s;
  pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  sync::event gate(e.ex);
  reserve_state rs;
  outcome r, w;
  e.ex.spawn(reserve_then_finish(c, &gate, &rs, &r));
  e.settle(s);
  CHECK(rs.reserved);
  e.ex.spawn(get(c, "/w", &w)); // waits for send ownership
  e.settle(s);
  gate.set();
  e.settle(s);
  // Without the reservation the finish would hand off to W and both would go together.
  REQUIRE(s.pending_writes() == 1u);
  CHECK(s.pending_bytes() == "GET /rf HTTP/1.1\r\nHost: h\r\n\r\n");
  CHECK_EQ(e.st.handoffs, 0u);
  s.auto_writes = true;
  s.feed(ok("rf") + ok("w"));
  REQUIRE(e.run(s, [&] { return r.done && w.done; }));
  CHECK(r.body == "rf");
  CHECK(w.body == "w");
  CHECK_EQ(e.st.sends, 2u);
}

TEST_CASE("http pipeline: the flush reservation waits for the send in flight, and the next "
          "submission is its holder's") {
  env e;
  sstream s;
  pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  outcome a;
  e.ex.spawn(get(c, "/a", &a));
  e.settle(s);
  REQUIRE(s.pending_writes() == 1u); // A in flight
  sync::event gate(e.ex), hold(e.ex);
  bool y_sent = false;
  reserve_state rs;
  e.ex.spawn(finisher(c, &gate, &y_sent)); // Y owns the connection
  e.ex.spawn(reserver(c, &rs, {}, &hold)); // R waits for it
  e.settle(s);
  gate.set(); // Y finishes: R waits, so Y hands off (its bytes stay buffered)
  e.settle(s);
  CHECK_EQ(e.st.handoffs, 1u);
  CHECK(!rs.reserved); // a send is in flight
  s.complete_write();  // A's send completes: R reserves the next submission
  e.settle(s);
  CHECK(rs.reserved);
  // Y wants its bytes out (wait_for_sent), but they are in R's batch: nothing is sent
  // while R holds the reservation, however long.
  CHECK_EQ(s.pending_writes(), 0u);
  e.advance(seconds(1));
  e.settle(s);
  CHECK_EQ(s.pending_writes(), 0u);
  CHECK(!y_sent);
  hold.set(); // R writes "x" and flushes: Y's and R's bytes in that one send
  e.settle(s);
  REQUIRE(s.pending_writes() == 1u);
  CHECK_EQ(s.pending_bytes(), std::string_view("GET /y HTTP/1.1\r\nHost: h\r\n\r\nPUT /r "
                                               "HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: "
                                               "chunked\r\n\r\n1\r\nx\r\n"));
  s.complete_write();
  e.settle(s);
  CHECK(rs.flushed);
  CHECK(y_sent);
  s.auto_writes = true;
  s.feed(ok("a") + ok("y") + ok("r"));
  REQUIRE(e.run(s, [&] { return rs.finished && a.done; }));
  CHECK_EQ(e.st.sends, 3u); // A; Y with R; R's last chunk
}

TEST_CASE("http pipeline: a canceled reservation wait reserves nothing") {
  env e;
  sstream s;
  pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  outcome a;
  e.ex.spawn(get(c, "/a", &a));
  e.settle(s);
  REQUIRE(s.pending_writes() == 1u);
  io::cancel_source src;
  reserve_state rs;
  e.ex.spawn(reserver(c, &rs, src.token()));
  e.settle(s);
  CHECK(!rs.reserved);
  src.request_cancel();
  e.settle(s);
  CHECK(rs.canceled);
  // R went on without a reservation: its flush waits for A's send like anyone's.
  CHECK_EQ(s.pending_writes(), 1u);
  s.auto_writes = true;
  s.feed(ok("a") + ok("r"));
  REQUIRE(e.run(s, [&] { return rs.finished && a.done; }));
  CHECK(rs.flushed);
}

namespace {
template <class C>
task<void> flusher(C& c, bool* flushed, bool* finished) {
  auto r = co_await c.begin("POST", "/f", "h");
  REQUIRE(r.has_value());
  REQUIRE(co_await r->write("abc"));
  *flushed = co_await r->flush();
  *finished = co_await r->finish();
  outcome o;
  co_await collect(*r, &o);
}
} // namespace

TEST_CASE("http pipeline: flush waits for its watermark; a partial write advances only what it "
          "confirmed") {
  env e;
  sstream s;
  pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  bool flushed = false, finished = false;
  e.ex.spawn(flusher(c, &flushed, &finished));
  e.settle(s);
  REQUIRE(s.pending_writes() == 1u);
  const std::string first(s.pending_bytes());
  s.complete_write(10);
  e.settle(s);
  CHECK(!flushed);
  CHECK_EQ(c.progress().completed, 10u);
  CHECK_EQ(c.progress().submitted, first.size());
  REQUIRE(s.pending_writes() == 1u);
  CHECK(s.pending_bytes() == std::string_view(first).substr(10)); // the rest, resubmitted
  s.complete_write();
  e.settle(s);
  CHECK(flushed);
  CHECK_EQ(c.progress().completed, first.size());
  s.auto_writes = true;
  s.feed(ok(""));
  REQUIRE(e.run(s, [&] { return finished; }));
  CHECK(s.wire() == first + "0\r\n\r\n");
}

namespace {
using timed_client = pclient<sstream, 8, sim::virtual_clock>;
template <class C>
task<void> keep(C& c, std::string target, std::optional<typename C::request>* out,
                sync::event* gate) {
  auto r = co_await c.begin("GET", target, "h");
  REQUIRE(r.has_value());
  if (gate)
    (void)co_await gate->wait();
  REQUIRE(co_await r->finish());
  *out = std::move(*r);
}
} // namespace

TEST_CASE("http pipeline: partial writes across request boundaries stamp only what they "
          "confirmed") {
  env e;
  sstream s;
  timed_client c(s, e.ex, e.ex, e.pool, e.cfg, e.st, e.clock);
  sync::event gate(e.ex);
  std::optional<timed_client::request> ra, rb;
  e.ex.spawn(keep(c, "/a", &ra, &gate));
  e.ex.spawn(keep(c, "/b", &rb, nullptr));
  e.settle(s);
  e.advance(milliseconds(1));
  gate.set();
  e.settle(s);
  // A handed off; B sent both and awaits its send (B's handle comes back after it).
  REQUIRE(ra.has_value());
  REQUIRE(s.pending_writes() == 1u);
  const instant t0 = e.w.now();
  const std::size_t len_a = std::string_view("GET /a HTTP/1.1\r\nHost: h\r\n\r\n").size();
  const auto& ta = ra->timing();
  CHECK(ta.send_requested == ta.send_acquired); // A had the connection at once
  CHECK(ta.first_byte_serialized == t0);
  CHECK(ta.first_send_started == t0);
  CHECK(ta.first_send_completed == instant::min());
  e.advance(milliseconds(1));
  const instant t1 = e.w.now();
  s.complete_write(len_a + 3); // all of A, part of B
  e.settle(s);
  CHECK(ta.first_send_completed == t1);
  CHECK(ta.last_send_completed == t1);
  CHECK(!rb.has_value()); // B's bytes are not all out
  e.advance(milliseconds(1));
  const instant t2 = e.w.now();
  s.complete_write();
  e.settle(s);
  REQUIRE(rb.has_value());
  const auto& tb = rb->timing();
  CHECK(tb.send_requested < tb.send_acquired);           // B waited for A
  CHECK(ta.first_send_started == tb.first_send_started); // one reading for the send
  CHECK(tb.first_send_completed == t1);
  CHECK(tb.last_send_completed == t2);
  CHECK(ta.last_send_completed == t1); // not covered by the second completion
  CHECK(tb.last_send_started == t1);   // the rest was a second attempt, after t1
  CHECK(ta.last_send_started == t0);
  // Receive boundaries.
  s.feed(ok("x") + ok("y"));
  outcome oa, ob;
  e.ex.spawn(collect(*ra, &oa));
  e.ex.spawn(collect(*rb, &ob));
  REQUIRE(e.run(s, [&] { return oa.done && ob.done; }));
  CHECK(ta.first_response_byte != instant::min());
  CHECK(ta.receive_acquired != instant::min());
  CHECK(ta.receive_finished >= ta.last_response_byte);
  CHECK(tb.receive_finished != instant::min());
  ra.reset();
  rb.reset();
}

// --- stranded bytes ---------------------------------------------------------------------------

namespace {
template <class C>
task<void> begin_canceled(C& c, io::cancel_token t, bool* failed) {
  auto r = co_await c.begin("GET", "/x", "h", {}, t);
  *failed = !r.has_value() && r.error() == io::error::canceled;
}
template <class C>
task<void> begin_and_drop(C& c, bool* began) {
  auto r = co_await c.begin("GET", "/x", "h");
  *began = r.has_value();
  // dropped here without writing anything
}
template <class C>
task<void> finish_then_receive(C& c, sync::event* gate, sync::event* later, outcome* o) {
  auto r = co_await c.begin("GET", "/a", "h");
  REQUIRE(r.has_value());
  (void)co_await gate->wait();
  REQUIRE(co_await r->finish());
  (void)co_await later->wait();
  co_await collect(*r, o);
}
} // namespace

TEST_CASE("http pipeline: removing the last waiting writer leaves no bytes stranded") {
  { // canceled while queued: A finds no writer and sends
    env e;
    sstream s;
    pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
    sync::event gate(e.ex);
    outcome a;
    io::cancel_source src;
    bool failed = false;
    e.ex.spawn(get(c, "/a", &a, &gate));
    e.ex.spawn(begin_canceled(c, src.token(), &failed));
    e.settle(s);
    src.request_cancel();
    e.settle(s);
    CHECK(failed);
    gate.set();
    e.settle(s);
    CHECK_EQ(s.pending_writes(), 1u);
    CHECK_EQ(e.st.handoffs, 0u);
    s.auto_writes = true;
    s.feed(ok("a"));
    REQUIRE(e.run(s, [&] { return a.done; }));
  }
  { // granted, then gone without writing: A's receive sends what A left buffered
    env e;
    sstream s;
    pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
    sync::event gate(e.ex), later(e.ex);
    outcome a;
    bool began = false;
    e.ex.spawn(finish_then_receive(c, &gate, &later, &a));
    e.ex.spawn(begin_and_drop(c, &began));
    e.settle(s);
    gate.set();
    e.settle(s);
    CHECK(began);
    CHECK_EQ(e.st.handoffs, 1u);
    CHECK_EQ(s.pending_writes(), 0u); // buffered, awaited by nobody yet
    later.set();
    e.settle(s);
    REQUIRE(s.pending_writes() == 1u);
    CHECK(s.pending_bytes() == "GET /a HTTP/1.1\r\nHost: h\r\n\r\n");
    s.auto_writes = true;
    s.feed(ok("a"));
    REQUIRE(e.run(s, [&] { return a.done; }));
    CHECK(a.body == "a");
  }
}

// --- receiving ----------------------------------------------------------------------------------

namespace {
template <class C>
task<void> send_three(C& c, std::optional<typename C::request> (*out)[3], sync::event* gate) {
  for (int i = 0; i < 3; ++i) {
    auto r = co_await c.begin("GET", "/" + std::to_string(i), "h");
    REQUIRE(r.has_value());
    REQUIRE(co_await r->finish());
    (*out)[i] = std::move(*r);
  }
  (void)gate;
}
} // namespace

TEST_CASE("http pipeline: 1xx, abandoned and failed responses are not given to the wrong "
          "request") {
  { // receivers started out of order; a 100 before the first; B's own read order
    env e;
    sstream s;
    s.auto_writes = true;
    pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
    std::optional<pclient<>::request> r[3];
    e.ex.spawn(send_three(c, &r, nullptr));
    e.settle(s);
    REQUIRE(r[2].has_value());
    outcome o[3];
    e.ex.spawn(collect(*r[2], &o[2]));
    e.ex.spawn(collect(*r[1], &o[1]));
    e.ex.spawn(collect(*r[0], &o[0]));
    s.feed("HTTP/1.1 100 Continue\r\n\r\n" + ok("zero") +
           "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\none\r\n0\r\n\r\n" +
           "HTTP/1.1 404 Not Found\r\nContent-Length: 3\r\n\r\ntwo");
    REQUIRE(e.run(s, [&] { return o[0].done && o[1].done && o[2].done; }));
    CHECK(o[0].body == "zero");
    CHECK(o[1].body == "one");
    CHECK(o[2].body == "two");
    CHECK_EQ(o[2].status, 404);
    CHECK_EQ(e.st.interim, 1u);
    for (auto& x : r)
      x.reset();
  }
  { // the first request abandoned: the second's receive drains its response
    env e;
    sstream s;
    s.auto_writes = true;
    pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
    std::optional<pclient<>::request> r[3];
    e.ex.spawn(send_three(c, &r, nullptr));
    e.settle(s);
    r[0].reset();
    outcome o1;
    e.ex.spawn(collect(*r[1], &o1));
    s.feed(ok("dropped") + ok("mine"));
    REQUIRE(e.run(s, [&] { return o1.done; }));
    CHECK(o1.body == "mine");
    CHECK_EQ(e.st.drained, 1u);
    r[1].reset();
    s.feed(ok("last"));
    r[2].reset(); // drained by nobody: fine, the client is going away
  }
  { // EOF after the first response: the others fail, and may be retried (GET)
    env e;
    sstream s;
    s.auto_writes = true;
    pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
    std::optional<pclient<>::request> r[3];
    e.ex.spawn(send_three(c, &r, nullptr));
    e.settle(s);
    outcome o[3];
    for (int i = 0; i < 3; ++i)
      e.ex.spawn(collect(*r[i], &o[i]));
    s.feed(ok("zero"));
    s.feed_eof();
    REQUIRE(e.run(s, [&] { return o[0].done && o[1].done && o[2].done; }));
    CHECK(o[0].body == "zero");
    CHECK(o[1].err == io::error::connection_reset);
    CHECK(o[2].err == io::error::connection_reset);
    CHECK(o[1].retry_safe);
    CHECK(c.broken());
    for (auto& x : r)
      x.reset();
  }
}

TEST_CASE("http pipeline: Connection: close ends the connection after that response") {
  env e;
  sstream s;
  s.auto_writes = true;
  pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  std::optional<pclient<>::request> r[3];
  e.ex.spawn(send_three(c, &r, nullptr));
  e.settle(s);
  outcome o[3], late;
  for (int i = 0; i < 3; ++i)
    e.ex.spawn(collect(*r[i], &o[i]));
  s.feed("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 2\r\n\r\nok" + ok("never"));
  REQUIRE(e.run(s, [&] { return o[0].done && o[1].done && o[2].done; }));
  CHECK(o[0].body == "ok");
  CHECK(o[1].err == io::error::closed);
  CHECK(o[2].err == io::error::closed);
  e.ex.spawn(get(c, "/late", &late));
  REQUIRE(e.run(s, [&] { return late.done; }));
  CHECK(late.err == io::error::closed); // no new request on a closed connection
  for (auto& x : r)
    x.reset();
}

namespace {
template <class C>
task<void> post_then(C& c, std::string method, outcome* o) {
  auto r = co_await c.begin(method, "/p", "h");
  REQUIRE(r.has_value());
  REQUIRE(co_await r->finish());
  o->sent = true;
  co_await collect(*r, o);
}
} // namespace

TEST_CASE("http pipeline: a failed non-idempotent request is retry-safe only if none of it was "
          "submitted") {
  { // submitted, then the server closes before answering: not safe to send again
    env e;
    sstream s;
    s.auto_writes = true;
    pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
    outcome p;
    e.ex.spawn(post(c, "/p", &p));
    e.settle(s);
    REQUIRE(s.wire().starts_with("POST /p HTTP/1.1\r\n"));
    s.feed_eof();
    REQUIRE(e.run(s, [&] { return p.done; }));
    CHECK(p.err != io::error{});
    CHECK(!p.retry_safe);
  }
  { // still buffered behind a send that fails: safe
    env e;
    sstream s;
    pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
    outcome a, p;
    e.ex.spawn(get(c, "/a", &a));
    e.settle(s);
    REQUIRE(s.pending_writes() == 1u);
    e.ex.spawn(post(c, "/p", &p));
    e.settle(s);
    s.fail_write();
    REQUIRE(e.run(s, [&] { return a.done && p.done; }));
    CHECK(p.err != io::error{});
    CHECK(p.retry_safe);
    CHECK(s.wire().find("POST") == std::string_view::npos);
  }
}

TEST_CASE("http pipeline: nothing is pipelined after a non-idempotent request until its status") {
  env e;
  sstream s;
  s.auto_writes = true;
  pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  outcome p, g;
  e.ex.spawn(post_then(c, "POST", &p));
  e.ex.spawn(get(c, "/g", &g));
  e.settle(s);
  CHECK(p.sent);
  CHECK(!g.sent); // waits for the POST's final status
  CHECK(s.wire() == "POST /p HTTP/1.1\r\nHost: h\r\n\r\n");
  s.feed("HTTP/1.1 100 Continue\r\n\r\n"); // interim: not final
  e.settle(s);
  CHECK(!g.sent);
  s.feed(ok("posted"));
  e.settle(s);
  CHECK(g.sent);
  s.feed(ok("g"));
  REQUIRE(e.run(s, [&] { return p.done && g.done; }));
  CHECK(p.body == "posted");
  CHECK(g.body == "g");
}

TEST_CASE("http pipeline: at most MaxOutstanding requests in flight") {
  env e;
  sstream s;
  s.auto_writes = true;
  pclient<sstream, 2> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  outcome o[3];
  for (int i = 0; i < 3; ++i)
    e.ex.spawn(get(c, "/" + std::to_string(i), &o[i]));
  e.settle(s);
  CHECK(o[0].sent && o[1].sent);
  CHECK(!o[2].sent);
  CHECK_EQ(c.outstanding(), 2u);
  s.feed(ok("0"));
  e.settle(s);
  CHECK(o[2].sent); // the first response read: a slot is free
  s.feed(ok("1") + ok("2"));
  REQUIRE(e.run(s, [&] { return o[0].done && o[1].done && o[2].done; }));
  CHECK(o[2].body == "2");
}

TEST_CASE("http pipeline: an abandoned response holding the last slot is drained by the next "
          "writer, within max_drain") {
  for (bool small : {true, false}) {
    env e;
    e.cfg.max_drain = 10;
    sstream s;
    s.auto_writes = true;
    pclient<sstream, 1> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
    std::optional<pclient<sstream, 1>::request> r;
    e.ex.spawn(keep(c, "/a", &r, nullptr));
    e.settle(s);
    REQUIRE(r.has_value());
    r.reset(); // abandoned before its response
    outcome b;
    e.ex.spawn(get(c, "/b", &b));
    s.feed(ok(small ? "tiny" : "far too long to drain") + ok("b"));
    REQUIRE(e.run(s, [&] { return b.done; }));
    if (small) {
      CHECK(b.body == "b");
      CHECK_EQ(e.st.drained, 1u);
    } else {
      CHECK(b.err == io::error::message_too_long);
      CHECK(c.broken());
    }
  }
}

TEST_CASE("http pipeline: an abandoned response whose head is larger than a pool's buffer with its "
          "fields is drained") {
  env e;
  sstream s;
  s.auto_writes = true;
  pclient<sstream, 1> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  std::optional<pclient<sstream, 1>::request> r;
  e.ex.spawn(keep(c, "/a", &r, nullptr));
  e.settle(s);
  REQUIRE(r.has_value());
  r.reset(); // abandoned before its response
  std::string fields;
  for (int i = 0; i < 100; ++i)
    fields += "X: " + std::string(10, 'x') + "\r\n";
  const std::string head = "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n" + fields + "\r\n";
  REQUIRE(head.size() < e.pool.buffer_size());
  REQUIRE(head.size() + 101 * http::field_entry_bytes > e.pool.buffer_size());
  outcome b;
  e.ex.spawn(get(c, "/b", &b));
  s.feed(head + "tiny" + ok("b"));
  REQUIRE(e.run(s, [&] { return b.done; }));
  CHECK(b.body == "b");
  CHECK_EQ(e.st.drained, 1u);
}

TEST_CASE("http pipeline: interim heads, however many, leave nothing in the arena") {
  env e;
  sstream s;
  s.auto_writes = true;
  pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  outcome a;
  e.ex.spawn(get(c, "/a", &a));
  const std::string hint =
      "HTTP/1.1 103 Early Hints\r\nLink: " + std::string(400, 'l') + "\r\n\r\n";
  std::string all;
  while (all.size() < 2 * sizeof(continue_arena.bytes))
    all += hint;
  s.feed(all + ok("a"));
  REQUIRE(e.run(s, [&] { return a.done; }));
  CHECK(a.body == "a");
}

TEST_CASE("http pipeline: malformed and cut-short responses retire the connection") {
  for (const char* bad : {"HTTP/1.1 200 OK\r\nContent-Length: 3\r\nContent-Length: 4\r\n\r\n",
                          "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n",
                          "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nshort"}) {
    env e;
    sstream s;
    s.auto_writes = true;
    pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
    std::optional<pclient<>::request> r[3];
    e.ex.spawn(send_three(c, &r, nullptr));
    e.settle(s);
    outcome o[3];
    for (int i = 0; i < 3; ++i)
      e.ex.spawn(collect(*r[i], &o[i]));
    s.feed(bad);
    s.feed_eof();
    REQUIRE(e.run(s, [&] { return o[0].done && o[1].done && o[2].done; }));
    CHECK(o[0].err != io::error{});
    CHECK(o[1].err != io::error{});
    CHECK(c.broken());
    for (auto& x : r)
      x.reset();
  }
}

TEST_CASE("http pipeline: a server that never answers times out, and every waiter is settled") {
  env e;
  e.cfg.read_timeout = seconds(2);
  sstream s;
  s.auto_writes = true;
  pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  outcome o[3];
  for (int i = 0; i < 3; ++i)
    e.ex.spawn(get(c, "/" + std::to_string(i), &o[i]));
  REQUIRE(e.run(s, [&] { return o[0].done && o[1].done && o[2].done; }, seconds(30)));
  CHECK(o[0].err == io::error::canceled);
  CHECK(o[1].err == io::error::canceled);
  CHECK(e.st.timeouts >= 1u);
}

// --- Expect: 100-continue and early responses ----------------------------------------------

namespace {
struct expect_run {
  http::continue_result cr{};
  bool cr_ok = false, finished = false;
  outcome o;
};
template <class C>
task<void> expect_put(C& c, bool chunked, expect_run* x) {
  auto r = co_await c.begin("PUT", "/e", "h", http::begin_options{.expect_continue = true});
  REQUIRE(r.has_value());
  if (!chunked)
    REQUIRE(r->set_content_length(3));
  auto w = co_await r->wait_continue(continue_arena);
  x->cr_ok = w.has_value();
  if (w)
    x->cr = *w;
  if (w && *w != http::continue_result::final_response)
    REQUIRE(co_await r->write("abc"));
  x->finished = co_await r->finish();
  co_await collect(*r, &x->o);
}
const std::string expect_head =
    "PUT /e HTTP/1.1\r\nHost: h\r\nExpect: 100-continue\r\nContent-Length: 3\r\n\r\n";
} // namespace

TEST_CASE("http pipeline: Expect: 100-continue accepted (once or twice), the head first") {
  for (int times : {1, 2}) {
    env e;
    sstream s;
    pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
    expect_run x;
    e.ex.spawn(expect_put(c, false, &x));
    e.settle(s);
    REQUIRE(s.pending_writes() == 1u);
    CHECK(s.pending_bytes() == expect_head); // the head alone
    s.complete_write();
    e.settle(s);
    CHECK(!x.cr_ok);
    std::string conts;
    for (int i = 0; i < times; ++i)
      conts += "HTTP/1.1 100 Continue\r\n\r\n";
    s.feed(conts);
    s.auto_writes = true;
    e.settle(s);
    CHECK(x.cr_ok && x.cr == http::continue_result::proceed);
    s.feed(ok("put"));
    REQUIRE(e.run(s, [&] { return x.o.done; }));
    CHECK(s.wire() == expect_head + "abc");
    CHECK(x.o.body == "put");
    CHECK_EQ(e.st.interim, static_cast<std::uint64_t>(times));
  }
}

namespace {
// An expectation asked for on a request that turns out to have no content: ended at once,
// or with a declared length of 0 and a wait_continue (which then has nothing to wait for).
template <class C>
task<void> expect_empty(C& c, bool zero_length, expect_run* x) {
  auto r = co_await c.begin("PUT", "/n", "h", http::begin_options{.expect_continue = true});
  REQUIRE(r.has_value());
  if (zero_length) {
    REQUIRE(r->set_content_length(0));
    auto w = co_await r->wait_continue(continue_arena);
    x->cr_ok = w.has_value();
    if (w)
      x->cr = *w;
  }
  x->finished = co_await r->finish();
  co_await collect(*r, &x->o);
}
} // namespace

TEST_CASE("http pipeline: Expect: 100-continue is not sent on a request without content") {
  for (bool zero_length : {false, true}) {
    env e;
    sstream s;
    s.auto_writes = true;
    pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
    expect_run x;
    e.ex.spawn(expect_empty(c, zero_length, &x));
    e.settle(s);
    s.feed(ok("n"));
    REQUIRE(e.run(s, [&] { return x.o.done; }));
    CHECK(x.finished);
    CHECK(s.wire().find("Expect") == std::string_view::npos);
    CHECK(x.o.body == "n");
    if (zero_length)
      CHECK(x.cr_ok && x.cr == http::continue_result::proceed);
    CHECK_EQ(e.st.continue_timeouts, 0u);
  }
}

TEST_CASE("http pipeline: Expect: 100-continue refused: a final status, no body, then close") {
  env e;
  sstream s;
  s.auto_writes = true;
  pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  expect_run x;
  e.ex.spawn(expect_put(c, false, &x));
  e.settle(s);
  s.feed("HTTP/1.1 417 Expectation Failed\r\nContent-Length: 0\r\n\r\n");
  REQUIRE(e.run(s, [&] { return x.o.done; }));
  CHECK(x.cr == http::continue_result::final_response);
  CHECK(x.finished);
  CHECK_EQ(x.o.status, 417);
  CHECK(s.wire() == expect_head); // no body was sent
  CHECK(c.broken());              // a declared length not met: the connection closes
  CHECK_EQ(e.st.early_responses, 1u);
}

TEST_CASE("http pipeline: Expect: 100-continue never answered, or late: the body goes anyway") {
  for (bool late : {false, true}) {
    env e;
    e.cfg.continue_timeout = seconds(1);
    sstream s;
    s.auto_writes = true;
    pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
    expect_run x;
    e.ex.spawn(expect_put(c, false, &x));
    REQUIRE(e.run(s, [&] { return x.cr_ok; }));
    CHECK(x.cr == http::continue_result::timed_out);
    CHECK_EQ(e.st.continue_timeouts, 1u);
    if (late)
      s.feed("HTTP/1.1 100 Continue\r\n\r\n"); // after the body: an interim, skipped
    s.feed(ok("done"));
    REQUIRE(e.run(s, [&] { return x.o.done; }));
    CHECK(s.wire() == expect_head + "abc");
    CHECK(x.o.body == "done");
    CHECK(!c.broken());
  }
}

namespace {
template <class C>
task<void> uploader(C& c, sync::event* more, bool* stopped, bool* finished,
                    std::optional<typename C::request>* out) {
  auto r = co_await c.begin("PUT", "/up", "h");
  REQUIRE(r.has_value());
  REQUIRE(co_await r->write("abc"));
  REQUIRE(co_await r->flush());
  *out = std::move(*r);
  (void)co_await more->wait();
  auto& q = **out;
  const bool wrote = co_await q.write("def");
  *stopped = !wrote && q.upload_stopped();
  *finished = co_await q.finish();
}
} // namespace

TEST_CASE("http pipeline: an early final response stops a chunked upload, which ends well "
          "framed") {
  env e;
  sstream s;
  s.auto_writes = true;
  pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  sync::event more(e.ex);
  bool stopped = false, finished = false;
  std::optional<pclient<>::request> r;
  e.ex.spawn(uploader(c, &more, &stopped, &finished, &r));
  e.settle(s);
  REQUIRE(r.has_value());
  outcome o;
  e.ex.spawn(collect(*r, &o)); // response read while the upload goes on
  s.feed("HTTP/1.1 413 Content Too Large\r\nContent-Length: 4\r\n\r\nbig!");
  e.settle(s);
  CHECK(o.done);
  CHECK_EQ(o.status, 413);
  more.set();
  e.settle(s);
  CHECK(stopped);
  CHECK(finished);
  CHECK(s.wire().ends_with("3\r\nabc\r\n0\r\n\r\n")); // "def" never went; the last chunk did
  CHECK(!c.broken());
  r.reset();
  outcome next; // the connection still carries requests
  e.ex.spawn(get(c, "/next", &next));
  s.feed(ok("n"));
  REQUIRE(e.run(s, [&] { return next.done; }));
  CHECK(next.body == "n");
}

// --- resources
// -------------------------------------------------------------------------------------

TEST_CASE("http pipeline: no buffer, a failing stream or a failing send settles every waiter") {
  { // the pool is empty: the request fails and the waiters with it
    env e;
    sstream s;
    pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
    std::vector<lease> held;
    for (lease l = e.pool.try_acquire(); !l.empty(); l = e.pool.try_acquire())
      held.push_back(std::move(l));
    sync::event gate(e.ex);
    outcome a, b;
    e.ex.spawn(get(c, "/a", &a, &gate));
    e.ex.spawn(get(c, "/b", &b));
    e.settle(s);
    gate.set();
    REQUIRE(e.run(s, [&] { return a.done && b.done; }));
    CHECK(a.err == io::error::no_buffer_space);
    CHECK(b.err == io::error::no_buffer_space);
    CHECK_EQ(s.writes_started(), 0u);
  }
  { // every operation fails at once: no spin
    env e;
    using fstream = io::legacy_stream<io::testing::failing_stream>;
    fstream s;
    using fclient = http::pipelined_client<fstream, exec::executor, sync::wait_list>;
    fclient c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
    outcome o[3];
    for (int i = 0; i < 3; ++i)
      e.ex.spawn(get(c, "/" + std::to_string(i), &o[i]));
    int steps = 0;
    while (e.ex.run_ready(64) > 0 && ++steps < 1000) {
    }
    CHECK(steps < 1000);
    for (auto& x : o)
      CHECK(x.done && x.err != io::error{});
    CHECK(c.broken());
  }
  { // the second send fails: a request already sent and one waiting both fail
    env e;
    sstream s;
    pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
    outcome a, b;
    e.ex.spawn(get(c, "/a", &a));
    e.settle(s);
    e.ex.spawn(get(c, "/b", &b));
    e.settle(s);
    s.fail_write(io::error::connection_reset);
    REQUIRE(e.run(s, [&] { return a.done && b.done; }));
    CHECK(a.err == io::error::connection_reset);
    CHECK(b.err == io::error::connection_reset);
    CHECK(!a.retry_safe || a.err != io::error{}); // GET: retry_safe is the caller's to use
  }
}

namespace {
template <class C>
task<void> overlong(C& c, bool* refused, bool* broken) {
  auto r = co_await c.begin("PUT", "/l", "h");
  REQUIRE(r.has_value());
  REQUIRE(r->set_content_length(2));
  *refused = !co_await r->write("abc");
  *broken = c.broken();
}
} // namespace

TEST_CASE("http pipeline: bytes beyond a declared length are refused and the connection retired") {
  env e;
  sstream s;
  pclient<> c(s, e.ex, e.ex, e.pool, e.cfg, e.st);
  bool refused = false, broken = false;
  e.ex.spawn(overlong(c, &refused, &broken));
  e.settle(s);
  CHECK(refused);
  CHECK(broken);
  CHECK_EQ(s.writes_started(), 0u);
}

// --- simulated twin against the vtr server
// ---------------------------------------------------------

namespace {
struct echo {
  void operator()(const http::request& rq, http::response& rs) {
    rs.write(rq.method());
    rs.write(" ");
    rs.write(rq.target());
    rs.write(" ");
    rs.write_number(rq.body.size());
  }
};
template <class C>
task<void> twin_put(C& c, outcome* o) {
  auto r = co_await c.begin("PUT", "/put", "h");
  REQUIRE(r.has_value());
  REQUIRE(co_await r->write_borrowed(std::as_bytes(std::span(big))));
  REQUIRE(co_await r->finish());
  co_await collect(*r, o);
}
} // namespace

TEST_CASE("http pipeline: simulated twin: pipelined requests against the vtr server") {
  sim::world w;
  sim::io_backend b(w);
  sim::virtual_clock clock(w);
  exec::executor ex{clock_ref(clock)};
  fixed_buffer_pool<16384, 8> conn_pool;
  fixed_buffer_pool<4096, 8> resp_pool, pool;
  http::server_config scfg;
  scfg.limits.max_body = 1 << 20;
  http::server_stats sst;
  http::pipeline_config cfg;
  http::pipeline_stats st;
  echo h;
  io::cancel_source stop;
  auto [cs, ss] = sim::legacy::make_stream_pair(b);
  ex.spawn(
      http::serve_connection(std::move(ss), ex, conn_pool, resp_pool, h, scfg, sst, stop.token()));
  {
    using sim_client = http::pipelined_client<sim::legacy::stream, exec::executor, sync::wait_list>;
    sim_client c(cs, ex, ex, pool, cfg, st);
    sync::event gate(ex);
    outcome o[5];
    ex.spawn(get(c, "/0", &o[0], &gate));
    ex.spawn(get(c, "/1", &o[1]));
    ex.spawn(twin_put(c, &o[2]));
    ex.spawn(get(c, "/3", &o[3]));
    ex.spawn(get(c, "/4", &o[4]));
    auto all = [&] {
      for (auto& x : o)
        if (!x.done)
          return false;
      return true;
    };
    for (int i = 0; i < 100 && !gate.is_set(); ++i) {
      ex.run_ready(64);
      w.poll();
    }
    gate.set();
    const instant end = w.now() + seconds(60);
    while (!all()) {
      bool p = ex.fire_timers() > 0;
      p |= ex.run_ready(64) > 0;
      p |= w.poll();
      if (p)
        continue;
      const instant d = std::min(ex.next_timer(), w.next_event());
      REQUIRE(d != instant::max() && d <= end);
      w.wait(d);
    }
    CHECK(o[0].body == "GET /0 0");
    CHECK(o[1].body == "GET /1 0");
    CHECK(o[2].body == "PUT /put 6000");
    CHECK(o[3].body == "GET /3 0");
    CHECK(o[4].body == "GET /4 0");
    CHECK(sst.pipelined >= 1u); // the server found requests already buffered
    CHECK(st.handoffs >= 1u);
    // The borrowed body went as one gather write with what was buffered before it.
    CHECK(st.sends < 5u);
  }
  stop.request_cancel();
  cs.close();
  const instant end = w.now() + seconds(60);
  while (ex.stats().live_tasks > 0 && w.now() < end) {
    bool p = ex.fire_timers() > 0;
    p |= ex.run_ready(64) > 0;
    p |= w.poll();
    if (!p) {
      const instant d = std::min(ex.next_timer(), w.next_event());
      if (d == instant::max())
        break;
      w.wait(d);
    }
  }
}
