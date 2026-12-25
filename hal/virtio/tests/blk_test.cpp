// virtio-blk driver against the simulated device: initialization and negotiation, the
// block contract (write-back and write-through, 4 KiB blocks, a small queue, without
// event indexes), sector arithmetic, FUA as write and flush, the device's error answers,
// hostile used entries, completions out of order, an abandoned request, a full queue,
// DMA mapping failures, DEVICE_NEEDS_RESET and shutdown with requests in flight.
#include "sim_blk_device.hpp"
#include "sim_device.hpp" // host_dma

#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/virtio/blk.hpp>
#include <vtr/virtio/pci_transport.hpp>

using namespace vtr;
using virtio::testing::host_dma;
using virtio::testing::sim_blk_device;
using driver = virtio::blk_device<sim_blk_device, host_dma>;

namespace {

constexpr std::uint32_t buf_size = 32768, buf_count = 16;

struct fixture {
  using device_type = driver;
  explicit fixture(sim_blk_device::options o = {}, virtio::blk_config c = {}) : dev(o) {
    auto r = drv.init(dev, dma, dma_memory, c);
    ok = r.has_value();
    if (!r)
      error = r.error();
  }
  ~fixture() {
    drv.shutdown();
    for (const char* v : dev.violations)
      std::fprintf(stderr, "  driver broke a device rule: %s\n", v);
    CHECK(dev.violations.empty());
    CHECK_EQ(dma.live, 0);
    CHECK_EQ(dma.live_static, 0);
    CHECK_EQ(dma.mismatched, 0);
  }
  fixture(const fixture&) = delete;
  fixture& operator=(const fixture&) = delete;
  sim_blk_device dev;
  host_dma dma;
  alignas(64) std::byte dma_memory[driver::memory_needed(256)];
  alignas(4096) std::byte memory[buffer_pool::memory_required(buf_size, buf_count)];
  buffer_pool pool{memory, buf_size, buf_count};
  driver drv;
  bool ok = false;
  virtio::blk_init_error error{};

  driver& device() { return drv; }
  lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() { return pool.available(); }
  void fail_device() { dev.force_status = virtio::blk_req::ioerr; } // every answer IOERR
  bool run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    for (int i = 0; i < 100000 && !hook.done; ++i)
      drv.poll();
    return hook.done;
  }
};

void contract(fixture& f) {
  for (const char* name : io::testing::block_case_names) {
    const auto r = io::testing::run_block_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  block contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
  }
}

// The driver throws its failures (decision 0096): each helper below returns a thrown
// failure's code as its status and records its kind here (thrown::none: nothing thrown).
using io::testing::thrown;
thrown last_thrown = thrown::none;

task<void> do_write(driver& d, lease l, std::uint64_t lba, io::block_write o,
                    io::result<std::size_t>& out, bool& back) {
  last_thrown = thrown::none;
  try {
    auto c = co_await d.write_blocks(lba, std::move(l), {}, o);
    out = c.status;
    back = !c.buffer.empty();
  } catch (const vtr::failure& e) {
    out = std::unexpected(e.code());
    last_thrown = io::testing::kind_of(e);
  }
}
task<void> do_read(driver& d, lease l, std::uint64_t lba, io::result<std::size_t>& out,
                   std::uint32_t& committed) {
  last_thrown = thrown::none;
  committed = 0;
  try {
    auto c = co_await d.read_blocks(lba, 1, std::move(l));
    out = c.status;
    committed = c.buffer.size();
  } catch (const vtr::failure& e) {
    out = std::unexpected(e.code());
    last_thrown = io::testing::kind_of(e);
  }
}
task<void> do_flush(driver& d, io::result<void>& out) {
  last_thrown = thrown::none;
  try {
    out = co_await d.flush();
  } catch (const vtr::failure& e) {
    out = std::unexpected(e.code());
    last_thrown = io::testing::kind_of(e);
  }
}

