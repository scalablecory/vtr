// The Cadence GEM driver against its register model (sim_gem.hpp): initialization and its
// failures, the shared packet contract, ring wraparound, the stop at a full receive ring
// and the restart, hostile write-backs, transmit backpressure and errors, DMA refusals,
// interrupts, the link mode from the PHY, the MDIO port with the PHY drivers on it, PHY
// loopback, and shutdown with buffers in flight. Every fixture checks on destruction that
// the model saw no access the hardware would refuse and no broken device rule (the
// priority queue parked included), and that every mapping was given back.
#include <vtr/cadence/testing/sim_gem.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

#include <array>
#include <cstdio>

using namespace vtr;
using cadence::testing::host_dma;
using cadence::testing::sim_gem;

TEST_CASE("each error of init has words") {
  using cadence::gem_init_error;
  CHECK_EQ(testing::error_text_fault(gem_init_error::bad_config, gem_init_error::no_buffers), "");
}

TEST_CASE("a configuration is valid when the rings and the clock are possible") {
  CHECK(cadence::gem_config{}.valid());
  CHECK(cadence::gem_config{.rx_ring = 2, .tx_ring = 2, .pclk_hz = 540'000'000}.valid());
  CHECK(!cadence::gem_config{.pclk_hz = 540'000'001}.valid());
  for (std::uint16_t bad : {std::uint16_t{1}, std::uint16_t{257}}) {
    CHECK(!cadence::gem_config{.rx_ring = bad}.valid());
    CHECK(!cadence::gem_config{.tx_ring = bad}.valid());
  }
}
namespace bits = cadence::gem_bits;
namespace reg = cadence::gem_reg;

namespace {

cadence::gem_config small_config() {
  cadence::gem_config c;
  c.rx_ring = 16;
  c.tx_ring = 16;
  return c;
}

constexpr std::size_t rx_count = 48;
const io::mac_address board_mac{{0x02, 0x76, 0x74, 0x72, 0x00, 0x02}};

struct fixture {
  using bus = sim_gem::space::bus_type;
  using driver = cadence::gem_device<bus, host_dma>;
  using device_type = driver;

  explicit fixture(sim_gem::options o = sim_gem::options(), cadence::gem_config c = small_config())
      : dev(dma, o) {
    auto r = drv.init(dev.bus(), dma, mem, rx_pool, clock, c);
    ok = r.has_value();
    if (!ok)
      err = r.error();
  }
  ~fixture() {
    drv.shutdown();
    for (const char* v : dev.violations)
      std::fprintf(stderr, "  driver broke a device rule: %s\n", v);
    CHECK(dev.violations.empty());
    if (dev.s.faults() != 0)
      std::fprintf(stderr, "  register fault at 0x%x (kind %d, write %d)\n",
                   dev.s.first_fault().offset, static_cast<int>(dev.s.first_fault().kind),
                   static_cast<int>(dev.s.first_fault().write));
    CHECK_EQ(dev.s.faults(), 0u);
    CHECK_EQ(dma.mismatched, 0);
    CHECK_EQ(dma.live, 0);
    CHECK_EQ(dma.live_static, 0);
  }
  fixture(const fixture&) = delete;
  fixture& operator=(const fixture&) = delete;

  sim::world world;
  sim::virtual_clock clock{world};
  host_dma dma;
  sim_gem dev;
  fixed_buffer_pool<2048, rx_count> rx_pool;
  fixed_buffer_pool<2048, 64> pool;
  fixed_buffer_pool<2048, 1> fault_pool; // fail_device's frame, held by the device until shutdown
  alignas(64) std::byte mem[driver::memory_needed(256, 256)];
  driver drv;
  bool ok = false;
  cadence::gem_init_error err{};

  driver& device() { return drv; }
  task<void> inject(std::span<const std::byte> f) {
    dev.deliver(f);
    co_return;
  }
  task<std::size_t> capture(std::span<std::byte> out) {
    if (dev.sent.empty())
      co_return 0;
    auto f = std::move(dev.sent.front());
    dev.sent.pop_front();
    std::memcpy(out.data(), f.data(), f.size());
    co_return f.size();
  }
  lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  // A frame fails with an AXI response error and the transmitter never stops: the next
  // poll's ring reset times out and fails the device.
  void fail_device() {
    dev.opts().tx_go_stuck = true;
    dev.opts().tx_fail_bits = bits::txstatus_resp_not_ok;
    lease out = fault_pool.try_acquire();
    std::memcpy(out.append(60).data(), frame(60, 9).data(), 60);
    (void)drv.try_transmit(std::move(out));
    drv.poll();
  }
  bool run(task<void> t, int polls = 100000) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    for (int i = 0; i < polls && !hook.done; ++i)
      drv.poll();
    return hook.done;
  }
  static std::vector<std::byte> frame(io::mac_address dst, std::size_t n, std::uint8_t k) {
    std::vector<std::byte> f(n);
    for (int i = 0; i < 6; ++i)
      f[i] = std::byte{dst.bytes[i]};
    for (int i = 6; i < 12; ++i)
      f[i] = std::byte{0x02};
    f[12] = std::byte{0x88};
    f[13] = std::byte{0xb5};
    for (std::size_t i = 14; i < n; ++i)
      f[i] = static_cast<std::byte>(k + i);
    return f;
  }
  std::vector<std::byte> frame(std::size_t n, std::uint8_t k) { return frame(drv.mac(), n, k); }
  // A receive that throws is a test failure.
  static task<void> receive_into(driver& d, lease b, io::cancel_token t,
                                 io::completion<std::size_t>& o) {
    io::testing::caught thrown;
    co_await io::testing::receive_caught(d, std::move(b), &o, &thrown, t);
    CHECK(thrown.kind == io::testing::thrown::none);
  }
  // Receives one frame now (polling); one that does not complete within 1000 polls is
  // canceled (and completes with error::canceled).
  io::completion<std::size_t> receive_now(lease l) {
    io::completion<std::size_t> out{std::unexpected(io::error::timed_out), {}};
    io::cancel_source stop;
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(receive_into(drv, std::move(l), stop.token(), out), &hook);
    for (int i = 0; i < 1000 && !hook.done; ++i)
      drv.poll();
    if (!hook.done) {
      stop.request_cancel();
      drv.poll();
    }
    REQUIRE(hook.done);
    return out;
  }
  bool send(std::size_t n, std::uint8_t k) {
    auto l = pool.try_acquire();
    auto f = frame(n, k);
    std::memcpy(l.append(static_cast<std::uint32_t>(n)).data(), f.data(), n);
    return drv.try_transmit(std::move(l)).has_value();
  }
};

} // namespace

// --- initialization ------------------------------------------------------------------------

