// A stream's sends are queued and handed to Windows together, once a pass of the port's
// loop. Windows does nothing with a queued send until then, so each case here is a way for
// one to be left behind: the loop that sleeps next, a full queue, the end of the stream sent
// before it, a socket or an engine that goes.
#include "../src/native.hpp"
#include "stream_steps.hpp"

#include <chrono>
#include <cstdlib>
#include <thread>
#include <vector>
#include <vtr/testing/panics.hpp>

using namespace vtr;
using namespace vtr::rio::testing;

namespace {
// Waits until `done()`. Each wait has no reason of its own to end before a far deadline, so a
// send left behind shows as false.
template <class F>
bool wait_until(iocp::port& p, F done) {
  const iocp::monotonic_clock clock;
  const auto start = clock.now();
  for (int waits = 0; !done() && waits < 1000; ++waits)
    p.wait(start + time::seconds(3));
  return done() && clock.now() - start < time::seconds(2);
}

// Reads until the end, or until there are `enough` bytes.
task<void> read_until(rio::tcp_stream& s, std::vector<std::byte>* got, std::size_t enough,
                      bool* ended_by_peer) {
  while (got->size() < enough) {
    ended one;
    co_await read(s, &one);
    if (!one.ok)
      co_return;
    if (one.got.empty()) {
      *ended_by_peer = true;
      co_return;
    }
    const auto part = one.got.bytes();
    got->insert(got->end(), part.begin(), part.end());
  }
}
constexpr std::size_t to_the_end = ~std::size_t{0};
} // namespace

TEST_CASE("rio: writes issued together go to Windows as one batch, before the port sleeps") {
  iocp::port p;
  rio::engine on(p, roomy());
  auto [client, server] = registered_pair(on, {.sends = rio::max_sends});
  for (const std::size_t count : {std::size_t{1}, std::size_t{rio::max_sends}}) {
    std::vector<std::byte> got;
    bool end = false;
    start_detached(read_until(server, &got, 10 * count, &end));
    const std::uint64_t before = on.stats().commits;
    const auto bytes = pattern(10 * count);
    std::vector<ended> sent(count);
    for (std::size_t i = 0; i < count; ++i)
      start_detached(write(client, std::span(bytes).subspan(10 * i, 10), &sent[i]));
    CHECK_EQ(on.stats().commits, before); // queued only
    CHECK(wait_until(p, [&] { return sent.back().done && got.size() == bytes.size(); }));
    CHECK(sent.back().ok);
    CHECK(got == bytes);
    CHECK_EQ(on.stats().commits, before + 1);
  }
}

// What a TLS stream's flush writes below its records when they have gone already.
TEST_CASE("rio: a flush of no bytes ends at once with nothing queued, and leaves in the same "
          "batch what was promised before it") {
  iocp::port p;
  rio::engine on(p, roomy());
  auto [client, server] = registered_pair(on);
  const auto bytes = pattern(20);
  std::vector<std::byte> got;
  bool end = false;
  start_detached(read_until(server, &got, bytes.size(), &end));
  const std::uint64_t before = on.stats().commits;
  ended first, none, last;
  start_detached(write(client, std::span(bytes).first(10), &first, {}, io::more));
  start_detached(write(client, {}, &none, {}, io::flush)); // behind a send that is under way
  CHECK_EQ(on.stats().commits, before + 1);                // before the port runs
  CHECK(wait_until(p, [&] { return none.done && got.size() == 10; }));
  CHECK(first.ok);
  CHECK(none.ok);
  CHECK_EQ(on.stats().commits, before + 1);
  ended alone;
  start_detached(write(client, {}, &alone, {}, io::flush));
  CHECK(alone.ok); // before the port runs again
  start_detached(write(client, std::span(bytes).last(10), &last));
  CHECK(wait_until(p, [&] { return last.done && got.size() == bytes.size(); }));
  CHECK(got == bytes);
  CHECK(!end); // no end of the stream among them
  CHECK_EQ(on.stats().commits, before + 2);
}

