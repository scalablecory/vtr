// block: the simulated device against the block contract (write-back and write-through,
// aligned, limited, out-of-order), its fault injection (power loss: lost, torn in any
// arrangement and reordered unflushed writes, those larger than the log too; flushed and
// FUA writes kept; bit flips; failing ranges; a stalled device; a full queue) and the
// slice view. Also the mark that lets a demo overwrite a disk.
#include <vtr/block/legacy.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/block/slice.hpp>
#include <vtr/block/testing/overwrite_mark.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

#include <vector>

using namespace vtr;
using block::memory_device;
using block::memory_options;
using block::power_faults;

namespace {

constexpr std::uint32_t buf_size = 32768;
constexpr std::uint32_t buf_count = 12;

// Buffers aligned to 4096, as the contract asks.
struct aligned_pool {
  alignas(4096) std::byte memory[buffer_pool::memory_required(buf_size, buf_count)];
  buffer_pool pool{memory, buf_size, buf_count};
};

template <class D>
bool drive(D& d, task<void> t) {
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(std::move(t), &hook);
  for (int i = 0; i < 100000 && !hook.done; ++i)
    d.poll();
  return hook.done;
}

// A device of `blocks` blocks with its own storage.
template <std::size_t Q = 8, std::size_t P = 64>
struct mem_fixture {
  explicit mem_fixture(memory_options o = {}, std::size_t blocks = 256,
                       std::size_t log_blocks = 128)
      : media(blocks * o.block_size), cache(o.volatile_cache ? blocks * o.block_size : 0),
        log(log_blocks * o.block_size), dev(o, media, cache, log) {}
  using device_type = memory_device<Q, P>;
  std::vector<std::byte> media, cache, log;
  memory_device<Q, P> dev;
  aligned_pool buffers;
  device_type& device() { return dev; }
  lease buffer() { return buffers.pool.try_acquire(); }
  std::size_t buffers_free() { return buffers.pool.available(); }
  bool run(task<void> t) { return drive(dev, std::move(t)); }
  void lose_unflushed() {
    dev.power_cut(block::lose_every_unflushed_write);
    dev.power_on();
  }
  void fail_device() { dev.fail_next(~std::uint32_t{0}); }
};

template <class F>
void contract_case(F& f, const char* name) {
  const auto r = io::testing::run_block_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  block contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                 r.expr);
  CHECK(r.ok());
}
template <class F>
void whole_contract(F& f) {
  for (const char* name : io::testing::block_case_names)
    contract_case(f, name);
}