TEST_CASE("init reads the MAC, programs the MAC and DMA and fills the receive ring") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(f.drv.mac() == board_mac);
  CHECK(f.dev.sar_active()); // the high word written after the low
  CHECK_EQ(f.dev.reg32(reg::nwctrl::offset), bits::nwctrl_mpe | bits::nwctrl_te | bits::nwctrl_re);
  CHECK_EQ(f.dev.reg32(reg::nwcfg::offset), 0x00080000u | bits::nwcfg_fcs_remove |
                                                bits::nwcfg_mcast_hash | bits::nwcfg_fd |
                                                bits::nwcfg_gige);
  CHECK_EQ(f.dev.reg32(reg::dmacfg::offset), bits::dmacfg_addr64 | (0x20u << 16) |
                                                 bits::dmacfg_rx_pbuf_full |
                                                 bits::dmacfg_tx_pbuf_full | 0x10u);
  CHECK_EQ(f.dev.reg32(reg::hashlo::offset), 0xffffffffu);
  CHECK_EQ(f.dev.reg32(reg::hashhi::offset), 0xffffffffu);
  CHECK_EQ(f.drv.rx_posted(), 16u); // every descriptor holds a buffer
  CHECK_EQ(f.rx_pool.available(), rx_count - 16u);
  CHECK_EQ(f.drv.priority_queues(), 0x2u);
  CHECK(!f.dev.rx_stopped());
  CHECK_EQ(f.dev.imr(),
           0x07ffffffu & ~(bits::isr_rx_complete | bits::isr_rx_used | bits::isr_tx_used |
                           bits::isr_tx_underrun | bits::isr_tx_retry_limit | bits::isr_tx_corrupt |
                           bits::isr_tx_complete | bits::isr_rx_overrun | bits::isr_resp_not_ok));
}

TEST_CASE("the data bus width is the design's") {
  sim_gem::options o;
  o.dcfg1 = 0x02d00110 | (2u << 25); // 64 bits
  fixture f(o);
  REQUIRE(f.ok);
  CHECK_EQ(f.dev.reg32(reg::nwcfg::offset) & bits::nwcfg_dbw_mask, 1u << 21);
  sim_gem::options p;
  p.dcfg1 = (p.dcfg1 & ~(7u << 25)) | (4u << 25); // 128 bits
  fixture g(p);
  CHECK_EQ(g.dev.reg32(reg::nwcfg::offset) & bits::nwcfg_dbw_mask, 2u << 21);
}

TEST_CASE("a configured MAC replaces the one in specific address 1") {
  auto c = small_config();
  c.mac = io::mac_address{{0x02, 0, 0, 0, 0, 0x42}};
  fixture f({}, c);
  REQUIRE(f.ok);
  CHECK(f.drv.mac() == c.mac);
  CHECK_EQ(f.dev.reg32(reg::spaddr1lo::offset), 0x00000002u);
  CHECK_EQ(f.dev.reg32(reg::spaddr1hi::offset), 0x4200u);
  // Unicast to it is received, to the board's MAC is not.
  CHECK(f.dev.deliver(f.frame(c.mac, 60, 1)));
  CHECK(!f.dev.deliver(f.frame(board_mac, 60, 1)));
}

TEST_CASE("without priority queues nothing is parked; with seven all are") {
  sim_gem::options o;
  o.queues = 1;
  fixture f(o);
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.priority_queues(), 0u);
  sim_gem::options p;
  p.queues = 8;
  fixture g(p);
  REQUIRE(g.ok);
  CHECK_EQ(g.drv.priority_queues(), 0xfeu);
  for (std::uint32_t q = 1; q < 8; ++q)
    CHECK(g.dev.reg32(reg::q_rxqbase + 4 * (q - 1)) != 0);
}

TEST_CASE("init failures are reported and give every buffer and mapping back") {
  for (std::uint16_t bad : {std::uint16_t{0}, std::uint16_t{1}, std::uint16_t{257}}) {
    auto c = small_config();
    c.rx_ring = bad;
    fixture f({}, c);
    CHECK(f.err == cadence::gem_init_error::bad_config);
    c = small_config();
    c.tx_ring = bad;
    fixture g({}, c);
    CHECK(g.err == cadence::gem_init_error::bad_config);
  }
  {
    sim_gem::options o;
    o.modid = 0x00010000; // a MACB: module ID 1
    fixture f(o);
    CHECK(f.err == cadence::gem_init_error::not_gem);
    o.modid = 0xffffffff; // nobody answers on this bus
    fixture g(o);
    CHECK(g.err == cadence::gem_init_error::not_gem);
  }
  {
    sim_gem::options o;
    o.addr64 = false;
    fixture f(o);
    CHECK(f.err == cadence::gem_init_error::unsupported);
  }
  {
    sim_gem::options o;
    o.mac = io::mac_address{};
    fixture f(o);
    CHECK(f.err == cadence::gem_init_error::no_mac);
    CHECK_EQ(f.rx_pool.available(), rx_count);
    sim_gem::options m;
    m.mac = io::mac_address{{0x01, 0, 0x5e, 0, 0, 1}};
    fixture g(m);
    CHECK(g.err == cadence::gem_init_error::no_mac);
  }
  {
    auto c = small_config();
    c.rx_ring = 64; // more than the pool holds
    fixture f({}, c);
    CHECK(f.err == cadence::gem_init_error::no_buffers);
    CHECK_EQ(f.rx_pool.available(), rx_count);
    CHECK(!f.drv.memory_mapped());
  }
  {
    fixture f;
    f.drv.shutdown();
    f.dma.refuse_static = true;
    auto r = f.drv.init(f.dev.bus(), f.dma, f.mem, f.rx_pool, f.clock, small_config());
    CHECK(!r && r.error() == cadence::gem_init_error::no_memory);
    f.dma.refuse_static = false;
    r = f.drv.init(f.dev.bus(), f.dma, std::span<std::byte>(f.mem).first(100), f.rx_pool, f.clock,
                   small_config());
    CHECK(!r && r.error() == cadence::gem_init_error::no_memory);
    r = f.drv.init(f.dev.bus(), f.dma, std::span<std::byte>(f.mem).subspan(16), f.rx_pool, f.clock,
                   small_config());
    CHECK(!r && r.error() == cadence::gem_init_error::no_memory);
    f.dma.static_bias = 8; // mapped misaligned
    r = f.drv.init(f.dev.bus(), f.dma, f.mem, f.rx_pool, f.clock, small_config());
    CHECK(!r && r.error() == cadence::gem_init_error::no_memory);
    // Mapped across a 4 GiB boundary: the queue base's high word is shared.
    f.dma.static_bias =
        ((std::uint64_t{1} << 32) - 64) - (reinterpret_cast<std::uintptr_t>(f.mem) & 0xffffffffu);
    r = f.drv.init(f.dev.bus(), f.dma, f.mem, f.rx_pool, f.clock, small_config());
    CHECK(!r && r.error() == cadence::gem_init_error::no_memory);
    f.dma.static_bias = 0;
    CHECK_EQ(f.dma.live_static, 0);
    CHECK_EQ(f.rx_pool.available(), rx_count);
  }
}