lease filled(fixture& f, std::uint32_t bytes, std::uint8_t v) {
  lease l = f.buffer();
  std::memset(l.append(bytes).data(), v, bytes);
  return l;
}
io::result<std::size_t> write_sync(fixture& f, std::uint64_t lba, std::uint32_t bytes,
                                   std::uint8_t v, io::block_write o = io::block_write::none) {
  io::result<std::size_t> st = std::unexpected(io::error::io_failure);
  bool back = false;
  REQUIRE(f.run(do_write(f.drv, filled(f, bytes, v), lba, o, st, back)));
  CHECK(back == (last_thrown == thrown::none)); // a throw released the lease
  return st;
}
io::result<std::size_t> read_sync(fixture& f, std::uint64_t lba,
                                  std::uint32_t* committed = nullptr) {
  io::result<std::size_t> st = std::unexpected(io::error::io_failure);
  std::uint32_t c = 0;
  REQUIRE(f.run(do_read(f.drv, f.buffer(), lba, st, c)));
  if (committed)
    *committed = c;
  return st;
}

} // namespace

TEST_CASE("virtio-blk: each error of init has words") {
  using virtio::blk_init_error;
  CHECK_EQ(
      vtr::testing::error_text_fault(blk_init_error::reset_timeout, blk_init_error::bad_geometry),
      "");
}

TEST_CASE("virtio-blk: initializes, negotiates what it uses, and reports the geometry") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(f.dev.driver_ok());
  CHECK(f.dev.driver_features == (virtio::feature::version_1 | virtio::feature::ring_event_idx |
                                  virtio::blk_feature::size_max | virtio::blk_feature::seg_max |
                                  virtio::blk_feature::blk_size | virtio::blk_feature::flush));
  const auto g = f.drv.geometry();
  CHECK_EQ(g.block_size, 512u);
  CHECK_EQ(g.block_count, 2048u);
  CHECK_EQ(g.max_transfer_blocks, 128u); // size_max 64 KiB
  CHECK_EQ(g.queue_depth, 32u);          // min(QueueDepth, 128 / 3)
  CHECK(g.volatile_cache);
  CHECK(!g.read_only);
  CHECK(io::valid_geometry(g));
}

TEST_CASE("virtio-blk: passes the block contract (write-back cache)") {
  fixture f;
  REQUIRE(f.ok);
  contract(f);
  CHECK_EQ(f.drv.in_flight(), 0u);
  CHECK_EQ(f.pool.available(), buf_count);
}

TEST_CASE("virtio-blk: passes the block contract with 4 KiB blocks, write-through, a queue of "
          "eight (two requests) and no event indexes") {
  sim_blk_device::options o;
  o.blk_size = 4096;
  o.capacity_sectors = 64 * 8;
  o.features &= ~(virtio::blk_feature::flush | virtio::feature::ring_event_idx);
  virtio::blk_config c;
  c.queue_size = 8;
  fixture f(o, c);
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.geometry().block_size, 4096u);
  CHECK_EQ(f.drv.geometry().block_count, 64u);
  CHECK_EQ(f.drv.geometry().queue_depth, 2u);
  CHECK(!f.drv.geometry().volatile_cache);
  contract(f);
  CHECK_EQ(f.dev.flushes, 0u); // write-through: no flush request is ever sent
}

TEST_CASE("virtio-blk: LBAs become 512-byte sectors, and data lands there") {
  sim_blk_device::options o;
  o.blk_size = 4096;
  o.capacity_sectors = 64 * 8;
  fixture f(o);
  REQUIRE(f.ok);
  REQUIRE(write_sync(f, 3, 4096, 0x5c));
  CHECK(f.dev.disk[3 * 4096 - 1] == std::byte{0});
  CHECK(f.dev.disk[3 * 4096] == std::byte{0x5c});
  CHECK(f.dev.disk[4 * 4096 - 1] == std::byte{0x5c});
  CHECK(f.dev.disk[4 * 4096] == std::byte{0});
  // A blk_size the contract does not allow falls back to 512-byte blocks.
  sim_blk_device::options odd;
  odd.blk_size = 520;
  fixture g(odd);
  REQUIRE(g.ok);
  CHECK_EQ(g.drv.geometry().block_size, 512u);
}

