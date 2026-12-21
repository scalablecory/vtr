// Responses that meet on a connection waiting for its buffers (vtr/http/sources.hpp,
// decision 0122): a pipelined response held for the next one keeps a budget of its own, an
// overdue one is not held, and what the stream accepted by the deadline or the stop stands.
// Over simulated streams, and over scripted ones where the test completes each write.
#include "http_sources_fixture.hpp"
#include <vtr/io/testing/scripted_stream.hpp>
#include <vtr/testing/testing.hpp>

namespace {
// Each request takes the time its path says: "/<seconds>", more digits for a longer body.
// A buffered handler takes it with the clock, an awaited one in a sleep that no stop ends.
struct busy_handler {
  sim::world* clock = nullptr;
  std::vector<std::string> served;
  void operator()(const http::request& rq, http::response& rs) {
    served.emplace_back(rq.path());
    const instant end = clock->now() + asked(rq);
    while (clock->now() < end)
      clock->wait(end);
    answer(rq, rs);
  }
  static duration asked(const http::request& rq) {
    return milliseconds(std::strtoll(std::string(rq.path().substr(1)).c_str(), nullptr, 10));
  }
  // The path as the body, and for "/0big" enough more that no other response fits behind it.
  static void answer(const http::request& rq, http::response& rs) {
    (void)rs.write("took ");
    (void)rs.write(rq.path());
    if (rq.path() == "/0big")
      (void)rs.write(std::string(3500, 'b'));
    (void)rs.write(";");
  }
};
struct dozing_handler {
  exec::executor* timers = nullptr;
  std::vector<std::string> served;
  task<void> operator()(const http::request& rq, http::response& rs) {
    served.emplace_back(rq.path());
    if (const duration span = busy_handler::asked(rq); span.ns != 0)
      (void)co_await timers->sleep_for(span);
    busy_handler::answer(rq, rs);
  }
};

template <class Handler, std::uint32_t Responses>
struct held_lab : source_lab<Handler, fixed_storage<16384, 1>, fixed_storage<4096, Responses>> {
  held_lab() {
    if constexpr (std::is_same_v<Handler, busy_handler>)
      this->world.h.clock = &this->world.w;
    else
      this->world.h.timers = &this->world.ex;
  }
};

std::string pipelined(std::initializer_list<std::string_view> paths) {
  std::string text;
  for (const std::string_view path : paths) {
    text += "GET ";
    text += path;
    text += " HTTP/1.1\r\nHost: example\r\n\r\n";
  }
  return text;
}

// A was finished in time and held for B, whose handler overran: A goes out, B does not.
template <class Handler, std::uint32_t Responses>
void held_before_overrun() {
  for (const std::string_view held : {"/0", "/0big"}) {
    held_lab<Handler, Responses> lab;
    session& peer = lab.open(pipelined({held, "/40000"}));
    REQUIRE(lab.ends(peer));
    CHECK_EQ(lab.ended_after(peer), 40);
    CHECK_EQ(count(peer.reply, ok_line), 1u);
    CHECK(peer.reply.find("took " + std::string(held)) != std::string::npos);
    CHECK(peer.reply.ends_with(";"));
    CHECK_EQ(lab.world.h.served.size(), 2u);
    CHECK(lab.storage_back());
  }
}

// B overran and C is complete behind it: B is not held for C, whose budget is its own.
template <class Handler>
void overdue_before_next() {
  held_lab<Handler, 2> lab;
  session& peer = lab.open(pipelined({"/40000", "/0"}));
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 40);
  CHECK(peer.reply.empty());
  CHECK_EQ(lab.world.h.served.size(), 1u);
  CHECK(lab.storage_back());
}
} // namespace

TEST_CASE("http sources: a held response goes out though the next buffered one overran") {
  held_before_overrun<busy_handler, 2>();
}

TEST_CASE("http sources: a held response goes out though the next awaited one overran") {
  held_before_overrun<dozing_handler, 2>();
  held_before_overrun<dozing_handler, 1>(); // sent before the wait for its buffer
}

TEST_CASE("http sources: a buffered response past its deadline is not held for the next") {
  overdue_before_next<busy_handler>();
}

TEST_CASE("http sources: an awaited response past its deadline is not held for the next") {
  overdue_before_next<dozing_handler>();
}