// --- the shared packet contract -------------------------------------------------------------

namespace {
bool contract_case(const char* name) {
  fixture f;
  if (!f.ok)
    return false;
  auto r = io::testing::run_packet_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  contract %s: %s\n", r.suite_case, r.expr);
  return r.ok();
}
} // namespace

TEST_CASE("contract: a unicast address and an MTU of at least 1500") {
  CHECK(contract_case("identity"));
}
TEST_CASE("contract: transmitted frames reach the device unchanged") {
  CHECK(contract_case("transmit"));
}
TEST_CASE("contract: frames from the device are received unchanged") {
  CHECK(contract_case("receive"));
}
TEST_CASE("contract: a canceled receive returns its buffer; receiving goes on") {
  CHECK(contract_case("cancel_receive"));
}
TEST_CASE("contract: an abandoned receive gives its buffer back; receiving goes on") {
  CHECK(contract_case("abandoned_receive"));
}
TEST_CASE("contract: an empty or oversized frame throws invalid_argument, its lease back") {
  CHECK(contract_case("transmit_refuses"));
}
TEST_CASE("contract: an 802.1Q-tagged frame of the MTU is sent whole") {
  CHECK(contract_case("tagged_frame"));
}
TEST_CASE("contract: as many frames are taken as it says it has room for") {
  CHECK(contract_case("room_is_kept"));
}
TEST_CASE("contract: a transmitter that does not stop fails receive and transmit with io_failure") {
  CHECK(contract_case("failed_device_throws"));
}

// --- rings ---------------------------------------------------------------------------------

TEST_CASE("rings of 2 and 8 wrap many times, in both directions") {
  for (std::uint16_t n : {std::uint16_t{2}, std::uint16_t{8}}) {
    auto c = small_config();
    c.rx_ring = n;
    c.tx_ring = n;
    fixture f({}, c);
    REQUIRE(f.ok);
    for (unsigned k = 0; k < 50; ++k) {
      const std::size_t len = 60 + (k * 37) % 1400;
      auto in = f.frame(len, static_cast<std::uint8_t>(k));
      REQUIRE(f.dev.deliver(in));
      auto r = f.receive_now(f.pool.try_acquire());
      REQUIRE(r.status.has_value());
      CHECK_EQ(*r.status, len);
      CHECK(std::memcmp(r.buffer.bytes().data(), in.data(), len) == 0);
      REQUIRE(f.send(len, static_cast<std::uint8_t>(k)));
      REQUIRE(!f.dev.sent.empty());
      CHECK(f.dev.sent.back() == in);
      f.dev.sent.clear();
      f.drv.poll();
    }
    CHECK_EQ(f.drv.stats().rx_frames, 50u);
    CHECK_EQ(f.drv.stats().tx_frames, 50u);
    CHECK_EQ(f.drv.rx_posted(), n);
    CHECK_EQ(f.drv.tx_in_flight(), 0u);
  }
}

TEST_CASE("a short frame is reported at the device's padded length of 60") {
  fixture f;
  REQUIRE(f.ok);
  auto in = f.frame(42, 1);
  REQUIRE(f.dev.deliver(in));
  auto r = f.receive_now(f.pool.try_acquire());
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 60u);
  CHECK(std::memcmp(r.buffer.bytes().data(), in.data(), 42) == 0);
}

TEST_CASE("a full ring stops the device; receiving restarts it, frames in order") {
  fixture f;
  REQUIRE(f.ok);
  for (unsigned k = 0; k < 16; ++k)
    REQUIRE(f.dev.deliver(f.frame(100, static_cast<std::uint8_t>(k))));
  CHECK(f.dev.rx_stopped());
  CHECK(!f.dev.deliver(f.frame(100, 99))); // no descriptor: not taken
  CHECK_EQ(f.dev.rx_stalled, 1u);
  for (unsigned k = 0; k < 16; ++k) {
    auto r = f.receive_now(f.pool.try_acquire());
    REQUIRE(r.status.has_value());
    CHECK(r.buffer.bytes()[14] == static_cast<std::byte>(k + 14));
  }
  // The first buffer posted after the stop re-enabled receive: the device reads again.
  CHECK(!f.dev.rx_stopped());
  CHECK_EQ(f.drv.stats().rx_restarts, 1u);
  REQUIRE(f.dev.deliver(f.frame(100, 7)));
  CHECK(f.receive_now(f.pool.try_acquire()).status.has_value());
  CHECK_EQ(f.drv.rx_posted(), 16u);
}

TEST_CASE("receive is not re-enabled while the device still holds buffers") {
  fixture f;
  REQUIRE(f.ok);
  for (unsigned k = 0; k < 40; ++k) {
    REQUIRE(f.dev.deliver(f.frame(80, static_cast<std::uint8_t>(k))));
    REQUIRE(f.receive_now(f.pool.try_acquire()).status.has_value());
  }
  CHECK_EQ(f.drv.stats().rx_restarts, 0u);
}

// --- write-backs the driver must not believe -----------------------------------------------

TEST_CASE("bad lengths and frames over several buffers are dropped and counted") {
  fixture f;
  REQUIRE(f.ok);
  REQUIRE(f.dev.forge_rx(bits::rx_sof | bits::rx_eof | 0));    // length 0
  REQUIRE(f.dev.forge_rx(bits::rx_sof | bits::rx_eof | 4000)); // past the buffer
  REQUIRE(f.dev.forge_rx(bits::rx_sof));                       // start, no end
  REQUIRE(f.dev.forge_rx(0));                                  // a continuation
  REQUIRE(f.dev.forge_rx(bits::rx_eof | 100));                 // its end
  REQUIRE(f.dev.forge_rx(bits::rx_eof | 100));                 // an end with no start
  auto in = f.frame(80, 3);
  REQUIRE(f.dev.deliver(in));
  auto r = f.receive_now(f.pool.try_acquire());
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 80u);
  CHECK_EQ(f.drv.stats().rx_bad_length, 2u);
  CHECK_EQ(f.drv.stats().rx_fragmented, 2u);
  CHECK_EQ(f.drv.stats().rx_frames, 1u);
  CHECK_EQ(f.drv.rx_posted(), 16u); // every dropped buffer went back
}

TEST_CASE("a frame longer than the device's buffer size is dropped whole") {
  fixture f;
  REQUIRE(f.ok);
  // The model splits by the DMA buffer size; with 64-byte buffers a 200-byte frame spans
  // four descriptors.
  f.dev.s.poke(reg::dmacfg::offset,
               (f.dev.reg32(reg::dmacfg::offset) & ~(0xffu << 16)) | (1u << 16));
  REQUIRE(f.dev.deliver(f.frame(200, 1)));
  f.dev.s.poke(reg::dmacfg::offset,
               (f.dev.reg32(reg::dmacfg::offset) & ~(0xffu << 16)) | (0x20u << 16));
  auto in = f.frame(90, 2);
  REQUIRE(f.dev.deliver(in));
  auto r = f.receive_now(f.pool.try_acquire());
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 90u);
  CHECK_EQ(f.drv.stats().rx_fragmented, 1u);
}