TEST_CASE("virtio-blk: a FUA write is the write and then a flush, before it completes") {
  fixture f;
  REQUIRE(f.ok);
  REQUIRE(write_sync(f, 1, 512, 1));
  CHECK_EQ(f.dev.flushes, 0u);
  REQUIRE(write_sync(f, 2, 512, 2, io::block_write::fua));
  CHECK_EQ(f.dev.flushes, 1u);
  CHECK_EQ(f.dev.flushed_writes, 2u); // the flush came after the write
  CHECK_EQ(f.drv.stats().fua_flushes, 1u);
  // A failed write is not followed by a flush.
  f.dev.force_status = virtio::blk_req::ioerr;
  CHECK(write_sync(f, 3, 512, 3, io::block_write::fua).error() == io::error::io_failure);
  CHECK_EQ(f.dev.flushes, 1u);
  // A FUA write whose flush fails fails.
  f.dev.force_status = -1;
  struct flip {
    static task<void> run(fixture& f, io::result<std::size_t>& st) {
      f.dev.hold = true;
      bool back = false;
      co_await do_write(f.drv, filled(f, 512, 4), 4, io::block_write::fua, st, back);
    }
  };
  io::result<std::size_t> st = 0;
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(flip::run(f, st), &hook);
  f.dev.release(); // the write succeeds
  f.dev.force_status = virtio::blk_req::ioerr;
  f.drv.poll(); // the flush is sent, and fails
  f.drv.poll();
  REQUIRE(hook.done);
  CHECK(st.error() == io::error::io_failure);
}

TEST_CASE("virtio-blk: the device's error answers throw io_failure, or invalid_argument "
          "(unsupported)") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.force_status = virtio::blk_req::ioerr;
  std::uint32_t committed = 9;
  CHECK(read_sync(f, 0, &committed).error() == io::error::io_failure);
  CHECK(last_thrown == thrown::io_failure);
  CHECK_EQ(committed, 0u);
  f.dev.force_status = virtio::blk_req::unsupp;
  CHECK(write_sync(f, 0, 512, 1).error() == io::error::unsupported);
  CHECK(last_thrown == thrown::invalid_argument);
  f.dev.force_status = 7; // no such status
  io::result<void> fl = {};
  REQUIRE(f.run(do_flush(f.drv, fl)));
  CHECK(fl.error() == io::error::io_failure);
  CHECK(last_thrown == thrown::io_failure);
  CHECK_EQ(f.pool.available(), buf_count);
  CHECK_EQ(f.drv.stats().io_errors, 1u);
  CHECK_EQ(f.drv.stats().unsupported, 1u);
  CHECK_EQ(f.drv.stats().bad_status, 1u);
  f.dev.force_status = -1;
  CHECK(read_sync(f, 0).has_value());
  // A request past the device's end that the driver let through would be IOERR; the
  // driver refuses it first.
  CHECK(read_sync(f, 2048).error() == io::error::invalid_argument);
  CHECK(last_thrown == thrown::invalid_argument);
  CHECK_EQ(f.dev.reads, 2u);
}

TEST_CASE("virtio-blk: a used length too short for the data is a failure, nothing committed") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.short_used = true;
  std::uint32_t committed = 9;
  CHECK(read_sync(f, 0, &committed).error() == io::error::io_failure);
  CHECK_EQ(committed, 0u);
  CHECK_EQ(f.drv.stats().short_used, 1u);
  f.dev.short_used = false;
  CHECK(read_sync(f, 0, &committed).has_value());
  CHECK_EQ(committed, 512u);
}

TEST_CASE("virtio-blk: a read after bytes a lease holds keeps them behind a bounce pool") {
  fixture f;
  REQUIRE(f.ok);
  f.dma.bounce = true;
  REQUIRE(write_sync(f, 5, 512, 0x22).has_value());
  struct reader {
    static task<void> run(driver& d, lease l, lease& out) {
      try {
        auto c = co_await d.read_blocks(5, 1, std::move(l));
        out = std::move(c.buffer);
      } catch (const vtr::failure&) {
        out.reset();
      }
    }
  };
  const auto with_bytes = [&f] {
    lease held = f.buffer();
    std::memset(held.append(512).data(), 0x11, 512);
    return held;
  };
  lease got;
  REQUIRE(f.run(reader::run(f.drv, with_bytes(), got)));
  REQUIRE(got.size() == 1024u);
  CHECK(got.bytes()[0] == std::byte{0x11} && got.bytes()[511] == std::byte{0x11});
  CHECK(got.bytes()[512] == std::byte{0x22} && got.bytes()[1023] == std::byte{0x22});
  // One in flight at a shutdown: unmapped as it was mapped (the fixture checks).
  f.dev.hold = true;
  start_detached(reader::run(f.drv, with_bytes(), got));
  f.drv.shutdown();
  CHECK(got.empty());
}

