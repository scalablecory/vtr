// netstack_test: a TCP stream's send watch (tcp_stream::watch_sends): the marks it reports
// as bytes are written, sent and acknowledged, its end when the connection goes, and that an
// unset watch hears nothing.
#include "netstack_test.hpp"

#include <optional>
#include <vector>

namespace {
// A watch that records every call; with `unwatch_in_call` it unsets itself from its first.
struct recorder {
  net::tcp_stream::send_watch watch;
  std::vector<std::optional<net::tcp_stream::marks>> calls;
  net::tcp_stream* stream = nullptr;
  bool unwatch_in_call = false;

  recorder() noexcept {
    watch.context = this;
    watch.changed = [](net::tcp_stream::send_watch& w,
                       std::optional<net::tcp_stream::marks> now) noexcept {
      auto& self = *static_cast<recorder*>(w.context);
      self.calls.push_back(now);
      if (self.unwatch_in_call)
        self.stream->unwatch_sends(w);
    };
  }
};

lease filled(stream_fixture& f, std::uint32_t bytes) {
  lease buffer = f.buffer();
  std::memset(buffer.append(bytes).data(), 'w', bytes);
  return buffer;
}

constexpr duration one_way = milliseconds(10);
// Long enough for the peer's acknowledgment, delayed ACK included (RFC 9293 3.8.6.3: at
// most 500 ms).
constexpr duration ack_wait = milliseconds(600);

// What the recorder saw at each step of a 100-byte write on a link of 10 ms each way.
struct watched {
  std::optional<net::tcp_stream::marks> before, after_write, after_ack;
  std::size_t calls_after_ack = 0, calls_after_unwatch = 0;
};
task<void> write_watched(stream_fixture& f, recorder& r, watched& out) {
  auto [a, b] = co_await f.connect();
  r.stream = &a;
  out.before = a.send_marks();
  a.watch_sends(r.watch);
  (void)co_await a.write(filled(f, 100));
  out.after_write = r.calls.empty() ? std::nullopt : r.calls.back();
  co_await f.n.ex.sleep_for(ack_wait); // the acknowledgment comes back
  out.after_ack = r.calls.empty() ? std::nullopt : r.calls.back();
  out.calls_after_ack = r.calls.size();
  a.unwatch_sends(r.watch);
  (void)co_await a.write(filled(f, 100));
  co_await f.n.ex.sleep_for(one_way * 4);
  out.calls_after_unwatch = r.calls.size();
  a.close();
  b.close();
}

task<void> peer_resets(stream_fixture& f, recorder& r, bool& unset_after) {
  auto [a, b] = co_await f.connect();
  r.stream = &a;
  a.watch_sends(r.watch);
  b.abort();
  co_await f.n.ex.sleep_for(one_way * 4);
  // Unset by the stack: unwatching it again does nothing, and nothing more is heard.
  a.unwatch_sends(r.watch);
  unset_after = true;
  a.close();
}

task<void> unwatch_from_call(stream_fixture& f, recorder& r) {
  auto [a, b] = co_await f.connect();
  r.stream = &a;
  r.unwatch_in_call = true;
  a.watch_sends(r.watch);
  (void)co_await a.write(filled(f, 100));
  co_await f.n.ex.sleep_for(one_way * 4);
  (void)co_await a.write(filled(f, 100));
  co_await f.n.ex.sleep_for(one_way * 4);
  a.close();
  b.close();
}

// `quiet` watches a second connection; `self_unset` and `stays` both watch the first, and
// `self_unset` (set last, so the stack calls it first) unsets itself in its call.
struct three_watches {
  recorder quiet, self_unset, stays;
};
task<void> two_connections(stream_fixture& f, three_watches& w) {
  auto [a, b] = co_await f.connect();
  auto [c, d] = co_await f.connect();
  w.quiet.stream = &c;
  c.watch_sends(w.quiet.watch);
  w.stays.stream = &a;
  a.watch_sends(w.stays.watch);
  w.self_unset.stream = &a;
  w.self_unset.unwatch_in_call = true;
  a.watch_sends(w.self_unset.watch);
  (void)co_await a.write(filled(f, 100));
  co_await f.n.ex.sleep_for(ack_wait);
  a.unwatch_sends(w.stays.watch);
  c.unwatch_sends(w.quiet.watch);
  a.close();
  b.close();
  c.close();
  d.close();
}
} // namespace

TEST_CASE("netstack: a send watch sees the bytes written and sent at once, then acknowledged, "
          "and nothing once unset") {
  stream_fixture f(41, sim::link_config{.latency = one_way});
  recorder r;
  watched seen;
  REQUIRE(f.run(write_watched(f, r, seen)));
  REQUIRE(seen.before.has_value());
  REQUIRE(seen.after_write.has_value());
  REQUIRE(seen.after_ack.has_value());
  const std::uint32_t start = seen.before->written;
  CHECK_EQ(seen.after_write->written, start + 100);
  CHECK_EQ(seen.after_write->sent, start + 100);   // the window takes it: sent with the write
  CHECK_EQ(seen.after_write->acknowledged, start); // its acknowledgment is a round trip off
  CHECK_EQ(seen.after_ack->acknowledged, start + 100);
  CHECK_EQ(seen.calls_after_unwatch, seen.calls_after_ack);
}

TEST_CASE("netstack: a send watch is told once with no marks when its connection goes") {
  stream_fixture f(42, sim::link_config{.latency = one_way});
  recorder r;
  bool unset_after = false;
  REQUIRE(f.run(peer_resets(f, r, unset_after)));
  CHECK(unset_after);
  REQUIRE(!r.calls.empty());
  CHECK(!r.calls.back().has_value());
  std::size_t gone = 0;
  for (const auto& call : r.calls)
    gone += call.has_value() ? 0 : 1;
  CHECK_EQ(gone, std::size_t{1});
}

TEST_CASE("netstack: watching a closed stream is told at once with no marks") {
  net::tcp_stream closed;
  recorder r;
  r.stream = &closed;
  closed.watch_sends(r.watch);
  CHECK_EQ(r.calls.size(), std::size_t{1});
  REQUIRE(!r.calls.empty());
  CHECK(!r.calls.front().has_value());
}

TEST_CASE("netstack: a send watch that unsets itself in its call hears nothing more") {
  stream_fixture f(43, sim::link_config{.latency = one_way});
  recorder r;
  REQUIRE(f.run(unwatch_from_call(f, r)));
  CHECK_EQ(r.calls.size(), std::size_t{1});
}

TEST_CASE("netstack: a send watch hears only its own connection, and one that unsets itself "
          "leaves the next watch called") {
  stream_fixture f(44, sim::link_config{.latency = one_way});
  three_watches w;
  REQUIRE(f.run(two_connections(f, w)));
  CHECK(w.quiet.calls.empty());
  CHECK_EQ(w.self_unset.calls.size(), std::size_t{1});
  REQUIRE(!w.stays.calls.empty());
  REQUIRE(w.stays.calls.front().has_value());
  // Its first call is the write's (sent, not yet acknowledged), the one the other's
  // unsetting must not skip; the acknowledgment's comes later.
  CHECK(w.stays.calls.front()->acknowledged != w.stays.calls.front()->sent);
  CHECK(w.stays.calls.size() >= std::size_t{2});
}