TEST_CASE("a used bit set on a descriptor not in flight is not believed") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.forge_used(false, 5); // transmit: nothing queued there
  f.drv.poll();
  CHECK_EQ(f.drv.tx_in_flight(), 0u);
  REQUIRE(f.send(64, 1));
  CHECK_EQ(f.drv.stats().tx_frames, 1u);
}

// --- transmit -------------------------------------------------------------------------------

TEST_CASE("a full transmit ring refuses sends until the device completes them") {
  sim_gem::options o;
  o.tx_paused = true;
  fixture f(o);
  REQUIRE(f.ok);
  for (unsigned k = 0; k < 15; ++k) {
    CHECK(f.drv.has_room(15 - k) && !f.drv.has_room(16 - k));
    REQUIRE(f.send(64, static_cast<std::uint8_t>(k)));
  }
  CHECK(!f.drv.has_room(1));
  CHECK(!f.send(64, 15));
  CHECK_EQ(f.drv.stats().tx_full, 1u);
  CHECK_EQ(f.drv.tx_in_flight(), 15u);
  f.dev.run_tx();
  CHECK_EQ(f.dev.sent.size(), 15u);
  CHECK(f.drv.has_room(15)); // it looks for itself
  (void)f.drv.poll();
  CHECK_EQ(f.drv.tx_in_flight(), 0u);
  CHECK_EQ(f.pool.available(), 64u);
  for (unsigned k = 0; k < 15; ++k)
    CHECK(f.dev.sent[k][14] == static_cast<std::byte>(k + 14));
}

TEST_CASE("frame sizes: 1 to 1514 bytes are sent, 0 and 1515 untagged throw invalid_argument") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(f.send(1514, 1));
  const io::testing::caught refused{io::testing::thrown::invalid_argument,
                                    io::error::invalid_argument};
  auto empty = f.pool.try_acquire();
  CHECK(io::testing::caught_from([&] { (void)f.drv.try_transmit(std::move(empty)); }) == refused);
  auto big = f.pool.try_acquire();
  big.append(1515);
  CHECK(io::testing::caught_from([&] { (void)f.drv.try_transmit(std::move(big)); }) == refused);
  // The refused leases released, and the first frame reclaimed by the next try_transmit.
  CHECK_EQ(f.pool.available(), 64u);
  CHECK_EQ(f.drv.stats().tx_frames, 1u);
  CHECK_EQ(f.dev.sent.size(), 1u);
}

TEST_CASE("transmit error bits in a completed descriptor are counted") {
  sim_gem::options o;
  o.tx_paused = true;
  fixture f(o);
  REQUIRE(f.ok);
  REQUIRE(f.send(64, 1));
  // The device reports a retry limit exceeded on the frame (bit 29) with used.
  f.dev.forge_used(false, 0);
  auto* d = reinterpret_cast<std::byte*>(static_cast<std::uintptr_t>(
      f.dev.reg32(reg::txqbase::offset) | (std::uint64_t{f.dev.reg32(reg::tbqph::offset)} << 32)));
  std::uint32_t w1;
  std::memcpy(&w1, d + 4, 4);
  w1 |= 1u << 29;
  std::memcpy(d + 4, &w1, 4);
  f.drv.poll();
  CHECK_EQ(f.drv.stats().tx_errors, 1u);
  CHECK_EQ(f.drv.tx_in_flight(), 0u);
}

namespace {
// A program that sleeps until the interrupt line rises: one frame fails with `status`, and the
// next one is good.
void fails_and_goes_on(std::uint32_t status, std::uint32_t cause, bool writes_back) {
  sim_gem::options o;
  o.tx_fail_writes_back = writes_back;
  fixture f(o);
  REQUIRE(f.ok);
  f.dev.opts().tx_fail_bits = status;
  REQUIRE(f.send(64, 1));
  CHECK(f.dev.line()); // the program wakes
  CHECK_EQ(f.drv.acknowledge(), cause);
  CHECK(f.drv.poll());
  CHECK_EQ(f.drv.stats().tx_resets, 1u); // the transmitter's ring starts anew
  CHECK_EQ(f.drv.stats().tx_dropped, writes_back ? 0u : 1u);
  CHECK_EQ(f.drv.stats().tx_errors, writes_back ? 1u : 0u);
  CHECK_EQ(f.pool.available(), 64u);
  REQUIRE(f.send(64, 2));
  f.drv.poll();
  REQUIRE(f.dev.sent.size() == 1u);
  CHECK(f.dev.sent[0][14] == static_cast<std::byte>(2 + 14));
  CHECK_EQ(f.drv.stats().tx_resets, 1u);
  CHECK_EQ(f.drv.stats().tx_dropped, writes_back ? 0u : 1u);
}
void fails_and_goes_on(std::uint32_t status, std::uint32_t cause) {
  fails_and_goes_on(status, cause, false);
  fails_and_goes_on(status, cause, true);
}
} // namespace

TEST_CASE("a frame that underran wakes a sleeping program, and the next one goes out") {
  fails_and_goes_on(bits::txstatus_underrun, bits::isr_tx_underrun);
}

TEST_CASE("a frame past its retry limit wakes a sleeping program, and the next one goes out") {
  fails_and_goes_on(bits::txstatus_retry_limit, bits::isr_tx_retry_limit);
}

TEST_CASE("a frame cut by a bus error wakes a sleeping program, and the next one goes out") {
  fails_and_goes_on(bits::txstatus_amba_error, bits::isr_tx_corrupt);
}

TEST_CASE("a frame with a refused bus access wakes a sleeping program, and the next goes out") {
  fails_and_goes_on(bits::txstatus_resp_not_ok, bits::isr_resp_not_ok);
}

TEST_CASE("a frame sent right after one that came back with an error is not dropped for it") {
  sim_gem::options o;
  o.tx_fail_writes_back = true;
  fixture f(o);
  REQUIRE(f.ok);
  f.dev.opts().tx_fail_bits = bits::txstatus_amba_error;
  REQUIRE(f.send(64, 1));
  REQUIRE(f.send(64, 2)); // nobody has polled in between
  f.drv.poll();
  CHECK_EQ(f.dev.sent.size(), 1u);
  CHECK_EQ(f.drv.stats().tx_dropped, 0u);
}

