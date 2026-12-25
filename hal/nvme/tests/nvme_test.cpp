// NVMe driver against the simulated controller: initialization (disable, admin queues,
// enable, identify, the active namespace list, queue creation), the block contract
// (volatile cache or not, 4 KiB blocks, a short queue, completions reversed, a doorbell
// stride), PRP lists, FUA, flush, the controller's error statuses, hostile completion
// entries (identifiers not in flight, stale and repeated ones, another queue, a head
// pointer out of range, the stale phase), identify data the driver must refuse, a
// controller that never becomes ready, never disables, never answers or reports a fatal
// status, a full queue, DMA mapping failures, an abandoned request, shutdown with
// requests in flight, and the PCI register window.
#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/nvme/nvme.hpp>
#include <vtr/nvme/testing/sim_controller.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using nvme::testing::host_dma;
using nvme::testing::sim_controller;
using driver = nvme::device<sim_controller, host_dma, 32>;
using small_driver = nvme::device<sim_controller, host_dma, 4>;

TEST_CASE("nvme: each error has words") {
  using nvme::init_error;
  using nvme::namespace_error;
  CHECK_EQ(testing::error_text_fault(init_error::absent, init_error::transfer_too_small), "");
  CHECK_EQ(testing::error_text_fault(namespace_error::inactive, namespace_error::metadata), "");
}

TEST_CASE("nvme: a configuration is valid when each wait looks and a transfer holds a block") {
  CHECK(nvme::config{}.valid());
  CHECK(nvme::config{.max_transfer_bytes = 512}.valid());
  CHECK(!nvme::config{.max_transfer_bytes = 511}.valid());
  CHECK(!nvme::config{.ready_polls = 0}.valid());
  CHECK(!nvme::config{.admin_polls = 0}.valid());
  CHECK(!nvme::config{.shutdown_polls = 0}.valid());
}

namespace {

constexpr std::uint32_t buf_size = 32768, buf_count = 16;

template <class D = driver>
struct fixture {
  using device_type = D;
  explicit fixture(sim_controller::options o = {}, nvme::config c = fast()) : dev(o) {
    auto r = drv.init(dev, dma, dma_memory, c);
    ok = r.has_value();
    if (!r)
      error = r.error();
  }
  ~fixture() {
    drv.shutdown();
    for (const char* v : dev.violations)
      std::fprintf(stderr, "  driver broke a controller rule: %s\n", v);
    CHECK(dev.violations.empty());
    CHECK_EQ(dma.live, 0);
    CHECK_EQ(dma.live_static, 0);
    CHECK_EQ(dma.mismatched, 0);
    CHECK(!dev.dma_on);
  }
  fixture(const fixture&) = delete;
  fixture& operator=(const fixture&) = delete;
  static nvme::config fast() {
    nvme::config c;
    c.ready_polls = 1000;
    c.admin_polls = 1000;
    c.shutdown_polls = 1000;
    return c;
  }
  sim_controller dev;
  host_dma dma;
  alignas(4096) std::byte dma_memory[D::memory_needed];
  alignas(4096) std::byte memory[buffer_pool::memory_required(buf_size, buf_count)];
  buffer_pool pool{memory, buf_size, buf_count};
  D drv;
  bool ok = false;
  nvme::init_error error{};

  D& device() { return drv; }
  lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() { return pool.available(); }
  // Every later command completes with SCT 2 (media), Unrecovered Read Error.
  void fail_device() { dev.force_status = 0x281; }
  bool run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    for (int i = 0; i < 100000 && !hook.done; ++i) {
      if (dev.hold && dev.held() > 0 && i % 3 == 2)
        dev.release();
      drv.poll();
    }
    return hook.done;
  }
};