TEST_CASE("virtio-blk: used entries naming no request in flight are counted and ignored") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.hold = true;
  io::result<std::size_t> st = 0;
  std::uint32_t committed = 0;
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(do_read(f.drv, f.buffer(), 5, st, committed), &hook);
  f.dev.inject_used(1, 513);    // not a chain head
  f.dev.inject_used(3, 513);    // a head, not in flight
  f.dev.inject_used(3000, 513); // past the queue
  f.drv.poll();
  CHECK(!hook.done);
  CHECK_EQ(f.drv.stats().bad_used, 3u);
  f.dev.release();
  f.drv.poll();
  REQUIRE(hook.done);
  CHECK(st && *st == 512u);
  // The same request answered twice: the second answer finds nothing in flight.
  f.dev.inject_used(0, 513);
  f.drv.poll();
  CHECK_EQ(f.drv.stats().bad_used, 4u);
}

TEST_CASE("virtio-blk: completions in reverse order each reach their own request") {
  fixture f;
  REQUIRE(f.ok);
  for (std::uint64_t b = 0; b < 4; ++b)
    REQUIRE(write_sync(f, b, 512, static_cast<std::uint8_t>(0x10 + b)));
  f.dev.hold = true;
  f.dev.reverse = true;
  struct reader {
    static task<void> run(driver& d, lease l, std::uint64_t lba, bool& ok) {
      auto c = co_await d.read_blocks(lba, 1, std::move(l));
      ok = c.status && c.buffer.bytes()[0] == static_cast<std::byte>(0x10 + lba) &&
           c.buffer.bytes()[511] == static_cast<std::byte>(0x10 + lba);
    }
  };
  bool ok[4]{};
  for (std::uint64_t b = 0; b < 4; ++b)
    start_detached(reader::run(f.drv, f.buffer(), b, ok[b]));
  CHECK_EQ(f.dev.pending(), 4u);
  f.dev.release();
  f.drv.poll();
  for (bool b : ok)
    CHECK(b);
}

TEST_CASE("virtio-blk: an abandoned request keeps its buffer mapped and owned until the device "
          "answers") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.hold = true;
  {
    auto a = f.drv.read_blocks(0, 1, f.buffer());
    REQUIRE(!a.await_ready());
    REQUIRE(a.await_suspend(std::noop_coroutine()));
  }
  CHECK_EQ(f.pool.available(), buf_count - 1);
  CHECK_EQ(f.dma.live, 1);
  f.dev.release();
  f.drv.poll();
  CHECK_EQ(f.pool.available(), buf_count);
  CHECK_EQ(f.dma.live, 0);
  CHECK_EQ(f.drv.table_stats().abandoned, 1u);
}

TEST_CASE("virtio-blk: a full queue refuses at once; a refused DMA mapping is counted") {
  virtio::blk_config c;
  c.queue_size = 8; // two requests
  fixture f({}, c);
  REQUIRE(f.ok);
  f.dev.hold = true;
  {
    auto a = f.drv.read_blocks(0, 1, f.buffer());
    auto b = f.drv.read_blocks(1, 1, f.buffer());
    REQUIRE(a.await_suspend(std::noop_coroutine()));
    REQUIRE(b.await_suspend(std::noop_coroutine()));
    auto x = f.drv.read_blocks(2, 1, f.buffer());
    CHECK(!x.await_suspend(std::noop_coroutine()));
    auto r = x.await_resume();
    CHECK(r.status.error() == io::error::no_buffer_space);
    CHECK(!r.buffer.empty());
    CHECK_EQ(f.dev.pending(), 2u);
  }
  f.dev.release();
  f.drv.poll();
  f.dma.capacity = 0; // the domain has no mapping left
  CHECK(read_sync(f, 0).error() == io::error::no_buffer_space);
  CHECK(last_thrown == thrown::none); // exhaustion the caller waits out: a value
  CHECK_EQ(f.drv.stats().dma_map_failures, 1u);
  f.dma.capacity = -1;
  CHECK(read_sync(f, 0).has_value());
  CHECK_EQ(f.pool.available(), buf_count);
}