TEST_CASE("a transmitter that does not stop after a frame came back fails the next send") {
  sim_gem::options o;
  o.tx_fail_writes_back = true;
  o.tx_go_stuck = true;
  fixture f(o);
  REQUIRE(f.ok);
  f.dev.opts().tx_fail_bits = bits::txstatus_amba_error;
  REQUIRE(f.send(64, 1));
  CHECK(io::testing::caught_from([&] { (void)f.send(64, 2); }) ==
        io::testing::caught{io::testing::thrown::io_failure, io::error::io_failure});
  CHECK_EQ(f.pool.available(), 64u);
}

TEST_CASE("sends after shutdown throw state_conflict (closed)") {
  fixture f;
  REQUIRE(f.ok);
  f.drv.shutdown();
  CHECK(io::testing::caught_from([&] { (void)f.send(64, 1); }) ==
        io::testing::caught{io::testing::thrown::state_conflict, io::error::closed});
  CHECK_EQ(f.pool.available(), 64u);
}

TEST_CASE("a transmitter that does not stop after an error fails the device until init") {
  fixture f;
  REQUIRE(f.ok);
  f.fail_device();
  CHECK(!f.drv.ready());
  CHECK_EQ(f.drv.stats().tx_resets, 1u);
  CHECK_EQ(f.drv.stats().tx_stop_timeouts, 1u);
  const io::testing::caught failed{io::testing::thrown::io_failure, io::error::io_failure};
  CHECK(io::testing::caught_from([&] { (void)f.send(64, 1); }) == failed);
  CHECK_EQ(f.pool.available(), 64u);
  CHECK_EQ(f.fault_pool.available(), 0u); // its ring is not rewritten under a running device
  f.drv.shutdown();
  CHECK_EQ(f.fault_pool.available(), 1u);
  CHECK(io::testing::caught_from([&] { (void)f.send(64, 2); }) == failed);
  f.dev.opts().tx_go_stuck = false;
  REQUIRE(f.drv.init(f.dev.bus(), f.dma, f.mem, f.rx_pool, f.clock, small_config()).has_value());
  CHECK(f.send(64, 3));
  f.drv.shutdown(); // init cleared the failure: a stopped device is closed again
  CHECK(io::testing::caught_from([&] { (void)f.send(64, 4); }) ==
        io::testing::caught{io::testing::thrown::state_conflict, io::error::closed});
}

// --- DMA refusals and buffers ---------------------------------------------------------------

TEST_CASE("DMA refusals: a send fails, a receive buffer waits and is posted later") {
  fixture f;
  REQUIRE(f.ok);
  f.dma.capacity = f.dma.live; // no more mappings
  CHECK(!f.send(64, 1));
  CHECK_EQ(f.drv.stats().dma_map_failures, 1u);
  REQUIRE(f.dev.deliver(f.frame(64, 2)));
  // The received buffer's mapping ends on receive; the fresh lease's is refused.
  f.dma.capacity = f.dma.live - 1;
  auto r = f.receive_now(f.pool.try_acquire());
  REQUIRE(r.status.has_value());
  CHECK_EQ(f.drv.rx_posted(), 15u);
  CHECK_EQ(f.drv.stats().dma_map_failures, 2u);
  f.drv.poll();
  CHECK_EQ(f.drv.rx_posted(), 15u); // one attempt per poll, still refused
  CHECK_EQ(f.drv.stats().dma_map_failures, 3u);
  f.dma.capacity = -1;
  f.drv.poll();
  CHECK_EQ(f.drv.rx_posted(), 16u);
  CHECK_EQ(f.drv.stats().dma_map_failures, 3u);
}

TEST_CASE("a receive buffer the GEM cannot address is returned to its pool") {
  fixture f;
  REQUIRE(f.ok);
  f.dma.lease_bias = 4; // mapped at an address with a flag bit set
  REQUIRE(f.dev.deliver(f.frame(64, 2)));
  auto r = f.receive_now(f.pool.try_acquire());
  REQUIRE(r.status.has_value());
  CHECK_EQ(f.drv.stats().rx_misaligned, 1u);
  CHECK_EQ(f.drv.rx_posted(), 15u);
  CHECK_EQ(f.pool.available(), 64u); // the refused lease went back (r holds an rx_pool one)
  f.dma.lease_bias = 0;
}

TEST_CASE("a small lease gets a copy; one too small for the frame gets message_too_long") {
  fixture f;
  REQUIRE(f.ok);
  fixed_buffer_pool<256, 4> small;
  auto in = f.frame(200, 1);
  REQUIRE(f.dev.deliver(in));
  auto r = f.receive_now(small.try_acquire());
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 200u);
  CHECK(std::memcmp(r.buffer.bytes().data(), in.data(), 200) == 0);
  CHECK_EQ(f.drv.stats().rx_copied, 1u);
  REQUIRE(f.dev.deliver(f.frame(600, 2)));
  auto t = f.receive_now(small.try_acquire());
  CHECK(!t.status && t.status.error() == io::error::message_too_long);
  CHECK(!t.buffer.empty());
  CHECK_EQ(f.drv.stats().rx_too_long, 1u);
  CHECK_EQ(f.drv.rx_posted(), 16u);
}

TEST_CASE("a second receive at once fails with its lease; the first keeps waiting") {
  fixture f;
  REQUIRE(f.ok);
  io::completion<std::size_t> first{std::unexpected(io::error::timed_out), {}};
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(fixture::receive_into(f.drv, f.pool.try_acquire(), {}, first), &hook);
  auto second = f.receive_now(f.pool.try_acquire());
  CHECK(!second.status && second.status.error() == io::error::no_buffer_space);
  CHECK(!second.buffer.empty());
  REQUIRE(f.dev.deliver(f.frame(70, 1)));
  f.drv.poll();
  REQUIRE(hook.done);
  CHECK(first.status && *first.status == 70u);
}

TEST_CASE("shutdown with buffers in flight gives everything back; a waiting receive closes") {
  sim_gem::options o;
  o.tx_paused = true;
  fixture f(o);
  REQUIRE(f.ok);
  for (unsigned k = 0; k < 5; ++k)
    REQUIRE(f.send(64, static_cast<std::uint8_t>(k)));
  REQUIRE(f.dev.deliver(f.frame(64, 1)));
  io::completion<std::size_t> out{std::unexpected(io::error::timed_out), {}};
  io::testing::caught thrown;
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  REQUIRE(f.receive_now(f.pool.try_acquire()).status.has_value());
  start_detached(io::testing::receive_caught(f.drv, f.pool.try_acquire(), &out, &thrown), &hook);
  f.drv.shutdown();
  CHECK_EQ(f.dev.reg32(reg::nwctrl::offset) & (bits::nwctrl_re | bits::nwctrl_te), 0u);
  CHECK_EQ(f.dev.imr(), 0x07ffffffu);
  f.drv.poll();
  REQUIRE(hook.done);
  CHECK(thrown == io::testing::caught{io::testing::thrown::state_conflict, io::error::closed});
  CHECK_EQ(f.pool.available(), 64u); // the waiting receive's lease went back
  CHECK_EQ(f.rx_pool.available(), rx_count);
  CHECK_EQ(f.dma.live, 0);
}