// Synchronous helpers over a device, for the fault tests. The device throws its failures
// (decision 0096): each helper returns a thrown failure's code as its status, and its kind
// in `kind` when given (thrown::none when nothing was thrown).
using io::testing::thrown;
template <class F>
io::result<std::size_t> write_sync(F& f, std::uint64_t lba, std::uint32_t count, std::uint8_t v,
                                   io::block_write o = io::block_write::none,
                                   thrown* kind = nullptr) {
  io::result<std::size_t> out = std::unexpected(io::error::io_failure);
  thrown k = thrown::none;
  struct body {
    static task<void> run(F& f, std::uint64_t lba, std::uint32_t count, std::uint8_t v,
                          io::block_write o, io::result<std::size_t>& out, thrown& k) {
      lease l = f.buffer();
      std::memset(l.append(count * f.device().geometry().block_size).data(), v,
                  count * f.device().geometry().block_size);
      try {
        auto c = co_await f.device().write_blocks(lba, std::move(l), {}, o);
        out = c.status;
      } catch (const vtr::failure& e) {
        out = std::unexpected(e.code());
        k = io::testing::kind_of(e);
      }
    }
  };
  REQUIRE(f.run(body::run(f, lba, count, v, o, out, k)));
  if (kind)
    *kind = k;
  return out;
}
template <class F>
io::result<void> flush_sync(F& f, thrown* kind = nullptr) {
  io::result<void> out = std::unexpected(io::error::io_failure);
  thrown k = thrown::none;
  struct body {
    static task<void> run(F& f, io::result<void>& out, thrown& k) {
      try {
        out = co_await f.device().flush();
      } catch (const vtr::failure& e) {
        out = std::unexpected(e.code());
        k = io::testing::kind_of(e);
      }
    }
  };
  REQUIRE(f.run(body::run(f, out, k)));
  if (kind)
    *kind = k;
  return out;
}
// Block `lba` as reads see it.
template <class F>
std::vector<std::byte> read_sync(F& f, std::uint64_t lba, io::result<std::size_t>* status = nullptr,
                                 thrown* kind = nullptr) {
  std::vector<std::byte> out;
  io::result<std::size_t> st = std::unexpected(io::error::io_failure);
  thrown k = thrown::none;
  struct body {
    static task<void> run(F& f, std::uint64_t lba, std::vector<std::byte>& out,
                          io::result<std::size_t>& st, thrown& k) {
      try {
        auto c = co_await f.device().read_blocks(lba, 1, f.buffer());
        st = c.status;
        if (c.status)
          out.assign(c.buffer.bytes().begin(), c.buffer.bytes().end());
      } catch (const vtr::failure& e) {
        st = std::unexpected(e.code());
        k = io::testing::kind_of(e);
      }
    }
  };
  REQUIRE(f.run(body::run(f, lba, out, st, k)));
  if (status)
    *status = st;
  if (kind)
    *kind = k;
  return out;
}
// Block `lba` of the media (what a power cut left).
template <class F>
std::span<const std::byte> media_block(F& f, std::uint64_t lba) {
  const std::uint32_t bs = f.dev.geometry().block_size;
  return f.dev.media().subspan(lba * bs, bs);
}
bool all_are(std::span<const std::byte> b, std::uint8_t v) {
  for (auto x : b)
    if (x != std::byte{v})
      return false;
  return true;
}

} // namespace

TEST_CASE("block: the simulated device passes the block contract (write-back cache)") {
  mem_fixture<> f;
  whole_contract(f);
  CHECK_EQ(f.dev.in_flight(), 0u);
  CHECK_EQ(f.buffers.pool.available(), buf_count);
}

TEST_CASE("block: the simulated device passes the block contract (write-through, 4096-byte "
          "blocks, aligned, 3-block transfers, shuffled completions)") {
  memory_options o;
  o.volatile_cache = false;
  o.block_size = 4096;
  o.buffer_alignment = 4096;
  o.max_transfer_blocks = 3;
  o.shuffle_completions = true;
  o.seed = 7;
  mem_fixture<> f(o, 64, 0);
  whole_contract(f);
  CHECK(!f.dev.geometry().volatile_cache);
}

TEST_CASE("block: the simulated device passes the block contract with a queue of one and "
          "cancels that do not abort") {
  memory_options o;
  o.cancel_aborts = false;
  mem_fixture<1, 4> f(o, 64, 8);
  whole_contract(f);
}

namespace {
// A slice of a mem_fixture's device, as a contract fixture.
struct slice_fixture {
  using device_type = block::slice<memory_device<>>;
  mem_fixture<>& outer;
  device_type& window;
  device_type& device() { return window; }
  lease buffer() { return outer.buffer(); }
  std::size_t buffers_free() { return outer.buffers_free(); }
  bool run(task<void> t) { return drive(outer.dev, std::move(t)); }
  void lose_unflushed() { outer.lose_unflushed(); }
};
} // namespace

TEST_CASE("block: a slice passes the block contract and renumbers its window") {
  mem_fixture<> f({}, 512);
  block::slice<memory_device<>> s(f.dev, 100, 200);
  slice_fixture sf{f, s};
  whole_contract(sf);
  CHECK_EQ(s.geometry().block_count, 200u);
  // Block 0 of the slice is block 100 of the device; nothing outside the window changed.
  REQUIRE(write_sync(sf, 0, 1, 0xab));
  CHECK(all_are(read_sync(f, 100), 0xab));
  CHECK(all_are(read_sync(f, 99), 0));
  CHECK(all_are(read_sync(f, 300), 0));
  // A request leaving the window is refused, not cut short or wrapped.
  thrown kind = thrown::none;
  CHECK(write_sync(sf, 199, 2, 1, {}, &kind).error() == io::error::invalid_argument);
  CHECK(kind == thrown::invalid_argument);
  CHECK(write_sync(sf, 200, 1, 1).error() == io::error::invalid_argument);
  CHECK(all_are(read_sync(f, 300), 0));
}