template <class F>
void contract(F& f) {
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

template <class D>
task<void> do_write(D& d, lease l, std::uint64_t lba, io::block_write o,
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
template <class D>
task<void> do_read(D& d, lease l, std::uint64_t lba, std::uint32_t count,
                   io::result<std::size_t>& out, lease& back) {
  last_thrown = thrown::none;
  try {
    auto c = co_await d.read_blocks(lba, count, std::move(l));
    out = c.status;
    back = std::move(c.buffer);
  } catch (const vtr::failure& e) {
    out = std::unexpected(e.code());
    last_thrown = io::testing::kind_of(e);
  }
}
template <class D>
task<void> do_flush(D& d, io::result<void>& out) {
  last_thrown = thrown::none;
  try {
    out = co_await d.flush();
  } catch (const vtr::failure& e) {
    out = std::unexpected(e.code());
    last_thrown = io::testing::kind_of(e);
  }
}

template <class F>
lease filled(F& f, std::uint32_t bytes, std::uint8_t v) {
  lease l = f.buffer();
  std::memset(l.append(bytes).data(), v, bytes);
  return l;
}
template <class F>
io::result<std::size_t> write_sync(F& f, std::uint64_t lba, std::uint32_t bytes, std::uint8_t v,
                                   io::block_write o = io::block_write::none) {
  io::result<std::size_t> st = std::unexpected(io::error::io_failure);
  bool back = false;
  REQUIRE(f.run(do_write(f.drv, filled(f, bytes, v), lba, o, st, back)));
  CHECK(back == (last_thrown == thrown::none)); // a throw released the lease
  return st;
}
template <class F>
io::result<std::size_t> read_sync(F& f, std::uint64_t lba, std::uint32_t count = 1) {
  io::result<std::size_t> st = std::unexpected(io::error::io_failure);
  lease back;
  REQUIRE(f.run(do_read(f.drv, f.buffer(), lba, count, st, back)));
  CHECK(back.empty() == (last_thrown != thrown::none));
  return st;
}
template <class F>
io::result<void> flush_sync(F& f) {
  io::result<void> st = std::unexpected(io::error::io_failure);
  REQUIRE(f.run(do_flush(f.drv, st)));
  return st;
}

} // namespace

TEST_CASE("nvme: initializes the controller and reports the namespace's geometry") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(f.dev.enabled());
  CHECK(f.dev.io_queues_created());
  CHECK(f.dev.dma_on);
  CHECK_EQ(f.dev.features_number_of_queues, 0u); // one submission and one completion queue
  CHECK_EQ(f.drv.nsid(), 1u);
  CHECK_EQ(f.drv.queue_entries(), 64u);
  const auto g = f.drv.geometry();
  CHECK_EQ(g.block_size, 512u);
  CHECK_EQ(g.block_count, 2048u);
  CHECK_EQ(g.max_transfer_blocks, 256u); // the config's 128 KiB; MDTS 5 allows the same
  CHECK_EQ(g.buffer_alignment, 4u);
  CHECK_EQ(g.queue_depth, 32u);
  CHECK(g.volatile_cache);
  CHECK(g.native_fua);
  CHECK(!g.read_only);
  CHECK(io::valid_geometry(g));
}

TEST_CASE("nvme: MDTS, the queue size and 4 KiB blocks bound the geometry") {
  sim_controller::options o;
  o.mdts = 2; // 16 KiB
  o.mqes = 7; // 8 entries: 7 commands
  o.block_size = 4096;
  o.blocks = 256;
  fixture f(o);
  REQUIRE(f.ok);
  const auto g = f.drv.geometry();
  CHECK_EQ(g.block_size, 4096u);
  CHECK_EQ(g.block_count, 256u);
  CHECK_EQ(g.max_transfer_blocks, 4u);
  CHECK_EQ(g.queue_depth, 7u);
  CHECK_EQ(f.drv.queue_entries(), 8u);
}

TEST_CASE("nvme: passes the block contract (volatile write cache)") {
  fixture f;
  REQUIRE(f.ok);
  contract(f);
  CHECK_EQ(f.drv.in_flight(), 0u);
  CHECK_EQ(f.pool.available(), buf_count);
}

TEST_CASE("nvme: passes the block contract without a volatile cache, flushes not sent") {
  sim_controller::options o;
  o.vwc = false;
  fixture f(o);
  REQUIRE(f.ok);
  CHECK(!f.drv.geometry().volatile_cache);
  contract(f);
  CHECK_EQ(f.dev.flushes, 0u);
  CHECK(f.drv.stats().flushes > 0);
}

TEST_CASE("nvme: passes the block contract with 4 KiB blocks and a doorbell stride") {
  sim_controller::options o;
  o.block_size = 4096;
  o.blocks = 512;
  o.dstrd = 2; // doorbells 16 bytes apart
  fixture f(o);
  REQUIRE(f.ok);
  contract(f);
}

TEST_CASE("nvme: passes the block contract with a queue of four entries") {
  sim_controller::options o;
  o.mqes = 3;
  fixture<small_driver> f(o);
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.geometry().queue_depth, 3u);
  contract(f);
}

TEST_CASE("nvme: passes the block contract with completions held and reversed") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.hold = true;
  f.dev.reverse = true;
  contract(f);
}

TEST_CASE("nvme: a transfer over several pages from a misaligned start uses a PRP list") {
  fixture f;
  REQUIRE(f.ok);
  // 16 blocks (8 KiB) starting 4 bytes into the buffer: three pages, PRP2 a list.
  lease l = f.buffer();
  l.set_region(4, 0);
  std::byte* p = l.append(8192).data();
  for (int i = 0; i < 8192; ++i)
    p[i] = static_cast<std::byte>(i * 13 + 1);
  io::result<std::size_t> st = std::unexpected(io::error::io_failure);
  bool back = false;
  REQUIRE(f.run(do_write(f.drv, std::move(l), 100, io::block_write::none, st, back)));
  REQUIRE(st.has_value());
  CHECK_EQ(*st, 8192u);
  const auto& w = f.dev.io_log.back();
  CHECK_EQ(w.opcode, nvme::io_op::write);
  CHECK_EQ(w.blocks, 16u);
  CHECK_EQ(w.slba, 100u);
  // PRP2 is a list in the driver's memory, not a page of the data.
  CHECK(w.prp2 != 0 && (w.prp2 < w.prp1 || w.prp2 >= w.prp1 + 8192));
  const auto* list = reinterpret_cast<const std::uint64_t*>(w.prp2);
  CHECK_EQ(list[0], (w.prp1 + 4095) / 4096 * 4096);
  CHECK_EQ(list[1], list[0] + 4096);
  for (int i = 0; i < 8192; ++i)
    if (f.dev.media()[100 * 512 + i] != static_cast<std::byte>(i * 13 + 1)) {
      CHECK(false);
      break;
    }
  // Read it back into a buffer also starting 4 bytes in.
  lease r = f.buffer();
  r.set_region(4, 0);
  lease got;
  REQUIRE(f.run(do_read(f.drv, std::move(r), 100, 16, st, got)));
  REQUIRE(st.has_value());
  CHECK_EQ(got.size(), 8192u);
  CHECK(std::memcmp(got.bytes().data(), f.dev.media().data() + 100 * 512, 8192) == 0);
  // Exactly two pages from a page boundary: PRP2 is the second page itself.
  CHECK(write_sync(f, 0, 8192, 3).has_value());
  CHECK(f.dev.io_log.back().prp2 % 4096 == 0 && f.dev.io_log.back().prp2 != 0);
}