TEST_CASE("a transmitter that never stops is waited for a bounded time and counted") {
  sim_gem::options o;
  o.tx_go_stuck = true;
  fixture f(o);
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.stats().tx_stop_timeouts, 1u); // init's quiesce
  f.drv.shutdown();
  CHECK_EQ(f.drv.stats().tx_stop_timeouts, 2u);
}

// --- interrupts -----------------------------------------------------------------------------

TEST_CASE("a received frame raises the line; acknowledge clears it and counts") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(!f.dev.line());
  REQUIRE(f.dev.deliver(f.frame(64, 1)));
  CHECK(f.dev.line());
  const auto causes = f.drv.acknowledge();
  CHECK(causes & bits::isr_rx_complete);
  CHECK(!f.dev.line());
  CHECK_EQ(f.drv.stats().interrupts, 1u);
  CHECK(f.receive_now(f.pool.try_acquire()).status.has_value());
  CHECK_EQ(f.drv.acknowledge(), 0u);
  CHECK_EQ(f.drv.stats().interrupts, 1u);
}

TEST_CASE("without interrupts nothing is enabled and the driver is polled") {
  auto c = small_config();
  c.interrupts = false;
  fixture f({}, c);
  REQUIRE(f.ok);
  CHECK_EQ(f.dev.imr(), 0x07ffffffu);
  REQUIRE(f.dev.deliver(f.frame(64, 1)));
  CHECK(!f.dev.line());
  CHECK(f.receive_now(f.pool.try_acquire()).status.has_value());
  CHECK_EQ(f.dev.irq_raises, 0u);
}

// --- addresses ------------------------------------------------------------------------------

TEST_CASE("broadcast, multicast and our unicast are received; other unicast is not") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(f.dev.deliver(f.frame(io::mac_address{{0xff, 0xff, 0xff, 0xff, 0xff, 0xff}}, 60, 1)));
  CHECK(f.dev.deliver(f.frame(io::mac_address{{0x01, 0x00, 0x5e, 0x00, 0x00, 0xfb}}, 60, 1)));
  CHECK(f.dev.deliver(f.frame(io::mac_address{{0x33, 0x33, 0xff, 0x00, 0x00, 0x02}}, 60, 1)));
  CHECK(f.dev.deliver(f.frame(board_mac, 60, 1)));
  CHECK(!f.dev.deliver(f.frame(io::mac_address{{0x02, 0, 0, 0, 0, 9}}, 60, 1)));
  CHECK_EQ(f.dev.rx_dropped, 1u);
}

// --- link and MDIO --------------------------------------------------------------------------

TEST_CASE("set_link puts the PHY's mode in the network configuration") {
  fixture f;
  REQUIRE(f.ok);
  const std::uint32_t base =
      f.dev.reg32(reg::nwcfg::offset) & ~(bits::nwcfg_gige | bits::nwcfg_speed100 | bits::nwcfg_fd);
  CHECK(!f.drv.set_link({true, 1000, true, true, false, false})); // as init set it
  CHECK(f.drv.set_link({true, 100, false, true, false, false}));
  CHECK_EQ(f.dev.reg32(reg::nwcfg::offset), base | bits::nwcfg_speed100);
  CHECK(f.drv.set_link({true, 10, true, false, false, false}));
  CHECK_EQ(f.dev.reg32(reg::nwcfg::offset), base | bits::nwcfg_fd);
  CHECK(!f.drv.set_link({})); // down: the MAC keeps its mode
  CHECK_EQ(f.dev.reg32(reg::nwcfg::offset), base | bits::nwcfg_fd);
  CHECK(f.drv.set_link({true, 1000, true, true, false, false}));
  CHECK_EQ(f.dev.reg32(reg::nwcfg::offset), base | bits::nwcfg_gige | bits::nwcfg_fd);
  CHECK_EQ(f.drv.stats().link_changes, 3u);
}

TEST_CASE("the PHY drivers run on the GEM's MDIO port: QEMU's PHY at 23, 1000 Mb/s") {
  fixture f;
  REQUIRE(f.ok);
  auto m = f.drv.mdio();
  const auto a = phy::find_c22(m);
  REQUIRE(a.has_value());
  CHECK_EQ(*a, 23u);
  phy::c22_phy p(m, *a);
  const auto id = p.identify();
  REQUIRE(id.has_value());
  CHECK_EQ(id->raw, 0x01410cc2u);
  REQUIRE(p.start_autoneg().has_value());
  const auto s = p.link_changed();
  REQUIRE(s.has_value() && s->has_value());
  CHECK((*s)->up);
  CHECK_EQ((*s)->mbps, 1000u);
  CHECK(!f.drv.set_link(**s));
  f.dev.set_cable(false);
  const auto d = p.link_changed();
  REQUIRE(d.has_value() && d->has_value());
  CHECK(!(*d)->up);
}

TEST_CASE("clause 45 frames on the GEM's MDIO port reach a clause 45 PHY") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.mdio_bus().add_c45(5);
  auto m = f.drv.mdio();
  phy::c45_phy p(m, 5);
  const auto id = p.identify();
  REQUIRE(id.has_value());
  CHECK_EQ(id->id.raw, 0x002b09abu);
  CHECK(p.status()->up);
  REQUIRE(m.write45(5, phy::mmd::pcs, 0x1234, 0xbeef).has_value());
  CHECK_EQ(*m.read45(5, phy::mmd::pcs, 0x1234), 0xbeefu);
  CHECK(m.read(32, 0).error() == phy::mdio_error::bad_frame);
  CHECK(m.read(0, 32).error() == phy::mdio_error::bad_frame);
  CHECK(m.read45(0, 32, 0).error() == phy::mdio_error::bad_frame);
  CHECK(m.write45(32, 1, 0, 0).error() == phy::mdio_error::bad_frame);
}

TEST_CASE("an MDIO port that never goes idle times out, bounded") {
  sim_gem::options o;
  o.mdio_stuck = true;
  fixture f(o);
  REQUIRE(f.ok);
  auto m = f.drv.mdio();
  CHECK(m.read(23, 2).error() == phy::mdio_error::timeout);
  CHECK(m.write(23, 0, 0).error() == phy::mdio_error::timeout);
  CHECK(m.read45(23, 1, 0).error() == phy::mdio_error::timeout);
  CHECK(phy::find_c22(m).error() == phy::error::bus);
  CHECK_EQ(f.dev.mdio_frames, 0u);
}

TEST_CASE("gem_mdio::enable sets the management port enable bit and keeps the rest") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.s.poke(reg::nwctrl::offset, bits::nwctrl_te);
  auto m = f.drv.mdio();
  m.enable();
  CHECK_EQ(f.dev.reg32(reg::nwctrl::offset), bits::nwctrl_te | bits::nwctrl_mpe);
}

