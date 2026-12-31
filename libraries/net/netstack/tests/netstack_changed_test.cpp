// netstack_test: tcp_stream::changed, which waits for what the stack does next with an open
// connection: what wakes it, that nobody is left waiting, and that nobody else is woken.
#include "netstack_test.hpp"

#include <optional>
#include <vector>
#include <vtr/testing/panics.hpp>

namespace {
constexpr duration one_way = milliseconds(10);

// Waits for changes until it is told `false`, or until it is destroyed.
struct waiting {
  struct promise_type {
    waiting get_return_object() noexcept {
      return {std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception() noexcept { vtr::panic("a wait threw"); }
  };
  std::coroutine_handle<promise_type> frame;
};
struct seen_change {
  bool open = false;
  time::instant at{};
  std::optional<net::tcp_stream::marks> marks;
};
waiting sees_changes(stream_fixture& f, const net::tcp_stream& stream, io::cancel_token token,
                     std::vector<seen_change>& seen) {
  bool open = true;
  while (open) {
    open = co_await stream.changed(token);
    seen.push_back({open, f.n.ex.now(), stream.send_marks()});
  }
}

lease letters(stream_fixture& f, std::uint32_t bytes) {
  lease buffer = f.buffer();
  std::memset(buffer.append(bytes).data(), 'c', bytes);
  return buffer;
}

// Somebody waits for the changes of a quiet connection when `then` does something to it.
template <class Then>
task<void> while_one_waits(stream_fixture& f, std::vector<seen_change>& seen, instant& began,
                           Then then) {
  auto [ours, peer] = co_await f.connect();
  (void)co_await f.n.ex.sleep_for(seconds(1));
  io::cancel_source stop;
  const waiting one = sees_changes(f, ours, stop.token(), seen);
  began = f.n.ex.now();
  co_await then(f, ours, peer, stop);
  (void)co_await f.n.ex.sleep_for(seconds(1));
  one.frame.destroy();
}
using stream = net::tcp_stream;

task<void> writes(stream_fixture& f, stream& ours, stream&, io::cancel_source&) {
  for (const io::write_mode mode : {io::more, io::write}) {
    (void)co_await ours.write(letters(f, 50), {}, mode);
    const auto now = ours.send_marks();
    REQUIRE(now.has_value());
    CHECK(now->held);
  }
}
task<void> flushes_behind_a_write(stream_fixture& f, stream& ours, stream&, io::cancel_source&) {
  (void)co_await ours.write(letters(f, 100));
  (void)co_await ours.write(letters(f, 100), {}, io::flush);
  const auto now = ours.send_marks();
  REQUIRE(now.has_value());
  CHECK_EQ(now->sent, now->written);
}
task<void> closes(stream_fixture&, stream& ours, stream&, io::cancel_source&) {
  ours.close();
  CHECK(!co_await ours.changed());
}
task<void> aborts(stream_fixture&, stream& ours, stream&, io::cancel_source&) {
  ours.abort();
  co_return;
}
task<void> loses_its_peer(stream_fixture&, stream&, stream& peer, io::cancel_source&) {
  peer.abort();
  co_return;
}
task<void> cancels(stream_fixture&, stream&, stream&, io::cancel_source& stop) {
  stop.request_cancel();
  co_return;
}
struct waited {
  explicit waited(auto then) : hosts(47, sim::link_config{.latency = one_way}) {
    REQUIRE(hosts.run(while_one_waits(hosts, seen, began, then)));
  }
  stream_fixture hosts;
  std::vector<seen_change> seen;
  instant began{};
};
} // namespace

TEST_CASE("netstack: a wait for changes ends as the turn sends, and again when the peer "
          "acknowledges") {
  const waited result(&writes);
  REQUIRE(result.seen.size() == 2);
  const seen_change &sent = result.seen[0], &heard = result.seen[1];
  CHECK(sent.open);
  CHECK(sent.at == result.began);
  REQUIRE(sent.marks.has_value());
  CHECK(!sent.marks->held);
  CHECK_EQ(sent.marks->sent, sent.marks->written);
  CHECK_EQ(sent.marks->acknowledged, sent.marks->written - 100);
  CHECK(heard.at >= result.began + one_way * 2);
  REQUIRE(heard.marks.has_value());
  CHECK_EQ(heard.marks->acknowledged, heard.marks->written);
}

TEST_CASE("netstack: a wait for changes ends in the same turn when a flush took along what "
          "waited for its end") {
  const waited result(&flushes_behind_a_write);
  REQUIRE(!result.seen.empty());
  CHECK(result.seen[0].at == result.began);
}

TEST_CASE("netstack: a wait for changes is told at once that its stream was closed, aborted or "
          "that it was canceled") {
  for (const auto then : {&closes, &aborts, &cancels}) {
    const waited result(then);
    REQUIRE(result.seen.size() == 1);
    CHECK(!result.seen[0].open);
    CHECK(result.seen[0].at == result.began);
  }
}

TEST_CASE("netstack: a wait for changes hears of the peer's reset once") {
  const waited result(&loses_its_peer);
  REQUIRE(result.seen.size() == 1); // the stream is still open, with an error in it
  CHECK(result.seen[0].open);
  CHECK(result.seen[0].at == result.began + one_way);
}

namespace {
// The stream moves while somebody waits; then the waiter goes, once while it waits and once
// when it is woken already.
task<void> moves_and_goes(stream_fixture& f, std::vector<seen_change>& seen) {
  auto [first, peer] = co_await f.connect();
  (void)co_await f.n.ex.sleep_for(seconds(1));
  const waiting one = sees_changes(f, first, {}, seen);
  net::tcp_stream ours = std::move(first);
  (void)co_await ours.write(letters(f, 100));
  (void)co_await f.n.ex.sleep_for(microseconds(1));
  REQUIRE(seen.size() == 2); // the change, and `first` that is closed since the move
  CHECK(seen[0].open);
  CHECK(!seen[1].open);
  one.frame.destroy();

  const waiting two = sees_changes(f, ours, {}, seen);
  two.frame.destroy();
  (void)co_await f.n.ex.sleep_for(seconds(1));
  const waiting three = sees_changes(f, ours, {}, seen); // its place is free again
  ours.abort();
  three.frame.destroy();
  (void)co_await f.n.ex.sleep_for(seconds(1));
  CHECK_EQ(seen.size(), 2u);
}

// A closed stream's waiter, and the connections that get its slot after it.
task<void> outlives_its_connection(stream_fixture& f, std::vector<seen_change>& seen) {
  auto [ours, peer] = co_await f.connect();
  (void)co_await f.n.ex.sleep_for(seconds(1));
  const waiting one = sees_changes(f, ours, {}, seen);
  ours.abort();
  for (int i = 0; i < 20; ++i) {
    auto [next, other] = co_await f.connect();
    (void)co_await next.write(letters(f, 100));
    (void)co_await f.n.ex.sleep_for(seconds(1));
    next.abort();
  }
  CHECK_EQ(seen.size(), 1u);
  one.frame.destroy();
}
task<void> waits_twice(stream_fixture& f, std::vector<seen_change>& seen) {
  auto [ours, peer] = co_await f.connect();
  (void)co_await f.n.ex.sleep_for(seconds(1));
  (void)sees_changes(f, ours, {}, seen);
  (void)sees_changes(f, ours, {}, seen);
}
} // namespace

TEST_CASE("netstack: a wait for changes outlasts its stream's move, and may be destroyed") {
  stream_fixture f(48);
  std::vector<seen_change> seen;
  REQUIRE(f.run(moves_and_goes(f, seen)));
}

TEST_CASE("netstack: a wait for changes hears nothing of the connection that gets its slot") {
  stream_fixture f(49);
  std::vector<seen_change> seen;
  REQUIRE(f.run(outlives_its_connection(f, seen)));
}

TEST_CASE("netstack: a second wait for the changes of one connection panics") {
  const auto [panicked, text] = testing::panics_with([] {
    stream_fixture f(50);
    std::vector<seen_change> seen;
    (void)f.run(waits_twice(f, seen));
  });
  CHECK(panicked);
  CHECK(text.find("field == nullptr") != std::string::npos);
}
