// bcm2835 DMA: a legacy channel over the register model (dma_model.hpp) and memory that is
// not coherent with the CPU's cache, through DMA domains (decision 0039): the source and
// the control blocks cleaned, the destination invalidated before and after, a dirty
// destination line not written back over what the engine wrote; a coherent domain doing
// no maintenance; the model catching a domain that does none. Then the engine: lite
// channels' chains, peripheral transfers paced by DREQ, errors, the bound, cancels,
// abandoned transfers and refusals.
#include "bus_drive.hpp"
#include "dma_model.hpp"

#include <cstring>
#include <new>
#include <vtr/bcm2835/dma.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using bcm2835::dma_error;
using bcm2835::model::drive;

namespace {

constexpr std::size_t arena = 256 * 1024;
using mem_t = bcm2835::model::coherence_model<arena>;
using model_t = bcm2835::model::dma_model<arena>;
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
            {phys_addr{0}, dma_addr{bcm2835::model::pi3_bus_base}, arena}) {}
};

using model_bus = model_t::space::bus_type;
template <class M, std::size_t Depth = 4>
using channel_t = bcm2835::dma_channel<model_bus, domain_of<M>, bcm2835::model::vclock, Depth>;

// Arena layout: control blocks at 0, then buffers at 4 KiB.
constexpr std::size_t cb_at = 0, buffers_at = 4096;

std::span<bcm2835::dma_cb> blocks(std::size_t n) {
  auto* p = new (g_mem.cpu.data() + cb_at) bcm2835::dma_cb[n];
  return {p, n};
}
// A lease over the arena at byte `at`, of `n` bytes, filled with `v + i`.
lease region(std::size_t at, std::uint32_t n, std::uint8_t v) {
  lease l = lease::borrow({g_mem.cpu.data() + at, n});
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
  bcm2835::dma_completion c;
  CHECK(f.run(copy_into(f.chan, region(buffers_at, 128, 3), region(buffers_at + 512, 128, 0), c)));
  REQUIRE(c.status.has_value());
  CHECK(holds(c.destination, 3));
  CHECK_EQ(g_coherent_calls, 0u);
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
  bcm2835::model::done_hook hook;
  start_detached(
      copy_into(ch, region(buffers_at, 3000, 9), region(buffers_at + 4096, 3000, 0), c, s.token()),
      &hook);
  ch.poll();
  m.advance_to(m.clock.t + time::nanoseconds((256 + 100) * m.word_ns));
  s.request_cancel();
  bcm2835::model::settle(ch, m);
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
  static std::byte outside[64];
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

TEST_CASE("dma: no END by the bound is timeout with what moved; stuck writes are counted") {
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
  f.m.stall = false;
  f.m.writes_stuck = true;
  f.m.stall = true;
  CHECK(f.run(copy_into(f.chan, region(buffers_at, 8, 1), region(buffers_at + 2048, 8, 0), c)));
  CHECK_EQ(c.status.error(), dma_error::timeout);
  CHECK_EQ(f.chan.stuck_writes(), 1u);
  f.m.stall = f.m.writes_stuck = false;
  CHECK(f.run(copy_into(f.chan, region(buffers_at, 8, 1), region(buffers_at + 2048, 8, 0), c)));
  CHECK(c.status.has_value());
}

TEST_CASE("dma: a cancel stops the transfer in flight and reports what moved") {
  fixture<noncoherent_memory> f;
  REQUIRE(f.chan.init().has_value());
  io::cancel_source s;
  bcm2835::dma_completion c;
  bcm2835::model::done_hook hook;
  start_detached(
      send_to(f.chan, region(buffers_at, 64, 1), {dma_addr{0x7e204004u}, 6}, c, s.token()), &hook);
  f.chan.poll();
  f.m.advance_to(f.m.clock.t + time::nanoseconds(3 * f.m.dreq_word_ns));
  s.request_cancel();
  bcm2835::model::settle(f.chan, f.m);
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
  bcm2835::model::done_hook ha, hb;
  start_detached(send_to(f.chan, region(buffers_at, 16, 1), {dma_addr{0x7e204004u}, 6}, a), &ha);
  start_detached(copy_into(f.chan, region(buffers_at + 64, 8, 1), region(buffers_at + 128, 8, 0), b,
                           s.token()),
                 &hb);
  s.request_cancel();
  bcm2835::model::settle(f.chan, f.m);
  REQUIRE(ha.done);
  REQUIRE(hb.done);
  CHECK(a.status.has_value());
  CHECK_EQ(b.status.error(), dma_error::canceled);
  CHECK(b.buffer && b.destination);
  CHECK_EQ(f.m.blocks_loaded, 1u);
  // Abandoned while on the engine: it runs to its end, and the slot is freed with both
  // leases given back (counted by their release).
  int released = 0;
  const release_fn count = [](void* ctx, std::byte*) noexcept { ++*static_cast<int*>(ctx); };
  {
    bcm2835::dma_completion c;
    lease src(g_mem.cpu.data() + buffers_at, 4000, count, &released);
    (void)src.append(4000);
    lease dst(g_mem.cpu.data() + buffers_at + 8192, 4000, count, &released);
    (void)dst.append(4000);
    auto t = copy_into(f.chan, std::move(src), std::move(dst), c);
    t.handle().resume();
    f.chan.poll();
  }
  CHECK_EQ(f.chan.table_stats().abandoned, 1u);
  CHECK_EQ(released, 0); // the engine still has them
  bcm2835::model::settle(f.chan, f.m);
  CHECK_EQ(f.chan.in_flight(), 0u);
  CHECK_EQ(released, 2);
  CHECK_EQ(f.m.ch[4].cs & bcm2835::dma_regs::cs_active, 0u);
}