TEST_CASE("nvme: a read after bytes a lease holds keeps them behind a bounce pool") {
  fixture f;
  REQUIRE(f.ok);
  f.dma.bounce = true;
  REQUIRE(write_sync(f, 7, 512, 0x22).has_value());
  io::result<std::size_t> st = std::unexpected(io::error::io_failure);
  lease got;
  REQUIRE(f.run(do_read(f.drv, filled(f, 512, 0x11), 7, 1, st, got)));
  REQUIRE(st.has_value());
  REQUIRE(got.size() == 1024u);
  CHECK(got.bytes()[0] == std::byte{0x11} && got.bytes()[511] == std::byte{0x11});
  CHECK(got.bytes()[512] == std::byte{0x22} && got.bytes()[1023] == std::byte{0x22});
  // One in flight at a shutdown: unmapped as it was mapped (the fixture checks).
  f.dev.hold = true;
  start_detached(do_read(f.drv, filled(f, 512, 0x11), 7, 1, st, got));
  f.drv.shutdown();
  CHECK(!st.has_value());
}

TEST_CASE("nvme: a FUA write sets the FUA bit; a plain write and a flush do not") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(write_sync(f, 5, 512, 1, io::block_write::fua).has_value());
  CHECK(f.dev.io_log.back().fua);
  CHECK(write_sync(f, 6, 512, 1).has_value());
  CHECK(!f.dev.io_log.back().fua);
  CHECK(flush_sync(f).has_value());
  CHECK_EQ(f.dev.io_log.back().opcode, nvme::io_op::flush);
  CHECK_EQ(f.dev.io_log.back().nsid, 1u);
  CHECK_EQ(f.dev.flushes, 1u);
  CHECK_EQ(f.drv.stats().fua_writes, 1u);
}

TEST_CASE("nvme: failure statuses throw from the request; the controller keeps serving") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.force_status = 0x281; // SCT 2 (media), Unrecovered Read Error
  auto r = read_sync(f, 0);
  CHECK(!r && r.error() == io::error::io_failure);
  CHECK(last_thrown == thrown::io_failure);
  f.dev.force_status = nvme::sc_invalid_opcode;
  auto w = write_sync(f, 0, 512, 1);
  CHECK(!w && w.error() == io::error::unsupported);
  CHECK(last_thrown == thrown::invalid_argument);
  f.dev.force_status = nvme::sc_write_protected; // protected after init: a read-only state
  w = write_sync(f, 0, 512, 1);
  CHECK(!w && w.error() == io::error::read_only);
  CHECK(last_thrown == thrown::state_conflict);
  f.dev.force_status = 0x4000; // DNR alone: still a success status
  CHECK(read_sync(f, 0).has_value());
  f.dev.force_status = -1;
  CHECK(read_sync(f, 0).has_value());
  CHECK_EQ(f.drv.stats().io_errors, 1u);
  CHECK_EQ(f.drv.stats().unsupported, 2u);
  CHECK_EQ(f.pool.available(), buf_count);
}

TEST_CASE("nvme: a write-protected namespace is read-only; writes are refused before submission") {
  sim_controller::options o;
  o.write_protected = true;
  fixture f(o);
  REQUIRE(f.ok);
  CHECK(f.drv.geometry().read_only);
  const auto before = f.dev.io_log.size();
  auto w = write_sync(f, 0, 512, 1);
  CHECK(!w && w.error() == io::error::read_only);
  CHECK(last_thrown == thrown::state_conflict);
  CHECK_EQ(f.dev.io_log.size(), before);
  CHECK(read_sync(f, 0).has_value());
}

