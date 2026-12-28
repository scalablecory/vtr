// The event log's request ends over TLS (web_host/delivery.hpp, common, so it runs hosted): a
// response written to a TLS stream ends when TCP has sent the end of the records that seal its last
// byte, never at the mark when its server told it written. A scripted stack, TCP stream and TLS
// state stand in for netstack's and tls-stream's: the test moves their marks and calls the pump's
// hook as tls::stream_state does.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/web_host/delivery.hpp>

using namespace vtr;
using web_host::connection_watch;
using web_host::held_request;

namespace {

// A stack with a transmit function the tap can go in front of.
struct fake_stack {
  using transmit_fn = int (*)(void* ctx, int frame, std::uint32_t segment_size) noexcept;
  struct transmitter {
    transmit_fn fn = nullptr;
    void* ctx = nullptr;
  };
  transmit_fn fn = [](void*, int, std::uint32_t) noexcept { return 0; };
  void* ctx = nullptr;
  transmitter swap_transmitter(transmitter next) noexcept {
    const transmitter was{fn, ctx};
    fn = next.fn;
    ctx = next.ctx;
    return was;
  }
  // A frame goes: whatever function is in place now (the tap, while an end waits).
  void transmit() noexcept { (void)fn(ctx, 0, 0); }
};

// A TCP stream's marks, moved by the test.
struct fake_tcp {
  struct marks {
    std::uint32_t written = 0;
    std::uint32_t sent = 0;
    std::uint32_t acknowledged = 0;
  };
  fake_stack* stack = nullptr;
  marks now{};
  [[nodiscard]] fake_stack* owner() const noexcept { return stack; }
  [[nodiscard]] std::optional<marks> send_marks() const noexcept { return now; }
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

// A connection over TLS followed by deliveries; with `acks`, the host's receive loop calls
// `input` (frame_in) and the deliveries listen to it.
struct fixture {
  explicit fixture(bool acks = false) {
    tls.tcp.stack = &stack;
    tls.tcp.now = {.written = 1000, .sent = 1000, .acknowledged = 1000};
    conn.follow_tls(tls);
    conn.responses_told();
    if (acks)
      ends.listen_to(input);
  }
  fake_stack stack;
  fake_tls tls;
  events seen;
  web_host::input_tap input;
  web_host::deliveries<events> ends{seen};
  connection_watch conn;
  // A frame comes in, acknowledging up to `acknowledged`.
  void frame_in(std::uint32_t acknowledged) {
    tls.tcp.now.acknowledged = acknowledged;
    input();
  }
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
  void send_to(std::uint32_t sent) {
    tls.tcp.now.sent = sent;
    stack.transmit();
  }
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
  CHECK(!f.ends.tapping()); // nothing waits: the tap is out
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

TEST_CASE("hello-web delivery: a TLS response ends at the frame TCP sends inside the pump "
          "write, before the write returns") {
  fixture f;
  f.tls.write(100);
  f.answered(200);
  f.ends.written(f.conn);
  f.tls.seal(122);
  // TCP takes the records and sends them before the pump's write returns to the stream.
  f.tls.tcp.now.written += 122;
  f.send_to(1000 + 122);
  CHECK(f.seen.delivered == std::vector<std::uint16_t>{200});
  f.tls.queued -= 122;
  f.tls.marks.written(122);
  CHECK_EQ(f.seen.delivered.size(), 1u);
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
  fixture f(true);
  f.served(200, 100, 122);
  CHECK(f.seen.delivered == std::vector<std::uint16_t>{200});
  CHECK(f.seen.acked.empty());
  CHECK(f.input.fn != nullptr); // something waits: each frame in is checked
  CHECK(f.ends.tapping());
  f.frame_in(1000 + 121);
  CHECK(f.seen.acked.empty());
  f.frame_in(1000 + 122);
  CHECK(f.seen.acked == std::vector<std::uint16_t>{200});
  f.frame_in(1000 + 122);
  CHECK_EQ(f.seen.acked.size(), 1u);
  // Nothing waits now: the input tap and the transmit tap are at rest, the record back.
  CHECK(f.input.fn == nullptr);
  CHECK(!f.ends.tapping());
  CHECK_EQ(f.ends.held(), 0u);
}

TEST_CASE("hello-web delivery: each of two responses on one connection is acknowledged by its "
          "own mark, and the tap rests only after the second") {
  fixture f(true);
  f.served(200, 100, 122);
  f.served(404, 50, 72);
  CHECK(f.seen.delivered == (std::vector<std::uint16_t>{200, 404}));
  f.frame_in(1000 + 122);
  CHECK(f.seen.acked == std::vector<std::uint16_t>{200});
  CHECK(f.input.fn != nullptr);
  f.frame_in(1000 + 194);
  CHECK(f.seen.acked == (std::vector<std::uint16_t>{200, 404}));
  CHECK(f.input.fn == nullptr);
  // A third, on the slot the first gave back, waits for its own mark again.
  f.served(201, 10, 32);
  f.frame_in(1000 + 194);
  CHECK_EQ(f.seen.acked.size(), 2u);
  f.frame_in(1000 + 226);
  CHECK(f.seen.acked == (std::vector<std::uint16_t>{200, 404, 201}));
  CHECK_EQ(f.ends.held(), 0u);
}

TEST_CASE("hello-web delivery: a connection that closes before its response is acknowledged "
          "gives no acknowledgment and frees the record") {
  fixture f(true);
  f.served(200, 100, 122);
  f.ends.closed(f.conn);
  CHECK(f.seen.acked.empty());
  CHECK(f.input.fn == nullptr);
  CHECK(!f.ends.tapping());
  CHECK_EQ(f.ends.held(), 0u);
  f.frame_in(1000 + 122);
  CHECK(f.seen.acked.empty());
}

TEST_CASE("hello-web delivery: a host whose receive loop gives no input tap does not hold a sent "
          "response for its acknowledgment") {
  fixture f;
  f.served(200, 100, 122);
  CHECK(f.seen.delivered == std::vector<std::uint16_t>{200});
  CHECK_EQ(f.ends.held(), 0u);
  CHECK(!f.ends.tapping());
  CHECK(f.input.fn == nullptr);
}

TEST_CASE("hello-web delivery: a response its connection ends before sending is not held for "
          "an acknowledgment") {
  fixture f(true);
  f.tls.write(100);
  f.answered(500);
  f.ends.written(f.conn);
  f.ends.closed(f.conn);
  CHECK(f.seen.delivered == std::vector<std::uint16_t>{500});
  CHECK(f.input.fn == nullptr);
  CHECK_EQ(f.ends.held(), 0u);
}

TEST_CASE("hello-web delivery: connections on two stacks are held at once, each end at its "
          "own stack's frame, and each stack's tap comes off with its last end") {
  fake_stack first_stack, second_stack;
  const fake_stack::transmit_fn first_own = first_stack.fn, second_own = second_stack.fn;
  fake_tcp first{.stack = &first_stack, .now = {.written = 100, .sent = 100}};
  fake_tcp second{.stack = &second_stack, .now = {.written = 500, .sent = 500}};
  events seen;
  web_host::deliveries<events> ends{seen};
  connection_watch a, b;
  a.follow(first);
  a.responses_told();
  b.follow(second);
  b.responses_told();
  // A response on the first stack waits for its frame: the first stack's tap goes on.
  held_request* held_a = ends.hold(a);
  REQUIRE(held_a != nullptr);
  held_a->status = 200;
  first.now.written = 160;
  ends.written(a);
  CHECK(first_stack.fn != first_own);
  // One on the second stack meanwhile is held too (not ended at its answer), its stack tapped.
  held_request* held_b = ends.hold(b);
  REQUIRE(held_b != nullptr);
  held_b->status = 201;
  second.now.written = 540;
  ends.written(b);
  CHECK(seen.delivered.empty());
  CHECK(second_stack.fn != second_own);
  // The second stack's frame ends the second's request alone, and its tap comes off.
  second.now.sent = 540;
  second_stack.transmit();
  CHECK(seen.delivered == std::vector<std::uint16_t>{201});
  CHECK(second_stack.fn == second_own);
  CHECK(first_stack.fn != first_own);
  // Then the first's, by its own stack's frame.
  first.now.sent = 160;
  first_stack.transmit();
  CHECK(seen.delivered == (std::vector<std::uint16_t>{201, 200}));
  CHECK(first_stack.fn == first_own);
  CHECK(!ends.tapping());
  // Each stack's tap is kept and goes on again for its next end.
  held_request* again = ends.hold(b);
  REQUIRE(again != nullptr);
  again->status = 202;
  second.now.written = 600;
  ends.written(b);
  CHECK(second_stack.fn != second_own);
  CHECK(first_stack.fn == first_own);
  ends.closed(a);
  ends.closed(b);
  CHECK(seen.delivered == (std::vector<std::uint16_t>{201, 200, 202}));
  CHECK(second_stack.fn == second_own);
  CHECK_EQ(ends.held(), 0u);
  // A connection slot reused on the other stack takes that stack's tap, not its last one's.
  a.follow(second);
  held_request* reused = ends.hold(a);
  REQUIRE(reused != nullptr);
  reused->status = 203;
  second.now.written = 700;
  ends.written(a);
  CHECK(second_stack.fn != second_own);
  CHECK(first_stack.fn == first_own);
  ends.closed(a);
  CHECK(second_stack.fn == second_own);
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
  fake_stack stack;
  fake_tcp_waits tcp{{.stack = &stack, .now = {.written = 100, .sent = 100}},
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
  tcp.now.sent = 130; // a frame, not the last: the window is closed, a probe due at 5 ms
  stack.transmit();
  CHECK(seen.sending == std::vector<std::uint16_t>{200});
  REQUIRE(seen.waits.size() == 1u);
  CHECK(seen.waits[0].window_closed);
  CHECK(seen.waits[0].until == time::instant{5'000'000});
  tcp.now.sent = 131; // once; a zero-window probe's byte is no end of the wait
  stack.transmit();
  CHECK_EQ(seen.waits.size(), 1u);
  tcp.waits_now = fake_tcp_waits::wait{.window = 4096, .until = time::instant{6'000'000}};
  tcp.now.sent = 150; // the window open: the wait ends, once, before the response's end
  stack.transmit();
  REQUIRE(seen.waits.size() == 2u);
  CHECK(seen.waits[1].resumed);
  CHECK(seen.delivered.empty());
  tcp.now.sent = 155;
  stack.transmit();
  CHECK_EQ(seen.waits.size(), 2u);
  tcp.now.sent = 160;
  stack.transmit();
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
  tcp.now.sent = 200; // acknowledgments let more out: that wait ends
  stack.transmit();
  REQUIRE(seen.waits.size() == 4u);
  CHECK(seen.waits[3].resumed);
  ends.closed(conn);
  // The slot reused for a stream that cannot say: its sending step alone.
  fake_tcp plain{.stack = &stack, .now = {.written = 500, .sent = 500}};
  conn.follow(plain);
  held = ends.hold(conn);
  REQUIRE(held != nullptr);
  held->status = 202;
  plain.now.written = 560;
  ends.written(conn);
  plain.now.sent = 530;
  stack.transmit();
  CHECK(seen.sending == (std::vector<std::uint16_t>{200, 201, 202}));
  CHECK_EQ(seen.waits.size(), 4u);
  ends.closed(conn);
}

TEST_CASE("hello-web delivery: a watch that follows a TCP stream, then is forgotten or follows "
          "a told transport, reads no send wait of the stream it followed") {
  fake_stack stack;
  fake_tcp_waits tcp{{.stack = &stack, .now = {.written = 100, .sent = 100}},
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
  conn.forget();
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
