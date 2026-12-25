// netstack_test: a TCP stream's send marks (tcp_stream::send_marks) as bytes are written,
// sent and acknowledged, and a transmit function put in front of the device's
// (stack::swap_transmitter), which sees each frame after its segment moved the sent mark.
#include "netstack_test.hpp"

#include <optional>

namespace {
lease filled(stream_fixture& f, std::uint32_t bytes) {
  lease buffer = f.buffer();
  std::memset(buffer.append(bytes).data(), 'w', bytes);
  return buffer;
}

constexpr duration one_way = milliseconds(10);
// Long enough for the peer's acknowledgment, delayed ACK included (RFC 9293 3.8.6.3: at
// most 500 ms).
constexpr duration ack_wait = milliseconds(600);

// The marks at each step of a 100-byte write on a link of 10 ms each way.
struct marked {
  std::optional<net::tcp_stream::marks> before, after_write, after_ack, past_window, after_close;
};
// Writes past the first congestion window (RFC 5681 3.1: at most four segments of 1460).
constexpr std::uint32_t past_window_writes = 8;
constexpr std::uint32_t past_window_bytes = 1000;
task<void> write_marked(stream_fixture& f, marked& out) {
  auto [a, b] = co_await f.connect();
  out.before = a.send_marks();
  (void)co_await a.write(filled(f, 100));
  out.after_write = a.send_marks();
  co_await f.n.ex.sleep_for(ack_wait);
  out.after_ack = a.send_marks();
  for (std::uint32_t i = 0; i < past_window_writes; ++i)
    (void)co_await a.write(filled(f, past_window_bytes));
  out.past_window = a.send_marks();
  a.close();
  out.after_close = a.send_marks();
  b.close();
}

// A transmit function in front of the device's: counts the frames, and records the client
// stream's sent mark as each passes.
struct tap {
  net::stack::transmitter next;
  const net::tcp_stream* stream = nullptr;
  std::uint32_t frames = 0;
  std::optional<std::uint32_t> last_sent;

  static io::result<void> call(void* ctx, vtr::lease frame, std::uint32_t segment_size) noexcept {
    auto& self = *static_cast<tap*>(ctx);
    ++self.frames;
    if (self.stream != nullptr)
      if (const auto now = self.stream->send_marks())
        self.last_sent = now->sent;
    return self.next.fn(self.next.ctx, std::move(frame), segment_size);
  }
};

struct tapped {
  std::uint32_t written = 0; // the write's last byte's mark
  std::uint32_t frames_while_on = 0, frames_after_off = 0;
  bool restored = false; // swap_transmitter gave back the tap when it was taken out
};
task<void> write_tapped(stream_fixture& f, tap& t, tapped& out) {
  auto [a, b] = co_await f.connect();
  net::stack& st = *a.owner();
  t.stream = &a;
  t.next = st.swap_transmitter({&tap::call, &t});
  (void)co_await a.write(filled(f, 100));
  out.written = a.send_marks()->written;
  co_await f.n.ex.sleep_for(one_way * 4);
  out.frames_while_on = t.frames;
  const net::stack::transmitter was = st.swap_transmitter(t.next);
  out.restored = was.fn == &tap::call && was.ctx == &t;
  (void)co_await a.write(filled(f, 100));
  co_await f.n.ex.sleep_for(one_way * 4);
  out.frames_after_off = t.frames;
  a.close();
  b.close();
}
} // namespace

TEST_CASE("netstack: a stream's marks show a write sent with it, acknowledged a round trip "
          "later, and none once closed") {
  stream_fixture f(41, sim::link_config{.latency = one_way});
  marked seen;
  REQUIRE(f.run(write_marked(f, seen)));
  REQUIRE(seen.before.has_value());
  REQUIRE(seen.after_write.has_value());
  REQUIRE(seen.after_ack.has_value());
  const std::uint32_t start = seen.before->written;
  CHECK_EQ(seen.before->sent, start);
  CHECK_EQ(seen.after_write->written, start + 100);
  CHECK_EQ(seen.after_write->sent, start + 100);   // the window takes it: sent with the write
  CHECK_EQ(seen.after_write->acknowledged, start); // its acknowledgment is a round trip off
  CHECK_EQ(seen.after_ack->acknowledged, start + 100);
  // Written past what the window sends at once: the sent mark stays behind the written one.
  REQUIRE(seen.past_window.has_value());
  CHECK_EQ(seen.past_window->written, start + 100 + past_window_writes * past_window_bytes);
  CHECK(seen.past_window->sent != seen.past_window->written);
  CHECK(!seen.after_close.has_value());
}

TEST_CASE("netstack: a transmit function put in front sees each frame with the sent mark "
          "moved, and taking it out gives it back") {
  stream_fixture f(42, sim::link_config{.latency = one_way});
  tap t;
  tapped seen;
  REQUIRE(f.run(write_tapped(f, t, seen)));
  CHECK(seen.frames_while_on >= 1u);
  REQUIRE(t.last_sent.has_value());
  CHECK_EQ(*t.last_sent, seen.written); // the data segment's frame: its mark already moved
  CHECK(seen.restored);
  CHECK_EQ(seen.frames_after_off, seen.frames_while_on); // out: the next write passes it by
}
