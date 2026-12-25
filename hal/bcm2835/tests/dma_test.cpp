// bcm2835 DMA: a legacy channel over the register model (dma_model.hpp) and memory that is
// not coherent with the CPU's cache, through DMA domains (decision 0039): the source and
// the control blocks cleaned, the destination invalidated before and after, a dirty
// destination line not written back over what the engine wrote; a coherent domain doing
// no maintenance; the model catching a domain that does none. Then the engine: lite
// channels' chains, peripheral transfers paced by DREQ, errors, the bound, cancels,
// abandoned transfers and refusals; the interrupt; and a stop whose writes do not drain:
// what is kept, what gives it back, and what destroying the driver leaves.
#include <array>
#include <cstring>
#include <new>
#include <utility>
#include <vtr/bcm2835/dma.hpp>
#include <vtr/bcm2835/testing/bus_drive.hpp>
#include <vtr/bcm2835/testing/dma_model.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using bcm2835::dma_error;
using bcm2835::testing::drive;

TEST_CASE("bcm2835 dma: each error has a text of its own") {
  CHECK_EQ(testing::error_text_fault(dma_error::canceled, dma_error::in_use), "");
}

namespace {

constexpr std::size_t arena = 256 * 1024;
using mem_t = bcm2835::testing::coherence_model<arena>;
using model_t = bcm2835::testing::dma_model<arena>;
mem_t g_mem;
std::uint64_t g_coherent_calls = 0;

// The arena as physical memory from 0: what the CPU sees through its cache.
struct noncoherent_memory {
  static constexpr bool coherent = false;
  static phys_addr phys_of(const void* p) noexcept { return phys_addr{g_mem.offset_of(p)}; }
  static void clean(std::span<const std::byte> s) noexcept { g_mem.clean(s); }
  static void invalidate(std::span<const std::byte> s) noexcept { g_mem.invalidate(s); }
};
// A domain that claims non-coherence and maintains nothing: the model must catch it.
struct forgetful_memory {
  static constexpr bool coherent = false;
  static phys_addr phys_of(const void* p) noexcept { return phys_addr{g_mem.offset_of(p)}; }
  static void clean(std::span<const std::byte>) noexcept {}
  static void invalidate(std::span<const std::byte>) noexcept {}
};
struct coherent_memory {
  static constexpr bool coherent = true;
  static phys_addr phys_of(const void* p) noexcept { return phys_addr{g_mem.offset_of(p)}; }
  static void clean(std::span<const std::byte>) noexcept { ++g_coherent_calls; }
  static void invalidate(std::span<const std::byte>) noexcept { ++g_coherent_calls; }
};

template <class M>
struct domain_of : machine::linear_dma_domain<M> {
  domain_of()
      : machine::linear_dma_domain<M>(
            {phys_addr{0}, dma_addr{bcm2835::testing::pi3_bus_base}, arena}) {}
};

using model_bus = model_t::space::bus_type;
template <class M, std::size_t Depth = 4>
using channel_t = bcm2835::dma_channel<model_bus, domain_of<M>, bcm2835::testing::vclock, Depth>;
using irq_channel_t = bcm2835::dma_channel<model_bus, domain_of<noncoherent_memory>,
                                           bcm2835::testing::vclock, 4, true>;

// Arena layout: control blocks at 0, then buffers at 4 KiB.
constexpr std::size_t cb_at = 0, buffers_at = 4096;

std::span<bcm2835::dma_cb> blocks(std::size_t n) {
  auto* p = new (g_mem.cpu.data() + cb_at) bcm2835::dma_cb[n];
  return {p, n};
}
// `n` bytes up to a whole cache line.
constexpr std::uint32_t to_line(std::uint32_t n) { return (n + 63) / 64 * 64; }
// A lease over the arena at byte `at`, of `n` bytes, filled with `v + i`; the rest of its last
// cache line is its tailroom.
lease region(std::size_t at, std::uint32_t n, std::uint8_t v) {
  lease l = lease::borrow({g_mem.cpu.data() + at, to_line(n)});
  auto s = l.append(n);
  for (std::uint32_t i = 0; i < n; ++i)
    s[i] = static_cast<std::byte>(v + i);
  return l;
}
bool holds(const lease& l, std::uint8_t v) {
  for (std::uint32_t i = 0; i < l.size(); ++i)
    if (l.bytes()[i] != static_cast<std::byte>(static_cast<std::uint8_t>(v + i)))
      return false;
  return true;
}

constexpr std::uint32_t pi3_mask = 0x7f35; // the Pi 3 firmware's brcm,dma-channel-mask

template <class M, std::size_t Depth = 4>
struct fixture {
  explicit fixture(unsigned ch = 4, std::size_t ncb = 4, bool coherent = false)
      : chan(m.s.bus(), dom, m.clock, blocks(ncb), {.channel = ch, .channel_mask = pi3_mask}) {
    g_mem.cpu.fill(std::byte{0});
    g_mem.sync();
    m.coherent = coherent;
  }
  model_t m{g_mem};
  domain_of<M> dom;
  channel_t<M, Depth> chan;
  bool run(task<void> t) { return drive(chan, m, std::move(t)); }
};

template <class C>
task<void> copy_into(C& c, lease src, lease dst, bcm2835::dma_completion& out,
                     io::cancel_token t = {}) {
  out = co_await c.copy(std::move(src), std::move(dst), t);
}
template <class C>
task<void> send_to(C& c, lease src, bcm2835::dma_peripheral p, bcm2835::dma_completion& out,
                   io::cancel_token t = {}) {
  out = co_await c.to_peripheral(std::move(src), p, t);
}
template <class C>
task<void> take_from(C& c, lease dst, bcm2835::dma_peripheral p, bcm2835::dma_completion& out) {
  out = co_await c.from_peripheral(std::move(dst), p);
}

} // namespace

TEST_CASE("dma: a copy through a non-coherent domain cleans, invalidates and arrives whole") {
  fixture<noncoherent_memory> f;
  REQUIRE(f.chan.init().has_value());
  // The CPU wrote both buffers and nothing is in memory yet: the source is dirty in the
  // cache, and so is the destination (stale bytes the engine must not lose to).
  lease src = region(buffers_at, 256, 0x10);
  lease dst = region(buffers_at + 1024, 256, 0xee);
  bcm2835::dma_completion c;
  CHECK(f.run(copy_into(f.chan, std::move(src), std::move(dst), c)));
  REQUIRE(c.status.has_value());
  CHECK_EQ(c.transferred, 256u);
  CHECK(holds(c.buffer, 0x10));
  CHECK(holds(c.destination, 0x10)); // the CPU reads what the engine wrote
  CHECK_EQ(f.m.blocks_loaded, 1u);
  CHECK_EQ(f.m.violations, 0u);
  CHECK_EQ(f.m.s.faults(), 0u);
}

