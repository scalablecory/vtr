// The event log's request ends over TLS (web_host/delivery.hpp, common, so it runs hosted): a
// response written to a TLS stream ends when TCP has sent the end of the records that seal its last
// byte, never at the mark when its server told it written. A scripted TCP stream and TLS state
// stand in for netstack's and tls-stream's: the test moves their marks, wakes who waits for the
// stream's changes and calls the pump's hook as tls::stream_state does.
#include <coroutine>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web_host/delivery.hpp>

using namespace vtr;
using web_host::connection_watch;
using web_host::held_request;

namespace {

// A TCP stream's marks, moved by the test, and the one coroutine that waits for its changes, as
// net::tcp_stream::changed lets it.
struct fake_tcp {
  struct marks {
    std::uint32_t written = 0;
    std::uint32_t sent = 0;
    std::uint32_t acknowledged = 0;
    bool held = false;
  };
  struct change {
    const fake_tcp* of;
    std::coroutine_handle<> mine{};
    ~change() {
      if (mine && of->waiter == mine)
        of->waiter = nullptr;
    }
    bool await_ready() const noexcept { return of->over; }
    void await_suspend(std::coroutine_handle<> waits) noexcept {
      VTR_ASSERT(!of->waiter);
      of->waiter = mine = waits;
    }
    bool await_resume() const noexcept { return !of->over; }
  };
  marks now{};
  bool over = false; // the stream is closed
  mutable std::coroutine_handle<> waiter{};
  mutable unsigned looks = 0; // how often its marks were read
  [[nodiscard]] change changed() const noexcept { return {this}; }
  [[nodiscard]] std::optional<marks> send_marks() const noexcept {
    ++looks;
    return over ? std::nullopt : std::optional(now);
  }
  // The stack did something with the connection.
  void stir() const {
    if (waiter)
      std::exchange(waiter, nullptr).resume();
  }
  void send_to(std::uint32_t sent) {
    now.sent = sent;
    stir();
  }
  void acknowledge(std::uint32_t acknowledged) {
    now.acknowledged = acknowledged;
    stir();
  }
};

// A TLS stream's state: its transport, its pump's hook and the plaintext it holds unsealed.
struct fake_tls {
  fake_tcp tcp;
  web_host::tls_pump_marks marks;
  std::size_t held = 0;
  fake_tcp& transport() noexcept { return tcp; }
  web_host::tls_pump_marks& hook() noexcept { return marks; }
  [[nodiscard]] std::size_t held_plaintext() const noexcept { return held; }
  std::size_t queued = 0; // ciphertext in `out`
  // The application writes `n` bytes of plaintext.
  void write(std::size_t n) noexcept { held += n; }
  // The pump seals what is held into records of `bytes` ciphertext behind what `out` holds.
  void seal(std::uint32_t bytes) noexcept {
    const std::size_t n = held;
    held = 0;
    queued += bytes;
    marks.sealed(n, queued);
  }
  // A pump write returns, TCP having taken `bytes` from the front of `out`.
  void pump_written(std::uint32_t bytes) noexcept {
    queued -= bytes;
    tcp.now.written += bytes;
    marks.written(bytes);
  }
};

// The events deliveries tells: each sending step, each end and each acknowledgment, by status.
struct events {
  std::vector<std::uint16_t> sending, delivered, acked;
  void request_sending(held_request& held) noexcept { sending.push_back(held.status); }
  void request_delivered(const held_request& held, connection_watch& /*conn*/) noexcept {
    delivered.push_back(held.status);
  }
  void request_acked(const held_request& held) noexcept { acked.push_back(held.status); }
};

// A connection over TLS followed by deliveries.
struct fixture {
  fixture() {
    tls.tcp.now = {.written = 1000, .sent = 1000, .acknowledged = 1000};
    conn.follow_tls(tls);
    conn.responses_told();
  }
  fake_tls tls;
  events seen;
  web_host::deliveries<events> ends{seen};
  connection_watch conn;
  // Whether somebody waits for the connection's changes.
  [[nodiscard]] bool followed() const noexcept { return tls.tcp.waiter != nullptr; }
  void acknowledge(std::uint32_t acknowledged) { tls.tcp.acknowledge(acknowledged); }
  // A response of `plaintext` bytes, `ciphertext` on the wire, answered with `status`,
  // sealed, written and sent whole.
  void served(std::uint16_t status, std::size_t plaintext, std::uint32_t ciphertext) {
    tls.write(plaintext);
    answered(status);
    ends.written(conn);
    tls.seal(ciphertext);
    tls.pump_written(ciphertext);
    send_to(tls.tcp.now.written);
  }
  ~fixture() { ends.closed(conn); }
  // The handler answers with status `status`: its end is held.
  void answered(std::uint16_t status) {
    held_request* held = ends.hold(conn);
    REQUIRE(held != nullptr);
    held->status = status;
  }
  // Frames leave until TCP's sent mark is `sent`.
  void send_to(std::uint32_t sent) { tls.tcp.send_to(sent); }
};

} // namespace