TEST_CASE("block: flushed and FUA writes survive every power cut") {
  for (std::uint64_t seed = 1; seed <= 64; ++seed) {
    mem_fixture<> f;
    REQUIRE(write_sync(f, 1, 4, 0x11));
    REQUIRE(flush_sync(f));
    // An unflushed write to the block the FUA write then overwrites: replayed at the cut,
    // it must not land over the FUA data.
    REQUIRE(write_sync(f, 8, 1, 0x77));
    REQUIRE(write_sync(f, 8, 1, 0x22, io::block_write::fua));
    REQUIRE(write_sync(f, 20, 4, 0x33)); // not flushed
    f.dev.power_cut({.seed = seed});
    f.dev.power_on();
    for (std::uint64_t b = 1; b < 5; ++b)
      CHECK(all_are(media_block(f, b), 0x11));
    CHECK(all_are(media_block(f, 8), 0x22));
    CHECK(all_are(read_sync(f, 8), 0x22));
  }
}

TEST_CASE("block: a power cut with no faults enabled keeps every unflushed write") {
  mem_fixture<> f;
  REQUIRE(write_sync(f, 3, 2, 0x44));
  REQUIRE(write_sync(f, 3, 1, 0x55)); // overwrites the first block
  CHECK_EQ(f.dev.unflushed(), 2u);
  f.dev.power_cut(
      {.seed = 9, .lose = false, .tear = false, .torn_blocks = false, .reorder = false});
  CHECK(all_are(media_block(f, 3), 0x55));
  CHECK(all_are(media_block(f, 4), 0x44));
  CHECK_EQ(f.dev.stats().writes_kept, 2u);
}

TEST_CASE("block: lost unflushed writes are lost whole, and kept ones whole") {
  bool saw_lost = false, saw_kept = false;
  for (std::uint64_t seed = 1; seed <= 64; ++seed) {
    mem_fixture<> f;
    REQUIRE(write_sync(f, 10, 4, 0x66));
    f.dev.power_cut({.seed = seed, .tear = false, .torn_blocks = false});
    const bool first = all_are(media_block(f, 10), 0x66);
    for (std::uint64_t b = 10; b < 14; ++b)
      CHECK(all_are(media_block(f, b), first ? 0x66 : 0));
    (first ? saw_kept : saw_lost) = true;
  }
  CHECK(saw_lost);
  CHECK(saw_kept);
}

TEST_CASE("block: a flush makes the writes before it durable; the writes after it may be lost") {
  mem_fixture<> f;
  REQUIRE(write_sync(f, 1, 4, 0x11));
  REQUIRE(write_sync(f, 9, 1, 0x12));
  REQUIRE(flush_sync(f));
  REQUIRE(write_sync(f, 9, 1, 0x13)); // unflushed: lost at the cut
  REQUIRE(write_sync(f, 20, 2, 0x14));
  f.dev.power_cut(block::lose_every_unflushed_write);
  f.dev.power_on();
  for (std::uint64_t b = 1; b < 5; ++b)
    CHECK(all_are(media_block(f, b), 0x11));
  CHECK(all_are(media_block(f, 9), 0x12));
  CHECK(all_are(read_sync(f, 9), 0x12));
  CHECK(all_are(media_block(f, 20), 0));
  CHECK(all_are(media_block(f, 21), 0));
  CHECK_EQ(f.dev.stats().writes_lost, 2u);
}