TEST_CASE("dma: the model catches a domain that maintains nothing") {
  fixture<forgetful_memory> f;
  REQUIRE(f.chan.init().has_value());
  lease src = region(buffers_at, 64, 0x10);
  lease dst = region(buffers_at + 1024, 64, 0xee);
  bcm2835::dma_completion c;
  CHECK(f.run(copy_into(f.chan, std::move(src), std::move(dst), c)));
  // The control block never reached memory: the engine read a block of zeros and moved
  // nothing, and the CPU still sees its own stale destination.
  CHECK(!holds(c.destination, 0x10));
  CHECK_EQ(f.m.words, 0u);
}

TEST_CASE("dma: a coherent domain does no maintenance and the copy arrives") {
  fixture<coherent_memory> f(4, 4, true);
  REQUIRE(f.chan.init().has_value());
  g_coherent_calls = 0;
  const std::uint64_t loads_ordered = barrier::trace.rmb;
  bcm2835::dma_completion c;
  CHECK(f.run(copy_into(f.chan, region(buffers_at, 128, 3), region(buffers_at + 512, 128, 0), c)));
  REQUIRE(c.status.has_value());
  CHECK(holds(c.destination, 3));
  CHECK_EQ(g_coherent_calls, 0u);
  // Nothing else orders the status that says END before the CPU's reads of the bytes.
  CHECK(barrier::trace.rmb > loads_ordered);
}

TEST_CASE("dma: init refuses the firmware's channels and enables the ARM's") {
  {
    fixture<noncoherent_memory> f(1); // channel 1 is the firmware's (mask 0x7f35)
    CHECK_EQ(f.chan.init().error(), dma_error::in_use);
  }
  {
    fixture<noncoherent_memory> f(15);
    CHECK_EQ(f.chan.init().error(), dma_error::invalid_argument);
  }
  fixture<noncoherent_memory> f(8);
  REQUIRE(f.chan.init().has_value());
  CHECK(f.chan.lite());
  CHECK_EQ(f.m.enable, 1u << 8);
  CHECK_EQ(f.chan.max_transfer(), 4u * bcm2835::dma_lite_max);
  model_t m2{g_mem};
  domain_of<noncoherent_memory> dom;
  static bcm2835::dma_cb outside[1];
  channel_t<noncoherent_memory> c2(m2.s.bus(), dom, m2.clock, outside,
                                   {.channel = 4, .channel_mask = pi3_mask});
  CHECK_EQ(c2.init().error(), dma_error::unaddressable); // its blocks are not reachable
}

namespace {
// Counts the static mappings that are live, and can hand out an address the 32-bit engine
// does not reach.
struct static_counter : domain_of<noncoherent_memory> {
  int live = 0;
  bool high = false;
  std::expected<dma_addr, machine::dma_error> map_static(std::span<const std::byte> s) noexcept {
    ++live;
    if (high)
      return dma_addr{0x1'0000'0000};
    return domain_of::map_static(s);
  }
  void unmap_static(std::span<const std::byte>) noexcept { --live; }
};
using counted_channel =
    bcm2835::dma_channel<model_bus, static_counter, bcm2835::testing::vclock, 4>;
} // namespace

TEST_CASE("dma: a second init maps the control blocks once, and a refused one not at all") {
  model_t m{g_mem};
  g_mem.cpu.fill(std::byte{0});
  g_mem.sync();
  static_counter dom;
  {
    counted_channel ch(m.s.bus(), dom, m.clock, blocks(4),
                       {.channel = 4, .channel_mask = pi3_mask});
    REQUIRE(ch.init().has_value());
    CHECK_EQ(dom.live, 1);
    REQUIRE(ch.init().has_value());
    CHECK_EQ(dom.live, 1);
    dom.high = true;
    const auto refused = ch.init();
    REQUIRE(!refused.has_value());
    CHECK_EQ(refused.error(), dma_error::unaddressable);
    CHECK_EQ(dom.live, 0);
    // Refused: the channel has no control blocks to run a transfer with.
    bcm2835::dma_completion c;
    CHECK(drive(ch, m,
                copy_into(ch, region(buffers_at, 64, 1), region(buffers_at + 1024, 64, 0), c)));
    CHECK(!c.status.has_value());
    CHECK_EQ(m.blocks_loaded, 0u);
    dom.high = false;
    REQUIRE(ch.init().has_value());
    CHECK(drive(ch, m,
                copy_into(ch, region(buffers_at, 64, 1), region(buffers_at + 1024, 64, 0), c)));
    CHECK(c.status.has_value());
    CHECK(holds(c.destination, 1));
  }
  CHECK_EQ(dom.live, 0);
}

TEST_CASE("dma: init during a transfer is refused and the transfer completes") {
  fixture<noncoherent_memory> f;
  REQUIRE(f.chan.init().has_value());
  bcm2835::dma_completion running, after;
  start_detached(
      copy_into(f.chan, region(buffers_at, 256, 5), region(buffers_at + 1024, 256, 0), running));
  const auto queued = f.chan.init();
  REQUIRE(!queued.has_value());
  CHECK_EQ(queued.error(), dma_error::in_use);
  f.chan.poll();
  const auto active = f.chan.init();
  REQUIRE(!active.has_value());
  CHECK_EQ(active.error(), dma_error::in_use);
  CHECK(f.run(copy_into(f.chan, region(buffers_at + 2048, 64, 9), region(buffers_at + 3072, 64, 0),
                        after)));
  REQUIRE(running.status.has_value());
  CHECK(holds(running.destination, 5));
  CHECK(after.status.has_value());
  CHECK_EQ(f.m.violations, 0u);
}

