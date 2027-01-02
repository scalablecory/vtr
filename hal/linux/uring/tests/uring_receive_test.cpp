// tcp_receive_stream (vtr/uring/receive.hpp) over loopback TCP: the receive contract's cases, the
// old read over it by the stream contract's, and what only the buffer ring and the kernel's
// operation in flight show: no buffer left, and every end that finds an operation there.
#include "receive_fixture.hpp"

#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/net6.hpp>

#include <random>
#include <string_view>
#include <sys/ioctl.h>
#include <unistd.h>

using namespace vtr;
using namespace receive_tests;
using io::arrival;
namespace cases = io::testing::receive_cases;
using stream = receive_fixture::Stream;
using uring::tcp_receive_stream;
using both_ends = std::pair<stream, stream>;

namespace {

bool passes(const io::testing::report& said, const char* name) {
  if (!said.ok())
    std::printf("%s: %s (line %d) %s\n", name, said.expr, said.line, said.what);
  return said.ok();
}

// Every case over a fixture of its own.
bool passes_all(options with) {
  bool all = true;
  for (const char* const name : io::testing::receive_case_names) {
    std::printf("%s\n", name); // a case that stalls ends in a panic of its fixture
    std::fflush(stdout);
    receive_fixture fixture(with);
    all &= passes(io::testing::run_receive_case(fixture, name), name);
  }
  return all;
}

// How a wait ended, seen from outside.
struct outcome {
  bool over = false;
  arrival said = arrival::data;
  io::error failed{};
};
task<void> waits(stream& on, std::size_t beyond, io::cancel_token stop, outcome& out) {
  out = {};
  try {
    out.said = co_await on.wait(beyond, stop);
  } catch (const state_conflict& failure) {
    out.failed = failure.is(io::error::closed) ? io::error::closed : io::error::io_failure;
  } catch (const connection_failure& failure) {
    out.failed = static_cast<io::error>(failure.code());
  }
  out.over = true;
}
// Begins it, and runs nothing.
void begin(stream& on, outcome& out, std::size_t beyond = 0, io::cancel_token stop = {}) {
  start_detached(waits(on, beyond, stop, out));
}

// Two connected streams from a fixture, outside any coroutine.
task<void> connects(receive_fixture& in, std::optional<both_ends>& out) {
  out.emplace(co_await in.connect());
}
std::optional<both_ends> connected(receive_fixture& in) {
  std::optional<both_ends> out;
  VTR_ASSERT(in.run(connects(in, out)));
  return out;
}
// Waits on `first`, and calls `then` from inside its completion: others that the kernel posted
// with it are still unread then.
template <class Then>
task<void> waits_and(stream& first, Then then) {
  (void)co_await first.wait();
  then();
}
// The pattern's bytes [from, to), straight into the peer's socket.
void sends(stream& peer, std::size_t from, std::size_t to) {
  std::vector<std::byte> bytes;
  for (std::size_t at = from; at < to; ++at)
    bytes.push_back(cases::sent_byte(at));
  VTR_ASSERT(::send(peer.fd(), bytes.data(), bytes.size(), MSG_NOSIGNAL) ==
             static_cast<ssize_t>(bytes.size()));
}
// Whether `on` shows just the pattern's bytes [from, to).
bool shows(const stream& on, std::size_t from, std::size_t to) {
  return on.data().size() == to - from && cases::is_sent(on.data(), from);
}
// What its socket holds.
std::size_t waiting(const stream& on) {
  int bytes = 0;
  VTR_ASSERT(::ioctl(on.fd(), FIONREAD, &bytes) == 0);
  return static_cast<std::size_t>(bytes);
}
void passes_time(receive_fixture& in, time::duration how_long) {
  const auto until = receive_fixture::clock{}.now() + how_long;
  (void)in.pump([&] { return receive_fixture::clock{}.now() >= until; });
}

// A pool of four buffers, all lent to `holder`'s reader.
constexpr options few_buffers{.buffer = 1024, .buffer_bytes = 4096, .spare = 0};
constexpr std::size_t fills_all = 4 * (1024 - io::received_pieces::head_size);
struct none_left {
  receive_fixture in{few_buffers};
  std::optional<both_ends> holder = connected(in);
  std::vector<lease> held;
  none_left() {
    sends(holder->first, 0, fills_all);
    for (std::size_t at = 0; at < fills_all;) {
      outcome got;
      begin(holder->second, got);
      VTR_ASSERT(in.pump([&] { return got.over; }));
      held.push_back(holder->second.take(holder->second.data().size()));
      at += held.back().size();
    }
    VTR_ASSERT(held.size() == 4);
  }
};

} // namespace

TEST_CASE("uring receive: the contract's cases hold") { CHECK(passes_all({})); }