TEST_CASE("block: an unflushed write larger than the log can be lost or torn, and with no log "
          "every write can") {
  mem_fixture<> f({}, 64, 8);         // a log of eight blocks
  REQUIRE(write_sync(f, 20, 9, 0x5)); // nine blocks: the cache holds its data
  CHECK_EQ(f.dev.unflushed(), 1u);
  CHECK(all_are(media_block(f, 28), 0));
  CHECK(all_are(read_sync(f, 28), 0x5));
  f.dev.power_cut(block::lose_every_unflushed_write);
  f.dev.power_on();
  for (std::uint64_t b = 20; b < 29; ++b)
    CHECK(all_are(media_block(f, b), 0));

  // A later write over it writes it back first, so the cut keeps its other blocks.
  REQUIRE(write_sync(f, 20, 9, 0x6));
  REQUIRE(write_sync(f, 24, 1, 0x7));
  CHECK(all_are(media_block(f, 20), 0x6));
  CHECK(all_are(media_block(f, 24), 0x6));
  f.dev.power_cut(block::lose_every_unflushed_write);
  f.dev.power_on();
  CHECK(all_are(media_block(f, 24), 0x6));
  CHECK(all_are(media_block(f, 28), 0x6));

  bool saw_lost = false, saw_kept = false, saw_torn = false;
  for (std::uint64_t seed = 1; seed <= 32; ++seed) {
    mem_fixture<> z({}, 64, 0); // no log
    REQUIRE(write_sync(z, 3, 4, 0x8));
    REQUIRE(write_sync(z, 10, 1, 0x9));
    CHECK_EQ(z.dev.unflushed(), 2u);
    z.dev.power_cut({.seed = seed});
    saw_lost |= z.dev.stats().writes_lost > 0;
    saw_kept |= z.dev.stats().writes_kept > 0;
    saw_torn |= z.dev.stats().writes_torn > 0;
  }
  CHECK(saw_lost);
  CHECK(saw_kept);
  CHECK(saw_torn);
}

TEST_CASE("block: torn unflushed writes land in any arrangement of old and new bytes") {
  bool saw_new_first = false, saw_old_first = false, saw_middle = false, saw_two_torn = false,
       saw_partial = false;
  for (std::uint64_t seed = 1; seed <= 256; ++seed) {
    mem_fixture<> f;
    REQUIRE(write_sync(f, 30, 8, 0x77));
    f.dev.power_cut({.seed = seed, .keep = false, .lose = false});
    unsigned whole = 0, torn = 0;
    for (std::uint64_t b = 30; b < 38; ++b) {
      const auto m = media_block(f, b);
      if (all_are(m, 0x77)) {
        ++whole;
        continue;
      }
      if (all_are(m, 0))
        continue;
      ++torn;
      // Every byte is old or new, and the new ones are one run: where does it lie?
      std::size_t lo = 0;
      while (m[lo] == std::byte{0})
        ++lo;
      std::size_t hi = lo;
      while (hi < m.size() && m[hi] == std::byte{0x77})
        ++hi;
      CHECK(all_are(m.subspan(hi), 0));
      if (lo == 0)
        saw_new_first = true;
      else if (hi == m.size())
        saw_old_first = true;
      else
        saw_middle = true;
    }
    saw_two_torn |= torn >= 2;
    saw_partial |= whole > 0 && whole < 8;
  }
  CHECK(saw_new_first);
  CHECK(saw_old_first);
  CHECK(saw_middle);
  CHECK(saw_two_torn);
  CHECK(saw_partial);
}

TEST_CASE("block: the new_prefix tear shape lands in part, one block torn mid-way") {
  bool saw_partial = false, saw_torn_block = false;
  for (std::uint64_t seed = 1; seed <= 64; ++seed) {
    mem_fixture<> f;
    REQUIRE(write_sync(f, 30, 8, 0x77));
    f.dev.power_cut({.seed = seed, .lose = false, .shape = block::tear_shape::new_prefix});
    unsigned whole = 0, torn = 0;
    for (std::uint64_t b = 30; b < 38; ++b) {
      const auto m = media_block(f, b);
      if (all_are(m, 0x77))
        ++whole;
      else if (!all_are(m, 0)) {
        // Torn: new bytes up to a point, old after it.
        std::size_t i = 0;
        while (i < m.size() && m[i] == std::byte{0x77})
          ++i;
        CHECK(i > 0);
        CHECK(all_are(m.subspan(i), 0));
        saw_torn_block = true;
        ++torn;
      }
    }
    CHECK(torn <= 1u);
    if (whole > 0 && whole < 8)
      saw_partial = true;
  }
  CHECK(saw_partial);
  CHECK(saw_torn_block);
}