TEST_CASE("nvme: completions naming no command in flight, or another queue, are ignored") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.hold = true;
  io::result<std::size_t> st = std::unexpected(io::error::io_failure);
  lease back;
  bool done = false;
  struct hook_t : detached_hook {
    bool* done;
  } hook;
  hook.done = &done;
  hook.on_done = [](detached_hook* h) noexcept { *static_cast<hook_t*>(h)->done = true; };
  start_detached(do_read(f.drv, f.buffer(), 3, 1, st, back), &hook);
  f.drv.poll();
  REQUIRE(!done);
  // The command is tag 0 of generation 1: cid 0x20 with 5 tag bits. Forgeries: a tag not
  // in flight, tag 0 with another generation, the right cid on queue 0 and on queue 2.
  const std::uint16_t head = f.dev.sq_head(1);
  f.dev.inject(0x0001 | 0x20, 1, head, 0);
  f.dev.inject(0x0000 | 0x40, 1, head, 0);
  f.dev.inject(0x20, 0, head, 0);
  f.dev.inject(0x20, 2, head, 0);
  f.dev.inject(0xffff, 1, head, 0);
  f.drv.poll();
  CHECK(!done);
  CHECK_EQ(f.drv.stats().bad_cid, 3u);
  CHECK_EQ(f.drv.stats().bad_sq_id, 2u);
  f.dev.release();
  f.drv.poll();
  CHECK(done);
  CHECK(st.has_value());
  // The real completion again, now stale: ignored.
  f.dev.inject(0x20, 1, head, 0);
  f.drv.poll();
  CHECK_EQ(f.drv.stats().bad_cid, 4u);
  CHECK(read_sync(f, 3).has_value());
}

TEST_CASE("nvme: a submission head pointer outside the commands submitted is not taken") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(read_sync(f, 0).has_value()); // tail 1, head 1
  // A head of 40 would claim entries never submitted: the queue would look empty past them.
  f.dev.inject(0x7ff, 1, 40, 0);
  f.dev.inject(0x7ff, 1, 64, 0);
  f.drv.poll();
  CHECK_EQ(f.drv.stats().bad_sq_head, 2u);
  CHECK(read_sync(f, 1).has_value());
}

TEST_CASE("nvme: an entry with the stale phase is not taken; the same slot with the right one is") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.stale_phase = true;
  io::result<std::size_t> st = std::unexpected(io::error::io_failure);
  lease back;
  bool done = false;
  struct hook_t : detached_hook {
    bool* done;
  } hook;
  hook.done = &done;
  hook.on_done = [](detached_hook* h) noexcept { *static_cast<hook_t*>(h)->done = true; };
  start_detached(do_read(f.drv, f.buffer(), 9, 1, st, back), &hook);
  for (int i = 0; i < 100; ++i)
    f.drv.poll();
  CHECK(!done); // the controller wrote the entry with the old phase: not new
  CHECK_EQ(f.drv.stats().bad_cid, 0u);
  f.dev.stale_phase = false;
  // The controller rewrites the same slot, now with the current phase: taken.
  f.dev.rewind_completion_tail();
  f.dev.inject(0x20, 1, f.dev.sq_head(1), 0);
  f.drv.poll();
  CHECK(done);
  CHECK(st.has_value());
}

TEST_CASE("nvme: a full completion queue of forged entries is taken one lap per poll") {
  fixture f;
  REQUIRE(f.ok);
  for (int i = 0; i < 63; ++i)
    f.dev.inject(0x7ff, 1, 0, 0);
  CHECK(f.drv.poll());
  CHECK_EQ(f.drv.stats().bad_cid, 63u);
  CHECK(!f.drv.poll());
  // The phase flipped with the wrap of the head; the device's view agrees.
  CHECK(read_sync(f, 0).has_value());
  CHECK(write_sync(f, 1, 512, 2).has_value());
}

TEST_CASE("nvme: the queue refuses a request past its depth with no_buffer_space") {
  sim_controller::options o;
  o.mqes = 3;
  fixture<small_driver> f(o);
  REQUIRE(f.ok);
  f.dev.hold = true;
  io::result<std::size_t> st[4];
  lease back[4];
  for (int i = 0; i < 4; ++i)
    start_detached(do_read(f.drv, f.buffer(), static_cast<std::uint64_t>(i), 1, st[i], back[i]));
  CHECK_EQ(f.drv.in_flight(), 3u);
  CHECK(!st[3] && st[3].error() == io::error::no_buffer_space);
  CHECK(!back[3].empty());
  f.dev.release();
  f.drv.poll();
  for (int i = 0; i < 3; ++i)
    CHECK(st[i].has_value() && *st[i] == 512u);
}

TEST_CASE("nvme: with a queue larger than the depth, the tags bound the requests in flight") {
  fixture<small_driver> f; // 64 entries offered, 8 used, 4 tags
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.queue_entries(), 8u);
  CHECK_EQ(f.drv.geometry().queue_depth, 4u);
  f.dev.hold = true;
  io::result<std::size_t> st[5];
  lease back[5];
  for (int i = 0; i < 5; ++i) {
    st[i] = std::unexpected(io::error::io_failure);
    start_detached(do_read(f.drv, f.buffer(), static_cast<std::uint64_t>(i), 1, st[i], back[i]));
  }
  CHECK_EQ(f.drv.in_flight(), 4u);
  CHECK(!st[4] && st[4].error() == io::error::no_buffer_space);
  f.dev.release();
  f.drv.poll();
  for (int i = 0; i < 4; ++i)
    CHECK(st[i].has_value() && *st[i] == 512u);
}