TEST_CASE("with the PHY in loopback, what is sent is received") {
  fixture f;
  REQUIRE(f.ok);
  auto m = f.drv.mdio();
  phy::c22_phy p(m, 23);
  REQUIRE(p.set_loopback(true).has_value());
  REQUIRE(f.send(300, 9));
  auto r = f.receive_now(f.pool.try_acquire());
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 300u);
  CHECK(r.buffer.bytes()[100] == static_cast<std::byte>(9 + 100));
  CHECK(f.dev.sent.empty());
}

// --- fixes for the review of 2026-12-12 (plan/reviews/2026-12-12-p13b-gem-phy.md) ------------

namespace {
// A frame the device writes back the next time the driver maps a lease: the device's
// thread running between the driver's decisions (host_dma::on_map).
struct concurrent_frame {
  sim_gem* dev = nullptr;
  std::vector<std::byte> pending;
  unsigned delivered = 0;
  void arm(host_dma& dma, sim_gem& d, std::vector<std::byte> f) {
    dev = &d;
    pending = std::move(f);
    dma.on_map_ctx = this;
    dma.on_map = [](void* c) noexcept {
      auto& s = *static_cast<concurrent_frame*>(c);
      if (s.pending.empty())
        return;
      if (s.dev->deliver(s.pending))
        ++s.delivered;
      s.pending.clear();
    };
  }
};
} // namespace

// P13BG-1 (the review's repro, on the fixture): the device completes the last posted
// descriptor and reads the next one, still used, while refill posts a buffer there. The
// restart is decided after the posts, from the receive status, so the device reads the
// descriptor again; a decision taken before posting left the receiver stopped for good.
TEST_CASE("a frame completed while refill posts does not leave the receiver stopped") {
  auto c = small_config();
  c.rx_ring = 4;
  c.tx_ring = 4;
  fixture f({}, c);
  REQUIRE(f.ok);
  // Descriptors 0 to 2 completed; the device holds descriptor 3, the last one posted.
  for (std::uint8_t k = 0; k < 3; ++k)
    REQUIRE(f.dev.deliver(f.frame(64, k)));
  CHECK(!f.dev.rx_stopped());
  // The next frame lands while the driver reposts descriptor 0's buffer.
  concurrent_frame race;
  race.arm(f.dma, f.dev, f.frame(64, 3));
  for (unsigned k = 0; k < 4; ++k) {
    auto r = f.receive_now(f.pool.try_acquire());
    REQUIRE(r.status.has_value());
    CHECK(r.buffer.bytes()[14] == static_cast<std::byte>(k + 14)); // in order
  }
  CHECK_EQ(race.delivered, 1u);
  f.dma.on_map = nullptr;
  CHECK_EQ(f.drv.rx_posted(), 4u);
  CHECK(!f.dev.rx_stopped());
  CHECK_EQ(f.drv.stats().rx_restarts, 1u);
  REQUIRE(f.dev.deliver(f.frame(64, 9)));
  CHECK(f.receive_now(f.pool.try_acquire()).status.has_value());
  CHECK_EQ(f.drv.stats().rx_restarts, 1u);
}

// P13BG-4: on silicon a start written while the transmitter is still busy is ignored.
TEST_CASE("a lost transmit start is written again when the transmitter is idle") {
  sim_gem::options o;
  o.tx_ignore_starts = 1;
  fixture f(o);
  REQUIRE(f.ok);
  REQUIRE(f.send(64, 1));
  CHECK_EQ(f.dev.tx_starts_lost, 1u);
  CHECK(f.dev.sent.empty());
  CHECK_EQ(f.drv.tx_in_flight(), 1u);
  f.drv.poll(); // queued, the oldest not done, go clear: started again
  CHECK_EQ(f.drv.stats().tx_restarts, 1u);
  REQUIRE(f.dev.sent.size() == 1u);
  CHECK(f.dev.sent[0][14] == static_cast<std::byte>(1 + 14));
  f.drv.poll();
  CHECK_EQ(f.drv.tx_in_flight(), 0u);
  // A transmitter still busy (go set) is left alone, and nothing queued costs nothing.
  f.dev.opts().tx_paused = true;
  REQUIRE(f.send(64, 2));
  for (int i = 0; i < 10; ++i)
    f.drv.poll();
  CHECK_EQ(f.drv.stats().tx_restarts, 1u);
  f.dev.opts().tx_paused = false;
  f.dev.run_tx();
  f.drv.poll();
  CHECK_EQ(f.drv.tx_in_flight(), 0u);
  CHECK_EQ(f.dev.sent.size(), 2u);
  CHECK_EQ(f.drv.stats().tx_restarts, 1u);
}

TEST_CASE("a start lost while the transmitter stops is made up for, though nothing tells it") {
  fixture f;
  REQUIRE(f.ok);
  exec::executor ex{time::clock_ref(f.clock)};
  struct patience { // ends the loop's sleep when nothing else does
    time::instant end;
    bool poll() noexcept { return false; }
    [[nodiscard]] time::instant next_deadline() const noexcept { return end; }
  } patience{f.world.now() + time::seconds(1)};
  f.world.wait(f.world.now() + time::milliseconds(5)); // not at 0, which a dead clock says too
  const time::instant start = f.world.now();
  f.dev.stop_late(time::clock_ref(f.clock), time::microseconds(20));
  REQUIRE(f.send(64, 1));
  REQUIRE(f.send(64, 2)); // while the transmitter stops behind the first
  CHECK_EQ(f.dev.tx_starts_lost, 1u);
  CHECK(f.drv.next_deadline() == start + time::microseconds(250));
  int asked = 0; // a deadline that is always past would spin
  const auto over = [&] {
    return f.dev.sent.size() == 2 || f.world.now() >= patience.end || ++asked == 1000;
  };
  exec::event_loop(ex, over, f.world, f.drv, patience);
  CHECK_EQ(f.dev.sent.size(), 2u);
  CHECK_EQ(f.drv.stats().tx_restarts, 1u);
  CHECK(f.world.now() - start <= time::milliseconds(1));
  f.world.wait(f.world.now() + time::microseconds(20));
  f.drv.poll();
  CHECK_EQ(f.drv.tx_in_flight(), 0u);
  CHECK(f.drv.next_deadline() == time::instant::max()); // nothing queued: no more looks
}

