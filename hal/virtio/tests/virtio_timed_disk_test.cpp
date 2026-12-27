// virtio::timed_disk (decision 0246) on the simulated disk: the block contract, a disk that never
// answers, one of several requests that is lost, a disk that gives up or leaves the bus, a start
// after the limit, and how long the processor may sleep.
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/virtio/testing/sim_blk_device.hpp>
#include <vtr/virtio/timed_disk.hpp>

using namespace vtr;
using namespace vtr::time;
using virtio::testing::host_dma;
using virtio::testing::sim_blk_device;
using driver = virtio::timed_disk<sim_blk_device, host_dma, exec::executor>;

static_assert(io::block_device<driver>);
static_assert(io::event_source<driver>);
static_assert(exec::tells_deadline<driver>);

namespace {

// Time that passes only when the loop has nothing to do, or when a case says so.
struct bench_clock {
  instant at{};
  unsigned waits = 0;
  instant now() const noexcept { return at; }
  bool poll() noexcept { return false; }
  void wait(instant until) noexcept {
    ++waits;
    if (until != instant::max() && until > at)
      at = until;
  }
};

constexpr std::uint32_t buffer_bytes = 32768, buffer_count = 16;

struct bench {
  using device_type = driver;
  bench_clock clock;
  exec::executor loop{clock_ref(clock)};
  sim_blk_device disk;
  host_dma dma;
  alignas(64) std::byte rings[driver::memory_needed(128)];
  alignas(4096) std::byte memory[buffer_pool::memory_required(buffer_bytes, buffer_count)];
  buffer_pool pool{memory, buffer_bytes, buffer_count};
  driver drv{loop};

  explicit bench(std::uint16_t vector = 0, duration limit = seconds(30)) {
    REQUIRE(start(vector, limit));
  }
  ~bench() {
    drv.shutdown();
    CHECK(disk.violations.empty());
    CHECK_EQ(dma.live, 0);
    CHECK_EQ(pool.available(), std::size_t{buffer_count});
  }
  bench(const bench&) = delete;
  bench& operator=(const bench&) = delete;

  bool start(std::uint16_t vector = 0, duration limit = seconds(30)) {
    return drv.init(disk, dma, rings, {.vector = vector}, limit).has_value();
  }
  // What run_block_case asks of a fixture.
  driver& device() { return drv; }
  lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() { return pool.available(); }
  void fail_device() { disk.force_status = virtio::blk_req::ioerr; }
  bool run(task<void> work) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(work), &hook);
    for (int i = 0; i < 100000 && !hook.done; ++i)
      (void)drv.poll();
    return hook.done;
  }
};

// What became of a request.
struct answer {
  bool ended = false;
  std::optional<io::error> failure{};
  io::testing::thrown kind = io::testing::thrown::none;
  instant at{};
};
task<void> read(bench& b, answer& out) {
  try {
    (void)co_await b.drv.read_blocks(0, 1, b.buffer());
  } catch (const vtr::failure& e) {
    out.failure = e.code();
    out.kind = io::testing::kind_of(e);
  }
  out.at = b.loop.now();
  out.ended = true;
}
task<void> read_after(bench& b, duration wait, answer& out) {
  (void)co_await b.loop.sleep_for(wait);
  co_await read(b, out);
}
task<void> durable_write(bench& b, answer& out) {
  lease data = b.buffer();
  std::memset(data.append(512).data(), 0x5a, 512);
  try {
    (void)co_await b.drv.write_blocks(1, std::move(data), {}, io::block_write::fua);
  } catch (const vtr::failure& e) {
    out.failure = e.code();
  }
  out.at = b.loop.now();
  out.ended = true;
}
task<void> pause(bench& b, duration time) { (void)co_await b.loop.sleep_for(time); }
void run_for(bench& b, duration time) { exec::run(b.loop, pause(b, time), b.clock, b.drv); }
instant after(duration time) { return instant{} + time; }

} // namespace