TEST_CASE("virtio-blk: shutdown with requests in flight throws state_conflict (closed) from them "
          "after the reset") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.hold = true;
  io::result<std::size_t> st = 0;
  bool back = false;
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(do_write(f.drv, filled(f, 1024, 1), 0, io::block_write::none, st, back), &hook);
  const unsigned resets = f.dev.resets;
  f.drv.shutdown();
  REQUIRE(hook.done);
  CHECK_EQ(f.dev.resets, resets + 1);
  CHECK(st.error() == io::error::closed);
  CHECK(last_thrown == thrown::state_conflict);
  CHECK(!back);
  CHECK_EQ(f.pool.available(), buf_count); // the lease went back while it was thrown
  CHECK_EQ(f.dma.live, 0);
  CHECK_EQ(f.dma.live_static, 0);
  CHECK(read_sync(f, 0).error() == io::error::closed);
  CHECK(last_thrown == thrown::state_conflict);
  CHECK(!f.drv.running());
}

namespace {
// Reads until the driver is stopped, starts it again itself, and reads once more.
task<void> restart_and_read(fixture& f, io::result<std::size_t>& again) {
  io::result<std::size_t> first = 1;
  std::uint32_t committed = 0;
  co_await do_read(f.drv, f.buffer(), 0, first, committed);
  f.dev.hold = false;
  if (!first && f.drv.init(f.dev, f.dma, f.dma_memory, {}))
    co_await do_read(f.drv, f.buffer(), 0, again, committed);
}
} // namespace

TEST_CASE("virtio-blk: a program that a shutdown wakes may start the driver again at once") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.hold = true;
  io::result<std::size_t> again = std::unexpected(io::error::canceled), other = again;
  std::uint32_t committed = 0;
  start_detached(restart_and_read(f, again));
  start_detached(do_read(f.drv, f.buffer(), 1, other, committed)); // told after the restart
  f.drv.shutdown();
  CHECK(!other && other.error() == io::error::closed);
  CHECK(f.drv.running());
  CHECK_EQ(f.dma.live_static, 1); // the new start's rings, not taken away again
  for (int i = 0; i < 100; ++i)
    f.drv.poll();
  CHECK(again && *again == 512);
  CHECK_EQ(f.pool.available(), buf_count);
}

TEST_CASE("virtio-blk: a disk that left the bus fails what is in flight, and nothing panics") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.hold = true;
  io::result<std::size_t> st = 0;
  std::uint32_t committed = 0;
  start_detached(do_read(f.drv, f.buffer(), 0, st, committed));
  f.dev.gone = true;
  CHECK(f.drv.check_device()); // all ones has the NEEDS_RESET bit
  CHECK(!f.drv.running());
  CHECK(!st && st.error() == io::error::io_failure);
  CHECK_EQ(f.pool.available(), buf_count);
}

TEST_CASE("virtio-blk: an init on a running driver ends its requests and stops its device") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.hold = true;
  io::result<std::size_t> st = 0;
  bool back = false;
  start_detached(do_write(f.drv, filled(f, 1024, 1), 0, io::block_write::none, st, back));
  sim_blk_device next;
  const unsigned resets = f.dev.resets;
  alignas(64) static std::byte memory[driver::memory_needed(256)];
  REQUIRE(f.drv.init(next, f.dma, memory, {}).has_value());
  CHECK_EQ(f.dev.resets, resets + 1);
  CHECK(st.error() == io::error::closed);
  CHECK(last_thrown == thrown::state_conflict);
  CHECK_EQ(f.pool.available(), buf_count);
  CHECK_EQ(f.dma.live_static, 1);
  CHECK(write_sync(f, 0, 512, 0x5a).has_value());
  CHECK(next.disk[0] == std::byte{0x5a});
  f.drv.shutdown(); // before `next` goes
  CHECK(next.violations.empty());
}

TEST_CASE("virtio-blk: DEVICE_NEEDS_RESET found by check_device fails what is in flight") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(!f.drv.check_device());
  f.dev.hold = true;
  io::result<std::size_t> st = 0;
  std::uint32_t committed = 0;
  start_detached(do_read(f.drv, f.buffer(), 0, st, committed));
  f.dev.enter_needs_reset();
  CHECK(f.drv.check_device());
  CHECK(st.error() == io::error::io_failure);
  CHECK(last_thrown == thrown::io_failure);
  CHECK_EQ(f.drv.stats().needs_reset, 1u);
  CHECK(read_sync(f, 0).error() == io::error::closed);
}