TEST_CASE("http sources: pipelined responses made at once still leave in one send") {
  held_lab<busy_handler, 2> lab;
  session& peer = lab.open(pipelined({"/0", "/0", "/0"}));
  lab.pass(seconds(1));
  CHECK_EQ(count(peer.reply, ok_line), 3u);
  CHECK_EQ(lab.world.stats.batched, 2u);
  CHECK_EQ(peer.client.peer_write_options().none + peer.client.peer_write_options().flush, 1u);
}

// --- writes the test completes ---------------------------------------------------------

namespace {
// One connection over a scripted stream.
template <class Handler, std::uint32_t Responses, bool Owned = false>
struct scripted_lab : held_lab<Handler, Responses> {
  using base = held_lab<Handler, Responses>;
  using wire_type = io::legacy_stream<io::testing::scripted_stream<Owned, 16384>>;
  using stream_type = http::source_stream<wire_type, decltype(base::request_source),
                                          decltype(base::response_source)>;
  stream_type wire{wire_type{}, this->request_source, this->response_source};

  explicit scripted_lab(std::string_view text) {
    wire.feed(text);
    this->world.ex.spawn(serve(this));
    settle();
  }
  ~scripted_lab() {
    this->world.stop.request_cancel();
    while (wire.held() != 0)
      wire.release_owned();
    advance(seconds(5));
    VTR_ASSERT(this->world.ex.stats().live_tasks == 0);
  }
  static task<void> serve(scripted_lab* lab) {
    alloc::arena_memory memory{};
    auto& world = lab->world;
    http::connection<stream_type, exec::executor, Handler> served(
        lab->wire, world.ex, lab->requests.pool, lab->responses.pool, world.h, world.cfg,
        world.stats, default_frames, memory);
    co_await served.run(world.stop.token());
  }
  // Runs everything due now.
  void settle() {
    for (bool progress = true; progress;) {
      progress = this->world.ex.fire_timers() > 0;
      progress |= this->world.ex.run_ready(64) > 0;
      progress |= wire.poll();
    }
  }
  // Moves the clock, stopping at each timer.
  void advance(duration span) {
    const instant end = this->world.w.now() + span;
    settle();
    while (this->world.w.now() < end) {
      this->world.w.wait(std::min(end, this->world.ex.next_timer()));
      settle();
    }
  }
};

// The held response's send fails: nothing more is sent, and the next is not asked for.
template <class Handler>
void held_send_failed() {
  scripted_lab<Handler, 1> lab(pipelined({"/0", "/0"}));
  REQUIRE(lab.wire.pending_writes() == 1);
  CHECK_EQ(lab.world.h.served.size(), 1u);
  lab.wire.fail_write();
  lab.settle();
  CHECK_EQ(lab.wire.writes_started(), 1u);
  CHECK_EQ(lab.world.h.served.size(), 1u);
  CHECK_EQ(lab.world.stats.no_buffer, 0u);
  CHECK_EQ(lab.responses.pool.available(), 1u);
}
} // namespace

TEST_CASE("http sources: a held response has its own time where the next used most of its own") {
  scripted_lab<busy_handler, 2> lab(pipelined({"/0", "/29000"}));
  REQUIRE(lab.wire.pending_writes() == 1);
  CHECK_EQ(count(std::string(lab.wire.pending_bytes()), ok_line), 1u); // alone
  lab.advance(seconds(20));                                            // the next one's is over
  REQUIRE(lab.wire.pending_writes() == 1);
  lab.wire.complete_write();
  lab.settle();
  CHECK(lab.wire.wire().ends_with("took /0;"));
  CHECK_EQ(lab.wire.writes_started(), 1u); // the next is dropped
  CHECK_EQ(lab.responses.pool.available(), 2u);
}

TEST_CASE("http sources: a held response that its peer does not take ends at write_timeout") {
  scripted_lab<busy_handler, 2> lab(pipelined({"/0", "/29000"}));
  lab.advance(seconds(29));
  CHECK_EQ(lab.wire.pending_writes(), 1u);
  lab.advance(seconds(2));
  CHECK_EQ(lab.wire.pending_writes(), 0u);
  CHECK(lab.wire.wire().empty());
  CHECK_EQ(lab.wire.writes_started(), 1u);
  CHECK_EQ(lab.responses.pool.available(), 2u);
}