TEST_CASE("nvme: a lease the DMA domain cannot map is refused with no_buffer_space") {
  fixture f;
  REQUIRE(f.ok);
  f.dma.capacity = 0;
  const auto before = f.dev.io_log.size();
  auto r = read_sync(f, 0);
  CHECK(!r && r.error() == io::error::no_buffer_space);
  CHECK_EQ(f.drv.stats().dma_map_failures, 1u);
  CHECK_EQ(f.dev.io_log.size(), before);
  f.dma.capacity = -1;
  CHECK(read_sync(f, 0).has_value());
}

TEST_CASE("nvme: an abandoned request keeps its lease until the controller answers") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.hold = true;
  {
    auto aw = f.drv.read_blocks(0, 1, f.buffer());
    REQUIRE(!aw.await_ready());
    REQUIRE(aw.await_suspend(std::noop_coroutine()));
  } // the awaiter is gone; the slot keeps the lease
  CHECK_EQ(f.pool.available(), buf_count - 1);
  CHECK_EQ(f.dma.live, 1);
  f.dev.release();
  f.drv.poll();
  CHECK_EQ(f.pool.available(), buf_count);
  CHECK_EQ(f.dma.live, 0);
  CHECK_EQ(f.drv.in_flight(), 0u);
}

TEST_CASE("nvme: shutdown notifies the controller and throws state_conflict (closed) from what "
          "is in flight") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.hold = true;
  io::result<std::size_t> st = io::result<std::size_t>{1};
  lease back;
  start_detached(do_read(f.drv, f.buffer(), 0, 1, st, back));
  f.drv.shutdown();
  CHECK(f.dev.shutdown_notified);
  CHECK(!f.dev.enabled());
  CHECK(!f.dev.dma_on);
  CHECK(!st && st.error() == io::error::closed);
  CHECK(last_thrown == thrown::state_conflict);
  CHECK(back.empty());
  CHECK_EQ(f.pool.available(), buf_count); // back in its pool while it was thrown
  auto r = read_sync(f, 0);
  CHECK(!r && r.error() == io::error::closed);
  CHECK(last_thrown == thrown::state_conflict);
}

namespace {
// Reads until the driver is stopped, starts it again itself, and reads once more.
task<void> restart_and_read(fixture<>& f, io::result<std::size_t>& again) {
  io::result<std::size_t> first = io::result<std::size_t>{1};
  lease back;
  co_await do_read(f.drv, f.buffer(), 0, 1, first, back);
  f.dev.hold = false;
  if (!first && f.drv.init(f.dev, f.dma, f.dma_memory, fixture<>::fast()))
    co_await do_read(f.drv, f.buffer(), 0, 2, again, back);
}
} // namespace

TEST_CASE("nvme: a program that a shutdown wakes may start the driver again at once") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.hold = true;
  io::result<std::size_t> again = std::unexpected(io::error::canceled), other = again;
  lease back;
  start_detached(restart_and_read(f, again));
  start_detached(do_read(f.drv, f.buffer(), 7, 1, other, back)); // told after the restart
  f.drv.shutdown();
  CHECK(!other && other.error() == io::error::closed);
  CHECK(f.drv.running());
  CHECK_EQ(f.drv.in_flight(), 1u);
  for (int i = 0; i < 100; ++i)
    f.drv.poll();
  CHECK(again && *again == 1024);
  CHECK_EQ(f.pool.available(), buf_count);
}

TEST_CASE(
    "nvme: a stuck controller that will not disable has its DMA stopped before buffers go back") {
  sim_controller::options o;
  o.never_disable = true;
  fixture f(o);
  REQUIRE(f.ok);
  f.dev.stall = true; // commands are fetched and never answered
  io::result<std::size_t> st = io::result<std::size_t>{1};
  lease back;
  start_detached(do_read(f.drv, f.buffer(), 0, 1, st, back));
  for (int i = 0; i < 1000; ++i)
    f.drv.poll();
  CHECK_EQ(f.drv.in_flight(), 1u);
  f.drv.shutdown();
  CHECK(f.dev.enabled()); // it never disabled...
  CHECK(!f.dev.dma_on);   // ...but it can no longer reach memory
  CHECK(!st && st.error() == io::error::closed);
  CHECK(back.empty()); // released while thrown, after the DMA stopped
  CHECK_EQ(f.pool.available(), buf_count);
  f.dev.stall = false;
  f.dev.inject(0x20, 1, 0, 0); // a late answer cannot be written
  CHECK_EQ(f.dev.posted_after_stop, 1u);
}

TEST_CASE("nvme: check_device stops a controller with a fatal status") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.hold = true;
  io::result<std::size_t> st = io::result<std::size_t>{1};
  lease back;
  start_detached(do_read(f.drv, f.buffer(), 0, 1, st, back));
  CHECK(!f.drv.check_device());
  f.dev.set_fatal();
  CHECK(f.drv.check_device());
  CHECK(!st && st.error() == io::error::io_failure);
  CHECK(last_thrown == thrown::io_failure);
  CHECK_EQ(f.drv.stats().fatal, 1u);
  CHECK(!f.drv.running());
}