TEST_CASE("block: unflushed writes to one block land in either order") {
  bool saw_old = false, saw_new = false;
  for (std::uint64_t seed = 1; seed <= 64; ++seed) {
    mem_fixture<> f;
    REQUIRE(write_sync(f, 5, 1, 0x01));
    REQUIRE(write_sync(f, 5, 1, 0x02));
    f.dev.power_cut({.seed = seed, .lose = false, .tear = false, .torn_blocks = false});
    if (all_are(media_block(f, 5), 0x01))
      saw_old = true;
    else if (all_are(media_block(f, 5), 0x02))
      saw_new = true;
    else
      CHECK(false);
  }
  CHECK(saw_old);
  CHECK(saw_new);
}

namespace {
task<void> write_then_record(memory_device<>& d, lease l, std::uint64_t lba,
                             io::result<std::size_t>& out, thrown& kind, bool& done) {
  try {
    auto c = co_await d.write_blocks(lba, std::move(l));
    out = c.status;
  } catch (const vtr::failure& e) {
    out = std::unexpected(e.code());
    kind = io::testing::kind_of(e);
  }
  done = true;
}
} // namespace

TEST_CASE("block: operations in flight at a power cut fail, the device stays off until "
          "power returns") {
  mem_fixture<> f;
  REQUIRE(write_sync(f, 2, 1, 0x10));
  REQUIRE(flush_sync(f));
  f.dev.stall = true;
  io::result<std::size_t> st = 0;
  thrown kind = thrown::none;
  bool done = false;
  lease l = f.buffer();
  std::memset(l.append(512).data(), 0x20, 512);
  start_detached(write_then_record(f.dev, std::move(l), 2, st, kind, done));
  CHECK(!done);
  f.dev.power_cut({.seed = 3, .lose = false, .tear = false, .torn_blocks = false});
  f.dev.stall = false;
  f.dev.poll();
  REQUIRE(done);
  CHECK(st.error() == io::error::io_failure);
  CHECK(kind == thrown::io_failure);
  // In flight, so it may land: here (no faults) it did.
  CHECK(all_are(media_block(f, 2), 0x20));
  // Off: every request fails until power_on().
  CHECK(write_sync(f, 4, 1, 1).error() == io::error::io_failure);
  CHECK(flush_sync(f).error() == io::error::io_failure);
  io::result<std::size_t> rs = 0;
  read_sync(f, 2, &rs);
  CHECK(rs.error() == io::error::io_failure);
  CHECK(!f.dev.powered());
  f.dev.power_on();
  CHECK(all_are(read_sync(f, 2), 0x20));
  CHECK(all_are(read_sync(f, 4), 0));
  CHECK_EQ(f.buffers.pool.available(), buf_count);
}

TEST_CASE("block: power fails at the n-th write, which is in flight and fails") {
  mem_fixture<> f;
  f.dev.cut_power_after_writes(3, {.seed = 1, .lose = false, .tear = false, .torn_blocks = false});
  CHECK(write_sync(f, 1, 1, 1).has_value());
  CHECK(write_sync(f, 2, 1, 2).has_value());
  CHECK(write_sync(f, 3, 1, 3).error() == io::error::io_failure);
  CHECK(!f.dev.powered());
  CHECK(write_sync(f, 4, 1, 4).error() == io::error::io_failure);
  f.dev.power_on();
  CHECK(all_are(read_sync(f, 1), 1));
  CHECK(all_are(read_sync(f, 3), 3)); // no faults chosen: the in-flight write landed
  CHECK(all_are(read_sync(f, 4), 0));
}