TEST_CASE("dma: a lite channel chains control blocks of at most 65532 bytes") {
  fixture<noncoherent_memory> f(8, 2);
  REQUIRE(f.chan.init().has_value());
  constexpr std::uint32_t n = 70'000;
  bcm2835::dma_completion c;
  CHECK(f.run(copy_into(f.chan, region(buffers_at, n, 1), region(buffers_at + 80'000, n, 0), c)));
  REQUIRE(c.status.has_value());
  CHECK_EQ(f.m.blocks_loaded, 2u);
  CHECK(holds(c.destination, 1));
  CHECK_EQ(f.m.violations, 0u);
  // Past what one block can take: unsupported, both leases back.
  fixture<noncoherent_memory> one(8, 1);
  REQUIRE(one.chan.init().has_value());
  CHECK_EQ(one.chan.max_transfer(), bcm2835::dma_lite_max);
  CHECK(
      one.run(copy_into(one.chan, region(buffers_at, n, 1), region(buffers_at + 80'000, n, 0), c)));
  CHECK_EQ(c.status.error(), dma_error::unsupported);
  CHECK(c.buffer && c.destination);
  CHECK_EQ(one.m.blocks_loaded, 0u);
  // A full channel does it in one block.
  fixture<noncoherent_memory> g(4, 1);
  REQUIRE(g.chan.init().has_value());
  CHECK(g.run(copy_into(g.chan, region(buffers_at, n, 1), region(buffers_at + 80'000, n, 0), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(g.m.blocks_loaded, 1u);
}

TEST_CASE("dma: a configured block limit chains; a cancel in the second block counts both") {
  model_t m{g_mem};
  g_mem.cpu.fill(std::byte{0});
  g_mem.sync();
  domain_of<noncoherent_memory> dom;
  channel_t<noncoherent_memory> ch(
      m.s.bus(), dom, m.clock, blocks(4),
      {.channel = 4, .channel_mask = pi3_mask, .max_block_bytes = 1026}); // whole words: 1024
  REQUIRE(ch.init().has_value());
  CHECK_EQ(ch.per_block(), 1024u);
  CHECK_EQ(ch.max_transfer(), 4096u);
  bcm2835::dma_completion c;
  CHECK(drive(ch, m,
              copy_into(ch, region(buffers_at, 3000, 9), region(buffers_at + 4096, 3000, 0), c)));
  REQUIRE(c.status.has_value());
  CHECK_EQ(m.blocks_loaded, 3u);
  CHECK(holds(c.destination, 9));
  // 1024 + 100 words: the cancel lands in the second block.
  io::cancel_source s;
  bcm2835::testing::done_hook hook;
  start_detached(
      copy_into(ch, region(buffers_at, 3000, 9), region(buffers_at + 4096, 3000, 0), c, s.token()),
      &hook);
  ch.poll();
  m.advance_to(m.clock.t + time::nanoseconds((256 + 100) * m.word_ns));
  s.request_cancel();
  bcm2835::testing::settle(ch, m);
  REQUIRE(hook.done);
  CHECK_EQ(c.status.error(), dma_error::canceled);
  CHECK_EQ(c.transferred, 1024u + 400u);
}

TEST_CASE("dma: malformed and unreachable requests are refused with the leases back") {
  fixture<noncoherent_memory> f;
  REQUIRE(f.chan.init().has_value());
  bcm2835::dma_completion c;
  CHECK(f.run(copy_into(f.chan, region(buffers_at, 6, 0), region(buffers_at + 64, 6, 0), c)));
  CHECK_EQ(c.status.error(), dma_error::unsupported); // not whole words
  CHECK(c.buffer.size() == 6 && c.destination.size() == 6);
  CHECK(f.run(copy_into(f.chan, region(buffers_at, 8, 0), region(buffers_at + 64, 12, 0), c)));
  CHECK_EQ(c.status.error(), dma_error::invalid_argument); // sizes differ
  CHECK(c.buffer.size() == 8 && c.destination.size() == 12);
  alignas(64) static std::byte outside[64];
  lease far = lease::borrow(outside);
  far.append(64);
  CHECK(f.run(copy_into(f.chan, region(buffers_at, 64, 0), std::move(far), c)));
  CHECK_EQ(c.status.error(), dma_error::unaddressable);
  CHECK(c.buffer.size() == 64 && c.destination.size() == 64);
  CHECK_EQ(f.chan.unaddressable(), 1u);
  CHECK_EQ(f.m.blocks_loaded, 0u);
  io::cancel_source src;
  src.request_cancel();
  CHECK(f.run(
      copy_into(f.chan, region(buffers_at, 8, 0), region(buffers_at + 64, 8, 0), c, src.token())));
  CHECK_EQ(c.status.error(), dma_error::canceled);
  CHECK(c.buffer && c.destination); // never submitted: the destination comes back too
}

TEST_CASE("dma: to and from a peripheral, paced by its DREQ, the FIFO address fixed") {
  fixture<noncoherent_memory> f;
  REQUIRE(f.chan.init().has_value());
  const bcm2835::dma_peripheral spi_tx{dma_addr{0x7e204004u}, 6};
  const auto t0 = f.m.clock.t;
  bcm2835::dma_completion c;
  CHECK(f.run(send_to(f.chan, region(buffers_at, 16, 1), spi_tx, c)));
  REQUIRE(c.status.has_value());
  CHECK_EQ(f.m.peripheral.got_count, 4u);
  CHECK_EQ(f.m.peripheral.got[0], 0x04030201u);
  CHECK_EQ(f.m.peripheral.got[3], 0x100f0e0du);
  CHECK((f.m.clock.t - t0).ns >= 4 * f.m.dreq_word_ns); // paced, not free running
  const std::uint32_t ti = f.m.ch[4].ti;
  CHECK((ti & bcm2835::dma_regs::ti_dest_dreq) != 0);
  CHECK((ti & bcm2835::dma_regs::ti_dest_inc) == 0);
  CHECK_EQ((ti >> bcm2835::dma_regs::ti_permap_shift) & 31u, 6u);
  CHECK(f.run(take_from(f.chan, region(buffers_at + 256, 8, 0), {dma_addr{0x7e204004u}, 7}, c)));
  REQUIRE(c.status.has_value());
  std::uint32_t w[2];
  std::memcpy(w, c.buffer.bytes().data(), 8);
  CHECK(w[0] == 0x1000 && w[1] == 0x1001);
}

TEST_CASE("dma: a chain of blocks keeps to a peripheral's FIFO address, both ways") {
  model_t m{g_mem};
  g_mem.cpu.fill(std::byte{0});
  g_mem.sync();
  domain_of<noncoherent_memory> dom;
  channel_t<noncoherent_memory> ch(m.s.bus(), dom, m.clock, blocks(4),
                                   {.channel = 4, .channel_mask = pi3_mask, .max_block_bytes = 16});
  REQUIRE(ch.init().has_value());
  bcm2835::dma_completion c;
  CHECK(drive(ch, m, send_to(ch, region(buffers_at, 32, 1), {dma_addr{0x7e204004u}, 6}, c)));
  REQUIRE(c.status.has_value());
  CHECK_EQ(m.blocks_loaded, 2u);
  REQUIRE(m.peripheral.got_count == 8u); // the second block's words too
  CHECK_EQ(m.peripheral.got[7], 0x201f1e1du);
  CHECK(
      drive(ch, m, take_from(ch, region(buffers_at + 256, 32, 0), {dma_addr{0x7e204004u}, 7}, c)));
  REQUIRE(c.status.has_value());
  std::uint32_t last = 0;
  std::memcpy(&last, c.buffer.bytes().data() + 28, 4);
  CHECK_EQ(last, 0x1007u);
}

TEST_CASE("dma: an engine error is fault, the channel reset, and the next transfer works") {
  fixture<noncoherent_memory> f;
  REQUIRE(f.chan.init().has_value());
  f.m.read_error_next = true;
  bcm2835::dma_completion c;
  CHECK(f.run(copy_into(f.chan, region(buffers_at, 32, 1), region(buffers_at + 64, 32, 0), c)));
  CHECK_EQ(c.status.error(), dma_error::fault);
  CHECK_EQ(f.chan.faults(), 1u);
  CHECK_EQ(f.m.ch[4].debug & bcm2835::dma_regs::debug_errors, 0u);
  CHECK_EQ(f.m.ch[4].cs, 0u); // reset
  CHECK(f.run(copy_into(f.chan, region(buffers_at, 32, 1), region(buffers_at + 64, 32, 0), c)));
  CHECK(c.status.has_value() && holds(c.destination, 1));
}

TEST_CASE("dma: no END by the bound is timeout with what moved, and the leases come back") {
  fixture<noncoherent_memory> f;
  REQUIRE(f.chan.init().has_value());
  f.m.stall = true;
  const auto t0 = f.m.clock.t;
  bcm2835::dma_completion c;
  CHECK(
      f.run(copy_into(f.chan, region(buffers_at, 1000, 1), region(buffers_at + 2048, 1000, 0), c)));
  CHECK_EQ(c.status.error(), dma_error::timeout);
  CHECK_EQ(c.transferred, 0u);
  // 1000 bytes at 1 MB/s and the 10 ms slack.
  CHECK_EQ((f.m.clock.t - t0).ns, 1'000'000 + time::milliseconds(10).ns);
  CHECK_EQ(f.chan.timeouts(), 1u);
  CHECK_EQ(f.chan.stuck_writes(), 0u);
  CHECK(!f.chan.wedged());
  CHECK(c.buffer && c.destination);
  f.m.stall = false;
  CHECK(f.run(copy_into(f.chan, region(buffers_at, 8, 1), region(buffers_at + 2048, 8, 0), c)));
  CHECK(c.status.has_value());
}

TEST_CASE("dma: a cancel stops the transfer in flight and reports what moved") {
  fixture<noncoherent_memory> f;
  REQUIRE(f.chan.init().has_value());
  io::cancel_source s;
  bcm2835::dma_completion c;
  bcm2835::testing::done_hook hook;
  start_detached(
      send_to(f.chan, region(buffers_at, 64, 1), {dma_addr{0x7e204004u}, 6}, c, s.token()), &hook);
  f.chan.poll();
  f.m.advance_to(f.m.clock.t + time::nanoseconds(3 * f.m.dreq_word_ns));
  s.request_cancel();
  bcm2835::testing::settle(f.chan, f.m);
  REQUIRE(hook.done);
  CHECK_EQ(c.status.error(), dma_error::canceled);
  CHECK_EQ(c.transferred, 12u);
  CHECK_EQ(f.m.peripheral.got_count, 3u);
  CHECK_EQ(f.m.ch[4].cs, 0u);
}

TEST_CASE("dma: a queued transfer canceled never starts; an abandoned one is stopped") {
  fixture<noncoherent_memory, 2> f;
  REQUIRE(f.chan.init().has_value());
  io::cancel_source s;
  bcm2835::dma_completion a, b;
  bcm2835::testing::done_hook ha, hb;
  start_detached(send_to(f.chan, region(buffers_at, 16, 1), {dma_addr{0x7e204004u}, 6}, a), &ha);
  start_detached(copy_into(f.chan, region(buffers_at + 64, 8, 1), region(buffers_at + 128, 8, 0), b,
                           s.token()),
                 &hb);
  s.request_cancel();
  bcm2835::testing::settle(f.chan, f.m);
  REQUIRE(ha.done);
  REQUIRE(hb.done);
  CHECK(a.status.has_value());
  CHECK_EQ(b.status.error(), dma_error::canceled);
  CHECK(b.buffer && b.destination);
  CHECK_EQ(f.m.blocks_loaded, 1u);
  // Abandoned while on the engine: the next poll() stops it, and the slot is freed with both
  // leases given back (counted by their release).
  int released = 0;
  const release_fn count = [](void* ctx, std::byte*) noexcept { ++*static_cast<int*>(ctx); };
  {
    bcm2835::dma_completion c;
    lease src(g_mem.cpu.data() + buffers_at, 4000, count, &released);
    (void)src.append(4000);
    lease dst(g_mem.cpu.data() + buffers_at + 8192, to_line(4000), count, &released);
    (void)dst.append(4000);
    auto t = copy_into(f.chan, std::move(src), std::move(dst), c);
    t.handle().resume();
    f.chan.poll();
  }
  CHECK_EQ(f.chan.table_stats().abandoned, 1u);
  CHECK_EQ(released, 0); // the engine still has them
  bcm2835::testing::settle(f.chan, f.m);
  CHECK_EQ(f.chan.in_flight(), 0u);
  CHECK_EQ(released, 2);
  CHECK_EQ(f.m.ch[4].cs & bcm2835::dma_regs::cs_active, 0u);
}

TEST_CASE("dma: a chain whose last write is out is not done, though ACTIVE is clear") {
  for (const std::uint32_t per_block : {0u, 64u}) { // one block, then two
    model_t m{g_mem};
    g_mem.cpu.fill(std::byte{0});
    g_mem.sync();
    m.idle_before_landed = true;
    domain_of<noncoherent_memory> dom;
    channel_t<noncoherent_memory> ch(
        m.s.bus(), dom, m.clock, blocks(2),
        {.channel = 4, .channel_mask = pi3_mask, .max_block_bytes = per_block});
    REQUIRE(ch.init().has_value());
    bcm2835::dma_completion c;
    bcm2835::testing::done_hook hook;
    start_detached(copy_into(ch, region(buffers_at, 128, 1), region(buffers_at + 4096, 128, 0), c),
                   &hook);
    ch.poll();
    m.advance_to(m.clock.t + time::nanoseconds(31 * m.word_ns));
    m.writes_stuck = true;
    m.advance_to(m.clock.t + time::nanoseconds(m.word_ns));
    REQUIRE(m.ch[4].late); // the 32nd word, launched and not landed
    REQUIRE((m.ch[4].cs & bcm2835::dma_regs::cs_active) == 0u);
    ch.poll();
    CHECK(!hook.done);
    m.land_writes();
    bcm2835::testing::settle(ch, m);
    REQUIRE(hook.done);
    CHECK(c.status.has_value());
    CHECK(holds(c.destination, 1));
  }
}

TEST_CASE("dma: a chain whose last write never lands ends at the bound, with the leases kept") {
  model_t m{g_mem};
  g_mem.sync();
  m.idle_before_landed = true;
  domain_of<noncoherent_memory> dom;
  channel_t<noncoherent_memory> ch(m.s.bus(), dom, m.clock, blocks(2),
                                   {.channel = 4, .channel_mask = pi3_mask, .max_block_bytes = 64});
  REQUIRE(ch.init().has_value());
  bcm2835::dma_completion c;
  bcm2835::testing::done_hook hook;
  start_detached(copy_into(ch, region(buffers_at, 128, 1), region(buffers_at + 4096, 128, 0), c),
                 &hook);
  ch.poll();
  m.advance_to(m.clock.t + time::nanoseconds(31 * m.word_ns));
  m.writes_stuck = true;
  m.advance_to(ch.next_due());
  ch.poll();
  REQUIRE(hook.done);
  REQUIRE(!c.status);
  CHECK_EQ(c.status.error(), dma_error::fault);
  CHECK(!c.destination);
  CHECK(ch.wedged());
  m.land_writes();
  ch.poll();
  CHECK(!ch.wedged());
}

namespace {
// A lease over the arena's `room` bytes at `at`, its data `n` zeros after `headroom`.
lease placed(std::size_t at, std::uint32_t room, std::uint32_t headroom, std::uint32_t n) {
  lease buffer = lease::borrow({g_mem.cpu.data() + at, room});
  buffer.clear(headroom);
  std::memset(buffer.append(n).data(), 0, n);
  return buffer;
}
} // namespace

TEST_CASE("dma: a destination that shares a cache line is refused, both ways it is written") {
  constexpr std::size_t line = buffers_at + 1024;
  struct place {
    std::size_t at;
    std::uint32_t room, headroom, n;
    bool whole;
  };
  constexpr place places[] = {
      {line, 64, 0, 64, true},        {line, 128, 0, 100, true},     {line, 64, 32, 32, true},
      {line, 64, 4, 56, true},        {line + 32, 32, 0, 32, false}, // its first line's start
      {line + 4, 124, 0, 124, false}, {line, 32, 0, 32, false},      // its last line's end
      {line, 127, 0, 124, false},     {line + 32, 32, 4, 28, false},
  };
  for (const place& p : places) {
    for (const bool copying : {true, false}) {
      fixture<noncoherent_memory> f;
      REQUIRE(f.chan.init().has_value());
      bcm2835::dma_completion c;
      lease to = placed(p.at, p.room, p.headroom, p.n);
      if (copying)
        CHECK(f.run(copy_into(f.chan, region(buffers_at, p.n, 1), std::move(to), c)));
      else
        CHECK(f.run(take_from(f.chan, std::move(to), {dma_addr{0x7e204004u}, 7}, c)));
      REQUIRE(c.status.has_value() == p.whole);
      CHECK_EQ((copying ? c.destination : c.buffer).size(), p.n); // the lease back either way
      if (p.whole && copying)
        CHECK(holds(c.destination, 1));
      if (!p.whole) {
        CHECK_EQ(c.status.error(), dma_error::unsupported);
        CHECK_EQ(f.m.blocks_loaded, 0u);
      }
    }
  }
}

TEST_CASE("dma: a source, and any buffer of a coherent engine, may share a cache line") {
  constexpr std::size_t line = buffers_at + 1024;
  {
    fixture<noncoherent_memory> f;
    REQUIRE(f.chan.init().has_value());
    bcm2835::dma_completion c;
    CHECK(f.run(copy_into(f.chan, placed(line + 32, 32, 0, 32), region(buffers_at, 32, 0xff), c)));
    REQUIRE(c.status.has_value());
    CHECK(c.destination.bytes()[31] == std::byte{0});
    CHECK(f.run(send_to(f.chan, placed(line + 32, 32, 0, 32), {dma_addr{0x7e204004u}, 6}, c)));
    CHECK(c.status.has_value());
  }
  fixture<coherent_memory> f(4, 4, true);
  REQUIRE(f.chan.init().has_value());
  bcm2835::dma_completion c;
  CHECK(f.run(copy_into(f.chan, region(buffers_at, 32, 1), placed(line + 32, 32, 0, 32), c)));
  REQUIRE(c.status.has_value());
  CHECK(holds(c.destination, 1));
}

TEST_CASE("dma: a cancel and an abandoned transfer make poll() due") {
  for (const bool abandon : {false, true}) {
    fixture<noncoherent_memory> f;
    REQUIRE(f.chan.init().has_value());
    io::cancel_source s;
    bcm2835::dma_completion c;
    {
      auto t = send_to(f.chan, region(buffers_at, 64, 1), {dma_addr{0x7e204004u}, 6}, c, s.token());
      t.handle().resume();
      f.chan.poll();
      CHECK(f.chan.next_due() > f.m.clock.t);
      if (!abandon) {
        s.request_cancel();
        CHECK(f.chan.next_due() <= f.m.clock.t);
        f.chan.poll();
        CHECK(t.done());
      }
    }
    if (abandon)
      CHECK(f.chan.next_due() <= f.m.clock.t);
    f.chan.poll();
    CHECK(f.chan.next_due() == time::instant::max()); // finished: nothing is due again
    CHECK_EQ(f.chan.in_flight(), 0u);
  }
}

TEST_CASE("dma: the cancel of a queued transfer makes poll() due") {
  fixture<noncoherent_memory> f;
  REQUIRE(f.chan.init().has_value());
  io::cancel_source s;
  bcm2835::dma_completion a, b;
  start_detached(send_to(f.chan, region(buffers_at, 64, 1), {dma_addr{0x7e204004u}, 6}, a));
  start_detached(
      send_to(f.chan, region(buffers_at + 64, 64, 1), {dma_addr{0x7e204004u}, 6}, b, s.token()));
  f.chan.poll();
  CHECK(f.chan.next_due() > f.m.clock.t);
  s.request_cancel();
  CHECK(f.chan.next_due() <= f.m.clock.t);
  f.chan.poll();
  REQUIRE(!b.status);
  CHECK_EQ(b.status.error(), dma_error::canceled);
  CHECK(f.chan.next_due() > f.m.clock.t); // the one in flight goes on
  bcm2835::testing::settle(f.chan, f.m);
  CHECK(a.status.has_value());
}

TEST_CASE("dma: errors an earlier owner left in DEBUG do not fail the first transfer") {
  fixture<noncoherent_memory> f;
  f.m.ch[4].debug = bcm2835::dma_regs::debug_errors;
  REQUIRE(f.chan.init().has_value());
  bcm2835::dma_completion c;
  CHECK(f.run(copy_into(f.chan, region(buffers_at, 64, 1), region(buffers_at + 256, 64, 0), c)));
  REQUIRE(c.status.has_value());
  CHECK_EQ(f.chan.faults(), 0u);
}

TEST_CASE("dma: the two priorities reach CS") {
  model_t m{g_mem};
  g_mem.sync();
  domain_of<noncoherent_memory> dom;
  channel_t<noncoherent_memory> ch(
      m.s.bus(), dom, m.clock, blocks(1),
      {.channel = 4, .channel_mask = pi3_mask, .priority = 5, .panic_priority = 9});
  REQUIRE(ch.init().has_value());
  bcm2835::dma_completion c;
  start_detached(copy_into(ch, region(buffers_at, 64, 1), region(buffers_at + 256, 64, 0), c));
  ch.poll();
  CHECK_EQ((m.ch[4].cs >> bcm2835::dma_regs::cs_priority_shift) & 0xffu, 0x95u);
  bcm2835::testing::settle(ch, m);
  CHECK(c.status.has_value());
}

namespace {
// A domain that counts the mappings in use, over a window placed anywhere.
struct counting_domain : machine::linear_dma_domain<noncoherent_memory> {
  using base = machine::linear_dma_domain<noncoherent_memory>;
  explicit counting_domain(std::uint64_t to) : base({phys_addr{0}, dma_addr{to}, arena}) {}
  int live = 0;
  std::expected<dma_addr, machine::dma_error> map(const lease& buffer, machine::dma_direction d) {
    const auto at = base::map(buffer, d);
    live += at ? 1 : 0;
    return at;
  }
  void unmap(const lease& buffer, machine::dma_direction d) {
    --live;
    base::unmap(buffer, d);
  }
};
using counting_channel =
    bcm2835::dma_channel<model_bus, counting_domain, bcm2835::testing::vclock, 4>;
} // namespace

TEST_CASE("dma: a copy whose destination is refused leaves its source unmapped") {
  model_t m{g_mem};
  g_mem.sync();
  counting_domain dom{bcm2835::testing::pi3_bus_base};
  counting_channel ch(m.s.bus(), dom, m.clock, blocks(1), {.channel = 4, .channel_mask = pi3_mask});
  REQUIRE(ch.init().has_value());
  alignas(64) static std::byte outside[64];
  lease far = lease::borrow(outside);
  far.append(64);
  bcm2835::dma_completion c;
  CHECK(drive(ch, m, copy_into(ch, region(buffers_at, 64, 0), std::move(far), c)));
  REQUIRE(!c.status);
  CHECK_EQ(c.status.error(), dma_error::unaddressable);
  CHECK_EQ(dom.live, 0);
}

TEST_CASE("dma: a buffer past the engine's 32 address bits is refused, the last one before not") {
  model_t m{g_mem};
  g_mem.sync();
  // The arena's byte buffers_at + 64 is at 4 GiB.
  counting_domain dom{0x1'0000'0000ull - buffers_at - 64};
  counting_channel ch(m.s.bus(), dom, m.clock, blocks(1), {.channel = 4, .channel_mask = pi3_mask});
  REQUIRE(ch.init().has_value());
  bcm2835::dma_completion c;
  const bcm2835::dma_peripheral fifo{dma_addr{0x7e204004u}, 6};
  CHECK(drive(ch, m, send_to(ch, region(buffers_at, 64, 1), fifo, c)));
  REQUIRE(!c.status);
  CHECK_EQ(c.status.error(), dma_error::fault); // the engine had it; the model has no RAM there
  CHECK(drive(ch, m, send_to(ch, region(buffers_at + 4, 64, 1), fifo, c)));
  REQUIRE(!c.status);
  CHECK_EQ(c.status.error(), dma_error::unaddressable);
  CHECK_EQ(dom.live, 0);
}

// --- interrupts --------------------------------------------------------------------------

TEST_CASE("dma: with interrupts one line rise ends a chain, and the driver releases the line") {
  for (const bool middle : {false, true}) { // whichever way the silicon reads INTEN
    model_t m{g_mem};
    m.middle_inten = middle;
    g_mem.sync();
    domain_of<noncoherent_memory> dom;
    irq_channel_t ch(m.s.bus(), dom, m.clock, blocks(4),
                     {.channel = 4, .channel_mask = pi3_mask, .max_block_bytes = 1024});
    REQUIRE(ch.init().has_value());
    bcm2835::dma_completion c;
    const auto run = bcm2835::testing::drive_on_line(
        ch, m, [&] { return m.line(20); },
        copy_into(ch, region(buffers_at, 3000, 9), region(buffers_at + 4096, 3000, 0), c));
    REQUIRE(run.done);
    REQUIRE(c.status.has_value());
    CHECK(holds(c.destination, 9));
    CHECK_EQ(m.blocks_loaded, 3u);
    CHECK_EQ(m.interrupts, 1u);
    CHECK_EQ(run.polls, 2u); // the submission and the end
    CHECK_EQ(run.stuck_high, 0u);
    CHECK(!m.line(20));
    CHECK_EQ(m.clock.t.ns, 750 * m.word_ns); // at the last word, not at the bound
    CHECK_EQ(m.violations, 0u);
  }
}

TEST_CASE("dma: without interrupts no control block asks for one") {
  fixture<noncoherent_memory> f;
  REQUIRE(f.chan.init().has_value());
  bcm2835::dma_completion c;
  CHECK(f.run(copy_into(f.chan, region(buffers_at, 64, 1), region(buffers_at + 256, 64, 0), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(f.m.interrupts, 0u);
}

TEST_CASE("dma: a lost interrupt costs the wait to the bound, not the transfer") {
  model_t m{g_mem};
  m.lose_interrupts = true;
  g_mem.sync();
  domain_of<noncoherent_memory> dom;
  irq_channel_t ch(m.s.bus(), dom, m.clock, blocks(4), {.channel = 4, .channel_mask = pi3_mask});
  REQUIRE(ch.init().has_value());
  bcm2835::dma_completion c;
  const auto run = bcm2835::testing::drive_on_line(
      ch, m, [&] { return m.line(20); },
      copy_into(ch, region(buffers_at, 1000, 9), region(buffers_at + 4096, 1000, 0), c));
  REQUIRE(run.done);
  CHECK(c.status.has_value());
  CHECK(holds(c.destination, 9));
  CHECK_EQ(m.clock.t.ns, 1'000'000 + time::milliseconds(10).ns);
}

TEST_CASE("dma: channels 11 and 12 share a line, and each releases only its own interrupt") {
  model_t m{g_mem};
  g_mem.sync();
  domain_of<noncoherent_memory> dom;
  const auto cbs = blocks(8);
  irq_channel_t a(m.s.bus(), dom, m.clock, cbs.first(4), {.channel = 11, .channel_mask = pi3_mask});
  irq_channel_t b(m.s.bus(), dom, m.clock, cbs.last(4), {.channel = 12, .channel_mask = pi3_mask});
  REQUIRE(a.init().has_value());
  REQUIRE(b.init().has_value());
  bcm2835::dma_completion ca, cb;
  bcm2835::testing::done_hook ha, hb;
  start_detached(copy_into(a, region(buffers_at, 64, 1), region(buffers_at + 256, 64, 0), ca), &ha);
  start_detached(copy_into(b, region(buffers_at + 512, 64, 2), region(buffers_at + 768, 64, 0), cb),
                 &hb);
  a.poll();
  b.poll();
  CHECK(!m.line(27));
  m.advance_to(m.clock.t + time::microseconds(1));
  CHECK(m.line(27));
  CHECK(!m.line(26) && !m.line(20));
  CHECK_EQ(m.s.bus().read<std::uint32_t>(bcm2835::dma_regs::int_status), 3u << 11);
  a.poll();
  CHECK(ha.done && !hb.done);
  CHECK(m.line(27)); // channel 12's is still pending
  b.poll();
  CHECK(hb.done);
  CHECK(!m.line(27));
  CHECK(holds(ca.destination, 1) && holds(cb.destination, 2));
}

TEST_CASE("dma: with interrupts a stopped transfer leaves the line low") {
  model_t m{g_mem};
  g_mem.sync();
  domain_of<noncoherent_memory> dom;
  irq_channel_t ch(m.s.bus(), dom, m.clock, blocks(4), {.channel = 4, .channel_mask = pi3_mask});
  REQUIRE(ch.init().has_value());
  io::cancel_source s;
  bcm2835::dma_completion c;
  bcm2835::testing::done_hook hook;
  start_detached(
      copy_into(ch, region(buffers_at, 64, 1), region(buffers_at + 256, 64, 0), c, s.token()),
      &hook);
  ch.poll();
  m.writes_stuck = true;
  m.advance_to(m.clock.t + time::microseconds(1));
  m.ch[4].cs |= bcm2835::dma_regs::cs_int; // it rose as the driver decided to stop
  s.request_cancel();
  ch.poll();
  CHECK(hook.done);
  CHECK(ch.wedged());
  CHECK(!m.line(20)); // or a level line would fire until the writes land
  m.land_writes();
  ch.poll();
  CHECK(!ch.wedged());
}

// --- writes that do not drain ------------------------------------------------------------

namespace {
// Leases whose release is counted: what the quarantine must hold back.
struct counted {
  int released = 0;
  lease at(std::size_t where, std::uint32_t n, std::uint8_t v) {
    lease l(
        g_mem.cpu.data() + where, n, [](void* c, std::byte*) noexcept { ++*static_cast<int*>(c); },
        &released);
    auto s = l.append(n);
    for (std::uint32_t i = 0; i < n; ++i)
      s[i] = static_cast<std::byte>(v + i);
    return l;
  }
};
constexpr std::size_t dst_at = buffers_at + 2048;
std::uint32_t ram_word(std::size_t at) {
  std::uint32_t w = 0;
  std::memcpy(&w, g_mem.ram.data() + at, 4);
  return w;
}
} // namespace

namespace {
// A copy stopped, for one of the three reasons a transfer is, with its first write out.
enum class why { cancel, bound, error };
struct wedged_copy : fixture<noncoherent_memory> {
  counted leases;
  io::cancel_source source;
  bcm2835::dma_completion done;
  bcm2835::testing::done_hook hook;
  explicit wedged_copy(why w) {
    (void)chan.init();
    start_detached(copy_into(chan, leases.at(buffers_at, 64, 1), leases.at(dst_at, 64, 0), done,
                             source.token()),
                   &hook);
    chan.poll();
    m.writes_stuck = true;
    m.advance_to(m.clock.t + time::nanoseconds(5 * m.word_ns));
    if (w == why::cancel)
      source.request_cancel();
    else if (w == why::bound)
      m.advance_to(chan.next_due());
    else
      m.ch[4].cs |= bcm2835::dma_regs::cs_error;
    chan.poll();
  }
};
} // namespace

TEST_CASE("dma: a stop whose writes do not drain is fault, and keeps the leases") {
  for (const why w : {why::cancel, why::bound, why::error}) {
    wedged_copy f(w);
    REQUIRE(f.m.ch[4].late); // one write is on its way
    REQUIRE(f.hook.done);
    REQUIRE(!f.done.status);
    CHECK_EQ(f.done.status.error(), dma_error::fault);
    CHECK(!f.done.buffer && !f.done.destination);
    CHECK_EQ(f.done.transferred, 4u);
    CHECK_EQ(f.leases.released, 0);
    CHECK(f.chan.wedged());
    CHECK_EQ(f.chan.stuck_writes(), 1u);
    CHECK_EQ(f.chan.in_flight(), 1u);
    CHECK_EQ(f.m.violations, 0u); // not reset
    f.m.land_writes();
  }
}

TEST_CASE("dma: a wedged channel looks again by itself, and once drained it works again") {
  for (const why w : {why::cancel, why::bound, why::error}) {
    wedged_copy f(w);
    CHECK_EQ((f.chan.next_due() - f.m.clock.t).ns, bcm2835::dma_wedged_recheck.ns);
    f.m.advance_to(f.chan.next_due());
    CHECK(!f.chan.poll()); // still out: nothing changes, and it is not due again at once
    CHECK(f.chan.next_due() > f.m.clock.t);
    CHECK_EQ(f.leases.released, 0);
    f.m.land_writes(); // into memory that is still the transfer's
    CHECK_EQ(ram_word(dst_at), 0x04030201u);
    CHECK_EQ(f.leases.released, 0);
    CHECK(f.chan.poll());
    CHECK(!f.chan.wedged());
    CHECK_EQ(f.leases.released, 2);
    CHECK_EQ(f.chan.in_flight(), 0u);
    CHECK_EQ(f.m.ch[4].cs, 0u); // reset, only now
    CHECK_EQ(f.m.violations, 0u);
    bcm2835::dma_completion c;
    CHECK(f.run(copy_into(f.chan, region(buffers_at, 64, 7), region(dst_at, 64, 0), c)));
    CHECK(c.status.has_value() && holds(c.destination, 7));
  }
}

TEST_CASE("dma: a wedged channel refuses queued and new transfers with their leases") {
  fixture<noncoherent_memory> f;
  REQUIRE(f.chan.init().has_value());
  io::cancel_source s;
  bcm2835::dma_completion a, b, c;
  bcm2835::testing::done_hook ha, hb;
  start_detached(copy_into(f.chan, region(buffers_at, 64, 1), region(dst_at, 64, 0), a, s.token()),
                 &ha);
  start_detached(copy_into(f.chan, region(buffers_at + 256, 64, 1), region(dst_at + 256, 64, 0), b),
                 &hb);
  f.chan.poll();
  f.m.writes_stuck = true;
  f.m.advance_to(f.m.clock.t + time::microseconds(1));
  s.request_cancel();
  f.chan.poll();
  REQUIRE(ha.done && hb.done); // the queued one does not wait for the engine
  REQUIRE(!b.status);
  CHECK_EQ(b.status.error(), dma_error::fault);
  CHECK(b.buffer.size() == 64 && b.destination.size() == 64);
  const auto t0 = f.m.clock.t;
  CHECK(f.run(copy_into(f.chan, region(buffers_at + 256, 64, 1), region(dst_at + 256, 64, 0), c)));
  REQUIRE(!c.status);
  CHECK_EQ(c.status.error(), dma_error::fault);
  CHECK(c.buffer && c.destination);
  CHECK_EQ((f.m.clock.t - t0).ns, 0); // at once
  CHECK_EQ(f.m.blocks_loaded, 1u);
  f.m.land_writes();
  f.chan.poll();
}

TEST_CASE("dma: a transfer abandoned and then wedged gives its leases back once drained") {
  fixture<noncoherent_memory> f;
  REQUIRE(f.chan.init().has_value());
  counted n;
  {
    bcm2835::dma_completion c;
    auto t = copy_into(f.chan, n.at(buffers_at, 64, 1), n.at(dst_at, 64, 0), c);
    t.handle().resume();
    f.chan.poll();
    f.m.writes_stuck = true;
    f.m.advance_to(f.m.clock.t + time::microseconds(1));
  }
  f.chan.poll(); // the abandoned awaiter's cancel
  CHECK(f.chan.wedged());
  CHECK_EQ(n.released, 0);
  f.m.land_writes();
  f.chan.poll();
  CHECK_EQ(n.released, 2);
  CHECK_EQ(f.chan.in_flight(), 0u);
}

TEST_CASE("dma: destroying the driver stops an abandoned transfer and releases its leases") {
  model_t m{g_mem};
  g_mem.sync();
  domain_of<noncoherent_memory> dom;
  counted n;
  {
    channel_t<noncoherent_memory> ch(m.s.bus(), dom, m.clock, blocks(1),
                                     {.channel = 4, .channel_mask = pi3_mask});
    REQUIRE(ch.init().has_value());
    bcm2835::dma_completion c;
    auto t = copy_into(ch, n.at(buffers_at, 64, 1), n.at(dst_at, 64, 0), c);
    t.handle().resume();
    ch.poll();
    CHECK(m.running(4));
  }
  CHECK(!m.running(4));
  CHECK_EQ(n.released, 2);
  const std::uint64_t moved = m.words;
  m.advance_to(m.clock.t + time::milliseconds(1));
  CHECK_EQ(m.words, moved);
}

namespace {
// Copies `src` to `dst` on a driver of its own with the first write stuck, abandons the
// transfer and destroys the driver: wedged before the destructor (`noticed`) or in it.
void destroy_wedged(model_t& m, lease src, lease dst, bool noticed) {
  g_mem.sync();
  domain_of<noncoherent_memory> dom;
  channel_t<noncoherent_memory> ch(m.s.bus(), dom, m.clock, blocks(2),
                                   {.channel = 4, .channel_mask = pi3_mask});
  REQUIRE(ch.init().has_value());
  bcm2835::dma_completion c;
  {
    auto t = copy_into(ch, std::move(src), std::move(dst), c);
    t.handle().resume();
    ch.poll();
    m.writes_stuck = true;
    m.advance_to(m.clock.t + time::microseconds(1));
  }
  if (noticed) {
    ch.poll();
    CHECK(ch.wedged());
  }
}
} // namespace

TEST_CASE("dma: destroying a wedged driver leaks the leases and leaves the channel paused") {
  for (const bool noticed : {true, false}) {
    model_t m{g_mem};
    counted n;
    destroy_wedged(m, n.at(buffers_at, 64, 1), n.at(dst_at, 64, 0), noticed);
    CHECK(m.s.reads() < bcm2835::dma_max_polls + 100u); // one bounded wait
    CHECK_EQ(n.released, 0);
    CHECK(!m.running(4));
    CHECK_EQ(m.violations, 0u); // not reset with a write out
    // The control blocks are the caller's again: the paused channel never reads them.
    std::memset(g_mem.cpu.data() + cb_at, 0xff, 2 * sizeof(bcm2835::dma_cb));
    g_mem.clean({g_mem.cpu.data() + cb_at, 2 * sizeof(bcm2835::dma_cb)});
    m.advance_to(m.clock.t + time::milliseconds(20));
    CHECK_EQ(m.blocks_loaded, 1u);
    m.land_writes();
    CHECK_EQ(ram_word(dst_at), 0x04030201u); // into memory nobody was given
    CHECK_EQ(n.released, 0);
  }
}

TEST_CASE("dma: a new driver refuses a channel with writes out, and works once they landed") {
  for (const bool noticed : {true, false}) {
    model_t m{g_mem};
    counted n;
    destroy_wedged(m, n.at(buffers_at, 64, 1), n.at(dst_at, 64, 0), noticed);
    domain_of<noncoherent_memory> dom;
    channel_t<noncoherent_memory> next(m.s.bus(), dom, m.clock, blocks(2),
                                       {.channel = 4, .channel_mask = pi3_mask});
    const auto refused = next.init();
    REQUIRE(!refused);
    CHECK_EQ(refused.error(), dma_error::fault);
    CHECK_EQ(m.violations, 0u);
    m.land_writes();
    REQUIRE(next.init().has_value());
    bcm2835::dma_completion c;
    CHECK(drive(next, m, copy_into(next, region(buffers_at, 64, 5), region(dst_at, 64, 0), c)));
    CHECK(c.status.has_value() && holds(c.destination, 5));
    CHECK_EQ(n.released, 0);
  }
}

namespace {
// Pages from the arena, for a pool whose buffers the engine can reach.
struct arena_pages {
  static inline std::size_t next = 64 * 1024;
  static void* allocate(std::size_t n, std::size_t align) noexcept {
    next = (next + align - 1) / align * align;
    if (next + n > arena)
      return nullptr;
    return g_mem.cpu.data() + std::exchange(next, next + n);
  }
  static void deallocate(void*, std::size_t, std::size_t) noexcept {}
};

// Wedges a transfer whose buffers are `pool`'s and destroys the driver.
template <class Pool>
void leak_two(Pool& pool) {
  model_t m{g_mem};
  lease a = pool.try_acquire(), b = pool.try_acquire();
  (void)a.append(64);
  (void)b.append(64);
  destroy_wedged(m, std::move(a), std::move(b), true);
}
} // namespace

TEST_CASE("dma: a pool with leaked buffers never lends them again, and panics if destroyed") {
  using pool_t = paged_buffer_pool<arena_pages>;
  CHECK(testing::panics([] {
    pool_t pool{4096};
    leak_two(pool);
  }));
  // Kept for the rest of the program, as the header asks, the pool goes on without them.
  alignas(pool_t) static std::byte storage[sizeof(pool_t)];
  auto& pool = *new (storage) pool_t{4096};
  leak_two(pool);
  CHECK_EQ(pool.stats().live_bytes, 2u * 4096u);
  std::array<lease, 8> held;
  for (lease& l : held) {
    l = pool.try_acquire();
    REQUIRE(static_cast<bool>(l));
  }
  CHECK_EQ(pool.stats().live_bytes, 10u * 4096u);
}