TEST_CASE("hello-web delivery: two pipelined TLS responses sharing one pump write end no "
          "earlier than the TCP mark of the records holding their last bytes") {
  fixture f;
  // The pump writes an earlier record (40 plaintext bytes, 62 on the wire), not yet returned.
  f.tls.write(40);
  f.tls.seal(62);
  // Meanwhile both responses are written into the stream and their server tells each.
  f.tls.write(100);
  f.answered(200);
  f.ends.written(f.conn);
  f.tls.write(80);
  f.answered(201);
  f.ends.written(f.conn);
  // Neither is in TCP yet: each says it is sending.
  CHECK(f.seen.delivered.empty());
  CHECK(f.seen.sending == (std::vector<std::uint16_t>{200, 201}));
  // The earlier write returns; then one seal and one write carry both responses' records,
  // which end at byte 1000 + 62 + 222.
  f.tls.pump_written(62);
  CHECK(f.seen.delivered.empty());
  f.tls.seal(222);
  f.tls.pump_written(222);
  // The frames carrying the earlier record and part of the shared seal leave: the first
  // response's bytes may be among them, but its end waits for its seal's last byte.
  f.send_to(1000 + 62);
  f.send_to(1000 + 62 + 150);
  CHECK(f.seen.delivered.empty());
  f.send_to(1000 + 62 + 222);
  CHECK(f.seen.delivered == (std::vector<std::uint16_t>{201, 200}));
}

TEST_CASE("hello-web delivery: a TLS response sealed apart from the next ends at its own "
          "records' TCP place, inside the pump write that carried both") {
  fixture f;
  f.tls.write(100);
  f.answered(200);
  f.ends.written(f.conn);
  f.tls.seal(122); // the first response's records: bytes 1000 to 1122
  f.tls.write(50);
  f.answered(201);
  f.ends.written(f.conn);
  f.tls.seal(72); // the second's, behind it
  f.tls.pump_written(194);
  f.send_to(1000 + 121);
  CHECK(f.seen.delivered.empty());
  f.send_to(1000 + 122);
  CHECK(f.seen.delivered == std::vector<std::uint16_t>{200});
  f.send_to(1000 + 194);
  CHECK(f.seen.delivered == (std::vector<std::uint16_t>{200, 201}));
}

TEST_CASE("hello-web delivery: a TLS response its pump has already written takes its records' "
          "TCP place when told") {
  fixture f;
  f.tls.write(100);
  f.tls.seal(122);
  f.tls.pump_written(122); // the pump wrote it before the server told
  f.answered(200);
  f.ends.written(f.conn);
  CHECK(f.seen.delivered.empty()); // in TCP, not yet sent
  CHECK(f.seen.sending == std::vector<std::uint16_t>{200});
  f.send_to(1000 + 121);
  CHECK(f.seen.delivered.empty());
  f.send_to(1000 + 122);
  CHECK(f.seen.delivered == std::vector<std::uint16_t>{200});
}

TEST_CASE("hello-web delivery: a TLS pump write that takes part of a response's records arms "
          "nothing; the write that takes the rest does") {
  fixture f;
  f.tls.write(100);
  f.answered(200);
  f.ends.written(f.conn);
  f.tls.seal(122);
  f.tls.pump_written(60); // part of the record
  f.send_to(1000 + 60);
  CHECK(f.seen.delivered.empty());
  f.tls.pump_written(62); // the rest
  CHECK(f.seen.delivered.empty());
  f.send_to(1000 + 122);
  CHECK(f.seen.delivered == std::vector<std::uint16_t>{200});
}