TEST_CASE("rio: a flush goes to Windows before it returns, with its stream's writes before it, "
          "and leaves other streams' to the pass") {
  iocp::port p;
  rio::engine on(p, roomy());
  auto one = registered_pair(on, {.sends = rio::max_sends});
  auto two = registered_pair(on);
  const auto bytes = pattern(30);
  std::vector<std::byte> got, other;
  bool end = false;
  start_detached(read_until(one.right, &got, bytes.size(), &end));
  start_detached(read_until(two.right, &other, 10, &end));
  const std::uint64_t before = on.stats().commits;
  ended usual, first, second, third;
  start_detached(write(two.left, std::span(bytes).first(10), &usual));
  start_detached(write(one.left, std::span(bytes).first(10), &first));
  CHECK_EQ(on.stats().commits, before);
  start_detached(write(one.left, std::span(bytes).subspan(10, 10), &second, {}, io::flush));
  CHECK_EQ(on.stats().commits, before + 1); // both of its writes
  start_detached(write(one.left, std::span(bytes).last(10), &third, {}, io::flush));
  CHECK_EQ(on.stats().commits, before + 2);
  CHECK(!first.done); // no writer runs on inside another's call
  CHECK(wait_until(p, [&] { return third.done && usual.done && got.size() + other.size() == 40; }));
  CHECK(got == bytes);
  CHECK_EQ(on.stats().commits, before + 3); // the other stream's, by the pass
}

TEST_CASE("rio: a pass over a stream without a queued send commits nothing") {
  iocp::port p;
  rio::engine on(p, roomy());
  auto [client, server] = registered_pair(on);
  const auto bytes = pattern(10);
  ended sent, in;
  REQUIRE(drive(p, write(client, bytes, &sent)));
  const std::uint64_t before = on.stats().commits;
  io::cancel_source cancel;
  start_detached(read(client, &in, cancel.token()));
  cancel.request_cancel(); // a pass ends the read
  REQUIRE(wait_until(p, [&] { return in.done; }));
  CHECK(is_value(in, io::error::canceled));
  CHECK_EQ(on.stats().commits, before);
}

namespace {
task<void> answer(rio::tcp_stream& s, std::span<const std::byte> bytes, ended* sent) {
  ended asked;
  co_await read(s, &asked);
  co_await write(s, bytes, sent);
}
} // namespace

TEST_CASE("rio: a write issued by the coroutine that a read resumed goes before the port sleeps") {
  iocp::port p;
  rio::engine on(p, roomy());
  auto [client, server] = registered_pair(on);
  const auto bytes = pattern(10);
  for (int i = 0; i < 20; ++i) {
    ended asked, answered;
    std::vector<std::byte> got;
    bool end = false;
    start_detached(answer(server, bytes, &answered));
    start_detached(read_until(client, &got, 10, &end));
    start_detached(write(client, bytes, &asked));
    REQUIRE(wait_until(p, [&] { return answered.done && got.size() == 10; }));
    CHECK(got == bytes);
  }
}

TEST_CASE("rio: writes past the sends that Windows may hold follow as those end") {
  constexpr std::size_t count = 16;
  static_assert(count > rio::max_sends);
  for (const std::uint32_t sends : {1u, rio::max_sends}) {
    iocp::port p;
    rio::engine on(p, roomy());
    auto [client, server] = registered_pair(on, {.sends = sends});
    std::vector<std::byte> got;
    bool end = false;
    start_detached(read_until(server, &got, 10 * count, &end));
    const auto bytes = pattern(10 * count);
    std::vector<ended> sent(count);
    for (std::size_t i = 0; i < count; ++i)
      start_detached(write(client, std::span(bytes).subspan(10 * i, 10), &sent[i]));
    REQUIRE(wait_until(p, [&] { return sent.back().done && got.size() == bytes.size(); }));
    for (const ended& each : sent)
      CHECK(each.ok);
    CHECK(got == bytes);
  }
}

TEST_CASE("rio: a piece that finds a buffer in the pass itself goes with that pass") {
  iocp::port p;
  rio::engine on(p, only(2, 4096));
  auto [client, server] = registered_pair(on, {.sends = 2, .slot_bytes = 0});
  const auto bytes = pattern(2 * 4096);
  lease other = on.buffers().try_acquire();
  const std::uint64_t before = on.stats().commits;
  ended sent;
  start_detached(write(client, bytes, &sent)); // its first half takes the last buffer
  CHECK_EQ(leased(on), 2u);
  other.reset();
  p.poll();
  CHECK_EQ(on.stats().commits, before + 1);
  CHECK(wait_until(p, [&] { return sent.done; }));
  CHECK(sent.ok);
  CHECK_EQ(on.stats().commits, before + 1); // both halves
}

namespace {
// Issues a write that its cancel ends while its bytes are only queued, then ends the stream.
task<void> cancel_then_end(rio::tcp_stream& s, std::span<const std::byte> bytes,
                           io::cancel_token stop, bool by_write, ended* sent, ended* shut) {
  co_await write(s, bytes, sent, stop);
  if (by_write)
    co_await write(s, {}, shut, {}, io::flush | io::end);
  else
    s.close();
}
} // namespace