TEST_CASE("nvme: init fails, bounded, on a controller that never becomes ready") {
  sim_controller::options o;
  o.never_ready = true;
  fixture f(o);
  CHECK(!f.ok);
  CHECK(f.error == nvme::init_error::ready_timeout);
  CHECK(f.dev.reads < 2000u);
}

TEST_CASE("nvme: init fails on a controller that reports a fatal status when enabled") {
  sim_controller::options o;
  o.fatal_on_enable = true;
  fixture f(o);
  CHECK(!f.ok);
  CHECK(f.error == nvme::init_error::controller_fatal);
}

TEST_CASE("nvme: init fails, bounded, on a controller that never answers an admin command") {
  sim_controller::options o;
  o.ignore_admin = true;
  fixture f(o);
  CHECK(!f.ok);
  CHECK(f.error == nvme::init_error::admin_timeout);
  // admin_polls (1000 here) is a time: each turn of the wait reads a register.
  CHECK(f.dev.reads >= 1000u);
  CHECK(f.dev.reads < 1100u);
}

TEST_CASE("nvme: init ends at once when the controller fails or goes away in an admin command") {
  sim_controller::options broken;
  broken.fatal_in_admin = true;
  fixture f(broken);
  CHECK(!f.ok);
  CHECK(f.error == nvme::init_error::controller_fatal);
  CHECK(f.dev.reads < 100u);

  sim_controller::options pulled;
  pulled.gone_in_admin = true;
  fixture g(pulled);
  CHECK(!g.ok);
  CHECK(g.error == nvme::init_error::absent);
  CHECK(g.dev.reads < 100u);
}

TEST_CASE("nvme: stray admin completions are skipped; a failed admin command fails init") {
  {
    sim_controller::options o;
    o.stray_admin = true;
    fixture f(o);
    CHECK(f.ok);
    CHECK(f.drv.stats().stray_admin >= 5u);
  }
  {
    sim_controller::options o;
    o.admin_fail_opcode = nvme::admin_op::create_sq;
    fixture f(o);
    CHECK(!f.ok);
    CHECK(f.error == nvme::init_error::admin_failed);
  }
}

TEST_CASE("nvme: init fails on a controller that is absent, or not one this driver can use") {
  {
    sim_controller::options o;
    o.absent = true;
    fixture f(o);
    CHECK(f.error == nvme::init_error::absent);
  }
  {
    sim_controller::options o;
    o.nvm = false;
    fixture f(o);
    CHECK(f.error == nvme::init_error::no_nvm_command_set);
  }
  {
    sim_controller::options o;
    o.mps_min = 1;
    fixture f(o);
    CHECK(f.error == nvme::init_error::no_4k_pages);
  }
  {
    sim_controller::options o;
    o.mqes = 0;
    fixture f(o);
    CHECK(f.error == nvme::init_error::bad_capabilities);
  }
  {
    sim_controller::options o;
    o.sqes = 0x77; // needs 128-byte entries
    fixture f(o);
    CHECK(f.error == nvme::init_error::entry_size);
  }
}

TEST_CASE("nvme: init refuses a doorbell stride that puts the I/O doorbells past the mapped "
          "registers") {
  for (std::uint8_t dstrd : {std::uint8_t{9}, std::uint8_t{10}, std::uint8_t{15}}) {
    sim_controller::options o;
    o.window = 0x2000; // the smallest BAR pci_registers maps
    o.dstrd = dstrd;
    fixture f(o);
    CHECK(!f.ok);
    CHECK(f.error == nvme::init_error::doorbells_unmapped);
    CHECK_EQ(f.dev.admin_commands, 0u);
  }
  // Stride 8: the completion doorbell of queue 1 is the window's last word.
  sim_controller::options o;
  o.window = 0x2000;
  o.dstrd = 8;
  fixture f(o);
  REQUIRE(f.ok);
  CHECK(read_sync(f, 0).has_value());
}

TEST_CASE("nvme: init refuses an MDTS smaller than one block; one block is enough") {
  {
    sim_controller::options o;
    o.block_size = 16384;
    o.blocks = 64;
    o.mdts = 1; // 8 KiB
    fixture f(o);
    CHECK(!f.ok);
    CHECK(f.error == nvme::init_error::transfer_too_small);
  }
  sim_controller::options o;
  o.block_size = 8192;
  o.blocks = 64;
  o.mdts = 1;
  fixture f(o);
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.geometry().max_transfer_blocks, 1u);
  CHECK(read_sync(f, 0).has_value());
}