TEST_CASE("hello-web delivery: a TLS response whose records TCP sends inside the pump's write "
          "ends as that write returns, which the stack tells nobody") {
  fixture f;
  f.tls.write(100);
  f.answered(200);
  f.ends.written(f.conn);
  f.tls.seal(122);
  f.tls.tcp.now.sent = 1000 + 122;
  f.tls.pump_written(122);
  CHECK(f.seen.delivered == std::vector<std::uint16_t>{200});
}

TEST_CASE("hello-web delivery: a response that waits only for the turn's end or for the next one "
          "is not said to be sending; one that the window keeps back is") {
  fixture f;
  f.tls.write(100);
  f.tls.seal(122);
  f.tls.pump_written(122);
  f.tls.tcp.now.held = true;
  f.answered(200);
  f.ends.written(f.conn);
  f.tls.tcp.stir(); // an acknowledgment of something earlier
  CHECK(f.seen.sending.empty());
  f.tls.tcp.now.held = false;
  f.send_to(1000 + 122);
  CHECK(f.seen.sending.empty());
  CHECK(f.seen.delivered == std::vector<std::uint16_t>{200});
  // The turn's end let the next one go, and the window kept some of it.
  f.tls.write(100);
  f.tls.seal(122);
  f.tls.pump_written(122);
  f.tls.tcp.now.held = true;
  f.answered(201);
  f.ends.written(f.conn);
  f.tls.tcp.now.held = false;
  f.send_to(1122 + 60);
  CHECK(f.seen.sending == std::vector<std::uint16_t>{201});
  // TCP holds a tail for the next bytes, but of this response it hasn't taken any yet.
  f.tls.tcp.now.held = true;
  f.tls.write(100);
  f.tls.seal(122);
  f.answered(202);
  f.ends.written(f.conn);
  CHECK(f.seen.sending == (std::vector<std::uint16_t>{201, 202}));
}

TEST_CASE("hello-web delivery: a TLS seal of part of what is held does not place a response "
          "whose last byte it left") {
  fixture f;
  f.tls.write(100);
  f.answered(200);
  f.ends.written(f.conn);
  // `out` has room for 60 of the 100 bytes: the first seal leaves 40 held.
  f.tls.held = 40;
  f.tls.queued += 82;
  f.tls.marks.sealed(60, f.tls.queued);
  f.tls.pump_written(82);
  f.send_to(1000 + 82);
  CHECK(f.seen.delivered.empty());
  f.tls.seal(62);
  f.tls.pump_written(62);
  f.send_to(1000 + 144);
  CHECK(f.seen.delivered == std::vector<std::uint16_t>{200});
}

TEST_CASE("hello-web delivery: a TLS connection that closes ends the responses its pump still "
          "holds, and a pump write after it tells nobody") {
  fixture f;
  f.tls.write(100);
  f.answered(500);
  f.ends.written(f.conn);
  f.ends.closed(f.conn);
  CHECK(f.seen.delivered == std::vector<std::uint16_t>{500});
  CHECK(f.tls.marks.moved == nullptr);
  f.tls.seal(122);
  f.tls.pump_written(122); // the stream's last write, after the connection's end
  CHECK_EQ(f.seen.delivered.size(), 1u);
}

TEST_CASE("hello-web delivery: a sent response is acknowledged once, by the first frame in "
          "whose acknowledged mark reaches its last byte") {
  fixture f;
  f.served(200, 100, 122);
  CHECK(f.seen.delivered == std::vector<std::uint16_t>{200});
  CHECK(f.seen.acked.empty());
  CHECK(f.followed());
  f.acknowledge(1000 + 121);
  CHECK(f.seen.acked.empty());
  f.acknowledge(1000 + 122);
  CHECK(f.seen.acked == std::vector<std::uint16_t>{200});
  // Nothing waits now, and the record is back.
  CHECK(!f.followed());
  CHECK_EQ(f.ends.held(), 0u);
}