TEST_CASE("http sources: nothing follows a held response whose send failed") {
  held_send_failed<busy_handler>();
  held_send_failed<dozing_handler>();
}

TEST_CASE("http sources: a finished response does not follow a held one whose send failed") {
  scripted_lab<busy_handler, 2> lab(pipelined({"/0", "/20000"})); // ten seconds left to it
  REQUIRE(lab.wire.pending_writes() == 1);
  CHECK_EQ(lab.world.h.served.size(), 2u);
  lab.wire.fail_write();
  lab.settle();
  CHECK_EQ(lab.wire.writes_started(), 1u);
  CHECK_EQ(lab.responses.pool.available(), 2u);
}

TEST_CASE("http sources: the server's stop ends a held response's own send") {
  scripted_lab<busy_handler, 1> lab(pipelined({"/0", "/0"}));
  REQUIRE(lab.wire.pending_writes() == 1);
  lab.world.stop.request_cancel();
  lab.settle();
  CHECK_EQ(lab.wire.pending_writes(), 0u);
  CHECK_EQ(lab.wire.writes_started(), 1u);
  CHECK_EQ(lab.responses.pool.available(), 1u);
}

TEST_CASE("http sources: a response accepted at its deadline counts, and the next is served") {
  scripted_lab<busy_handler, 1> lab(pipelined({"/0"}));
  REQUIRE(lab.wire.pending_writes() == 1);
  lab.advance(milliseconds(29999));
  lab.wire.complete_write(); // accepted; the server hears of it after the deadline
  lab.world.w.wait(lab.began + seconds(31));
  (void)lab.world.ex.fire_timers();
  lab.settle();
  CHECK(lab.wire.wire().ends_with("took /0;"));
  CHECK_EQ(lab.responses.pool.available(), 1u);
  lab.wire.feed(pipelined({"/1"}));
  lab.settle();
  REQUIRE(lab.wire.pending_writes() == 1);
  lab.wire.complete_write();
  lab.settle();
  CHECK(lab.wire.wire().ends_with("took /1;"));
}

TEST_CASE("http sources: a response accepted as the server stops counts") {
  scripted_lab<busy_handler, 1> lab(pipelined({"/0"}));
  REQUIRE(lab.wire.pending_writes() == 1);
  lab.wire.complete_write();
  lab.world.stop.request_cancel();
  lab.settle();
  CHECK(lab.wire.wire().ends_with("took /0;"));
  CHECK_EQ(lab.wire.writes_started(), 1u);
  CHECK_EQ(lab.responses.pool.available(), 1u);
}

TEST_CASE("http sources: a response accepted in part by its deadline is cut there") {
  for (const bool stopped : {false, true}) {
    scripted_lab<busy_handler, 1> lab(pipelined({"/0"}));
    REQUIRE(lab.wire.pending_writes() == 1);
    lab.wire.complete_write(10);
    lab.settle();
    CHECK_EQ(lab.wire.pending_writes(), 1u); // the rest
    if (stopped)
      lab.world.stop.request_cancel();
    else
      lab.advance(seconds(30));
    lab.settle();
    CHECK_EQ(lab.wire.wire(), std::string_view("HTTP/1.1 2"));
    CHECK_EQ(lab.wire.pending_writes(), 0u);
    CHECK_EQ(lab.responses.pool.available(), 1u);
  }
}

TEST_CASE("http sources: a buffer the stream keeps after accepting it is waited for") {
  scripted_lab<busy_handler, 1, true> lab(pipelined({"/0"}));
  lab.wire.complete_write();
  lab.settle();
  CHECK_EQ(lab.wire.held(), 1u); // as TCP keeps unacknowledged data
  CHECK_EQ(lab.responses.pool.available(), 0u);
  lab.wire.feed(pipelined({"/1"}));
  lab.advance(seconds(10));
  CHECK_EQ(lab.world.h.served.size(), 1u);
  lab.wire.release_owned();
  lab.settle();
  CHECK_EQ(lab.world.h.served.size(), 2u);
  CHECK_EQ(lab.wire.pending_writes(), 1u);
}