TEST_CASE("block: a bit flip changes exactly that bit, in the media and in reads") {
  mem_fixture<> f;
  REQUIRE(write_sync(f, 7, 1, 0));
  f.dev.flip_bit(7, 8 * 100 + 3);
  const auto b = read_sync(f, 7);
  for (std::size_t i = 0; i < b.size(); ++i)
    CHECK(b[i] == (i == 100 ? std::byte{8} : std::byte{0}));
  CHECK(media_block(f, 7)[100] == std::byte{8});
}

TEST_CASE("block: failing ranges fail reads and writes there, and a failed write changes "
          "nothing") {
  mem_fixture<> f;
  REQUIRE(write_sync(f, 40, 1, 0x5));
  f.dev.fail_writes(40, 2);
  thrown kind = thrown::none;
  CHECK(write_sync(f, 39, 2, 0x6, {}, &kind).error() == io::error::io_failure); // touches 40
  CHECK(kind == thrown::io_failure);
  CHECK_EQ(f.buffers.pool.available(), buf_count);
  CHECK(all_are(read_sync(f, 39), 0));
  CHECK(all_are(read_sync(f, 40), 0x5));
  CHECK(write_sync(f, 42, 1, 0x6).has_value()); // outside
  f.dev.fail_reads(42, 1);
  io::result<std::size_t> rs = 0;
  read_sync(f, 42, &rs);
  CHECK(rs.error() == io::error::io_failure);
  read_sync(f, 43, &rs);
  CHECK(rs.has_value());
  f.dev.fail_reads(0, 0);
  CHECK(all_are(read_sync(f, 42), 0x6));
  f.dev.fail_next(2);
  CHECK(flush_sync(f).error() == io::error::io_failure);
  CHECK(write_sync(f, 50, 1, 1).error() == io::error::io_failure);
  CHECK(write_sync(f, 50, 1, 1).has_value());
  CHECK_EQ(f.dev.stats().injected_failures, 2u);
}

TEST_CASE("block: a failing range whose end is past the last LBA reaches the end") {
  mem_fixture<> f;
  f.dev.fail_reads(10, ~std::uint64_t{0}); // everything from 10 on
  io::result<std::size_t> rs = 0;
  read_sync(f, 20, &rs);
  CHECK(rs.error() == io::error::io_failure);
  read_sync(f, 255, &rs);
  CHECK(rs.error() == io::error::io_failure);
  read_sync(f, 9, &rs);
  CHECK(rs.has_value());
  f.dev.fail_writes(~std::uint64_t{0} - 1, 4); // wraps past 2^64 - 1: touches nothing here
  CHECK(write_sync(f, 0, 2, 1).has_value());
  CHECK(write_sync(f, 254, 2, 1).has_value());
}

namespace {
template <class D>
task<void> read_record(D& d, lease l, io::cancel_token t, io::result<std::size_t>& out,
                       bool& got_lease, bool& done) {
  auto c = co_await d.read_blocks(0, 1, std::move(l), t);
  out = c.status;
  got_lease = !c.buffer.empty();
  done = true;
}
} // namespace

TEST_CASE("block: a stalled device completes nothing; a cancel or an abandon frees the buffer "
          "only at completion") {
  mem_fixture<> f;
  f.dev.stall = true;
  io::cancel_source src;
  io::result<std::size_t> st = 0;
  bool got = false, done = false;
  start_detached(read_record(f.dev, f.buffer(), src.token(), st, got, done));
  src.request_cancel();
  for (int i = 0; i < 100; ++i)
    f.dev.poll();
  CHECK(!done); // stalled: the cancel waits for the device
  CHECK_EQ(f.buffers.pool.available(), buf_count - 1);
  f.dev.stall = false;
  f.dev.poll();
  REQUIRE(done);
  CHECK(st.error() == io::error::canceled);
  CHECK(got);
  // Abandoned: the awaiter is destroyed while the device holds the buffer, which stays
  // the device's until the completion.
  f.dev.stall = true;
  {
    auto a = f.dev.read_blocks(0, 1, f.buffer());
    REQUIRE(!a.await_ready());
    REQUIRE(a.await_suspend(std::noop_coroutine()));
  }
  CHECK_EQ(f.buffers.pool.available(), buf_count - 1);
  CHECK_EQ(f.dev.in_flight(), 1u);
  f.dev.stall = false;
  f.dev.poll();
  CHECK_EQ(f.buffers.pool.available(), buf_count);
  CHECK_EQ(f.dev.in_flight(), 0u);
  CHECK_EQ(f.dev.table_stats().abandoned, 1u);
}