TEST_CASE("hello-web delivery: each of two responses on one connection is acknowledged by its "
          "own mark, and nobody waits after the second") {
  fixture f;
  f.served(200, 100, 122);
  f.served(404, 50, 72);
  CHECK(f.seen.delivered == (std::vector<std::uint16_t>{200, 404}));
  f.acknowledge(1000 + 122);
  CHECK(f.seen.acked == std::vector<std::uint16_t>{200});
  CHECK(f.followed());
  f.acknowledge(1000 + 194);
  CHECK(f.seen.acked == (std::vector<std::uint16_t>{200, 404}));
  CHECK(!f.followed());
  // A third, on the slot the first gave back, waits for its own mark again.
  f.served(201, 10, 32);
  f.acknowledge(1000 + 194);
  CHECK_EQ(f.seen.acked.size(), 2u);
  f.acknowledge(1000 + 226);
  CHECK(f.seen.acked == (std::vector<std::uint16_t>{200, 404, 201}));
  CHECK_EQ(f.ends.held(), 0u);
}

TEST_CASE("hello-web delivery: a connection that closes before its response is acknowledged "
          "gives no acknowledgment, frees the record and waits for nothing") {
  fixture f;
  f.served(200, 100, 122);
  f.ends.closed(f.conn);
  CHECK(f.seen.acked.empty());
  CHECK(!f.followed());
  CHECK_EQ(f.ends.held(), 0u);
}

TEST_CASE("hello-web delivery: a transport that closes under a connection ends its responses, "
          "sent and unsent") {
  fixture f;
  f.served(200, 100, 122);
  f.tls.write(100);
  f.answered(500);
  f.ends.written(f.conn);
  f.tls.tcp.over = true;
  f.tls.tcp.stir();
  CHECK(f.seen.delivered == (std::vector<std::uint16_t>{200, 500}));
  CHECK(f.seen.acked.empty());
  CHECK(!f.followed());
  CHECK_EQ(f.ends.held(), 0u);
}

TEST_CASE("hello-web delivery: a response its connection ends before it was written is not held "
          "for an acknowledgment") {
  fixture f;
  f.tls.write(100);
  f.answered(500); // the coroutine is there and has not begun
  CHECK(!f.followed());
  f.ends.closed(f.conn);
  CHECK(f.seen.delivered == std::vector<std::uint16_t>{500});
  CHECK_EQ(f.ends.held(), 0u);
}

TEST_CASE("hello-web delivery: a connection without memory for a record or for its coroutine "
          "holds no end, and holds the next") {
  for (std::size_t n = 1;; ++n) {
    fixture f;
    std::optional<refused_frames::refuse_nth> refusal(std::in_place, n);
    held_request* const held = f.ends.hold(f.conn);
    const std::size_t refused = refusal->refused();
    refusal.reset();
    if (refused == 0) {
      CHECK(held != nullptr);
      CHECK(n >= 3u); // the coroutine's frame and the one that starts it had their turns
      break;
    }
    CHECK(held == nullptr);
    CHECK_EQ(f.ends.refusals(), 1u);
    CHECK_EQ(f.ends.held(), 0u);
    f.served(200, 100, 122);
    f.acknowledge(1000 + 122);
    CHECK(f.seen.acked == std::vector<std::uint16_t>{200});
    CHECK_EQ(f.ends.refusals(), 1u);
  }
}

TEST_CASE("hello-web delivery: each connection's answer costs four looks at it, however many "
          "others are on their way in the same turn") {
  constexpr std::size_t clients = 1000;
  events seen;
  web_host::deliveries<events> ends{seen};
  std::vector<fake_tcp> streams(clients);
  std::vector<connection_watch> watches(clients);
  for (std::size_t i = 0; i < clients; ++i) {
    watches[i].follow(streams[i]);
    watches[i].responses_told();
    held_request* const held = ends.hold(watches[i]);
    REQUIRE(held != nullptr);
    held->status = 200;
    streams[i].now = {.written = 100, .held = true};
    ends.written(watches[i]);
  }
  CHECK(seen.delivered.empty());
  for (fake_tcp& stream : streams) {
    stream.now.held = false;
    stream.send_to(100);
  }
  CHECK_EQ(seen.delivered.size(), clients);
  for (fake_tcp& stream : streams)
    stream.acknowledge(100);
  CHECK_EQ(seen.acked.size(), clients);
  CHECK(seen.sending.empty());
  std::size_t looks = 0;
  for (const fake_tcp& stream : streams)
    looks += stream.looks;
  CHECK_EQ(looks, 4 * clients); // the hold, the answer, the turn's end, the acknowledgment
}