TEST_CASE("nvme: the namespace is the first active one, or the one named") {
  {
    sim_controller::options o;
    o.nsid = 7;
    fixture f(o);
    REQUIRE(f.ok);
    CHECK_EQ(f.drv.nsid(), 7u);
    CHECK(read_sync(f, 0).has_value());
    CHECK_EQ(f.dev.io_log.back().nsid, 7u);
  }
  {
    sim_controller::options o;
    o.no_active_namespaces = true;
    fixture f(o);
    CHECK(f.error == nvme::init_error::no_namespace);
  }
  {
    nvme::config c = fixture<>::fast();
    c.nsid = 2; // inactive: Identify Namespace returns zeros
    fixture f({}, c);
    CHECK(f.error == nvme::init_error::no_namespace);
  }
}

TEST_CASE(
    "nvme: identify namespace data with metadata, a bad block size or format index is refused") {
  {
    sim_controller::options o;
    o.metadata = 8;
    fixture f(o);
    CHECK(f.error == nvme::init_error::unsupported_format);
  }
  {
    sim_controller::options o;
    o.flbas_index = 1; // past NLBAF 0
    fixture f(o);
    CHECK(f.error == nvme::init_error::bad_format);
  }
  for (std::uint32_t lbads : {8u, 17u}) {
    alignas(8) std::byte page[4096]{};
    nvme::detail::put64(page, 100);
    nvme::detail::put32(page + 128, lbads << 16);
    const auto r = nvme::parse_identify_namespace(std::span<const std::byte, 4096>(page, 4096));
    CHECK(!r && r.error() == nvme::namespace_error::bad_format);
  }
}

TEST_CASE("nvme: identify parsing reads the fields where the specification puts them") {
  alignas(8) std::byte c[4096]{};
  c[77] = std::byte{6};
  c[512] = std::byte{0x66};
  c[513] = std::byte{0x44};
  nvme::detail::put32(c + 516, 3);
  c[525] = std::byte{1};
  const auto ci = nvme::parse_identify_controller(std::span<const std::byte, 4096>(c, 4096));
  CHECK_EQ(ci.mdts, 6u);
  CHECK_EQ(ci.sq_entry_min, 6u);
  CHECK_EQ(ci.sq_entry_max, 6u);
  CHECK_EQ(ci.cq_entry_min, 4u);
  CHECK_EQ(ci.namespaces, 3u);
  CHECK(ci.volatile_cache);
  // A namespace of 17 formats: FLBAS bits 6:5 extend the index (here format 17).
  alignas(8) std::byte n[4096]{};
  nvme::detail::put64(n, 1000);
  n[25] = std::byte{17};
  n[26] = std::byte{0x21}; // bits 3:0 = 1, bits 6:5 = 1: index 17
  n[99] = std::byte{1};
  nvme::detail::put32(n + 128 + 4 * 17, 12u << 16);
  const auto ns = nvme::parse_identify_namespace(std::span<const std::byte, 4096>(n, 4096));
  REQUIRE(ns.has_value());
  CHECK_EQ(ns->blocks, 1000u);
  CHECK_EQ(ns->block_size, 4096u);
  CHECK(ns->write_protected);
  const auto e = nvme::decode_completion(7, 0x00010005, 0x80000000u | (1u << 16) | 0x1234);
  CHECK_EQ(e.result, 7u);
  CHECK_EQ(e.sq_head, 5u);
  CHECK_EQ(e.sq_id, 1u);
  CHECK_EQ(e.cid, 0x1234u);
  CHECK(e.phase);
  CHECK_EQ(e.status, 0x4000u); // DNR
  CHECK(e.success());
}

TEST_CASE("nvme: init takes over an enabled controller by disabling it first") {
  sim_controller dev;
  host_dma dma;
  alignas(4096) static std::byte mem[driver::memory_needed];
  {
    driver first;
    REQUIRE(first.init(dev, dma, mem, fixture<>::fast()).has_value());
    // `first` is dropped without... its destructor shuts down. Enable by hand to model
    // firmware that left the controller running.
  }
  dev.write32(nvme::reg::cc, nvme::cc_bits::enable);
  dev.start_dma();
  CHECK(dev.enabled());
  driver second;
  REQUIRE(second.init(dev, dma, mem, fixture<>::fast()).has_value());
  CHECK(dev.io_queues_created());
  second.shutdown();
  CHECK_EQ(dma.live_static, 0);
  CHECK(dev.violations.empty());
}

namespace {
// A configuration space with one function: an NVMe controller (or not) whose BAR0 is a
// 16 KiB 64-bit memory BAR at 0xfe000000.
struct fake_config {
  std::uint32_t space[64]{};
  std::uint32_t bar0_mask = ~std::uint32_t{0x3fff};
  bool sizing0 = false, sizing1 = false;
  std::uint32_t read32(pci::address a, std::uint16_t off) {
    if (a.bus || a.device || a.function)
      return ~0u;
    if (off == pci::reg::bar0 && sizing0)
      return bar0_mask | 0x4;
    if (off == pci::reg::bar0 + 4 && sizing1)
      return ~0u;
    return space[off / 4];
  }
  void write32(pci::address a, std::uint16_t off, std::uint32_t v) {
    if (a.bus || a.device || a.function)
      return;
    if (off == pci::reg::bar0) {
      sizing0 = v == ~0u;
      if (!sizing0)
        space[off / 4] = v;
      return;
    }
    if (off == pci::reg::bar0 + 4) {
      sizing1 = v == ~0u;
      if (!sizing1)
        space[off / 4] = v;
      return;
    }
    space[off / 4] = v;
  }
};
} // namespace