TEST_CASE("block: a full queue refuses the next request at once with no_buffer_space") {
  mem_fixture<2, 8> f;
  f.dev.stall = true;
  {
    auto a = f.dev.read_blocks(0, 1, f.buffer());
    lease w = f.buffer();
    w.append(512);
    auto b = f.dev.write_blocks(1, std::move(w));
    REQUIRE(a.await_suspend(std::noop_coroutine()));
    REQUIRE(b.await_suspend(std::noop_coroutine()));
    auto c = f.dev.read_blocks(2, 1, f.buffer());
    CHECK(!c.await_suspend(std::noop_coroutine())); // no slot: completes at once
    auto r = c.await_resume();
    CHECK(r.status.error() == io::error::no_buffer_space);
    CHECK(!r.buffer.empty());
    CHECK_EQ(f.dev.table_stats().exhausted, 1u);
  }
  f.dev.stall = false;
  f.dev.poll();
  CHECK_EQ(f.dev.in_flight(), 0u);
  CHECK_EQ(f.buffers.pool.available(), buf_count);
}

TEST_CASE("block: a full log or record table writes the unflushed writes back first") {
  mem_fixture<8, 2> f({}, 64, 8); // two records, a log of eight blocks
  REQUIRE(write_sync(f, 1, 1, 1));
  REQUIRE(write_sync(f, 2, 1, 2));
  CHECK_EQ(f.dev.unflushed(), 2u);
  REQUIRE(write_sync(f, 3, 1, 3)); // no record left: 1 and 2 are written back
  CHECK_EQ(f.dev.unflushed(), 1u);
  CHECK(all_are(media_block(f, 1), 1));
  CHECK(all_are(media_block(f, 2), 2));
  CHECK(all_are(media_block(f, 3), 0));
  REQUIRE(write_sync(f, 10, 8, 4)); // the log cannot hold it beside 3: 3 goes first
  CHECK(all_are(media_block(f, 3), 3));
  CHECK_EQ(f.dev.unflushed(), 1u);
  REQUIRE(write_sync(f, 20, 9, 5)); // larger than the whole log: unflushed, in the cache
  CHECK(all_are(media_block(f, 28), 0));
  CHECK_EQ(f.dev.unflushed(), 2u);
  REQUIRE(flush_sync(f));
  CHECK(all_are(media_block(f, 28), 5));
  CHECK(all_are(media_block(f, 10), 4));
  CHECK(f.dev.stats().destages >= 3u);
}

TEST_CASE("block: a read-only device refuses writes with state_conflict (read_only), reads "
          "work") {
  memory_options o;
  o.read_only = true;
  mem_fixture<> f(o);
  thrown kind = thrown::none;
  CHECK(write_sync(f, 0, 1, 1, {}, &kind).error() == io::error::read_only);
  CHECK(kind == thrown::state_conflict);
  CHECK_EQ(f.buffers.pool.available(), buf_count);
  io::result<std::size_t> rs = 0;
  read_sync(f, 0, &rs);
  CHECK(rs.has_value());
  CHECK(f.dev.geometry().read_only);
}

namespace {
// has_overwrite_mark (or, with `put`, put_overwrite_mark) on a device; a throw is false and is
// said in `threw`.
template <class F>
bool mark_sync(F& f, bool put, bool* threw = nullptr) {
  bool out = false, thrown_out = false;
  struct body {
    static task<void> run(F& f, bool put, bool& out, bool& threw) {
      try {
        out = put ? co_await block::testing::put_overwrite_mark(f.device(), f.buffer())
                  : co_await block::testing::has_overwrite_mark(f.device(), f.buffer());
      } catch (const vtr::failure&) {
        threw = true;
      }
    }
  };
  REQUIRE(f.run(body::run(f, put, out, thrown_out)));
  if (threw)
    *threw = thrown_out;
  CHECK_EQ(f.buffers_free(), buf_count);
  return out;
}
void put_text(std::vector<std::byte>& media, std::size_t at, std::string_view text) {
  std::memcpy(media.data() + at, text.data(), text.size());
}
memory_options write_through(std::uint32_t block_size, std::uint32_t max_transfer = 256) {
  memory_options o;
  o.volatile_cache = false;
  o.block_size = block_size;
  o.max_transfer_blocks = max_transfer;
  return o;
}
} // namespace