TEST_CASE("hello-web delivery: while only an answer that isn't written yet is left on a "
          "connection, nobody waits for its changes; once written it is followed again") {
  fixture line;
  // HTTP/2: stream 1 is an event stream, stream 3 a page.
  held_request* const events_of_1 = line.ends.hold(line.conn, 1);
  held_request* const page_of_3 = line.ends.hold(line.conn, 3);
  REQUIRE(events_of_1 != nullptr);
  REQUIRE(page_of_3 != nullptr);
  events_of_1->status = 201;
  page_of_3->status = 203;
  CHECK(!line.followed());
  const auto writes = [&line](std::uint32_t stream) {
    line.tls.write(100);
    line.ends.written(line.conn, stream);
    line.tls.seal(122);
    line.tls.pump_written(122);
  };
  writes(3);
  CHECK(line.followed());
  line.send_to(1122);
  line.acknowledge(1122);
  CHECK(line.seen.acked == std::vector<std::uint16_t>{203});
  CHECK(!line.followed());
  // The event stream's bytes go on, and cost no look but the pump's own.
  const unsigned looks = line.tls.tcp.looks;
  for (std::uint32_t at = 1122; at < 2122; at += 100)
    line.send_to(at);
  CHECK_EQ(line.tls.tcp.looks, looks);
  // Another page, then the event stream's own end: the coroutine that stood still goes on.
  held_request* const page_of_5 = line.ends.hold(line.conn, 5);
  REQUIRE(page_of_5 != nullptr);
  page_of_5->status = 205;
  line.tls.tcp.now = {.written = 1122, .sent = 1122, .acknowledged = 1122};
  writes(5);
  CHECK(line.followed());
  line.send_to(1244);
  line.acknowledge(1244);
  CHECK(!line.followed());
  writes(1);
  CHECK(line.followed());
  line.send_to(1366);
  CHECK(line.seen.delivered == (std::vector<std::uint16_t>{203, 205, 201}));
  line.acknowledge(1366);
  CHECK(line.seen.acked == (std::vector<std::uint16_t>{203, 205, 201}));
  CHECK(!line.followed());
  CHECK_EQ(line.ends.held(), 0u);
}

TEST_CASE("hello-web delivery: an answer that isn't written yet ends with its connection, also "
          "where nobody waits for the connection's changes any more") {
  fixture f;
  held_request* const events_of_1 = f.ends.hold(f.conn, 1);
  held_request* const page_of_3 = f.ends.hold(f.conn, 3);
  REQUIRE(events_of_1 != nullptr);
  REQUIRE(page_of_3 != nullptr);
  events_of_1->status = 201;
  page_of_3->status = 203;
  f.tls.write(100);
  f.ends.written(f.conn, 3);
  f.tls.seal(122);
  f.tls.pump_written(122);
  f.send_to(1122);
  f.acknowledge(1122);
  CHECK(!f.followed());
  f.tls.tcp.over = true;
  f.ends.closed(f.conn);
  CHECK(f.seen.delivered == (std::vector<std::uint16_t>{203, 201}));
  CHECK_EQ(f.ends.held(), 0u);
}

TEST_CASE("hello-web delivery: a TLS response that is told while TCP has taken a pump write that "
          "has not returned ends at its own records' place") {
  fixture f;
  f.tls.write(100);
  f.tls.seal(122);
  f.tls.tcp.now.written = 1122; // TCP took them, and the pump's hook hasn't heard
  f.answered(200);
  f.ends.written(f.conn);
  f.send_to(1121);
  CHECK(f.seen.delivered.empty());
  f.send_to(1122);
  CHECK(f.seen.delivered == std::vector<std::uint16_t>{200});
}