// P13BG-5: a transmit error stops the transmitter with its queue pointer at the base.
TEST_CASE("a transmit error resets the ring: queued frames are dropped, sending goes on") {
  fixture f;
  REQUIRE(f.ok);
  REQUIRE(f.send(64, 1)); // descriptor 0, sent
  f.drv.poll();
  CHECK_EQ(f.drv.tx_in_flight(), 0u);
  f.dev.opts().tx_fail_bits = bits::txstatus_amba_error;
  REQUIRE(f.send(64, 2)); // descriptor 1: fails, the pointer back at descriptor 0
  REQUIRE(f.send(64, 3)); // descriptor 2: the device reads descriptor 0 (used) and stops
  CHECK_EQ(f.dev.sent.size(), 1u);
  CHECK_EQ(f.drv.tx_in_flight(), 2u);
  CHECK(f.drv.poll());
  CHECK_EQ(f.drv.stats().tx_resets, 1u);
  CHECK_EQ(f.drv.stats().tx_dropped, 2u);
  CHECK_EQ(f.drv.tx_in_flight(), 0u);
  CHECK_EQ(f.pool.available(), 64u);
  CHECK_EQ(f.dev.reg32(reg::txstatus::offset) & bits::txstatus_errors, 0u);
  CHECK_EQ(f.dev.reg32(reg::nwctrl::offset) & bits::nwctrl_te, bits::nwctrl_te);
  for (std::uint8_t k = 4; k < 40; ++k) { // the ring wraps after the reset
    REQUIRE(f.send(64, k));
    f.drv.poll();
  }
  REQUIRE(f.dev.sent.size() == 37u);
  CHECK(f.dev.sent[1][14] == static_cast<std::byte>(4 + 14));
  CHECK(f.dev.sent[36][14] == static_cast<std::byte>(39 + 14));
  CHECK_EQ(f.drv.tx_in_flight(), 0u);
  CHECK_EQ(f.drv.stats().tx_resets, 1u);
}

// P13BG-6: design configuration 1 bit 23 clear: the status clears when written back.
TEST_CASE("a GEM with a clear-on-write interrupt status gets its causes written back") {
  sim_gem::options o;
  o.dcfg1 &= ~bits::dcfg1_irq_read_clear;
  fixture f(o);
  REQUIRE(f.ok);
  REQUIRE(f.dev.deliver(f.frame(64, 1)));
  CHECK(f.dev.line());
  const auto causes = f.drv.acknowledge();
  CHECK(causes & bits::isr_rx_complete);
  CHECK(!f.dev.line()); // a read alone would leave the line up: a livelock in the handler
  CHECK_EQ(f.drv.acknowledge(), 0u);
  CHECK_EQ(f.drv.stats().interrupts, 1u);
  // Shutdown clears what is left the same way.
  REQUIRE(f.dev.deliver(f.frame(64, 2)));
  f.drv.shutdown();
  CHECK(!f.dev.line());
}

// P13BG-8: MDC at or below 2.5 MHz.
TEST_CASE("the MDC divider follows the pclk; a pclk past the table is refused") {
  CHECK_EQ(cadence::gem_mdc_divider(20'000'000), 0); // /8: 2.5 MHz
  CHECK_EQ(cadence::gem_mdc_divider(20'000'001), 1);
  CHECK_EQ(cadence::gem_mdc_divider(80'000'000), 2);
  CHECK_EQ(cadence::gem_mdc_divider(100'000'000), 3); // /48: 2.08 MHz
  CHECK_EQ(cadence::gem_mdc_divider(320'000'001), 7);
  CHECK_EQ(cadence::gem_mdc_divider(540'000'000), 7);
  CHECK_EQ(cadence::gem_mdc_divider(540'000'001), -1);
  CHECK_EQ(cadence::gem_mdc_divider(0), -1);
  auto c = small_config();
  c.pclk_hz = 100'000'000;
  fixture f({}, c);
  REQUIRE(f.ok);
  CHECK_EQ(f.dev.reg32(reg::nwcfg::offset) & bits::nwcfg_mdc_mask, 3u << 18);
  CHECK(f.drv.mdio().read(23, 2).has_value());
  c.pclk_hz = 600'000'000;
  fixture g({}, c);
  CHECK(!g.ok);
  CHECK(g.err == cadence::gem_init_error::bad_config);
  CHECK_EQ(g.dma.live_static, 0); // refused before anything was touched
}

// P13BG-9: transmit completions wake the loop, so leases come back without receive traffic.
TEST_CASE("a sent frame raises the line: transmit complete and the used bit read") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(!f.dev.line());
  REQUIRE(f.send(64, 1));
  CHECK(f.dev.line());
  const auto causes = f.drv.acknowledge();
  CHECK(causes & bits::isr_tx_complete);
  CHECK(causes & bits::isr_tx_used);
  CHECK(f.drv.poll());
  CHECK_EQ(f.drv.tx_in_flight(), 0u);
  CHECK_EQ(f.pool.available(), 64u);
}

// P13BG-16.
TEST_CASE("receive overruns and bus errors are counted") {
  fixture f;
  REQUIRE(f.ok);
  f.dev.raise_cause(bits::isr_rx_overrun);
  (void)f.drv.acknowledge();
  f.dev.raise_cause(bits::isr_resp_not_ok | bits::isr_rx_overrun);
  (void)f.drv.acknowledge();
  CHECK_EQ(f.drv.stats().rx_overruns, 2u);
  CHECK_EQ(f.drv.stats().bus_errors, 1u);
  CHECK_EQ(f.drv.stats().interrupts, 2u);
}

// P13BG-17: the device writes 2048 bytes from the address posted.
TEST_CASE("a caller's lease with headroom and data is posted from its start") {
  fixture f;
  REQUIRE(f.ok);
  REQUIRE(f.dev.deliver(f.frame(64, 1)));
  lease l = f.pool.try_acquire();
  l.clear(100);
  l.append(10);
  REQUIRE(f.receive_now(std::move(l)).status.has_value()); // `l` is now a spare, posted
  // Sixteen full frames: the last lands in the buffer `l` became.
  for (std::uint8_t k = 0; k < 16; ++k)
    REQUIRE(f.dev.deliver(f.frame(1514, k)));
  for (std::uint8_t k = 0; k < 16; ++k) {
    auto r = f.receive_now(f.pool.try_acquire());
    REQUIRE(r.status.has_value());
    CHECK_EQ(*r.status, 1514u);
    CHECK_EQ(r.buffer.headroom(), 0u);
    CHECK(r.buffer.bytes()[1513] == static_cast<std::byte>(k + 1513));
  }
}

// P13BG-18: on silicon a frame takes about 26 us; the data is there only at its end.
TEST_CASE("an MDIO read takes its data only after the port is idle again") {
  sim_gem::options o;
  o.mdio_busy_reads = 5;
  fixture f(o);
  REQUIRE(f.ok);
  auto m = f.drv.mdio();
  CHECK_EQ(*m.read(23, 2), 0x0141u);
  CHECK_EQ(*m.read(23, 3), 0x0cc2u);
  REQUIRE(m.write45(23, 1, 0x10, 0x1234).has_value()); // address and write frames back to back
  phy::c22_phy p(m, 23);
  CHECK_EQ(p.identify()->raw, 0x01410cc2u);
}