TEST_CASE("virtio-blk: a read-only device refuses writes before they reach it") {
  sim_blk_device::options o;
  o.features |= virtio::blk_feature::ro;
  fixture f(o);
  REQUIRE(f.ok);
  CHECK(f.drv.geometry().read_only);
  CHECK(write_sync(f, 0, 512, 1).error() == io::error::read_only);
  CHECK(last_thrown == thrown::state_conflict);
  CHECK_EQ(f.dev.writes, 0u);
  CHECK(read_sync(f, 0).has_value());
}

TEST_CASE("virtio-blk: initialization failures leave nothing mapped and never DRIVER_OK") {
  using E = virtio::blk_init_error;
  const auto fails = [](sim_blk_device::options o, E want, virtio::blk_config c = {}) {
    fixture f(o, c);
    CHECK(!f.ok);
    CHECK(f.error == want);
    CHECK(!f.dev.driver_ok());
  };
  sim_blk_device::options legacy;
  legacy.features = virtio::blk_feature::flush;
  fails(legacy, E::no_version_1);
  sim_blk_device::options reject;
  reject.reject_features = true;
  fails(reject, E::features_rejected);
  sim_blk_device::options noq;
  noq.queue_max = 0;
  fails(noq, E::queue_unavailable);
  sim_blk_device::options tiny;
  tiny.queue_max = 2;
  fails(tiny, E::no_memory);
  virtio::blk_config vec;
  vec.vector = 9; // the device takes four
  fails({}, E::vector_rejected, vec);
  sim_blk_device::options unstable;
  unstable.config_never_settles = true;
  fails(unstable, E::config_unstable);
  sim_blk_device::options empty;
  empty.capacity_sectors = 0;
  fails(empty, E::bad_geometry);
  sim_blk_device::options stuck;
  stuck.never_resets = true;
  fails(stuck, E::reset_timeout);
}

TEST_CASE("virtio-blk: a size_max below the block size or a seg_max of 0 is refused at init") {
  using E = virtio::blk_init_error;
  for (std::uint32_t size_max : {256u, 511u}) {
    sim_blk_device::options o;
    o.size_max = size_max;
    fixture f(o);
    CHECK(!f.ok);
    CHECK(f.error == E::bad_geometry);
    CHECK(!f.dev.driver_ok());
  }
  {
    sim_blk_device::options o;
    o.blk_size = 4096;
    o.capacity_sectors = 64 * 8;
    o.size_max = 2048;
    fixture f(o);
    CHECK(f.error == E::bad_geometry);
  }
  {
    sim_blk_device::options o;
    o.seg_max = 0;
    fixture f(o);
    CHECK(!f.ok);
    CHECK(f.error == E::bad_geometry);
  }
  // At the bounds: one block a segment, one segment a request.
  sim_blk_device::options o;
  o.size_max = 512;
  o.seg_max = 1;
  fixture f(o);
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.geometry().max_transfer_blocks, 1u);
  CHECK(write_sync(f, 3, 512, 0x42).has_value());
  CHECK(read_sync(f, 3).has_value());
  // Without the features, the fields are not read: 0 there means nothing.
  sim_blk_device::options off;
  off.features &= ~(virtio::blk_feature::size_max | virtio::blk_feature::seg_max);
  off.size_max = 0;
  off.seg_max = 0;
  fixture g(off);
  CHECK(g.ok);
}

TEST_CASE("virtio-blk: valid() says which settings init takes as they are written") {
  using virtio::blk_config;
  CHECK(blk_config{}.valid());
  CHECK((blk_config{.queue_size = 4, .max_transfer_bytes = 512}.valid()));
  CHECK((blk_config{.queue_size = 1024}.valid()));
  for (const std::uint16_t size : std::array<std::uint16_t, 4>{0, 2, 6, 2048})
    CHECK((!blk_config{.queue_size = size}.valid()));
  CHECK((!blk_config{.max_transfer_bytes = 511}.valid()));
  CHECK((fixture({}, {.queue_size = 4}).ok));
  CHECK((!fixture({}, {.queue_size = 2}).ok));
}

TEST_CASE("virtio-blk: the PCI transport reads 32-bit configuration fields") {
  static_assert(virtio::wide_config_transport<virtio::pci_transport>);
  static_assert(io::block_device<driver>);
  static_assert(io::event_source<driver>);
  CHECK(true);
}