TEST_CASE("block: only the mark and zeros after it to 64 KiB let a disk be overwritten") {
  for (const std::uint32_t size : {512u, 4096u}) {
    mem_fixture<> f(write_through(size), 256 * 512 / size * 2, 0);
    CHECK(!mark_sync(f, false)); // empty
    put_text(f.media, 1024, "a superblock");
    CHECK(!mark_sync(f, false)); // empty in its first block only, for 512 bytes
    put_text(f.media, 0, block::testing::overwrite_mark);
    CHECK(!mark_sync(f, false));
    std::memset(f.media.data() + 1024, 0, 512);
    CHECK(mark_sync(f, false));
    f.media[65535] = std::byte{1}; // the last byte that counts
    CHECK(!mark_sync(f, false));
    f.media[65535] = std::byte{0};
    f.media[65536] = std::byte{1};
    CHECK(mark_sync(f, false));
    f.media[block::testing::overwrite_mark.size() - 1] = std::byte{'c'};
    CHECK(!mark_sync(f, false));
  }
}

TEST_CASE("block: a mark that cannot be read whole is no mark") {
  mem_fixture<> f(write_through(512), 256, 0);
  REQUIRE(mark_sync(f, true));
  f.dev.fail_reads(127, 1);
  bool threw = false;
  CHECK(!mark_sync(f, false, &threw));
  CHECK(threw);
  mem_fixture<> small(write_through(512), 127, 0); // no room for it
  put_text(small.media, 0, block::testing::overwrite_mark);
  CHECK(!mark_sync(small, false));
  CHECK(!mark_sync(small, true));
}

TEST_CASE("block: the mark is put over what was there, durably, in requests the device takes") {
  mem_fixture<> f(write_through(512, 3), 256, 0); // 3 blocks a request: 43 of them
  std::memset(f.media.data(), 0xee, f.media.size());
  CHECK(mark_sync(f, true));
  CHECK(mark_sync(f, false));
  CHECK(f.media[65536] == std::byte{0xee}); // and no more
  mem_fixture<> cached;
  CHECK(mark_sync(cached, true));
  cached.lose_unflushed();
  CHECK(mark_sync(cached, false));
}

TEST_CASE("block: the legacy memory device returns a failure as its code, its faults reached as "
          "before") {
  std::vector<std::byte> media(64 * 512), cache(64 * 512), log(8 * 512);
  block::legacy::memory_device<> dev({}, media, cache, log);
  aligned_pool buffers;
  struct legacy_fixture {
    block::legacy::memory_device<>& dev;
    aligned_pool& buffers;
    block::legacy::memory_device<>& device() { return dev; }
    lease buffer() { return buffers.pool.try_acquire(); }
    bool run(task<void> t) { return drive(dev, std::move(t)); }
  } f{dev, buffers};
  dev.fail_reads(5, 1);
  io::result<std::size_t> rs = 0;
  thrown kind = thrown::none;
  read_sync(f, 5, &rs, &kind);
  CHECK(rs.error() == io::error::io_failure);
  CHECK(kind == thrown::none); // a code, not a throw
  CHECK(write_sync(f, 70, 1, 1, {}, &kind).error() == io::error::invalid_argument);
  CHECK(kind == thrown::none);
  CHECK(write_sync(f, 6, 1, 1).has_value());
  dev.fail_next(1);
  CHECK(flush_sync(f, &kind).error() == io::error::io_failure);
  CHECK(kind == thrown::none);
  CHECK_EQ(buffers.pool.available(), buf_count);
  CHECK_EQ(dev.converted().stats().injected_failures, 1u);
}