TEST_CASE("timed_disk: the block contract, with nothing out of time") {
  for (const char* name : io::testing::block_case_names) {
    bench b;
    const auto r = io::testing::run_block_case(b, name);
    if (!r.ok())
      std::fprintf(stderr, "  block contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
  }
}

TEST_CASE("timed_disk: a disk that never answers ends each request with timed_out at the limit") {
  bench b;
  b.disk.hold = true;
  answer first, second;
  b.loop.spawn(read(b, first));
  b.loop.spawn(read_after(b, seconds(10), second));
  run_for(b, seconds(60));
  REQUIRE(first.ended && second.ended);
  CHECK(first.failure == io::error::timed_out);
  CHECK(first.kind == io::testing::thrown::io_failure);
  CHECK(first.at == after(seconds(30)));
  CHECK(second.failure == io::error::timed_out); // the limit of one ends all
  CHECK(second.at == after(seconds(30)));
  CHECK(!b.drv.running());
  CHECK_EQ(b.pool.available(), std::size_t{buffer_count});
  answer late;
  b.loop.spawn(read(b, late));
  run_for(b, seconds(1));
  CHECK(late.failure == io::error::closed);
  CHECK(late.kind == io::testing::thrown::state_conflict);
}

TEST_CASE("timed_disk: one lost request among many that are answered is noticed") {
  bench b;
  b.disk.hold = true;
  answer lost;
  b.loop.spawn(read(b, lost));
  run_for(b, milliseconds(1));
  b.disk.forget_held(); // its answer never comes, and the disk goes on
  b.disk.hold = false;
  while (b.loop.now() < after(milliseconds(29500))) { // more often than the disk is looked at
    answer good;
    b.loop.spawn(read(b, good));
    run_for(b, milliseconds(400));
    CHECK(good.ended && !good.failure);
    CHECK(!lost.ended);
  }
  run_for(b, seconds(1));
  CHECK(lost.failure == io::error::timed_out);
  CHECK(lost.at == after(seconds(30)));
}

TEST_CASE("timed_disk: the limit is the program's, and counts from the request") {
  // Below a second, and between two of the looks that come once a second.
  for (const duration limit : {milliseconds(300), milliseconds(2500)}) {
    bench b(0, limit);
    run_for(b, seconds(100)); // nothing was asked of it: it stays well
    CHECK(b.drv.running());
    b.disk.hold = true;
    answer a;
    const instant asked = b.loop.now();
    b.loop.spawn(read(b, a));
    run_for(b, seconds(5));
    CHECK(a.failure == io::error::timed_out);
    CHECK(a.at == asked + limit);
  }
}

TEST_CASE("timed_disk: a durable write whose flush is not answered ends at the limit") {
  bench b;
  b.disk.hold = true;
  answer a;
  b.loop.spawn(durable_write(b, a));
  run_for(b, seconds(20));
  b.disk.release(); // the write is answered, and its flush is sent
  b.disk.hold = true;
  run_for(b, seconds(20));
  CHECK(a.failure == io::error::timed_out);
  CHECK(a.at == after(seconds(30))); // of the two together
}

TEST_CASE("timed_disk: a disk that gives up with a request out ends it within a second") {
  bench b;
  b.disk.hold = true;
  answer a;
  b.loop.spawn(read(b, a));
  run_for(b, milliseconds(100));
  b.disk.enter_needs_reset();
  run_for(b, seconds(3));
  CHECK(a.failure == io::error::io_failure);
  CHECK(a.at <= after(seconds(1)));
  CHECK_EQ(b.drv.facts().stats().needs_reset, 1u);
}

TEST_CASE("timed_disk: a disk that leaves the bus with a request out ends it within a second") {
  bench b;
  b.disk.hold = true;
  answer a;
  b.loop.spawn(read(b, a));
  run_for(b, milliseconds(1500));
  b.disk.gone = true;
  run_for(b, seconds(3));
  CHECK(a.failure == io::error::io_failure);
  CHECK(a.at <= after(milliseconds(2500)));
  CHECK_EQ(b.pool.available(), std::size_t{buffer_count});
}

TEST_CASE("timed_disk: after the limit init starts it again") {
  bench b;
  for (int round = 0; round < 40; ++round) { // more often than it has places for requests
    b.disk.hold = true;
    answer a;
    b.loop.spawn(read(b, a));
    run_for(b, seconds(31));
    CHECK(a.failure == io::error::timed_out);
    b.disk.hold = false;
    REQUIRE(b.start());
    answer good;
    b.loop.spawn(read(b, good));
    run_for(b, milliseconds(1));
    CHECK(good.ended && !good.failure);
  }
}

// A waiter that starts the disk again as soon as it has its answer.
task<void> read_and_restart(bench& b, answer& out, bool& started) {
  co_await read(b, out);
  started = b.start();
}

TEST_CASE(
    "timed_disk: a waiter that starts the disk again ends the requests answered with its own") {
  bench b;
  b.disk.hold = true;
  answer first, second;
  bool started = false;
  b.loop.spawn(read_and_restart(b, first, started));
  b.loop.spawn(read(b, second));
  run_for(b, milliseconds(1));
  CHECK_EQ(b.disk.pending(), std::size_t{2});
  b.disk.release(); // both answers are there at the next poll
  run_for(b, seconds(2));
  CHECK(first.ended && !first.failure);
  CHECK(started);
  CHECK_EQ(b.drv.facts().stats().bad_used, 0u);
  CHECK(second.failure == io::error::closed);
  answer good;
  b.loop.spawn(read(b, good));
  run_for(b, milliseconds(1));
  CHECK(good.ended && !good.failure);
}

TEST_CASE("timed_disk: a shutdown ends the requests with closed") {
  bench b;
  b.disk.hold = true;
  answer a;
  b.loop.spawn(read(b, a));
  run_for(b, seconds(2));
  b.drv.shutdown();
  run_for(b, milliseconds(1));
  CHECK(a.failure == io::error::closed);
  CHECK(b.drv.next_deadline() == instant::max());
}

TEST_CASE("timed_disk: the processor sleeps for as long as there is nothing to look at") {
  bench b;
  CHECK(b.drv.next_deadline() == instant::max());
  b.disk.hold = true;
  answer a;
  b.loop.spawn(read(b, a));
  run_for(b, milliseconds(1));
  CHECK(b.drv.next_deadline() == after(seconds(1)));
  const unsigned before = b.clock.waits;
  run_for(b, seconds(20));
  CHECK(b.clock.waits - before <= 22u); // a look each second
  b.disk.release();
  run_for(b, milliseconds(1));
  CHECK(a.ended && !a.failure);
  CHECK(b.drv.next_deadline() == instant::max());
}

TEST_CASE("timed_disk: a disk without an interrupt is polled while it has requests, and then not") {
  bench b(virtio::no_vector);
  CHECK(b.drv.next_deadline() == instant::max());
  b.disk.hold = true;
  answer a;
  b.loop.spawn(read(b, a));
  run_for(b, milliseconds(1));
  CHECK(b.drv.next_deadline() == b.loop.now() + driver::poll_period);
  b.disk.release();
  run_for(b, milliseconds(1));
  CHECK(a.ended && !a.failure);
  CHECK(b.drv.next_deadline() == instant::max());
}