TEST_CASE("hello-web delivery: a frame that ends one of many answers on a connection looks at no "
          "answer behind the first that isn't sent") {
  fixture f;
  constexpr std::uint16_t answers = 200;
  f.tls.tcp.now.held = true;
  for (std::uint16_t i = 0; i < answers; ++i) {
    f.tls.write(100);
    f.answered(i);
    f.ends.written(f.conn);
    f.tls.seal(122);
    f.tls.pump_written(122);
  }
  const std::size_t said = f.seen.sending.size();
  const unsigned looks = f.tls.tcp.looks;
  // They leave one by one, and are acknowledged one by one: in order, one look each.
  for (std::uint32_t i = 0; i < answers; ++i) {
    f.send_to(1000 + 122 * (i + 1));
    REQUIRE(f.seen.delivered.size() == i + 1);
    CHECK_EQ(f.seen.delivered.back(), i);
  }
  for (std::uint32_t i = 0; i < answers; ++i) {
    f.acknowledge(1000 + 122 * (i + 1));
    REQUIRE(f.seen.acked.size() == i + 1);
    CHECK_EQ(f.seen.acked.back(), i);
  }
  CHECK_EQ(f.tls.tcp.looks - looks, 2u * answers);
  CHECK_EQ(f.seen.sending.size(), said);
  CHECK(!f.followed());
}

namespace {

// A TCP stream that also says what its send waits on (net::tcp_stream::send_wait's shape).
struct fake_tcp_waits : fake_tcp {
  struct wait {
    std::uint32_t window = 0;
    time::instant until = time::instant::max();
  };
  std::optional<wait> waits_now{};
  // Every call of send_wait, on any object: one made through a reader left from an earlier
  // follow() counts too, whatever the object it misreads.
  static inline int reads = 0;
  [[nodiscard]] std::optional<wait> send_wait() const noexcept {
    ++reads;
    return waits_now;
  }
};
// The events with the send waits deliveries tells (host_events::request_send_waiting).
struct events_with_waits : events {
  std::vector<web_host::send_wait> waits;
  void request_send_waiting(held_request& /*held*/, const web_host::send_wait& wait) noexcept {
    waits.push_back(wait);
  }
};

} // namespace

TEST_CASE("hello-web delivery: a response its transport holds unsent tells what the send waits "
          "on once, at its sending step, and a reused slot's transport that cannot say tells "
          "nothing") {
  fake_tcp_waits tcp{{.now = {.written = 100, .sent = 100}},
                     {{.window = 0, .until = time::instant{5'000'000}}}};
  events_with_waits seen;
  web_host::deliveries<events_with_waits> ends{seen};
  connection_watch conn;
  conn.follow(tcp);
  conn.responses_told();
  held_request* held = ends.hold(conn);
  REQUIRE(held != nullptr);
  held->status = 200;
  tcp.now.written = 160;
  ends.written(conn);
  tcp.send_to(130); // a frame, not the last: the window is closed, a probe due at 5 ms
  CHECK(seen.sending == std::vector<std::uint16_t>{200});
  REQUIRE(seen.waits.size() == 1u);
  CHECK(seen.waits[0].window_closed);
  CHECK(seen.waits[0].until == time::instant{5'000'000});
  tcp.send_to(131); // once; a zero-window probe's byte is no end of the wait
  CHECK_EQ(seen.waits.size(), 1u);
  tcp.waits_now = fake_tcp_waits::wait{.window = 4096, .until = time::instant{6'000'000}};
  tcp.send_to(150); // the window open: the wait ends, once, before the response's end
  REQUIRE(seen.waits.size() == 2u);
  CHECK(seen.waits[1].resumed);
  CHECK(seen.delivered.empty());
  tcp.send_to(155);
  CHECK_EQ(seen.waits.size(), 2u);
  tcp.send_to(160);
  CHECK(seen.delivered == std::vector<std::uint16_t>{200});
  CHECK_EQ(seen.waits.size(), 2u);
  // The window open, no timer armed: the wait for acknowledgments, with no deadline.
  tcp.waits_now = fake_tcp_waits::wait{.window = 4096};
  held = ends.hold(conn);
  REQUIRE(held != nullptr);
  held->status = 201;
  tcp.now.written = 260;
  ends.written(conn);
  REQUIRE(seen.waits.size() == 3u); // told at the look its written mark makes
  CHECK(!seen.waits[2].window_closed);
  CHECK(!seen.waits[2].resumed);
  CHECK(seen.waits[2].until == time::instant::max());
  tcp.send_to(200); // acknowledgments let more out: that wait ends
  REQUIRE(seen.waits.size() == 4u);
  CHECK(seen.waits[3].resumed);
  ends.closed(conn);
  // The slot reused for a stream that cannot say: its sending step alone.
  fake_tcp plain{.now = {.written = 500, .sent = 500}};
  conn.follow(plain);
  held = ends.hold(conn);
  REQUIRE(held != nullptr);
  held->status = 202;
  plain.now.written = 560;
  ends.written(conn);
  plain.send_to(530);
  CHECK(seen.sending == (std::vector<std::uint16_t>{200, 201, 202}));
  CHECK_EQ(seen.waits.size(), 4u);
  ends.closed(conn);
}