TEST_CASE("rio: the end of the stream goes after the bytes queued before it") {
  for (const bool by_write : {false, true}) { // else by close()
    iocp::port p;
    rio::engine on(p, roomy());
    auto [client, server] = registered_pair(on);
    const auto bytes = pattern(1000);
    io::cancel_source cancel;
    ended sent, shut;
    std::vector<std::byte> got;
    bool end = false;
    start_detached(read_until(server, &got, to_the_end, &end));
    start_detached(cancel_then_end(client, bytes, cancel.token(), by_write, &sent, &shut));
    cancel.request_cancel();
    CHECK(wait_until(p, [&] { return end; }));
    CHECK(sent.ok); // copied and queued whole: the cancel came too late
    CHECK_EQ(shut.ok, by_write);
    CHECK(got == bytes);
  }
}

TEST_CASE("rio: an aborted stream and an engine that goes end the sends that no pass committed") {
  // In a child that ends itself: an engine that waits for good would hang the test.
  CHECK(vtr::testing::holds_in_child([] {
    std::thread([] {
      std::this_thread::sleep_for(std::chrono::seconds(5));
      std::_Exit(3);
    }).detach();
    iocp::port p;
    const auto bytes = pattern(1000);
    ended aborted, gone;
    {
      rio::engine on(p, roomy());
      auto one = registered_pair(on);
      auto two = registered_pair(on);
      const std::uint64_t before = on.stats().commits;
      start_detached(write(one.left, bytes, &aborted));
      one.left.abort();
      if (aborted.done || !wait_until(p, [&] { return aborted.done; }))
        return false;
      start_detached(write(two.left, bytes, &gone));
      if (on.stats().commits != before || leased(on) != 1)
        return false;
    } // the pool checks that every buffer came back
    return failed(aborted, io::testing::thrown::state_conflict, vtr::errc::closed) && gone.done;
  }));
}

namespace {
decltype(RIO_EXTENSION_FUNCTION_TABLE::RIOSend) real_send = nullptr;
// Takes every send, and refuses to be told of them.
BOOL PASCAL refuse_commit(RIO_RQ queue, PRIO_BUF data, ULONG count, DWORD how, PVOID context) {
  if (how != RIO_MSG_COMMIT_ONLY)
    return real_send(queue, data, count, how, context);
  ::WSASetLastError(WSAENOBUFS);
  return FALSE;
}
} // namespace

TEST_CASE("rio: sends that Windows will not start fail their writes, by a reset") {
  for (const io::write_level level : {io::write, io::flush}) { // told by the pass, in the call
    iocp::port p;
    rio::engine on(p, roomy());
    auto [client, server] = registered_pair(on);
    const auto bytes = pattern(1000);
    ended sent, in, later;
    start_detached(read(server, &in));
    {
      const RIO_EXTENSION_FUNCTION_TABLE real = rio::functions();
      real_send = real.RIOSend;
      rio::functions().RIOSend = &refuse_commit;
      start_detached(write(client, bytes, &sent, {}, level));
      const bool ended_both = wait_until(p, [&] { return sent.done && in.done; });
      rio::functions() = real;
      REQUIRE(ended_both);
    }
    CHECK(is_value(sent, io::error::no_buffer_space));
    CHECK(in.threw == (io::testing::caught{io::testing::thrown::connection_failure,
                                           vtr::errc::connection_reset}));
    REQUIRE(drive(p, write(client, bytes, &later)));
    CHECK(!later.ok);
    CHECK_EQ(leased(on), 0u);
  }
}

TEST_CASE("rio: an end of the stream before sends that Windows will not start is a reset too") {
  for (const bool by_write : {false, true}) { // else by close()
    iocp::port p;
    rio::engine on(p, roomy());
    auto [client, server] = registered_pair(on);
    const auto bytes = pattern(1000);
    io::cancel_source cancel;
    ended sent, shut, in;
    start_detached(read(server, &in));
    start_detached(cancel_then_end(client, bytes, cancel.token(), by_write, &sent, &shut));
    const RIO_EXTENSION_FUNCTION_TABLE real = rio::functions();
    real_send = real.RIOSend;
    rio::functions().RIOSend = &refuse_commit;
    cancel.request_cancel();
    const bool ended_both = wait_until(p, [&] { return in.done && shut.done == by_write; });
    rio::functions() = real;
    REQUIRE(ended_both);
    CHECK(in.threw == (io::testing::caught{io::testing::thrown::connection_failure,
                                           vtr::errc::connection_reset}));
    if (by_write)
      CHECK(is_value(shut, io::error::no_buffer_space));
    CHECK_EQ(on.closing(), 0u);
    CHECK_EQ(on.connections(), 1u); // the peer's
    CHECK_EQ(leased(on), 0u);
  }
}
