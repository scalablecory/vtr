// A ring that is built to count says for each system call why it was made, and which operations
// it gave the kernel. This program has its own src/ring.cpp, with VTR_URING_COUNTS.
#include <vtr/coro/detached.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/net.hpp>
#include <vtr/uring/ring_counts.hpp>

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <linux/io_uring.h>
#include <numeric>
#include <sys/ioctl.h>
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
  // The bytes that the peer could read now.
  [[nodiscard]] int came() const {
    int bytes = 0;
    VTR_ASSERT(::ioctl(peer, FIONREAD, &bytes) == 0);
    return bytes;
  }
  uring::tcp_stream ours;
  int peer = -1;
};

time::instant soon() { return uring::monotonic_clock{}.now() + time::milliseconds(10); }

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

TEST_CASE("uring counts: a sleep takes along what was queued before it, and a descriptor's close "
          "has a call of its own") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 1> pool;
  line one(r);
  int ended = 0;
  {
    const watched now(r);
    start_detached(hear(one.ours, pool, &ended));
    const auto began = uring::monotonic_clock{}.now();
    r.wait(began + time::milliseconds(20)); // nobody speaks
    CHECK(now.only(enter_reason::sleep, 1, 1));
    CHECK(uring::monotonic_clock{}.now() - began >= time::milliseconds(20));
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

TEST_CASE(
    "uring counts: after a sleep, one pass leaves what is new to the next sleep, and the pass "
    "after it does not") {
  uring::ring ring;
  REQUIRE(ring.init().has_value());
  fixed_buffer_pool<2048, 4> pool;
  line one(ring), other(ring);
  int ended = 0;
  ring.wait(soon());
  {
    const watched now(ring); // as the loop does it with nothing else to do
    start_detached(say(one.ours, pool, io::write, &ended));
    start_detached(hear(other.ours, pool, &ended));
    CHECK(!ring.poll());
    CHECK_EQ(one.came(), 0);
    ring.wait(uring::monotonic_clock{}.now() + time::seconds(2)); // ends by the write's completion
    CHECK_EQ(one.came(), 1);
    CHECK_EQ(ended, 1);
    CHECK(now.only(enter_reason::sleep, 1, 2));
    CHECK(now.whole());
  }
  {
    const watched now(ring); // as it does with something else to do
    start_detached(say(one.ours, pool, io::write, &ended));
    ring.poll();
    CHECK_EQ(one.came(), 1);
    ring.poll();
    CHECK_EQ(one.came(), 2);
    CHECK_EQ(ended, 2);
    CHECK(now.only(enter_reason::poll, 1, 1));
  }
  {
    const watched now(ring); // and no sleep came since
    start_detached(say(one.ours, pool, io::write, &ended));
    ring.poll();
    CHECK_EQ(one.came(), 3);
    CHECK(now.only(enter_reason::poll, 1, 1));
  }
  ring.wait(soon());
  {
    const watched now(ring); // who can't wait takes along what was left
    start_detached(say(one.ours, pool, io::write, &ended));
    ring.poll();
    start_detached(say(other.ours, pool, io::flush, &ended));
    CHECK_EQ(one.came(), 4);
    CHECK_EQ(other.came(), 1);
    CHECK(now.only(enter_reason::flush, 1, 2));
  }
  other.ours.close();
  for (int i = 0; i < 500 && ended < 6; ++i)
    ring.wait(soon());
  CHECK_EQ(ended, 6);
}

TEST_CASE("uring counts: a ring that is only polled submits in each poll") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 1> pool;
  line one(r);
  int ended = 0;
  for (int i = 1; i <= 5; ++i) { // somebody else sleeps
    const watched now(r);
    start_detached(say(one.ours, pool, io::write, &ended));
    r.poll();
    CHECK_EQ(one.came(), i);
    CHECK_EQ(ended, i);
    CHECK(now.only(enter_reason::poll, 1, 1));
  }
}

TEST_CASE("uring counts: a wait that need not sleep leaves nothing for a second pass") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 2> pool;
  line one(r), other(r);
  int ended = 0;
  r.wait(soon());
  start_detached(say(other.ours, pool, io::flush, &ended)); // its completion is there already
  {
    const watched now(r);
    start_detached(say(one.ours, pool, io::write, &ended));
    r.wait(time::instant::max());
    CHECK_EQ(ended, 1);
    CHECK(now.only(enter_reason::poll, 0, 0));
    r.poll();
    CHECK_EQ(one.came(), 1);
    CHECK_EQ(ended, 2);
    CHECK(now.only(enter_reason::poll, 1, 1));
  }
  {
    const watched now(r); // a time that is over already
    start_detached(say(one.ours, pool, io::write, &ended));
    r.wait(uring::monotonic_clock{}.now());
    CHECK_EQ(one.came(), 2);
    CHECK_EQ(ended, 3);
    CHECK(now.only(enter_reason::poll, 1, 1));
  }
}

