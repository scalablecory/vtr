// tcp_receive_stream (vtr/iocp/receive.hpp) over loopback TCP: the receive contract's cases, the
// old read over it by the stream contract's, and what only Windows' operation in flight and a pool
// with a limit show: no buffer left, and every end that finds a wait there.
#include "receive_fixture.hpp"

#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/testing/panics.hpp>

#include <random>

using namespace vtr;
using namespace vtr::iocp::testing;
using io::arrival;
using io::ipv4_endpoint;
using io::ipv6_endpoint;
namespace cases = io::testing::receive_cases;
using fixture = receive_fixture<ipv4_endpoint>;
using stream = fixture::stream_type;
using both_ends = std::pair<stream, stream>;

namespace {

bool passes(const io::testing::report& said, const char* name) {
  if (!said.ok())
    std::printf("%s: %s (line %d) %s\n", name, said.expr, said.line, said.what);
  return said.ok();
}

// Every case over a fixture of its own; no operation is left.
template <class Fixture = fixture>
bool passes_all(receive_options with) {
  bool all = true;
  for (const char* const name : io::testing::receive_case_names) {
    std::printf("%s\n", name); // a case that stalls ends in a panic of its fixture
    std::fflush(stdout);
    Fixture in(with);
    all &= passes(io::testing::run_receive_case(in, name), name);
    all &= in.pump([&] { return in.events.table().in_use() == 0; }, time::seconds(1));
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
bool is_over(fixture& in, const outcome& got, time::duration limit = time::milliseconds(400)) {
  return in.pump([&] { return got.over; }, limit);
}

// Two connected streams from a fixture, outside any coroutine.
task<void> connects(fixture& in, std::optional<both_ends>& out) {
  out.emplace(co_await in.connect());
}
std::optional<both_ends> connected(fixture& in) {
  std::optional<both_ends> out;
  VTR_ASSERT(in.run(connects(in, out)));
  return out;
}
// The pattern's bytes [from, to), straight into the peer's socket.
void sends(stream& peer, std::size_t from, std::size_t to) {
  std::vector<std::byte> bytes;
  for (std::size_t at = from; at < to; ++at)
    bytes.push_back(cases::sent_byte(at));
  VTR_ASSERT(send_now(peer.socket(), bytes) == bytes.size());
}
// Time passes, and nobody asks the port.
void sleeps(time::duration how_long) {
  const auto until = iocp::monotonic_clock{}.now() + how_long;
  while (iocp::monotonic_clock{}.now() < until) {
  }
}

// A pool of four buffers, all lent to `holder`'s reader.
constexpr receive_options few_buffers{.buffer = 1024, .buffer_bytes = 4096};
constexpr std::size_t fills_all = 4 * (1024 - io::received_pieces::head_size);
struct none_left {
  fixture in{few_buffers};
  std::optional<both_ends> holder = connected(in);
  std::vector<lease> held;
  none_left() {
    sends(holder->first, 0, fills_all);
    for (std::size_t at = 0; at < fills_all;) {
      outcome got;
      begin(holder->second, got);
      VTR_ASSERT(is_over(in, got));
      held.push_back(holder->second.take(holder->second.data().size()));
      at += held.back().size();
    }
    VTR_ASSERT(held.size() == 4);
  }
};
// Gives one of them back when `on` tells of its end, inside the port's pass.
task<void> gives_back(stream& on, std::vector<lease>& held) {
  (void)co_await on.wait();
  held.pop_back();
}

} // namespace

TEST_CASE("iocp receive: the contract's cases hold over IPv4") { CHECK(passes_all({})); }
TEST_CASE("iocp receive: the contract's cases hold over IPv6") {
  CHECK(passes_all<receive_fixture<ipv6_endpoint>>({}));
}
TEST_CASE("iocp receive: the contract's cases hold with buffers of 256 bytes") {
  CHECK(passes_all({.buffer = 256}));
}
TEST_CASE("iocp receive: the contract's cases hold with four buffers for both streams") {
  CHECK(passes_all(few_buffers));
}

TEST_CASE("iocp receive: read(lease) over it is a byte stream's") {
  for (const char* const name : io::testing::stream_case_names) {
    fixture in;
    CHECK(passes(io::testing::run_stream_case(in, name), name));
  }
}

TEST_CASE("iocp receive: who waits has no buffer, and a small request costs two calls") {
  fixture in;
  auto ends = connected(in);
  outcome got;
  begin(ends->second, got);
  in.passes(time::milliseconds(20));
  CHECK_EQ(in.receives.in_use(), 0u);
  const auto before = in.events.stats();
  sends(ends->first, 0, 100);
  CHECK(is_over(in, got));
  CHECK_EQ(in.events.stats().packets - before.packets, 1u);
  CHECK_EQ(in.events.stats().immediate, before.immediate); // and no look for more
  CHECK_EQ(in.held(), 2048u);
}

TEST_CASE("iocp receive: a sender who is not read leaves nothing with us but what was asked") {
  fixture in;
  auto ends = connected(in);
  sends(ends->first, 0, 30'000);
  in.passes(time::milliseconds(30));
  CHECK_EQ(in.held(), 0u); // nobody waits
  outcome got;
  begin(ends->second, got);
  CHECK(is_over(in, got));
  in.passes(time::milliseconds(30));
  CHECK_EQ(in.held(), 2048u);
}

TEST_CASE("iocp receive: a part of a message holds no buffer, and its rest is received behind it") {
  fixture in;
  auto ends = connected(in);
  outcome got;
  begin(ends->second, got, 299);
  for (std::size_t at = 0; at < 300; at += 100) {
    sends(ends->first, at, at + 100);
    in.passes(time::milliseconds(5));
    CHECK_EQ(in.receives.in_use(), 0u);
  }
  CHECK(is_over(in, got));
  CHECK(ends->second.data().size() == 300 && cases::is_sent(ends->second.data(), 0));
  CHECK_EQ(in.held(), 4096u); // a page
}

TEST_CASE("iocp receive: who finds no buffer waits without a spin, and has the next one") {
  none_left world;
  fixture& in = world.in;
  auto ends = connected(in);
  sends(ends->first, 0, 100);
  outcome got;
  begin(ends->second, got);
  in.passes(time::milliseconds(50));
  CHECK(in.buffers->has_line());
  const auto before = in.events.stats();
  in.events.wait(iocp::monotonic_clock{}.now() + time::milliseconds(200)); // one sleep, no turn
  CHECK(in.events.stats().dequeues - before.dequeues <= 2);
  CHECK_EQ(in.events.stats().immediate, before.immediate);
  CHECK(!got.over);
  world.held.pop_back();
  in.events.wait(iocp::monotonic_clock{}.now() + time::seconds(5)); // it doesn't sleep now
  CHECK(got.over && got.said == arrival::data);
  CHECK(ends->second.data().size() == 100 && cases::is_sent(ends->second.data(), 0));
  CHECK(!in.buffers->has_line());
}

TEST_CASE("iocp receive: of three who find no buffer each has one as they come back") {
  none_left world;
  fixture& in = world.in;
  std::vector<std::optional<both_ends>> all;
  outcome got[3];
  for (outcome& one : got) {
    all.push_back(connected(in));
    sends(all.back()->first, 0, 100);
    begin(all.back()->second, one);
    in.passes(time::milliseconds(20));
  }
  world.held.pop_back();
  for (std::size_t i = 0; i < 3; ++i) {
    CHECK(is_over(in, got[i]));
    for (std::size_t later = i + 1; later < 3; ++later)
      CHECK(!got[later].over);
    all[i]->second.consume(100); // the buffer goes to the next
  }
}

TEST_CASE("iocp receive: who has nothing to receive asks for no buffer") {
  none_left world;
  fixture& in = world.in;
  auto idle = connected(in), ends = connected(in);
  outcome none, got;
  begin(idle->second, none); // before the one with data
  in.passes(time::milliseconds(20));
  sends(ends->first, 0, 100);
  begin(ends->second, got);
  in.passes(time::milliseconds(20));
  CHECK(!got.over);
  world.held.pop_back();
  CHECK(is_over(in, got));
  CHECK(!none.over);
  idle.reset(); // its wait ends before the outcome goes
  CHECK(is_over(in, none));
}

TEST_CASE("iocp receive: an end and a reset are told while no buffer is left") {
  for (const bool reset : {false, true}) {
    for (const bool first : {false, true}) { // it came before the wait
      none_left world;
      fixture& in = world.in;
      auto ends = connected(in);
      outcome got;
      if (!first)
        begin(ends->second, got);
      in.passes(time::milliseconds(20));
      if (reset)
        ends->first.abort();
      else
        ends->first.shutdown_write();
      in.passes(time::milliseconds(20));
      if (first)
        begin(ends->second, got);
      CHECK(is_over(in, got));
      CHECK(reset ? got.failed == io::error::connection_reset : got.said == arrival::ended);
      CHECK_EQ(world.held.size(), 4u);
    }
  }
}

TEST_CASE("iocp receive: a newcomer takes no buffer from one who stands in the line") {
  none_left world;
  fixture& in = world.in;
  auto first = connected(in), late = connected(in);
  outcome one, two;
  sends(first->first, 0, 100);
  sends(late->first, 0, 100);
  begin(late->second, two);
  in.events.poll(); // its bytes are there: it looks at the pool in the next pass
  begin(first->second, one);
  in.passes(time::milliseconds(30));
  CHECK(!one.over && !two.over);
  world.held.pop_back();
  CHECK(in.pump([&] { return one.over || two.over; }, time::milliseconds(400)));
  in.passes(time::milliseconds(20));
  CHECK(two.over && !one.over);
  late->second.consume(100);
  CHECK(is_over(in, one));
}

TEST_CASE("iocp receive: a newcomer leaves the buffer that came back in its own pass to the line") {
  none_left world;
  fixture& in = world.in;
  auto first = connected(in), late = connected(in), giver = connected(in);
  outcome one, two;
  sends(first->first, 0, 100);
  begin(first->second, one);
  in.passes(time::milliseconds(20)); // it stands in the line
  start_detached(gives_back(giver->second, world.held));
  begin(late->second, two);
  in.passes(time::milliseconds(5));
  giver->first.close();
  sleeps(time::milliseconds(20));
  sends(late->first, 0, 100);
  sleeps(time::milliseconds(20)); // the port has both, the end first
  CHECK(in.pump([&] { return one.over || two.over; }, time::milliseconds(400)));
  in.passes(time::milliseconds(20));
  CHECK_EQ(world.held.size(), 3u);
  CHECK(one.over && !two.over);
  first->second.consume(100);
  CHECK(is_over(in, two));
}

TEST_CASE("iocp receive: one who leaves the line hands the buffer that came for it on") {
  for (const bool closes : {false, true}) {
    none_left world;
    fixture& in = world.in;
    auto first = connected(in), second = connected(in);
    sends(first->first, 0, 100);
    sends(second->first, 0, 100);
    outcome one, two;
    io::cancel_source stop;
    begin(first->second, one, 0, stop.token());
    in.passes(time::milliseconds(20));
    begin(second->second, two);
    in.passes(time::milliseconds(20));
    world.held.pop_back(); // for the first, who leaves in that moment
    if (closes)
      first->second.close();
    else
      stop.request_cancel();
    CHECK(!one.over); // from the port, not from inside the call
    CHECK(in.pump([&] { return one.over && two.over; }, time::milliseconds(400)));
    CHECK(closes ? one.failed == io::error::closed : one.said == arrival::canceled);
    CHECK(two.said == arrival::data);
  }
}

TEST_CASE("iocp receive: a wait in the line that was destroyed leaves its place") {
  none_left world;
  fixture& in = world.in;
  auto ends = connected(in);
  sends(ends->first, 0, 100);
  {
    auto gone = ends->second.wait();
    CHECK(!gone.await_ready());
    gone.await_suspend(std::noop_coroutine());
    CHECK(in.pump([&] { return in.buffers->has_line(); }, time::milliseconds(400)));
  }
  CHECK(!in.buffers->has_line());
  outcome got;
  begin(ends->second, got); // takes the operation over that is ending
  in.passes(time::milliseconds(20));
  CHECK(!got.over && in.buffers->has_line());
  world.held.pop_back();
  CHECK(is_over(in, got));
  CHECK(cases::is_sent(ends->second.data(), 0) && ends->second.data().size() == 100);
}

TEST_CASE("iocp receive: four who each hold a part and want more don't wait for each other") {
  fixture in(few_buffers);
  std::vector<std::optional<both_ends>> all; // as many as there are buffers
  outcome got[4];
  for (outcome& one : got) {
    all.push_back(connected(in));
    begin(all.back()->second, one, 7999);
    sends(all.back()->first, 0, 500);
    in.passes(time::milliseconds(5));
  }
  CHECK_EQ(in.receives.in_use(), 0u);
  for (std::size_t at = 500; at < 8000; at += 500) {
    for (auto& ends : all)
      sends(ends->first, at, at + 500);
    in.passes(time::milliseconds(2));
  }
  for (std::size_t i = 0; i < 4; ++i) {
    CHECK(is_over(in, got[i]));
    CHECK_EQ(all[i]->second.data().size(), 8000u);
    CHECK(cases::is_sent(all[i]->second.data(), 0));
  }
  CHECK_EQ(in.receives.in_use(), 0u); // blocks of pages have them
}

TEST_CASE("iocp receive: a reader who always leaves a rest receives an upload in large pieces") {
  constexpr std::size_t total = 10'000'000;
  fixture in({.buffer = 16384, .most_unread = 1024 * 1024, .socket_buffers = 0});
  auto ends = connected(in);
  std::vector<std::byte> all(total);
  for (std::size_t at = 0; at < total; ++at)
    all[at] = cases::sent_byte(at);
  const auto operations = [&] { return in.events.stats().immediate + in.events.stats().packets; };
  const auto before = operations();
  std::size_t sent = 0, at = 0;
  bool right = true;
  while (right && at + 10 < total) {
    while (sent < total) {
      const std::size_t n =
          send_now(ends->first.socket(), std::span<const std::byte>(all).subspan(
                                             sent, std::min<std::size_t>(total - sent, 65536)));
      if (n == 0)
        break;
      sent += n;
    }
    outcome got;
    begin(ends->second, got, ends->second.data().size());
    right = is_over(in, got, time::seconds(5)) && cases::is_sent(ends->second.data(), at);
    const std::size_t used = ends->second.data().size() - 10;
    ends->second.consume(used);
    at += used;
  }
  CHECK(right);
  std::printf("10 MB: %llu receives\n", static_cast<unsigned long long>(operations() - before));
  CHECK(operations() - before < 600);
  // The room that the upload had goes back once little comes, with a rest still there.
  for (int i = 0; i < 3; ++i) {
    outcome got;
    begin(ends->second, got, ends->second.data().size());
    sends(ends->first, total, total + 10);
    CHECK(is_over(in, got));
  }
  CHECK(ends->second.data().size() != 0 && in.held() <= 16384);
}

TEST_CASE("iocp receive: every end finds a wait that Windows has, and no buffer with it") {
  for (const int end : {0, 1, 2, 3}) {
    fixture in;
    auto ends = connected(in);
    outcome got;
    io::cancel_source stop;
    begin(ends->second, got, 0, stop.token());
    if (end == 0)
      stop.request_cancel();
    else if (end == 1)
      ends->second.close();
    else if (end == 2)
      ends->second.abort();
    else
      ends.reset();
    CHECK(!got.over); // from the port, not from inside the call
    CHECK_EQ(in.receives.in_use(), 0u);
    CHECK(is_over(in, got));
    CHECK(end == 0 ? got.said == arrival::canceled : got.failed == io::error::closed);
    CHECK_EQ(in.events.table().in_use(), 0u);
    if (end == 0) { // the stream goes on
      sends(ends->first, 0, 100);
      begin(ends->second, got);
      CHECK(is_over(in, got));
      CHECK(ends->second.data().size() == 100);
    }
  }
}

TEST_CASE("iocp receive: closed when Windows has told and nobody has heard") {
  fixture in;
  auto ends = connected(in);
  outcome got;
  begin(ends->second, got);
  sends(ends->first, 0, 100);
  sleeps(time::milliseconds(20));
  ends->second.close();
  CHECK(is_over(in, got));
  CHECK(got.failed == io::error::closed);
  CHECK_EQ(in.held(), 0u);
}

TEST_CASE("iocp receive: what comes for a wait that was destroyed is the next one's") {
  fixture in;
  auto ends = connected(in);
  for (const bool heard : {false, true}) { // before the next begins
    {
      auto gone = ends->second.wait();
      CHECK(!gone.await_ready());
      gone.await_suspend(std::noop_coroutine());
    }
    if (heard) {
      sends(ends->first, 0, 100);
      in.passes(time::milliseconds(20));
      CHECK_EQ(in.held(), 0u);
    }
    outcome got;
    begin(ends->second, got);
    CHECK_EQ(in.events.table().in_use(), 1u); // the same operation, or one more that looks
    if (!heard)
      sends(ends->first, 0, 100);
    CHECK(is_over(in, got));
    CHECK(ends->second.data().size() == 100 && cases::is_sent(ends->second.data(), 0));
    ends->second.consume(100);
  }
}

TEST_CASE("iocp receive: a canceled wait that was destroyed ends nothing of the next one's") {
  fixture in;
  auto ends = connected(in);
  io::cancel_source stop;
  {
    auto gone = ends->second.wait(0, stop.token());
    CHECK(!gone.await_ready());
    gone.await_suspend(std::noop_coroutine());
    stop.request_cancel();
  }
  outcome got;
  begin(ends->second, got); // the canceled operation is still there
  in.passes(time::milliseconds(20));
  CHECK(!got.over);
  sends(ends->first, 0, 100);
  CHECK(is_over(in, got));
  CHECK(got.said == arrival::data);
}

TEST_CASE("iocp receive: a wait ends also after the stream has moved") {
  fixture in;
  auto ends = connected(in);
  stream moved = std::move(ends->second);
  outcome got;
  begin(moved, got);
  sends(ends->first, 0, 100);
  CHECK(is_over(in, got));
  CHECK(moved.data().size() == 100 && ends->second.data().empty());
  ends->second = std::move(moved);
  begin(ends->second, got, 100);
  ends->second.close();
  CHECK(is_over(in, got));
  CHECK(got.failed == io::error::closed);
}

TEST_CASE("iocp receive: the buffers may go before the last operation of a closed stream") {
  for (const bool in_line : {false, true}) {
    none_left world;
    fixture& in = world.in;
    auto ends = connected(in);
    if (in_line)
      sends(ends->first, 0, 100);
    outcome got;
    begin(ends->second, got);
    in.passes(time::milliseconds(20));
    CHECK_EQ(in.buffers->has_line(), in_line);
    ends.reset();
    world.holder.reset();
    world.held.clear();
    in.buffers.reset();
    CHECK(is_over(in, got));
    CHECK(got.failed == io::error::closed);
  }
}

TEST_CASE("iocp receive: the port may go before the last operation of a closed stream") {
  outcome got;
  {
    fixture in;
    auto ends = connected(in);
    begin(ends->second, got);
    ends.reset();
    CHECK(!got.over);
  }
  CHECK(got.over && got.failed == io::error::closed);
}

TEST_CASE("iocp receive: the buffers may not go before an open stream") {
  CHECK(vtr::testing::panics_saying("before a tcp_receive_stream over it was closed", [] {
    fixture in;
    auto ends = connected(in);
    in.buffers.reset();
  }));
}

TEST_CASE("iocp receive: a second wait beside the first panics") {
  CHECK(vtr::testing::panics_saying("a wait began while another is out", [] {
    fixture in;
    auto ends = connected(in);
    outcome one, two;
    begin(ends->second, one);
    begin(ends->second, two);
  }));
}

TEST_CASE("iocp receive: what cannot receive is refused, and keeps its socket") {
  fixture in;
  paged_buffer_pool<> small{io::received_pieces::head_size};
  iocp::receive_buffers no_room(in.events, small);
  std::optional<std::pair<iocp::tcp_stream, iocp::tcp_stream>> plain;
  CHECK(in.run(
      [](fixture& f, auto& out) -> task<void> { out.emplace(co_await f.sockets()); }(in, plain)));
  const auto refuses = [&](iocp::receive_buffers& buffers, std::uint32_t most) {
    try {
      const iocp::tcp_receive_stream made(std::move(plain->first), buffers, most);
    } catch (const invalid_argument&) {
      return plain->first.socket() != iocp::no_socket;
    }
    return false;
  };
  CHECK(refuses(no_room, 1000)); // no room behind a piece's head
  CHECK(refuses(*in.buffers, 0));
  CHECK(refuses(*in.buffers, io::received_pieces::largest + 1));
  plain->first.close();
  bool closed = false;
  try {
    const iocp::tcp_receive_stream made(std::move(plain->first), *in.buffers);
  } catch (const state_conflict& failure) {
    closed = failure.is(io::error::closed);
  }
  CHECK(closed);
}

TEST_CASE("iocp receive: a reset drops what no wait had asked for, and is told each time") {
  fixture in;
  auto ends = connected(in);
  sends(ends->first, 0, 600);
  in.passes(time::milliseconds(20));
  ends->first.abort();
  in.passes(time::milliseconds(20));
  for (int i = 0; i < 2; ++i) {
    outcome got;
    begin(ends->second, got);
    CHECK(is_over(in, got));
    CHECK(got.failed == io::error::connection_reset);
  }
  CHECK(ends->second.data().empty());
}

namespace {

// A reader that does at random what the contract permits, and checks each byte.
task<void> reads_at_random(fixture& in, stream& from, std::size_t total, std::uint64_t seed,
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
}
task<void> sends_and_reads(fixture& in, both_ends& ends, std::size_t total, std::uint64_t seed,
                           bool& right) {
  co_await when_all(cases::sends(in, ends.first, 0, total),
                    reads_at_random(in, ends.second, total, seed, right));
}

} // namespace

TEST_CASE("iocp receive: readers at random share few buffers, and each has all of its bytes") {
  for (std::uint64_t seed = 1; seed <= 8; ++seed) {
    // Four buffers, of which each of three readers keeps one at most in a lease while it waits.
    fixture in(few_buffers);
    std::vector<std::optional<both_ends>> all;
    bool right[3] = {true, true, true};
    for (int i = 0; i < 3; ++i)
      all.push_back(connected(in));
    const auto one = [&](std::size_t i) -> task<void> {
      return sends_and_reads(in, *all[i], 60'000, seed * 10 + i, right[i]);
    };
    const bool ended = in.run([](auto a, auto b, auto c) -> task<void> {
      co_await when_all(std::move(a), std::move(b), std::move(c));
    }(one(0), one(1), one(2)));
    if (!ended || !right[0] || !right[1] || !right[2])
      std::printf("seed %llu: ended %d\n", static_cast<unsigned long long>(seed), ended);
    REQUIRE(ended && right[0] && right[1] && right[2]);
    CHECK_EQ(in.receives.in_use(), 0u);
  }
}