TEST_CASE("nvme: the PCI register window maps BAR0 of an NVMe function and bounds accesses") {
  fake_config cfg;
  cfg.space[0] = 0x00101b36;        // QEMU's NVMe: vendor 1b36, device 0010
  cfg.space[2] = 0x01080200;        // class 01, subclass 08, interface 02, revision 0
  cfg.space[4] = 0xfe000000u | 0x4; // 64-bit memory BAR
  cfg.space[5] = 0;
  pci::device<fake_config> d(cfg, {});
  alignas(4096) static std::uint32_t regs[4096]{}; // 16 KiB
  std::uint64_t mapped_at = 0, mapped_len = 0;
  auto map = [&](phys_addr p, std::uint64_t len) -> volatile void* {
    mapped_at = p.value;
    mapped_len = len;
    return regs;
  };
  nvme::pci_registers<fake_config> r;
  REQUIRE(r.probe(d, pci::host_bridge::identity(), map));
  CHECK_EQ(mapped_at, 0xfe000000u);
  CHECK_EQ(mapped_len, 16384u);
  const std::uint16_t command = d.read16(pci::reg::command);
  CHECK((command & pci::cmd::memory) != 0);
  CHECK((command & pci::cmd::bus_master) == 0); // not before start_dma
  r.start_dma();
  CHECK((d.read16(pci::reg::command) & pci::cmd::bus_master) != 0);
  r.stop_dma();
  CHECK((d.read16(pci::reg::command) & pci::cmd::bus_master) == 0);
  regs[0x1c / 4] = 1;
  CHECK_EQ(r.read32(0x1c), 1u);
  CHECK_EQ(r.read32(16384), ~0u); // past the window: all ones
  CHECK_EQ(r.read32(2), ~0u);     // misaligned
  r.write32(16384, 5);            // dropped
  r.write32(0x1000, 9);
  CHECK_EQ(regs[0x1000 / 4], 9u);
  // Not NVMe (a SATA controller): refused.
  cfg.space[2] = 0x01060100;
  nvme::pci_registers<fake_config> other;
  CHECK(!other.probe(d, pci::host_bridge::identity(), map));
  // NVMe behind a bridge window that does not hold the BAR: refused.
  cfg.space[2] = 0x01080200;
  pci::host_bridge narrow;
  narrow.add({bus_addr{0x80000000}, phys_addr{0x80000000}, 0x1000});
  nvme::pci_registers<fake_config> unreachable;
  CHECK(!unreachable.probe(d, narrow, map));
}

namespace {
// Two NVMe functions for one pci_registers, each with its own register memory.
struct two_functions {
  fake_config first_cfg, second_cfg;
  pci::device<fake_config> first{first_cfg, {}}, second{second_cfg, {}};
  std::vector<std::uint32_t> first_regs = std::vector<std::uint32_t>(4096),
                             second_regs = std::vector<std::uint32_t>(4096);
  nvme::pci_registers<fake_config> regs;
  two_functions() {
    for (fake_config* c : {&first_cfg, &second_cfg}) {
      c->space[2] = 0x01080200;
      c->space[4] = (c == &first_cfg ? 0xfe000000u : 0xfd000000u) | 0x4;
    }
    first_regs[7] = 1;
    second_regs[7] = 2;
  }
  bool probe(pci::device<fake_config>& d) {
    return regs.probe(
        d, pci::host_bridge::identity(), [this](phys_addr p, std::uint64_t) -> volatile void* {
          return p.value == 0xfe000000u ? first_regs.data() : second_regs.data();
        });
  }
  static bool masters(pci::device<fake_config>& d) {
    return (d.read16(pci::reg::command) & pci::cmd::bus_master) != 0;
  }
};
} // namespace

TEST_CASE("nvme: a refused probe leaves no controller, and a second one means the new one") {
  two_functions two;
  REQUIRE(two.probe(two.first));
  CHECK_EQ(two.regs.read32(0x1c), 1u);
  REQUIRE(two.probe(two.second));
  CHECK_EQ(two.regs.read32(0x1c), 2u);
  two.first_cfg.space[2] = 0x01060100; // a SATA controller
  CHECK(!two.probe(two.first));
  CHECK_EQ(two.regs.read32(0x1c), ~0u);
  CHECK_EQ(two.regs.mapped(), 0u);
  two.regs.start_dma(); // no device to turn bus mastering on for
  CHECK(!two_functions::masters(two.first));
  CHECK(!two_functions::masters(two.second));
}

TEST_CASE("nvme: a probe under a driver whose DMA is on panics, and is taken after stop_dma") {
  two_functions two;
  REQUIRE(two.probe(two.first));
  two.regs.start_dma(); // as device::init does
  CHECK(testing::panics([&] { (void)two.probe(two.second); }));
  two.regs.stop_dma(); // as device::shutdown does
  CHECK(!two_functions::masters(two.first));
  CHECK(two.probe(two.second));
}
