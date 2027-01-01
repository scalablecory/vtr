// A ring that is built to count says for each system call why it was made, and which operations
// it gave the kernel. This program has its own src/ring.cpp, with VTR_URING_COUNTS.
#include <vtr/coro/detached.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/net.hpp>
#include <vtr/uring/ring_counts.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <linux/io_uring.h>
#include <numeric>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

using namespace vtr;
using uring::enter_reason;

namespace {
uring::ring_counts counts;

// What came since it was made, which begins again with zeros.
struct watched {
  explicit watched(uring::ring& r) : ring(r), enters(r.stats().enters), sqes(r.stats().sqes) {
    counts = {};
  }
  // True when there were `calls` for this reason with `operations` in them, and no others.
  [[nodiscard]] bool only(enter_reason why, std::uint64_t calls, std::uint64_t operations) const {
    uring::ring_counts want;
    want.enters[static_cast<std::size_t>(why)] = calls;
    want.submitted[static_cast<std::size_t>(why)] = operations;
    return counts.enters == want.enters && counts.submitted == want.submitted;
  }
  // The sums are those that every ring has.
  [[nodiscard]] bool whole() const {
    const auto sum = [](const auto& all) {
      return std::accumulate(all.begin(), all.end(), std::uint64_t{0});
    };
    return sum(counts.enters) == ring.stats().enters - enters &&
           sum(counts.submitted) == ring.stats().sqes - sqes &&
           sum(counts.by_opcode) == ring.stats().sqes - sqes;
  }
  uring::ring& ring;
  std::uint64_t enters, sqes;
};

struct line {
  explicit line(uring::ring& r) {
    std::array<int, 2> ends{};
    VTR_ASSERT(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends.data()) == 0);
    ours = uring::tcp_stream(r, ends[0]);
    peer = ends[1];
  }
  line(const line&) = delete;
  line& operator=(const line&) = delete;
  ~line() { ::close(peer); }
  uring::tcp_stream ours;
  int peer = -1;
};

task<void> say(uring::tcp_stream& s, buffer_pool& pool, io::write_mode mode, int* out) {
  auto text = pool.try_acquire();
  text.append(1)[0] = std::byte{'x'};
  const auto sent = co_await s.write(std::move(text), {}, mode);
  *out += sent.status == 1u ? 1 : 0;
}

task<void> hear(uring::tcp_stream& s, buffer_pool& pool, int* out) {
  try {
    (void)co_await s.read(pool.try_acquire(), {});
  } catch (const vtr::state_conflict&) { // closed meanwhile
  }
  ++*out;
}
} // namespace

uring::ring_counts& uring::counts_of_this_thread() noexcept { return counts; }

TEST_CASE("uring counts: a flush and the loop's pass are told apart, each with its operations") {
  uring::ring ring;
  REQUIRE(ring.init().has_value());
  fixed_buffer_pool<2048, 4> pool;
  line one(ring), other(ring);
  int ended = 0;
  {
    const watched now(ring);
    start_detached(say(one.ours, pool, io::flush, &ended));
    CHECK(now.only(enter_reason::flush, 1, 1));
    CHECK_EQ(counts.by_opcode[IORING_OP_SEND], 1u);
    CHECK(now.whole());
  }
  for (int i = 0; i < 1000 && ended < 1; ++i)
    ring.poll();
  REQUIRE(ended == 1);
  {
    const watched now(ring);
    start_detached(say(one.ours, pool, io::write, &ended));
    start_detached(hear(other.ours, pool, &ended));
    CHECK(now.only(enter_reason::poll, 0, 0));
    ring.poll();
    CHECK(now.only(enter_reason::poll, 1, 2));
    CHECK_EQ(counts.by_opcode[IORING_OP_SEND], 1u);
    CHECK_EQ(counts.by_opcode[IORING_OP_RECV], 1u);
    CHECK(now.whole());
  }
  {
    const watched now(ring); // a pass before it leaves it no reason of its own
    start_detached(say(one.ours, pool, io::flush, &ended));
    CHECK(now.only(enter_reason::flush, 1, 1));
  }
  other.ours.close();
  for (int i = 0; i < 500 && ended < 4; ++i)
    ring.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  CHECK_EQ(ended, 4);
}

TEST_CASE("uring counts: a sleep, the submission just before it and a descriptor's close are told "
          "apart") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 1> pool;
  line one(r);
  int ended = 0;
  {
    const watched now(r);
    start_detached(hear(one.ours, pool, &ended));
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(20)); // nobody speaks
    CHECK_EQ(counts.enters[static_cast<std::size_t>(enter_reason::before)], 1u);
    CHECK_EQ(counts.submitted[static_cast<std::size_t>(enter_reason::before)], 1u);
    CHECK_EQ(counts.enters[static_cast<std::size_t>(enter_reason::sleep)], 1u);
    CHECK_EQ(counts.submitted[static_cast<std::size_t>(enter_reason::sleep)], 0u);
    CHECK(now.whole());
  }
  {
    const watched now(r);
    one.ours.close(); // its receive is canceled at once
    CHECK(now.only(enter_reason::close, 1, 1));
    CHECK_EQ(counts.by_opcode[IORING_OP_ASYNC_CANCEL], 1u);
    CHECK(now.whole());
  }
  for (int i = 0; i < 500 && ended < 1; ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  CHECK_EQ(ended, 1);
}

TEST_CASE("uring counts: a full queue is a reason of its own, and its operations wrap round the "
          "queue's end") {
  uring::ring r;
  REQUIRE(r.init(4).has_value());
  fixed_buffer_pool<2048, 16> pool;
  line one(r), other(r);
  int ended = 0;
  for (std::uint64_t round = 1; round <= 3; ++round) { // 5 into 4 places: each begins elsewhere
    const watched now(r);
    REQUIRE(::write(other.peer, "x", 1) == 1);
    start_detached(say(one.ours, pool, io::write, &ended));
    start_detached(say(one.ours, pool, io::write, &ended));
    start_detached(say(one.ours, pool, io::write, &ended));
    start_detached(hear(other.ours, pool, &ended));
    start_detached(say(one.ours, pool, io::write, &ended));
    CHECK(now.only(enter_reason::full, 1, 4));
    CHECK_EQ(counts.by_opcode[IORING_OP_SEND], 3u);
    CHECK_EQ(counts.by_opcode[IORING_OP_RECV], 1u);
    r.poll();
    CHECK_EQ(counts.by_opcode[IORING_OP_SEND], 4u);
    CHECK(now.whole());
    for (int i = 0; i < 500 && ended < static_cast<int>(5 * round); ++i)
      r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
    CHECK_EQ(ended, static_cast<int>(5 * round));
  }
}

TEST_CASE("uring counts: a pass that enters for completions alone says so") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  if (!(r.setup_flags() & IORING_SETUP_DEFER_TASKRUN))
    SKIP("this kernel posts completions by itself");
  fixed_buffer_pool<2048, 1> pool;
  line one(r);
  int heard = 0;
  start_detached(hear(one.ours, pool, &heard));
  r.poll();
  const watched now(r);
  REQUIRE(::write(one.peer, "x", 1) == 1);
  for (int i = 0; i < 1000 && heard == 0; ++i) {
    r.poll();
    ::usleep(1000);
  }
  CHECK_EQ(heard, 1);
  CHECK(now.only(enter_reason::completed, 1, 0));
  CHECK(now.whole());
}
