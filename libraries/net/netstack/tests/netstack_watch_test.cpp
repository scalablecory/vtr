// netstack_test: a TCP stream's send marks (tcp_stream::send_marks) as bytes are written,
// sent and acknowledged, and a transmit function put in front of the device's
// (stack::swap_transmitter), which sees each frame after its segment moved the sent mark;
// and the watched connect and write (tcp_waits.hpp), told what they wait on.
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
  std::optional<net::tcp_stream::marks> before, in_turn, after_write, after_ack, past_window,
      after_close;
};
// Writes past the first congestion window (RFC 5681 3.1: at most four segments of 1460).
constexpr std::uint32_t past_window_writes = 8;
constexpr std::uint32_t past_window_bytes = 1000;
task<void> write_marked(stream_fixture& f, marked& out) {
  auto [a, b] = co_await f.connect();
  out.before = a.send_marks();
  (void)co_await a.write(filled(f, 100));
  out.in_turn = a.send_marks();
  co_await f.n.ex.sleep_for(microseconds(1));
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

TEST_CASE("netstack: a stream's marks show a write sent as its turn ends, acknowledged a round "
          "trip later, and none once closed") {
  stream_fixture f(41, sim::link_config{.latency = one_way});
  marked seen;
  REQUIRE(f.run(write_marked(f, seen)));
  REQUIRE(seen.before.has_value());
  REQUIRE(seen.in_turn.has_value());
  REQUIRE(seen.after_write.has_value());
  REQUIRE(seen.after_ack.has_value());
  const std::uint32_t start = seen.before->written;
  CHECK_EQ(seen.before->sent, start);
  CHECK_EQ(seen.in_turn->written, start + 100);
  CHECK_EQ(seen.in_turn->sent, start); // more may be written in the same turn
  CHECK_EQ(seen.after_write->written, start + 100);
  CHECK_EQ(seen.after_write->sent, start + 100);   // the window takes it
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

namespace {

// A watch (net::tcp_watch) that records each wait with the stack's time when it was told,
// and the stream's send_wait() then (`stream`, when set).
struct recording_watch {
  sim::world* world = nullptr;
  const net::tcp_stream* stream = nullptr;
  std::vector<net::tcp_wait> waits{};
  std::vector<time::instant> told_at{};
  std::optional<net::tcp_wait> accessor{}; // the stream's send_wait() at the first wait
  unsigned ends = 0;                       // waited() calls
  void waiting(const net::tcp_wait& wait) noexcept {
    waits.push_back(wait);
    told_at.push_back(world->now());
    if (stream != nullptr && !accessor)
      accessor = stream->send_wait();
  }
  void waited() noexcept { ++ends; }
};
static_assert(net::tcp_watch<recording_watch>);

struct connected_watched {
  bool connected = false;
};
task<void> connect_watched(stream_fixture& f, recording_watch& watch, connected_watched& out) {
  auto listener = f.n.hosts[1]->net.tcp_listen(++f.port);
  net::tcp_stream b;
  auto accepted = stream_fixture::do_accept(listener, &b);
  auto made = co_await f.n.hosts[0]->net.tcp_connect({addr(2), f.port}, {}, watch);
  out.connected = made.has_value();
  co_await std::move(accepted);
  if (made)
    made->close();
  b.close();
}

// The client writes into a peer that never reads until its window is 0 and its own ring is
// full, then writes once more with the watch; the write ends when `stop` (a deadline) does.
struct closed_window {
  std::uint32_t written = 0; // before the watched write
  io::completion<std::size_t> last{};
};
task<void> write_into_closed_window(stream_fixture& f, recording_watch& watch, closed_window& out) {
  auto [a, b] = co_await f.connect();
  watch.stream = &a;
  // The peer's largest window and our send ring, 8192 bytes each: written until a write finds
  // no room for half a second, twice in a row with a second between for the
  // acknowledgments, so the peer's window is 0 and our ring full.
  for (int full = 0; full < 2;) {
    io::cancel_source give_up;
    exec::executor::deadline dl(f.n.ex, give_up, f.n.ex.now() + milliseconds(500));
    auto c = co_await a.write(filled(f, 1000), give_up.token());
    if (c.status && *c.status != 0) {
      out.written += static_cast<std::uint32_t>(*c.status);
      full = 0;
      continue;
    }
    ++full;
    co_await f.n.ex.sleep_for(seconds(1));
  }
  io::cancel_source stop;
  exec::executor::deadline dl(f.n.ex, stop, f.n.ex.now() + seconds(2));
  out.last = co_await a.write(filled(f, 100), stop.token(), io::write, watch);
  a.abort();
  b.close();
}

// A watched write that the send ring takes at once.
task<void> write_with_room(stream_fixture& f, recording_watch& watch) {
  auto [a, b] = co_await f.connect();
  (void)co_await a.write(filled(f, 100), {}, io::write, watch);
  a.close();
  b.close();
}

} // namespace

TEST_CASE("netstack: a watched connect is told its wait for the SYN-ACK once, until the SYN's "
          "retransmission timer, and its end once") {
  stream_fixture f(43, sim::link_config{.latency = one_way});
  recording_watch watch{.world = &f.n.w};
  connected_watched out;
  REQUIRE(f.run(connect_watched(f, watch, out)));
  CHECK(out.connected);
  REQUIRE(watch.waits.size() == 1u);
  CHECK(watch.waits[0].what == net::tcp_wait::on::syn_ack);
  // The SYN went at the connect's start: its timer is the initial RTO (RFC 6298 2.1) away.
  CHECK(watch.waits[0].until == watch.told_at[0] + tcp::config{}.rto_initial);
  CHECK_EQ(watch.ends, 1u);
}

TEST_CASE("netstack: a watched write into a closed window is told its wait for the window "
          "until the next zero-window probe, as send_wait() says, and its end once") {
  stream_fixture f(44, sim::link_config{.latency = one_way});
  recording_watch watch{.world = &f.n.w};
  closed_window out;
  REQUIRE(f.run(write_into_closed_window(f, watch, out)));
  CHECK(out.written > 8192u); // the send ring full, and the peer's ring as far as it took
  CHECK_EQ(watch.waits.size(), 1u);
  REQUIRE(!watch.waits.empty());
  const net::tcp_wait& wait = watch.waits[0];
  CHECK(wait.what == net::tcp_wait::on::peer_window);
  CHECK_EQ(wait.window, 0u);
  CHECK_EQ(wait.queued, 8192u);
  CHECK(wait.until > watch.told_at[0]); // a probe is due, not past
  CHECK(wait.until != time::instant::max());
  REQUIRE(watch.accessor.has_value());
  CHECK(watch.accessor->until == wait.until);
  CHECK_EQ(watch.ends, 1u);
  CHECK(!out.last.status); // the deadline ended it
}

TEST_CASE("netstack: a write that does not wait tells its watch nothing") {
  stream_fixture f(45, sim::link_config{.latency = one_way});
  recording_watch watch{.world = &f.n.w};
  REQUIRE(f.run(write_with_room(f, watch)));
  CHECK(watch.waits.empty());
  CHECK_EQ(watch.ends, 0u);
}