TEST_CASE("uring counts: a pass that enters for completions takes along what is new") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  if (!(r.setup_flags() & IORING_SETUP_DEFER_TASKRUN))
    SKIP("this kernel posts completions by itself");
  fixed_buffer_pool<2048, 2> pool;
  line one(r), other(r);
  int heard = 0, said = 0;
  start_detached(hear(one.ours, pool, &heard));
  r.wait(soon());
  REQUIRE(::write(one.peer, "x", 1) == 1);
  const watched now(r);
  start_detached(say(other.ours, pool, io::write, &said));
  for (int i = 0; i < 1000 && heard == 0; ++i) { // at once, where the writer runs the wake-up
    r.poll();
    CHECK_EQ(said, heard);
  }
  CHECK_EQ(heard, 1);
  CHECK_EQ(said, 1);
  CHECK(now.only(enter_reason::poll, 1, 1));
}

namespace {
// What the kernel answers to the next calls that submit: a number, or the real call.
struct answers {
  std::array<int, 3> next{};
  unsigned at = 0;
  std::array<unsigned, 3> asked{}; // with how many operations
  static int hook(void* ctx, unsigned to_submit, unsigned) noexcept {
    auto* self = static_cast<answers*>(ctx);
    if (to_submit == 0 || self->at == self->next.size())
      return uring::ring::enter_passthrough;
    self->asked[self->at] = to_submit;
    return self->next[self->at++];
  }
};
constexpr int really = uring::ring::enter_passthrough;
} // namespace

TEST_CASE("uring counts: a sleep that the kernel has no room to submit for is a short one, and the "
          "next pass tries again") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 1> pool;
  line one(r);
  int ended = 0;
  answers full{.next = {-EBUSY, really, really}};
  r.set_enter_hook(&answers::hook, &full);
  const watched now(r);
  start_detached(say(one.ours, pool, io::write, &ended));
  const auto began = uring::monotonic_clock{}.now();
  r.wait(began + time::seconds(8)); // it takes one thousandth
  CHECK(uring::monotonic_clock{}.now() - began < time::seconds(7));
  CHECK_EQ(r.stats().submits_deferred, 1u);
  CHECK_EQ(one.came(), 0);
  CHECK(now.only(enter_reason::sleep, 2, 0)); // the refused call, and the sleep
  r.poll();
  CHECK_EQ(one.came(), 1);
  CHECK_EQ(ended, 1);
  r.set_enter_hook(nullptr, nullptr);
}

TEST_CASE("uring counts: a sleep whose call took some of the operations, or none for a signal, "
          "gives the rest before it sleeps") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  // Nobody's operations, which complete at once: the kernel takes the first when it is asked
  // for one, whatever it was said to have taken before.
  for (int i = 0; i < 2; ++i) {
    ::io_uring_sqe* const e = r.sqe();
    REQUIRE(e != nullptr);
    e->opcode = IORING_OP_NOP;
  }
  answers some{.next = {-EINTR, 1, really}};
  r.set_enter_hook(&answers::hook, &some);
  const auto cqes = r.stats().cqes;
  r.wait(time::instant::max());
  CHECK_EQ(some.at, 3u);
  CHECK(some.asked == std::array<unsigned, 3>{2, 2, 1});
  CHECK_EQ(r.stats().cqes, cqes + 1);
  CHECK_EQ(r.stats().submits_deferred, 0u);
  r.set_enter_hook(nullptr, nullptr);
}

namespace {
struct crowd {
  exec::executor& loop;
  line& on;
  int ran = 0;
  int before_it_came = 0; // how many ran before the write was with the peer
};
task<void> one_of_many(crowd& all) {
  co_await all.loop.yield(); // until then it runs within spawn()
  ++all.ran;
  if (all.on.came() == 0)
    ++all.before_it_came;
  co_return;
}
task<void> write_before_many(crowd& all, buffer_pool& pool, int others, int* ended) {
  co_await io::pause_until(all.loop, all.loop.now() + time::milliseconds(2), {}); // the ring slept
  for (int i = 0; i < others; ++i)
    VTR_ASSERT(all.loop.spawn(one_of_many(all)));
  co_await say(all.on.ours, pool, io::write, ended);
}
} // namespace

TEST_CASE("uring counts: a write behind two hundred ready tasks goes after one pass more") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 1> pool;
  line one(r);
  uring::monotonic_clock clock;
  exec::executor loop{time::clock_ref(clock)};
  crowd all{loop, one};
  int ended = 0;
  constexpr int budget = 20;
  exec::run(loop, {.ready_budget = budget}, write_before_many(all, pool, 200, &ended), r);
  exec::drain(loop, r);
  CHECK_EQ(ended, 1);
  CHECK_EQ(all.ran, 200);
  CHECK(all.before_it_came > 0);
  CHECK(all.before_it_came <= 2 * budget);
}

namespace {
// Its last act is a write that it doesn't wait for.
task<void> leaves_a_write(exec::executor& loop, line& on, buffer_pool& pool, int* ended) {
  co_await io::pause_until(loop, loop.now() + time::milliseconds(2), {}); // the ring slept
  start_detached(say(on.ours, pool, io::write, ended));
}
} // namespace

TEST_CASE("uring counts: what the loop's last pass left goes with the stream's close") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 1> pool;
  line one(r);
  uring::monotonic_clock clock;
  exec::executor loop{time::clock_ref(clock)};
  int ended = 0;
  exec::run(loop, leaves_a_write(loop, one, pool, &ended), r);
  exec::drain(loop, r);
  CHECK_EQ(one.came(), 0); // it is on the ring
  one.ours.close();
  CHECK_EQ(one.came(), 1);
  for (int i = 0; i < 500 && pool.available() == 0; ++i)
    r.wait(soon());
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