TEST_CASE("hello-web delivery: a told wait that ends as the rest of the response waits for the "
          "turn's end alone is told to be over") {
  fake_tcp_waits tcp{{.now = {.written = 160, .sent = 100}},
                     {{.window = 0, .until = time::instant{5'000'000}}}};
  events_with_waits seen;
  web_host::deliveries<events_with_waits> ends{seen};
  connection_watch conn;
  conn.follow(tcp);
  conn.responses_told();
  held_request* const held = ends.hold(conn);
  REQUIRE(held != nullptr);
  held->status = 200;
  ends.written(conn);
  REQUIRE(seen.waits.size() == 1u);
  CHECK(seen.waits[0].window_closed);
  tcp.waits_now = fake_tcp_waits::wait{.window = 4096};
  tcp.now.held = true;
  tcp.stir(); // the peer opened its window
  REQUIRE(seen.waits.size() == 2u);
  CHECK(seen.waits[1].resumed);
  ends.closed(conn);
}

TEST_CASE("hello-web delivery: a watch that follows a TCP stream, then is forgotten or follows "
          "a told transport, reads no send wait of the stream it followed") {
  fake_tcp_waits tcp{{.now = {.written = 100, .sent = 100}},
                     {{.window = 0, .until = time::instant{5'000'000}}}};
  connection_watch conn;
  conn.follow(tcp);
  fake_tcp_waits::reads = 0;
  REQUIRE(conn.waits_on().has_value()); // the control: the stream's reader is there
  CHECK_EQ(fake_tcp_waits::reads, 1);
  // Forgotten, then following an HTTP/3 connection (its marks set again, its transport the
  // watch itself): no reader of the stream is left to misread it.
  conn.forget();
  conn.follow_told();
  CHECK(!conn.waits_on().has_value());
  CHECK_EQ(fake_tcp_waits::reads, 1);
  // Following a told transport straight after the stream, with no forget between.
  conn.follow(tcp);
  conn.follow_told();
  CHECK(!conn.waits_on().has_value());
  CHECK_EQ(fake_tcp_waits::reads, 1);
  // An end is over when it is told, and no record stays for an acknowledgment that never comes.
  events seen;
  web_host::deliveries<events> ends{seen};
  conn.responses_told();
  held_request* const held = ends.hold(conn);
  REQUIRE(held != nullptr);
  held->status = 200;
  ends.written(conn);
  CHECK(seen.delivered == std::vector<std::uint16_t>{200});
  CHECK_EQ(ends.held(), 0u);
  CHECK(seen.acked.empty());
  ends.closed(conn);
}

namespace {

// tls::read_wait's shape, which tls_pump_marks::reading takes as a template.
struct read_wait {
  enum class on : std::uint8_t { peer_flight, record_rest, next_record };
  on what;
};

void told_into(void* ctx, web_host::tls_pump_marks::read_told what) noexcept {
  static constexpr const char* names[] = {"flight", "record", "over"};
  *static_cast<std::string*>(ctx) += std::string(names[static_cast<int>(what)]) + " ";
}

} // namespace

TEST_CASE("hello-web delivery: the TLS pump's marks tell the handshake's flights once, a record's "
          "rest once per run of reads inside records, and its end at a record's boundary") {
  web_host::tls_pump_marks marks;
  std::string told;
  using on = read_wait::on;
  for (const on what : {on::peer_flight, on::record_rest})
    marks.reading(read_wait{what}); // nobody to tell yet
  CHECK_EQ(told, "");
  marks.waits = &told_into;
  marks.wait_ctx = &told;
  for (const on what :
       {on::peer_flight, on::peer_flight, on::next_record, on::record_rest, on::record_rest,
        on::record_rest, on::next_record, on::next_record, on::record_rest, on::next_record})
    marks.reading(read_wait{what});
  CHECK_EQ(told, "flight record over record over ");
}