TEST_CASE("uring receive: the contract's cases hold with buffers of 256 bytes") {
  CHECK(passes_all({.buffer = 256}));
}

TEST_CASE("uring receive: the contract's cases hold when each buffer is fetched on arrival") {
  CHECK(passes_all({.spare = 0}));
}

TEST_CASE("uring receive: the contract's cases hold with four buffers for both streams") {
  CHECK(passes_all(few_buffers));
  CHECK(passes_all({.buffer = 1024, .buffer_bytes = 4096, .spare = 1}));
}

TEST_CASE("uring receive: the contract's cases hold with a receive for each arrival") {
  CHECK(passes_all({.buffer = 256, .flows = false}));
  CHECK(passes_all({.buffer = 1024, .buffer_bytes = 4096, .spare = 0, .flows = false}));
}

TEST_CASE("uring receive: read(lease) over it is a byte stream's") {
  for (const char* const name : io::testing::stream_case_names) {
    receive_fixture fixture;
    CHECK(passes(io::testing::run_stream_case(fixture, name), name));
  }
}

TEST_CASE("uring receive: a sender who is not read leaves nothing with us but what was asked") {
  receive_fixture in;
  auto ends = connected(in);
  sends(ends->first, 0, 30'000);
  passes_time(in, time::milliseconds(30));
  CHECK_EQ(in.held(), 0u); // nobody waits
  outcome got;
  begin(ends->second, got);
  CHECK(in.pump([&] { return got.over; }));
  passes_time(in, time::milliseconds(30));
  CHECK_EQ(in.held(), 2048u);
}

TEST_CASE("uring receive: the trial says no to a kernel that tells no end") {
  using uring::detail::flow_order;
  using uring::detail::tells_the_end;
  for (int i = 0; i < 20; ++i) {
    CHECK_EQ(tells_the_end(flow_order::while_it_waits), uring::detail::kernel_flows());
    // Linux 6.18 has this fault. Once a kernel repairs it, the case needs another one.
    CHECK(!tells_the_end(flow_order::there_before));
  }
  receive_fixture in;
  CHECK_EQ(in.buffers->flows(), uring::detail::kernel_flows());
}

TEST_CASE("uring receive: on a kernel that failed the trial each arrival has its submission") {
  receive_fixture in({.flows = false});
  auto ends = connected(in);
  const auto before = in.ring.stats().sqes;
  for (std::size_t at = 0; at < 500; at += 50) {
    outcome got;
    begin(ends->second, got);
    sends(ends->first, at, at + 50);
    REQUIRE(in.pump([&] { return got.over; }));
    CHECK(shows(ends->second, at, at + 50));
    ends->second.consume(50);
  }
  CHECK_EQ(in.ring.stats().sqes - before, 10u);
  sends(ends->first, 500, 550);
  passes_time(in, time::milliseconds(5));
  CHECK_EQ(waiting(ends->second), 50u); // nobody asked, so it stays with the kernel
}

TEST_CASE("uring receive: one submission brings many requests, and no system call more") {
  if (!uring::detail::kernel_flows())
    SKIP("this kernel has no receive for many arrivals that can be trusted");
  receive_fixture in;
  auto ends = connected(in);
  const auto before = in.ring.stats().sqes;
  for (std::size_t at = 0; at < 1000; at += 50) {
    outcome got;
    begin(ends->second, got);
    sends(ends->first, at, at + 50);
    REQUIRE(in.pump([&] { return got.over; }));
    CHECK(shows(ends->second, at, at + 50));
    CHECK_EQ(in.held(), 2048u); // it lies where it came
    ends->second.consume(50);
  }
  CHECK_EQ(in.ring.stats().sqes - before, 1u);
  passes_time(in, time::milliseconds(5));
  CHECK_EQ(in.held(), 0u);        // nobody waits, and the kernel has no buffer either
  sends(ends->first, 1000, 1050); // the flow's last, before anybody asked
  passes_time(in, time::milliseconds(5));
  CHECK_EQ(in.buffers->stats().out, 0u);
  CHECK(shows(ends->second, 1000, 1050));
}

TEST_CASE("uring receive: a sender in small pieces who is not read fills less than two buffers") {
  receive_fixture in;
  auto ends = connected(in);
  outcome got;
  begin(ends->second, got);
  sends(ends->first, 0, 10);
  REQUIRE(in.pump([&] { return got.over; }));
  const auto looked_at = ends->second.data();
  for (std::size_t at = 10; at < 12'000; at += 10) {
    sends(ends->first, at, at + 10);
    in.ring.poll();
  }
  passes_time(in, time::milliseconds(10));
  CHECK(cases::is_sent(looked_at, 0)); // which stays where it lay
  CHECK(in.buffers->stats().out == 1);
  CHECK(in.held() <= 2048 + 2 * 4096); // what it looks at, and the unasked in pages
  // Ten segments may be on their way until the kernel acknowledges them, 40 ms later.
  CHECK(in.pump([&] { return waiting(ends->second) > 12'000 - 2 * 2048; }, time::seconds(2)));
  CHECK(waiting(ends->second) <= 11'000); // some did come unasked
  begin(ends->second, got, 11'999);
  REQUIRE(in.pump([&] { return got.over; }));
  CHECK(shows(ends->second, 0, 12'000));
}

TEST_CASE("uring receive: an end and a reset that come unasked are the next wait's") {
  for (const bool resets : {false, true}) {
    receive_fixture in;
    auto ends = connected(in);
    outcome got;
    begin(ends->second, got);
    sends(ends->first, 0, 10);
    REQUIRE(in.pump([&] { return got.over; }));
    for (std::size_t at = 10; at < 40; at += 10) { // behind what it looks at
      sends(ends->first, at, at + 10);
      passes_time(in, time::milliseconds(2));
    }
    if (resets)
      ends->first.abort();
    else
      ends->first.close();
    passes_time(in, time::milliseconds(10));
    CHECK_EQ(ends->second.data().size(), 10u);
    begin(ends->second, got, 1000);
    REQUIRE(in.pump([&] { return got.over; }, time::milliseconds(400)));
    CHECK(resets ? got.failed == io::error::connection_reset : got.said == arrival::ended);
    if (!resets)
      CHECK(shows(ends->second, 0, 40)); // together
  }
}

TEST_CASE("uring receive: a request and its reset that were there before the wait are both told") {
  for (const std::uint32_t most : {64u * 1024, 2500u}) { // by a flow, and by two single receives
    receive_fixture in({.most_unread = most});
    auto ends = connected(in);
    sends(ends->first, 0, 100);
    ends->first.abort();
    ::usleep(10'000);
    outcome got;
    begin(ends->second, got);
    REQUIRE(in.pump([&] { return got.over; }));
    CHECK(shows(ends->second, 0, 100));
    ends->second.consume(100);
    begin(ends->second, got);
    REQUIRE(in.pump([&] { return got.over; }, time::milliseconds(400)));
    CHECK(got.failed == io::error::connection_reset);
  }
}

TEST_CASE("uring receive: a part of a message that came by a flow holds no buffer") {
  receive_fixture in;
  auto ends = connected(in);
  outcome got;
  begin(ends->second, got, 99); // the flow's first arrival is a part
  sends(ends->first, 0, 50);
  passes_time(in, time::milliseconds(10));
  CHECK(!got.over);
  CHECK_EQ(in.buffers->stats().out, 0u);
  sends(ends->first, 50, 100);
  REQUIRE(in.pump([&] { return got.over; }));
  ends->second.consume(100);
  begin(ends->second, got); // a flow is out when the wait for more begins
  sends(ends->first, 100, 150);
  REQUIRE(in.pump([&] { return got.over; }));
  CHECK_EQ(in.buffers->stats().out, 1u);
  begin(ends->second, got, 99);
  CHECK_EQ(in.buffers->stats().out, 0u);
  sends(ends->first, 150, 200);
  REQUIRE(in.pump([&] { return got.over; }));
  CHECK(shows(ends->second, 100, 200));
}

TEST_CASE("uring receive: a stream whose bound two buffers exceed receives only what was asked") {
  receive_fixture in({.most_unread = 2500});
  auto ends = connected(in);
  outcome got;
  begin(ends->second, got);
  sends(ends->first, 0, 10);
  REQUIRE(in.pump([&] { return got.over; }));
  sends(ends->first, 10, 1000);
  passes_time(in, time::milliseconds(10));
  CHECK_EQ(ends->second.data().size(), 10u);
  CHECK_EQ(waiting(ends->second), 990u);
}

TEST_CASE("uring receive: who finds no buffer waits without a spin, and has the next one") {
  none_left world;
  receive_fixture& in = world.in;
  auto ends = connected(in);
  sends(ends->first, 0, 100);
  outcome got;
  begin(ends->second, got);
  passes_time(in, time::milliseconds(50));
  const auto before = in.ring.stats();
  passes_time(in, time::milliseconds(200));
  CHECK(!got.over);
  CHECK(in.ring.stats().sqes - before.sqes <= 2);
  // It is woken, and doesn't wait for its second look.
  const auto back = receive_fixture::clock{}.now();
  world.held.pop_back();
  CHECK(in.pump([&] { return got.over; }, time::milliseconds(400)));
  CHECK(receive_fixture::clock{}.now() - back < time::milliseconds(400));
  CHECK(got.said == arrival::data);
  CHECK(ends->second.data().size() == 100 && cases::is_sent(ends->second.data(), 0));
}

TEST_CASE("uring receive: of three who find no buffer each has one as they come back") {
  none_left world;
  receive_fixture& in = world.in;
  std::vector<std::optional<both_ends>> all;
  outcome got[3];
  for (outcome& one : got) {
    all.push_back(connected(in));
    sends(all.back()->first, 0, 100);
    begin(all.back()->second, one);
  }
  passes_time(in, time::milliseconds(50));
  world.held.pop_back();
  for (std::size_t i = 0; i < 3; ++i) {
    CHECK(in.pump([&] { return got[i].over; }, time::milliseconds(400)));
    for (std::size_t later = i + 1; later < 3; ++later)
      CHECK(!got[later].over);
    all[i]->second.consume(100); // the buffer goes to the next
  }
}

TEST_CASE("uring receive: who has nothing to receive asks for no buffer") {
  none_left world;
  receive_fixture& in = world.in;
  std::vector<std::optional<both_ends>> idle;
  outcome none[3], got;
  for (outcome& one : none) { // before the one with data
    idle.push_back(connected(in));
    begin(idle.back()->second, one);
  }
  passes_time(in, time::milliseconds(50));
  const auto before = in.ring.stats().sqes;
  passes_time(in, time::milliseconds(1200));
  CHECK_EQ(in.ring.stats().sqes, before); // nor does it look again
  auto ends = connected(in);
  sends(ends->first, 0, 100);
  begin(ends->second, got);
  passes_time(in, time::milliseconds(50));
  CHECK(!got.over);
  world.held.pop_back();
  CHECK(in.pump([&] { return got.over; }, time::milliseconds(400)));
  CHECK(cases::is_sent(ends->second.data(), 0) && ends->second.data().size() == 100);
  for (const outcome& one : none)
    CHECK(!one.over);
  idle.clear(); // their waits end before the outcomes go
  CHECK(in.pump([&] { return none[0].over && none[1].over && none[2].over; }));
}

TEST_CASE("uring receive: an end and a reset are told while no buffer is left") {
  for (const bool reset : {false, true}) {
    for (const bool first : {false, true}) { // it came before the wait
      none_left world;
      receive_fixture& in = world.in;
      auto ends = connected(in);
      outcome got;
      if (!first)
        begin(ends->second, got);
      passes_time(in, time::milliseconds(20));
      if (reset)
        ends->first.abort();
      else
        ends->first.shutdown_write();
      passes_time(in, time::milliseconds(20));
      if (first)
        begin(ends->second, got);
      CHECK(in.pump([&] { return got.over; }, time::milliseconds(400)));
      CHECK(reset ? got.failed == io::error::connection_reset : got.said == arrival::ended);
      CHECK_EQ(world.held.size(), 4u);
    }
  }
}

TEST_CASE("uring receive: a newcomer takes no buffer from one who stands in the line") {
  none_left world;
  receive_fixture& in = world.in;
  auto first = connected(in), late = connected(in);
  outcome one, two;
  sends(first->first, 0, 100);
  sends(late->first, 0, 100);
  begin(first->second, one);
  passes_time(in, time::milliseconds(50));
  world.held.pop_back();
  begin(late->second, two);
  CHECK(in.pump([&] { return one.over || two.over; }, time::milliseconds(400)));
  passes_time(in, time::milliseconds(20));
  CHECK(one.over && !two.over);
  first->second.consume(100);
  CHECK(in.pump([&] { return two.over; }, time::milliseconds(400)));
}

TEST_CASE(
    "uring receive: a buffer that goes back to the pool by another way is found in a second") {
  none_left world;
  receive_fixture& in = world.in;
  world.held.pop_back();
  lease other = in.buffers->source().try_acquire(); // somebody's who writes
  REQUIRE(!other.empty());
  std::vector<std::optional<both_ends>> all;
  outcome got[2];
  for (outcome& one : got) {
    all.push_back(connected(in));
    sends(all.back()->first, 0, 100);
    begin(all.back()->second, one);
    passes_time(in, time::milliseconds(50));
    other.reset(); // once the first stands in the line; the second comes later
  }
  CHECK(in.pump([&] { return got[0].over; }, time::milliseconds(1500)));
  CHECK(!got[1].over);
  all.clear(); // the second's wait ends before its outcome goes
  CHECK(in.pump([&] { return got[1].over; }));
}

TEST_CASE("uring receive: who takes a buffer sees that the pool has one for the line too") {
  none_left world;
  receive_fixture& in = world.in;
  world.held.pop_back();
  world.held.pop_back();
  lease one = in.receives.try_acquire(), two = in.receives.try_acquire();
  REQUIRE(!one.empty() && !two.empty());
  auto waiting = connected(in), other = connected(in);
  outcome first, late;
  sends(waiting->first, 0, 100);
  begin(waiting->second, first);
  passes_time(in, time::milliseconds(50));
  one.reset(); // into the kernel's ring, as a tcp_exchange_stream on the same ring has it
  CHECK(in.buffers->refill(in.buffers->stats().published));
  two.reset();
  sends(other->first, 0, 100);
  begin(other->second, late);
  CHECK(in.pump([&] { return first.over && late.over; }, time::milliseconds(400)));
}

TEST_CASE("uring receive: who stands in the line finds a buffer in the kernel's ring in a second") {
  none_left world;
  receive_fixture& in = world.in;
  world.held.pop_back();
  lease one = in.receives.try_acquire();
  REQUIRE(!one.empty());
  auto ends = connected(in);
  outcome got;
  sends(ends->first, 0, 100);
  begin(ends->second, got);
  passes_time(in, time::milliseconds(50));
  one.reset();
  CHECK(in.buffers->refill(in.buffers->stats().published));
  CHECK(in.pump([&] { return got.over; }, time::milliseconds(1500)));
}

TEST_CASE("uring receive: a reader who always leaves a rest receives an upload in large pieces") {
  constexpr std::size_t total = 10'000'000;
  receive_fixture in({.buffer = 16384, .most_unread = 1024 * 1024, .socket_buffers = 0});
  auto ends = connected(in);
  std::vector<std::byte> all(total);
  for (std::size_t at = 0; at < total; ++at)
    all[at] = cases::sent_byte(at);
  const auto before = in.ring.stats().sqes;
  std::size_t sent = 0, at = 0;
  std::uint32_t waits = 0;
  bool right = true;
  while (right && at + 10 < total) {
    while (sent < total) {
      const auto n = ::send(ends->first.fd(), all.data() + sent, total - sent, MSG_DONTWAIT);
      if (n <= 0)
        break;
      sent += static_cast<std::size_t>(n);
    }
    outcome got;
    begin(ends->second, got, ends->second.data().size());
    right = in.pump([&] { return got.over; }) && cases::is_sent(ends->second.data(), at);
    ++waits;
    const std::size_t used = ends->second.data().size() - 10;
    ends->second.consume(used);
    at += used;
  }
  CHECK(right);
  const auto receives = in.ring.stats().sqes - before;
  std::printf("10 MB: %llu receives, %u waits\n", static_cast<unsigned long long>(receives), waits);
  CHECK(receives < 400);
  // The room that the upload had goes back once little comes, with a rest still there.
  for (int i = 0; i < 3; ++i) {
    outcome got;
    begin(ends->second, got, ends->second.data().size());
    sends(ends->first, total, total + 10);
    CHECK(in.pump([&] { return got.over; }));
  }
  CHECK(ends->second.data().size() != 0 && in.held() <= 16384);
}

TEST_CASE("uring receive: one who leaves the line hands the buffer that came for it on") {
  for (const bool closes : {false, true}) {
    none_left world;
    receive_fixture& in = world.in;
    auto first = connected(in), second = connected(in);
    sends(first->first, 0, 100);
    sends(second->first, 0, 100);
    outcome one, two;
    io::cancel_source stop;
    begin(first->second, one, 0, stop.token());
    begin(second->second, two);
    passes_time(in, time::milliseconds(50));
    world.held.pop_back(); // for the first, who then leaves before it hears
    if (closes)
      first->second.close();
    else
      stop.request_cancel();
    CHECK(in.pump([&] { return one.over && two.over; }, time::milliseconds(400)));
    if (closes)
      CHECK(one.failed == io::error::closed);
    else
      CHECK(one.said == arrival::canceled);
    CHECK(two.said == arrival::data);
  }
}

TEST_CASE("uring receive: a wait in the line ends with its stream or its token at once") {
  for (const bool closes : {false, true}) {
    none_left world;
    receive_fixture& in = world.in;
    auto ends = connected(in);
    sends(ends->first, 0, 100);
    outcome got;
    io::cancel_source stop;
    begin(ends->second, got, 0, stop.token());
    passes_time(in, time::milliseconds(50));
    if (closes)
      ends->second.close();
    else
      stop.request_cancel();
    CHECK(!got.over); // from the ring, not from inside the call
    CHECK(in.pump([&] { return got.over; }, time::milliseconds(400)));
    CHECK(closes ? got.failed == io::error::closed : got.said == arrival::canceled);
    world.held.clear();
    if (!closes) { // nothing was lost
      begin(ends->second, got);
      CHECK(in.pump([&] { return got.over; }, time::milliseconds(400)));
      CHECK(cases::is_sent(ends->second.data(), 0) && ends->second.data().size() == 100);
    }
  }
}

TEST_CASE("uring receive: four who each hold a part and want more don't wait for each other") {
  options few = few_buffers;
  few.spare = 4;     // each picks one in the same submission
  few.flows = false; // else their parts come by one receive each, and need no more
  receive_fixture in(few);
  std::vector<std::optional<both_ends>> all; // as many as there are buffers
  outcome got[4];
  for (int i = 0; i < 4; ++i) {
    all.push_back(connected(in));
    sends(all.back()->first, 0, 3000); // more than a buffer, so each goes on at once
  }
  passes_time(in, time::milliseconds(5));
  for (int i = 0; i < 4; ++i)
    begin(all[i]->second, got[i], 7999);
  passes_time(in, time::milliseconds(20));
  CHECK_EQ(in.buffers->stats().out, 0u);
  for (const auto& ends : all)
    CHECK(shows(ends->second, 0, 3000));
  for (std::size_t at = 3000; at < 8000; at += 500) {
    for (auto& ends : all)
      sends(ends->first, at, at + 500);
    passes_time(in, time::milliseconds(2));
  }
  CHECK(in.pump([&] { return got[0].over && got[1].over && got[2].over && got[3].over; },
                time::milliseconds(800)));
  for (auto& ends : all) {
    CHECK_EQ(ends->second.data().size(), 8000u);
    CHECK(cases::is_sent(ends->second.data(), 0));
  }
}

TEST_CASE("uring receive: closed when the kernel has written and nobody has heard") {
  for (const bool behind : {false, true}) {
    receive_fixture in;
    auto ends = connected(in), before = connected(in);
    outcome got;
    if (behind) { // it writes behind a joined block, not into a buffer that it picks
      sends(ends->first, 0, 3000);
      begin(ends->second, got, 2999);
      CHECK(in.pump([&] { return got.over; }));
    }
    start_detached(waits_and(before->second, [&] {
      before->second.consume(100);
      ends->second.close();
    }));
    begin(ends->second, got, behind ? 3000 : 0);
    in.ring.flush();
    const auto taken = in.buffers->stats().taken;
    sends(before->first, 0, 100);
    sends(ends->first, 0, 100);
    CHECK(in.pump([&] { return got.over; }, time::milliseconds(400)));
    CHECK_EQ(in.buffers->stats().taken - taken, behind ? 1u : 2u); // both had been written
    CHECK(got.failed == io::error::closed);
    CHECK(ends->second.data().empty());
    CHECK_EQ(in.held(), 0u);
  }
}

TEST_CASE("uring receive: a token that fires after its wait was over does nothing") {
  receive_fixture in({.flows = false}); // else a receive is still there to be canceled
  auto ends = connected(in);
  io::cancel_source stop;
  auto past = ends->second.wait(0, stop.token());
  CHECK(!past.await_ready());
  past.await_suspend(std::noop_coroutine());
  sends(ends->first, 0, 100);
  CHECK(in.pump([&] { return !ends->second.data().empty(); }));
  stop.request_cancel(); // the finished wait still lives, as in a longer expression
  CHECK(past.await_resume() == arrival::data);
}

TEST_CASE("uring receive: a wait behind a block that was destroyed leaves no block to the next") {
  receive_fixture in;
  auto ends = connected(in);
  outcome got;
  sends(ends->first, 0, 3000);
  begin(ends->second, got, 2999);
  CHECK(in.pump([&] { return got.over; }));
  {
    auto gone = ends->second.wait(3000);
    CHECK(!gone.await_ready());
    gone.await_suspend(std::noop_coroutine());
  }
  ends->second.consume(3000);
  begin(ends->second, got);
  passes_time(in, time::milliseconds(20));
  CHECK(!got.over);
  CHECK_EQ(in.held(), 0u);
  sends(ends->first, 3000, 3100);
  CHECK(in.pump([&] { return got.over; }, time::milliseconds(400)));
  CHECK(cases::is_sent(ends->second.data(), 3000) && ends->second.data().size() == 100);
}

TEST_CASE("uring receive: a stream that is destroyed while it waits ends the wait with closed") {
  receive_fixture in;
  auto ends = connected(in);
  outcome got;
  begin(ends->second, got);
  in.ring.flush();
  ends.reset();
  CHECK(in.pump([&] { return got.over; }, time::milliseconds(400)));
  CHECK(got.failed == io::error::closed);
}

TEST_CASE("uring receive: the buffer ring may go before the last operation of a closed stream") {
  for (const bool chosen : {false, true}) {
    receive_fixture in;
    auto ends = connected(in), before = connected(in);
    outcome got;
    const auto all_go = [&] {
      before->second.consume(before->second.data().size());
      before->second.close();
      ends.reset();
      in.buffers.reset();
    };
    if (chosen)
      start_detached(waits_and(before->second, all_go));
    begin(ends->second, got);
    in.ring.flush();
    if (chosen) {
      sends(before->first, 0, 100);
      sends(ends->first, 0, 100);
      before->first.close();
    } else {
      before->first.close();
      all_go();
    }
    CHECK(in.pump([&] { return !in.buffers.has_value(); }));
    CHECK_EQ(in.receives.in_use(), 0u);
    CHECK(in.pump([&] { return got.over; }, time::milliseconds(400)));
    CHECK(got.failed == io::error::closed);
    CHECK(in.pump([&] { return in.ring.table().in_use() == 0; }));
  }
}

TEST_CASE("uring receive: the buffer ring may go before a closed stream has left the line") {
  none_left world;
  receive_fixture& in = world.in;
  std::vector<std::optional<both_ends>> all;
  outcome got[6]; // more than there are buffers, each of which wakes one
  for (outcome& one : got) {
    all.push_back(connected(in));
    sends(all.back()->first, 0, 100);
    begin(all.back()->second, one);
  }
  passes_time(in, time::milliseconds(50));
  all.clear();
  world.holder.reset();
  world.held.clear();
  in.buffers.reset();
  for (const outcome& one : got) {
    CHECK(in.pump([&] { return one.over; }, time::milliseconds(400)));
    CHECK(one.failed == io::error::closed);
  }
}

TEST_CASE("uring receive: the buffer ring may not go before an open stream") {
  CHECK(testing::panics_saying("before a tcp_receive_stream over it was closed", [] {
    receive_fixture in;
    auto ends = connected(in);
    in.buffers.reset();
  }));
}

TEST_CASE("uring receive: a second wait beside the first panics") {
  CHECK(testing::panics_saying("a wait began while another is out", [] {
    receive_fixture in;
    auto ends = connected(in);
    outcome one, two;
    begin(ends->second, one);
    begin(ends->second, two);
  }));
}

TEST_CASE("uring receive: consuming more than is there panics") {
  CHECK(testing::panics_saying("count <= first().size()", [] {
    receive_fixture in;
    (void)in.run(cases::consumes_too_much(in));
  }));
}

TEST_CASE("uring receive: what comes for a wait that was destroyed is the next one's") {
  receive_fixture in;
  auto ends = connected(in);
  for (const bool joined : {false, true}) {
    const std::size_t from = joined ? 3000 : 0;
    if (joined) { // a block lies there, so the next receive goes behind it
      outcome got;
      sends(ends->first, 0, 3000);
      begin(ends->second, got, 2999);
      CHECK(in.pump([&] { return got.over; }));
    }
    {
      auto gone = ends->second.wait(from);
      CHECK(!gone.await_ready());
      gone.await_suspend(std::noop_coroutine());
      in.ring.flush();
      sends(ends->first, from, from + 100);
      ::usleep(20'000);
    }
    ends->second.consume(from);
    outcome got;
    begin(ends->second, got);
    CHECK(in.pump([&] { return got.over; }, time::milliseconds(400)));
    CHECK_EQ(ends->second.data().size(), 100u);
    CHECK(cases::is_sent(ends->second.data(), from));
    ends->second.consume(100);
    if (joined)
      CHECK_EQ(in.held(), 0u);
  }
}

TEST_CASE("uring receive: what cannot receive is refused, and keeps its socket") {
  receive_fixture in;
  auto pool_ring = uring::receive_buffers(in.ring, in.sends, {.group = 7, .headroom = 40});
  std::optional<std::pair<uring::tcp_stream, uring::tcp_stream>> plain;
  CHECK(in.run([](receive_fixture& f, auto& out) -> task<void> {
    out.emplace(co_await f.sockets());
  }(in, plain)));
  const auto refuses = [&](uring::receive_buffers& buffers, std::uint32_t most) {
    try {
      const tcp_receive_stream made(std::move(plain->first), buffers, most);
    } catch (const invalid_argument&) {
      return plain->first.fd() >= 0;
    }
    return false;
  };
  CHECK(refuses(pool_ring, 1000)); // no room for a piece's head
  CHECK(refuses(*in.buffers, 0));
  CHECK(refuses(*in.buffers, io::received_pieces::largest + 1));
  plain->first.close();
  bool closed = false;
  try {
    const tcp_receive_stream made(std::move(plain->first), *in.buffers);
  } catch (const state_conflict& failure) {
    closed = failure.is(io::error::closed);
  }
  CHECK(closed);
}

namespace {

task<void> accepts_v6(uring::tcp6_listener& listener, uring::tcp6_stream& out) {
  auto stream = co_await listener.accept();
  VTR_ASSERT(stream.has_value());
  out = std::move(*stream);
}
task<void> over_ipv6(receive_fixture& in, bool& right) {
  auto listener = uring::tcp6_listener::listen(in.ring, {io::ipv6_address::loopback(), 0});
  uring::tcp6_stream accepted;
  std::optional<uring::tcp6_stream> asked;
  co_await when_all(accepts_v6(listener, accepted),
                    [](receive_fixture& f, io::ipv6_endpoint to, auto& out) -> task<void> {
                      auto stream = co_await uring::connect(f.ring, to);
                      VTR_ASSERT(stream.has_value());
                      out.emplace(std::move(*stream));
                    }(in, listener.local_endpoint(), asked));
  uring::tcp6_receive_stream reads(std::move(accepted), *in.buffers);
  lease hello = in.buffer();
  (void)hello.append("hello");
  (void)co_await asked->write(std::move(hello));
  const arrival said = co_await reads.wait(4);
  right = said == arrival::data && reads.data().size() == 5 &&
          reads.peer_endpoint() == asked->local_endpoint();
}

} // namespace

TEST_CASE("uring receive: an IPv6 socket receives the same way, and knows its peer") {
  receive_fixture in;
  bool right = false;
  CHECK(in.run(over_ipv6(in, right)));
  CHECK(right);
}

namespace {

// A reader that does at random what the contract permits, and checks each byte.
task<void> reads_at_random(receive_fixture& in, stream& from, std::size_t total, std::uint64_t seed,
                           bool& right) {
  std::mt19937_64 dice(seed);
  std::vector<std::pair<lease, std::size_t>> taken;
  std::size_t at = 0;
  while (at < total && right) {
    const std::size_t here = from.data().size();
    const std::size_t beyond =
        std::min<std::size_t>(total - at - 1, dice() % 3 == 0 ? here + dice() % 6000 : here);
    io::cancel_source stop;
    outcome got;
    begin(from, got, beyond, stop.token());
    if (dice() % 3 == 0) {
      co_await in.pause(time::microseconds(static_cast<std::int64_t>(dice() % 300)));
      stop.request_cancel();
    }
    while (!got.over)
      co_await in.pause(time::microseconds(50));
    right = got.said == arrival::data ? from.data().size() > beyond
                                      : got.said == arrival::canceled && stop.token().requested();
    right = right && cases::is_sent(from.data(), at);
    const std::size_t n = from.data().empty() ? 0 : dice() % (from.data().size() + 1);
    if (n != 0 && dice() % 4 == 0)
      taken.emplace_back(from.take(n), at);
    else
      from.consume(n);
    at += n;
    if (taken.size() > 1 || dice() % 2 == 0) {
      for (const auto& [bytes, place] : taken)
        right = right && cases::is_sent(bytes.bytes(), place);
      taken.clear();
    }
  }
  if (!right)
    co_return;
  outcome last; // the end that sends_and_ends makes
  begin(from, last);
  while (!last.over)
    co_await in.pause(time::microseconds(50));
  right = seed % 2 == 0 ? last.failed == io::error::connection_reset
                        : last.failed == io::error{} && last.said == arrival::ended;
}
// An even seed's stream ends with a reset, as soon as the other system has all bytes.
task<void> sends_and_ends(receive_fixture& in, stream& peer, std::size_t total,
                          std::uint64_t seed) {
  co_await cases::sends(in, peer, 0, total);
  for (int left = 1; left != 0;) {
    VTR_ASSERT(::ioctl(peer.fd(), TIOCOUTQ, &left) == 0);
    if (left != 0)
      co_await in.pause(time::microseconds(50));
  }
  if (seed % 2 == 0)
    peer.abort();
  else
    peer.close();
}
task<void> sends_and_reads(receive_fixture& in, both_ends& ends, std::size_t total,
                           std::uint64_t seed, bool& right) {
  co_await when_all(sends_and_ends(in, ends.first, total, seed),
                    reads_at_random(in, ends.second, total, seed, right));
}

} // namespace

TEST_CASE("uring receive: readers at random share few buffers, and each has all of its bytes") {
  for (std::uint64_t seed = 1; seed <= 20; ++seed) {
    // Four buffers, of which each of three readers keeps one at most in a lease while it waits.
    // With one in the kernel's ring a receive brings many arrivals, also unasked.
    receive_fixture in({.buffer = 1024,
                        .buffer_bytes = 4096,
                        .spare = static_cast<std::uint32_t>(seed % 2),
                        .flows = seed % 3 != 0});
    std::vector<std::optional<both_ends>> all;
    bool right[3] = {true, true, true};
    constexpr std::size_t total = 60'000;
    for (int i = 0; i < 3; ++i)
      all.push_back(connected(in));
    const auto one = [&](std::size_t i) -> task<void> {
      return sends_and_reads(in, *all[i], total, seed * 10 + i, right[i]);
    };
    const bool ended = in.run([](auto a, auto b, auto c) -> task<void> {
      co_await when_all(std::move(a), std::move(b), std::move(c));
    }(one(0), one(1), one(2)));
    if (!ended || !right[0] || !right[1] || !right[2])
      std::printf("seed %llu: ended %d\n", static_cast<unsigned long long>(seed), ended);
    REQUIRE(ended && right[0] && right[1] && right[2]);
    CHECK_EQ(in.buffers->stats().out, 0u);
  }
}
