// The 82574L (e1000e) and 82576 (igb) drivers against their register models
// (sim_nic.hpp): initialization and its failures, the shared packet contract, ring
// wraparound, hostile and erroneous write-backs, backpressure, DMA refusals, interrupts
// and their re-arming, link changes, shutdown with buffers in flight, and the PCI probe.
// Every case runs on both chips; every fixture checks on destruction that the model saw
// no access the hardware would refuse and no broken device rule, and that every mapping
// was given back.
#include <vtr/coro/detached.hpp>
#include <vtr/e1000/pci.hpp>
#include <vtr/e1000/testing/sim_nic.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

#include <array>
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>

using namespace vtr;
using e1000::e1000e_chip;
using e1000::igb_chip;
using e1000::testing::host_dma;

TEST_CASE("e1000: each error of init has words") {
  using e1000::init_error;
  CHECK_EQ(testing::error_text_fault(init_error::bad_config, init_error::no_buffers), "");
}

TEST_CASE("e1000: a configuration is valid when both rings have a possible size") {
  CHECK(e1000::nic_config{}.valid());
  for (std::uint16_t good : {std::uint16_t{8}, std::uint16_t{16}, std::uint16_t{256}}) {
    CHECK(e1000::nic_config{.rx_ring = good}.valid());
    CHECK(e1000::nic_config{.tx_ring = good}.valid());
  }
  for (std::uint16_t bad : {std::uint16_t{0}, std::uint16_t{12}, std::uint16_t{264}}) {
    CHECK(!e1000::nic_config{.rx_ring = bad}.valid());
    CHECK(!e1000::nic_config{.tx_ring = bad}.valid());
  }
}

namespace {

e1000::nic_config small_config() {
  e1000::nic_config c;
  c.rx_ring = 32;
  c.tx_ring = 32;
  c.rx_vector = 0;
  c.link_vector = 1;
  return c;
}

constexpr std::size_t rx_count = 64;

template <class Chip>
struct fixture {
  using model = e1000::testing::sim_nic<Chip>;
  using bus = typename model::space::bus_type;
  using driver = e1000::nic_device<bus, host_dma, Chip>;
  using device_type = driver;

  explicit fixture(typename model::options o = typename model::options(),
                   e1000::nic_config c = small_config())
      : dev(dma, o) {
    auto r = drv.init(dev.bus(), dma, mem, rx_pool, c);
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

  host_dma dma;
  model dev;
  fixed_buffer_pool<2048, rx_count> rx_pool;
  fixed_buffer_pool<2048, 64> pool;
  alignas(128) std::byte mem[driver::memory_needed(256, 256)];
  driver drv;
  bool ok = false;
  e1000::init_error err{};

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
  // Surprise removal, as the composition sees it: STATUS reads all ones at link_changed().
  void fail_device() {
    dev.opts().removed = true;
    (void)drv.link_changed();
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
  // One frame to `mac` (unicast to the device), `n` bytes, pattern `k`.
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
  // Receives one frame now (polling); a receive that does not complete within 1000 polls
  // is canceled (and completes with error::canceled). One that throws is a test failure.
  static task<void> receive_into(driver& d, lease b, io::cancel_token t,
                                 io::completion<std::size_t>& o) {
    io::testing::caught thrown;
    co_await io::testing::receive_caught(d, std::move(b), &o, &thrown, t);
    CHECK(thrown.kind == io::testing::thrown::none);
  }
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

// Each behaviour runs on both chips as its own test case.
#define BOTH_CHIPS(name, fn)                                                                       \
  TEST_CASE("e1000e: " name) { fn<e1000e_chip>(); }                                                \
  TEST_CASE("igb: " name) { fn<igb_chip>(); }

template <class Chip>
constexpr bool is_igb = std::is_same_v<Chip, igb_chip>;

// --- initialization ------------------------------------------------------------------------

template <class Chip>
void init_programs_the_device() {
  fixture<Chip> f;
  REQUIRE(f.ok);
  CHECK(f.drv.mac() == io::mac_address{{0x52, 0x54, 0x00, 0x12, 0x34, 0x56}});
  CHECK(f.drv.link_up());
  CHECK_EQ(f.dev.reg32(e1000::reg::rctl::offset), e1000::bits::rctl_en | e1000::bits::rctl_bam |
                                                      e1000::bits::rctl_mpe |
                                                      e1000::bits::rctl_secrc);
  CHECK(f.dev.reg32(e1000::reg::tctl::offset) & e1000::bits::tctl_en);
  CHECK(f.dev.reg32(e1000::reg::ctrl::offset) & e1000::bits::ctrl_slu);
  CHECK(f.dev.reg32(e1000::reg::ctrl_ext::offset) & e1000::bits::ctrl_ext_drv_load);
  // One descriptor stays unposted: 31 buffers in a ring of 32, RDT one behind RDH.
  CHECK_EQ(f.drv.rx_posted(), 31u);
  CHECK_EQ(f.dev.rx_tail(), 31u);
  CHECK_EQ(f.rx_pool.available(), rx_count - 31u);
  CHECK_EQ(f.dev.resets, 2u); // the model's power-on, and the driver's CTRL.RST
  if constexpr (is_igb<Chip>) {
    CHECK_EQ(f.dev.reg32(igb_chip::gpie::offset), igb_chip::gpie_msix_mode | igb_chip::gpie_pba);
    CHECK_EQ(f.dev.reg32(igb_chip::ivar0::offset), 0x80u);
    CHECK_EQ(f.dev.reg32(igb_chip::ivar_misc::offset), 0x8100u);
    CHECK_EQ(f.dev.reg32(igb_chip::eiac::offset), 3u);
    CHECK_EQ(f.dev.eims(), 3u);
    CHECK_EQ(f.dev.ims(), e1000::bits::icr_lsc);
    CHECK_EQ(f.dev.reg32(igb_chip::srrctl::offset), igb_chip::srrctl_value);
    CHECK_EQ(f.dev.autoneg_restarts, 1u);
  } else {
    CHECK_EQ(f.dev.reg32(e1000e_chip::ivar::offset), 0x8u | (0x9u << 16));
    CHECK_EQ(f.dev.reg32(e1000e_chip::eiac::offset),
             e1000e_chip::icr_rxq0 | e1000e_chip::icr_other);
    CHECK_EQ(f.dev.ims(), e1000e_chip::icr_rxq0 | e1000e_chip::icr_other | e1000::bits::icr_lsc);
    CHECK_EQ(f.dev.autoneg_restarts, 0u);
  }
}
BOTH_CHIPS("init resets the device, reads the MAC, programs the rings and fills receive",
           init_programs_the_device)

template <class Chip>
void polled_mode() {
  auto c = small_config();
  c.rx_vector = e1000::no_vector;
  c.link_vector = e1000::no_vector;
  fixture<Chip> f({}, c);
  REQUIRE(f.ok);
  CHECK_EQ(f.dev.ims(), 0u);
  if constexpr (is_igb<Chip>)
    CHECK_EQ(f.dev.eims(), 0u);
  f.dev.deliver(f.frame(60, 1));
  auto r = f.receive_now(f.pool.try_acquire());
  CHECK(r.status.has_value());
  CHECK_EQ(f.dev.total_interrupts(), 0u);
  CHECK_EQ(f.drv.stats().interrupt_rearms, 0u);
}
BOTH_CHIPS("without vectors nothing is unmasked and the driver is polled", polled_mode)

template <class Chip>
void init_failures() {
  using opts = typename fixture<Chip>::model::options;
  {
    opts o;
    o.reset_sticks = true;
    fixture<Chip> f(o);
    CHECK(!f.ok);
    CHECK(f.err == e1000::init_error::reset_timeout);
    CHECK_EQ(f.rx_pool.available(), rx_count);
    CHECK(!f.drv.memory_mapped());
  }
  {
    opts o;
    o.mac_valid = false;
    fixture<Chip> f(o);
    CHECK(!f.ok);
    CHECK(f.err == e1000::init_error::no_mac);
    CHECK_EQ(f.rx_pool.available(), rx_count);
  }
  {
    opts o;
    o.mac = io::mac_address{{0x01, 0, 0x5e, 0, 0, 1}}; // multicast
    fixture<Chip> f(o);
    CHECK(f.err == e1000::init_error::no_mac);
  }
  for (std::uint16_t bad : {std::uint16_t{0}, std::uint16_t{4}, std::uint16_t{12},
                            std::uint16_t{264}, std::uint16_t{512}}) {
    auto c = small_config();
    c.rx_ring = bad;
    fixture<Chip> f({}, c);
    CHECK(!f.ok);
    CHECK(f.err == e1000::init_error::bad_config);
    c = small_config();
    c.tx_ring = bad;
    fixture<Chip> g({}, c);
    CHECK(g.err == e1000::init_error::bad_config);
  }
  {
    auto c = small_config();
    c.link_vector = Chip::msix_vectors; // one past the table
    fixture<Chip> f({}, c);
    CHECK(f.err == e1000::init_error::bad_config);
    c = small_config();
    c.rx_vector = Chip::msix_vectors - 1; // the last entry is fine
    fixture<Chip> g({}, c);
    CHECK(g.ok);
  }
  {
    // A ring the pool cannot fill: everything taken is given back.
    auto c = small_config();
    c.rx_ring = 128;
    fixture<Chip> f({}, c);
    CHECK(!f.ok);
    CHECK(f.err == e1000::init_error::no_buffers);
    CHECK_EQ(f.rx_pool.available(), rx_count);
  }
  {
    fixture<Chip> f;
    f.drv.shutdown();
    f.dma.refuse_static = true;
    auto r = f.drv.init(f.dev.bus(), f.dma, f.mem, f.rx_pool, small_config());
    CHECK(!r && r.error() == e1000::init_error::no_memory);
    // Too small, and misaligned.
    f.dma.refuse_static = false;
    r = f.drv.init(f.dev.bus(), f.dma, std::span<std::byte>(f.mem).first(100), f.rx_pool,
                   small_config());
    CHECK(!r && r.error() == e1000::init_error::no_memory);
    r = f.drv.init(f.dev.bus(), f.dma, std::span<std::byte>(f.mem).subspan(16), f.rx_pool,
                   small_config());
    CHECK(!r && r.error() == e1000::init_error::no_memory);
    CHECK_EQ(f.rx_pool.available(), rx_count);
    // P13B-13: a translating domain maps the memory at a misaligned address: refused, and
    // the mapping ended (the fixture checks no static mapping is left, none mismatched).
    f.dma.static_bias = 8;
    r = f.drv.init(f.dev.bus(), f.dma, f.mem, f.rx_pool, small_config());
    CHECK(!r && r.error() == e1000::init_error::no_memory);
    CHECK_EQ(f.dma.live_static, 0);
    f.dma.static_bias = 0;
  }
  {
    // Bus mastering that never reports stopped: counted, bounded, and the reset goes on.
    opts o;
    o.master_never_stops = true;
    fixture<Chip> f(o);
    CHECK(f.ok);
    CHECK_EQ(f.drv.stats().master_disable_timeouts, 1u);
  }
  if constexpr (is_igb<Chip>) {
    opts o;
    o.mdic_never_ready = true;
    fixture<Chip> f(o);
    CHECK(f.err == e1000::init_error::phy_timeout);
    CHECK_EQ(f.rx_pool.available(), rx_count);
    opts p;
    p.phy_error = true;
    fixture<Chip> g(p);
    CHECK(g.err == e1000::init_error::phy_timeout);
    opts q;
    q.queue_never_enables = true;
    fixture<Chip> h(q);
    CHECK(h.err == e1000::init_error::queue_timeout);
    CHECK_EQ(h.rx_pool.available(), rx_count);
  }
}
BOTH_CHIPS("init failures are reported, bounded, and give every buffer back", init_failures)

// --- the shared packet contract -------------------------------------------------------------

template <class Chip>
bool contract_case(const char* name) {
  fixture<Chip> f;
  if (!f.ok)
    return false;
  auto r = io::testing::run_packet_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  contract %s: %s\n", r.suite_case, r.expr);
  return r.ok();
}
template <class Chip>
void contract_identity() {
  CHECK(contract_case<Chip>("identity"));
}
template <class Chip>
void contract_transmit() {
  CHECK(contract_case<Chip>("transmit"));
}
template <class Chip>
void contract_receive() {
  CHECK(contract_case<Chip>("receive"));
}
template <class Chip>
void contract_cancel() {
  CHECK(contract_case<Chip>("cancel_receive"));
}
template <class Chip>
void contract_abandoned() {
  CHECK(contract_case<Chip>("abandoned_receive"));
}
BOTH_CHIPS("contract: an abandoned receive gives its buffer back; receiving goes on",
           contract_abandoned)
BOTH_CHIPS("contract: a unicast address and an MTU of at least 1500", contract_identity)
BOTH_CHIPS("contract: transmitted frames reach the device unchanged", contract_transmit)
BOTH_CHIPS("contract: frames from the device are received unchanged", contract_receive)
BOTH_CHIPS("contract: a canceled receive returns its buffer; receiving goes on", contract_cancel)
template <class Chip>
void contract_refuses() {
  CHECK(contract_case<Chip>("transmit_refuses"));
}
template <class Chip>
void contract_tagged() {
  CHECK(contract_case<Chip>("tagged_frame"));
}
template <class Chip>
void contract_failed() {
  CHECK(contract_case<Chip>("failed_device_throws"));
}
BOTH_CHIPS("contract: an empty or oversized frame throws invalid_argument, its lease back",
           contract_refuses)
BOTH_CHIPS("contract: an 802.1Q-tagged frame of the MTU is sent whole", contract_tagged)
template <class Chip>
void contract_room() {
  CHECK(contract_case<Chip>("room_is_kept"));
}
BOTH_CHIPS("contract: as many frames are taken as it says it has room for", contract_room)
BOTH_CHIPS("contract: a removed device throws io_failure from receive and transmit",
           contract_failed)

// --- rings ---------------------------------------------------------------------------------

template <class Chip>
void rings_wrap() {
  auto c = small_config();
  c.rx_ring = 8;
  c.tx_ring = 8;
  fixture<Chip> f({}, c);
  REQUIRE(f.ok);
  for (unsigned k = 0; k < 50; ++k) {
    const std::size_t n = 60 + (k * 37) % 1400;
    auto in = f.frame(n, static_cast<std::uint8_t>(k));
    REQUIRE(f.dev.deliver(in));
    auto r = f.receive_now(f.pool.try_acquire());
    REQUIRE(r.status.has_value());
    CHECK_EQ(*r.status, n);
    CHECK(std::memcmp(r.buffer.bytes().data(), in.data(), n) == 0);
    REQUIRE(f.send(n, static_cast<std::uint8_t>(k)));
    REQUIRE(!f.dev.sent.empty());
    CHECK(f.dev.sent.back() == in);
    f.dev.sent.clear();
    f.drv.poll();
  }
  CHECK_EQ(f.drv.stats().rx_frames, 50u);
  CHECK_EQ(f.drv.stats().tx_frames, 50u);
  CHECK_EQ(f.drv.rx_posted(), 7u);
  CHECK_EQ(f.drv.tx_in_flight(), 0u);
}
BOTH_CHIPS("rings of 8 wrap many times, in both directions", rings_wrap)

template <class Chip>
void burst_then_receive() {
  fixture<Chip> f;
  REQUIRE(f.ok);
  // The device fills every posted buffer; the 32nd frame finds none and is dropped.
  for (unsigned k = 0; k < 32; ++k)
    f.dev.deliver(f.frame(100, static_cast<std::uint8_t>(k)));
  CHECK_EQ(f.dev.rx_dropped, 1u);
  for (unsigned k = 0; k < 31; ++k) {
    auto r = f.receive_now(f.pool.try_acquire());
    REQUIRE(r.status.has_value());
    CHECK(r.buffer.bytes()[14] == static_cast<std::byte>(k + 14));
  }
  CHECK_EQ(f.drv.rx_posted(), 31u);
}
BOTH_CHIPS("a full receive ring drops at the device; frames come out in order", burst_then_receive)

// --- write-backs the driver must not believe -----------------------------------------------

template <class Chip>
std::uint32_t crc_error() {
  return is_igb<Chip> ? 0x01000000u : 0x01u;
}
template <class Chip>
std::uint32_t checksum_error() {
  return is_igb<Chip> ? 0x20000000u : 0x20u;
}

template <class Chip>
void receive_errors_dropped() {
  fixture<Chip> f;
  REQUIRE(f.ok);
  REQUIRE(f.dev.forge_rx(60, true, crc_error<Chip>()));
  auto in = f.frame(80, 3);
  REQUIRE(f.dev.deliver(in));
  auto r = f.receive_now(f.pool.try_acquire());
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 80u);
  CHECK_EQ(f.drv.stats().rx_errors, 1u);
  CHECK_EQ(f.drv.stats().rx_frames, 1u);
  CHECK_EQ(f.drv.rx_posted(), 31u); // the dropped buffer went back to the ring
  // A checksum error is the stack's to judge: the frame is delivered.
  REQUIRE(f.dev.forge_rx(60, true, checksum_error<Chip>()));
  r = f.receive_now(f.pool.try_acquire());
  CHECK(r.status.has_value());
  CHECK_EQ(f.drv.stats().rx_errors, 1u);
}
BOTH_CHIPS("a frame with a receive error is dropped and its buffer reposted",
           receive_errors_dropped)

template <class Chip>
void fragmented_frames_dropped() {
  fixture<Chip> f;
  REQUIRE(f.ok);
  // A 3000-byte frame takes two 2048-byte buffers: no frame this driver accepts does.
  std::vector<std::byte> big(3000, std::byte{7});
  for (int i = 0; i < 6; ++i)
    big[i] = std::byte{0xff};
  REQUIRE(f.dev.deliver(big));
  // A forged start without EOP and its end.
  REQUIRE(f.dev.forge_rx(100, false, 0));
  REQUIRE(f.dev.forge_rx(100, false, 0));
  REQUIRE(f.dev.forge_rx(100, true, 0));
  auto in = f.frame(70, 9);
  REQUIRE(f.dev.deliver(in));
  auto r = f.receive_now(f.pool.try_acquire());
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 70u);
  CHECK(std::memcmp(r.buffer.bytes().data(), in.data(), 70) == 0);
  CHECK_EQ(f.drv.stats().rx_fragmented, 2u);
  CHECK_EQ(f.drv.stats().rx_frames, 1u);
  CHECK_EQ(f.drv.rx_posted(), 31u);
}
BOTH_CHIPS("a frame spread over descriptors is dropped with all its parts",
           fragmented_frames_dropped)

template <class Chip>
void bad_lengths_dropped() {
  fixture<Chip> f;
  REQUIRE(f.ok);
  REQUIRE(f.dev.forge_rx(0, true, 0));
  REQUIRE(f.dev.forge_rx(2049, true, 0));
  REQUIRE(f.dev.forge_rx(0xffff, true, 0));
  auto in = f.frame(64, 1);
  REQUIRE(f.dev.deliver(in));
  auto r = f.receive_now(f.pool.try_acquire());
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 64u);
  CHECK_EQ(f.drv.stats().rx_bad_length, 3u);
  // 2048 exactly is the buffer: accepted.
  REQUIRE(f.dev.forge_rx(2048, true, 0));
  r = f.receive_now(f.pool.try_acquire());
  CHECK(r.status.has_value() && *r.status == 2048u);
}
BOTH_CHIPS("a write-back of length 0 or past the buffer is dropped", bad_lengths_dropped)

template <class Chip>
void stray_done_bits_ignored() {
  fixture<Chip> f;
  REQUIRE(f.ok);
  // DD on the descriptor that holds no buffer (at RDT): never read.
  f.dev.forge_done(true, f.dev.rx_tail());
  auto r = f.receive_now(f.pool.try_acquire());
  CHECK(!r.status.has_value()); // nothing to receive: the receive did not complete
  CHECK_EQ(f.drv.stats().rx_frames, 0u);
  CHECK_EQ(f.drv.stats().rx_bad_length, 0u);
  // Transmit: DD on a descriptor past the frames in flight frees nothing.
  f.dev.tx_paused = true;
  REQUIRE(f.send(60, 1));
  REQUIRE(f.send(60, 2));
  f.dev.forge_done(false, 5);
  f.drv.poll();
  CHECK_EQ(f.drv.tx_in_flight(), 2u);
  f.dev.run_tx();
  f.drv.poll();
  CHECK_EQ(f.drv.tx_in_flight(), 0u);
  CHECK_EQ(f.dev.sent.size(), 2u);
  // Every posted buffer filled and taken while the domain refuses to map replacements:
  // the driver's index reaches RDT, and a done bit there is still not the device's.
  f.dma.capacity = 0;
  for (std::uint8_t k = 0; k < 31; ++k)
    REQUIRE(f.dev.deliver(f.frame(60, k)));
  for (int k = 0; k < 31; ++k)
    REQUIRE(f.receive_now(f.pool.try_acquire()).status.has_value());
  CHECK_EQ(f.drv.rx_posted(), 0u);
  f.dev.forge_done(true, f.dev.rx_tail());
  r = f.receive_now(f.pool.try_acquire());
  CHECK(!r.status.has_value());
  CHECK_EQ(f.drv.stats().rx_frames, 31u);
  f.dma.capacity = -1;
  f.drv.poll();
  CHECK_EQ(f.drv.rx_posted(), 31u);
  REQUIRE(f.dev.deliver(f.frame(60, 40)));
  CHECK(f.receive_now(f.pool.try_acquire()).status.has_value());
}
BOTH_CHIPS("done bits on descriptors the device does not hold are ignored", stray_done_bits_ignored)

// --- resources ------------------------------------------------------------------------------

template <class Chip>
void transmit_ring_full() {
  fixture<Chip> f;
  REQUIRE(f.ok);
  f.dev.tx_paused = true;
  for (unsigned k = 0; k < 31; ++k) {
    CHECK(f.drv.has_room(31 - k) && !f.drv.has_room(32 - k));
    REQUIRE(f.send(60, static_cast<std::uint8_t>(k)));
  }
  const auto before = f.pool.available();
  CHECK(!f.drv.has_room(1));
  CHECK(!f.send(60, 99)); // the lease is released, not kept
  CHECK_EQ(f.pool.available(), before);
  CHECK_EQ(f.drv.stats().tx_full, 1u);
  f.dev.run_tx();
  CHECK_EQ(f.dev.sent.size(), 31u);
  CHECK(f.drv.has_room(31)); // it looks for itself
  CHECK(!f.drv.has_room(32));
  CHECK(f.send(60, 100)); // reclaimed by the send itself
  CHECK_EQ(f.drv.tx_in_flight(), 1u);
  const io::testing::caught refused{io::testing::thrown::invalid_argument,
                                    io::error::invalid_argument};
  const auto free_now = f.pool.available();
  auto empty = f.pool.try_acquire();
  CHECK(io::testing::caught_from([&] { (void)f.drv.try_transmit(std::move(empty)); }) == refused);
  auto big = f.pool.try_acquire();
  big.append(1515); // untagged: one byte past the MTU and header
  CHECK(io::testing::caught_from([&] { (void)f.drv.try_transmit(std::move(big)); }) == refused);
  CHECK_EQ(f.pool.available(), free_now); // both leases back
}
BOTH_CHIPS("a full transmit ring refuses with no_buffer_space until it is reclaimed",
           transmit_ring_full)

template <class Chip>
void short_frame_filled() {
  fixture<Chip> f;
  REQUIRE(f.ok);
  REQUIRE(f.send(14, 0x5a)); // a header alone
  REQUIRE(f.send(17, 0x5b));
  REQUIRE(f.dev.sent.size() == 2u);
  const auto& filled = f.dev.sent[0];
  REQUIRE(filled.size() == e1000::min_sent_bytes);
  const auto header = f.frame(14, 0x5a);
  CHECK(std::memcmp(filled.data(), header.data(), 14) == 0);
  for (std::size_t i = 14; i < filled.size(); ++i)
    CHECK(filled[i] == std::byte{0});
  CHECK_EQ(f.dev.sent[1].size(), 17u);
  // A buffer without the room is refused, and goes back.
  f.drv.poll(); // takes the sent ones back
  const auto free_now = f.pool.available();
  auto full = f.pool.try_acquire();
  full.append(full.tailroom());
  full.trim_front(full.size() - 16);
  const io::testing::caught refused{io::testing::thrown::invalid_argument,
                                    io::error::invalid_argument};
  CHECK(io::testing::caught_from([&] { (void)f.drv.try_transmit(std::move(full)); }) == refused);
  CHECK_EQ(f.pool.available(), free_now);
}
BOTH_CHIPS("a frame too short for the chip's own padding is sent with zeros behind it",
           short_frame_filled)

template <class Chip>
void dma_refusals() {
  fixture<Chip> f;
  REQUIRE(f.ok);
  f.dma.capacity = 0; // no mapping left
  CHECK(!f.send(60, 1));
  CHECK_EQ(f.drv.stats().dma_map_failures, 1u);
  // A received frame's slot cannot be refilled: its replacement waits as a spare.
  REQUIRE(f.dev.deliver(f.frame(60, 2)));
  auto r = f.receive_now(f.pool.try_acquire());
  REQUIRE(r.status.has_value());
  r.buffer.reset(); // its mapping ended when it was taken from the ring
  CHECK_EQ(f.drv.rx_posted(), 30u);
  for (int i = 0; i < 5; ++i)
    f.drv.poll(); // one attempt per poll, refused each time
  CHECK_EQ(f.drv.rx_posted(), 30u);
  CHECK(f.drv.stats().dma_map_failures >= 6u);
  f.dma.capacity = -1;
  f.drv.poll();
  CHECK_EQ(f.drv.rx_posted(), 31u);
  CHECK(f.send(60, 3));
}
BOTH_CHIPS("a DMA domain that refuses mappings fails sends and holds receive buffers back",
           dma_refusals)

template <class Chip>
void small_caller_buffers() {
  fixture<Chip> f;
  REQUIRE(f.ok);
  fixed_buffer_pool<256, 4> tiny;
  auto in = f.frame(100, 5);
  REQUIRE(f.dev.deliver(in));
  auto r = f.receive_now(tiny.try_acquire());
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 100u);
  CHECK(std::memcmp(r.buffer.bytes().data(), in.data(), 100) == 0);
  CHECK_EQ(f.drv.stats().rx_copied, 1u);
  r.buffer.reset();
  REQUIRE(f.dev.deliver(f.frame(300, 6)));
  r = f.receive_now(tiny.try_acquire());
  CHECK(!r.status.has_value() && r.status.error() == io::error::message_too_long);
  CHECK(!r.buffer.empty()); // the caller's lease comes back
  CHECK_EQ(f.drv.stats().rx_too_long, 1u);
  CHECK_EQ(f.drv.rx_posted(), 31u);
  CHECK_EQ(f.rx_pool.available(), rx_count - 31u); // no buffer gained or lost
}
BOTH_CHIPS("a caller lease too small to post is filled by copying, or refused, never cut",
           small_caller_buffers)

// --- interrupts and link -------------------------------------------------------------------

template <class Chip>
void receive_interrupts_rearm() {
  fixture<Chip> f;
  REQUIRE(f.ok);
  REQUIRE(f.dev.deliver(f.frame(60, 1)));
  CHECK_EQ(f.dev.interrupts[0], 1u);
  auto r = f.receive_now(f.pool.try_acquire());
  REQUIRE(r.status.has_value());
  REQUIRE(f.dev.deliver(f.frame(60, 2)));
  CHECK_EQ(f.dev.interrupts[0], 2u); // the next frame interrupts again
  REQUIRE(f.dev.deliver(f.frame(60, 3)));
  // e1000e: masked until the driver takes the frames (EIAC); igb: each frame interrupts.
  CHECK_EQ(f.dev.interrupts[0], is_igb<Chip> ? 3u : 2u);
  // e1000e: taking frame 2 unmasks the cause, and frame 3, pending, interrupts then.
  CHECK(f.receive_now(f.pool.try_acquire()).status.has_value());
  CHECK_EQ(f.dev.interrupts[0], 3u);
  CHECK(f.receive_now(f.pool.try_acquire()).status.has_value());
  REQUIRE(f.dev.deliver(f.frame(60, 4)));
  CHECK_EQ(f.dev.interrupts[0], 4u);
  // Transmit completions raise nothing.
  const unsigned before = f.dev.total_interrupts();
  for (std::uint8_t k = 0; k < 5; ++k)
    REQUIRE(f.send(60, k));
  CHECK_EQ(f.dev.total_interrupts(), before);
}
BOTH_CHIPS("every received frame after one taken interrupts again; transmit does not",
           receive_interrupts_rearm)

template <class Chip>
void link_changes() {
  fixture<Chip> f;
  REQUIRE(f.ok);
  CHECK(f.drv.link_up());
  CHECK(!f.drv.link_changed().has_value());
  f.dev.set_link(false);
  CHECK_EQ(f.dev.interrupts[1], 1u);
  auto c = f.drv.link_changed();
  REQUIRE(c.has_value());
  CHECK(!*c);
  CHECK(!f.drv.link_up());
  CHECK_EQ(f.dev.interrupts[1], 1u); // the acknowledgement raises nothing by itself
  f.dev.set_link(true);
  CHECK_EQ(f.dev.interrupts[1], 2u); // acknowledged, so the next change interrupts
  c = f.drv.link_changed();
  REQUIRE(c.has_value());
  CHECK(*c);
  CHECK_EQ(f.dev.interrupts[1], 2u);
  f.dev.set_link(false);
  CHECK_EQ(f.dev.interrupts[1], 3u);
  CHECK(f.drv.link_changed().has_value());
  f.dev.set_link(true);
  CHECK_EQ(f.dev.interrupts[1], 4u);
  CHECK(f.drv.link_changed().has_value());
  CHECK_EQ(f.drv.stats().link_changes, 4u);
  CHECK_EQ(f.dev.interrupts[0], 0u);
  // Frames flow after the link returns.
  REQUIRE(f.dev.deliver(f.frame(60, 1)));
  CHECK(f.receive_now(f.pool.try_acquire()).status.has_value());
}
BOTH_CHIPS("link changes interrupt on their own vector, each one acknowledged", link_changes)

template <class Chip>
void frame_waits_for_link() {
  fixture<Chip> f;
  REQUIRE(f.ok);
  f.dev.set_link(false);
  REQUIRE(f.send(60, 7)); // taken all the same
  f.drv.poll();
  CHECK_EQ(f.dev.sent.size(), 0u);
  CHECK_EQ(f.drv.tx_in_flight(), 1u);
  f.dev.set_link(true);
  f.drv.poll();
  CHECK_EQ(f.dev.sent.size(), 1u);
  CHECK_EQ(f.drv.tx_in_flight(), 0u);
}
BOTH_CHIPS("a frame sent without a link waits in the ring and leaves when it is back",
           frame_waits_for_link)

// --- shutdown ------------------------------------------------------------------------------

template <class Chip>
void shutdown_releases_after_reset() {
  fixture<Chip> f;
  REQUIRE(f.ok);
  f.dev.tx_paused = true;
  for (std::uint8_t k = 0; k < 3; ++k)
    REQUIRE(f.send(60, k));
  // A receive waiting when the device goes away throws state_conflict (closed), its lease
  // back in its pool.
  io::completion<std::size_t> got{std::unexpected(io::error::timed_out), {}};
  io::testing::caught thrown;
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(io::testing::receive_caught(f.drv, f.pool.try_acquire(), &got, &thrown), &hook);
  f.drv.poll();
  CHECK(!hook.done);
  const auto resets = f.dev.resets;
  f.drv.shutdown();
  CHECK_EQ(f.dev.resets, resets + 1);
  CHECK_EQ(f.dma.live, 0);
  CHECK_EQ(f.dma.live_static, 0);
  CHECK_EQ(f.rx_pool.available(), rx_count);
  f.drv.poll();
  REQUIRE(hook.done);
  const io::testing::caught closed{io::testing::thrown::state_conflict, io::error::closed};
  CHECK(thrown == closed);
  CHECK_EQ(f.pool.available(), 64u);
  CHECK(io::testing::caught_from([&] { (void)f.send(60, 9); }) == closed);
  CHECK_EQ(f.pool.available(), 64u);
}
BOTH_CHIPS("shutdown resets the device, then releases every buffer; a waiting receive closes",
           shutdown_releases_after_reset)

// Surprise removal: STATUS reads all ones. link_changed() stops the driver as failed; a
// waiting receive and every send throw io_failure; shutdown releases without a reset (the
// device is gone), and the next init clears the failure.
template <class Chip>
void removed_device_fails() {
  fixture<Chip> fx;
  REQUIRE(fx.ok);
  REQUIRE(fx.send(60, 1));
  io::completion<std::size_t> got{std::unexpected(io::error::timed_out), {}};
  io::testing::caught thrown;
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(io::testing::receive_caught(fx.drv, fx.pool.try_acquire(), &got, &thrown), &hook);
  fx.drv.poll();
  REQUIRE(!hook.done);
  fx.dev.opts().removed = true;
  const auto change = fx.drv.link_changed();
  CHECK(change.has_value() && !*change); // the link went with the device
  CHECK(!fx.drv.ready());
  CHECK_EQ(fx.drv.stats().removals, 1u);
  fx.drv.poll();
  REQUIRE(hook.done);
  const io::testing::caught failed{io::testing::thrown::io_failure, io::error::io_failure};
  CHECK(thrown == failed);
  CHECK(io::testing::caught_from([&] { (void)fx.send(60, 2); }) == failed);
  const auto resets = fx.dev.resets;
  fx.drv.shutdown();
  CHECK_EQ(fx.dev.resets, resets);       // not reset: it is gone
  CHECK_EQ(fx.drv.stats().removals, 1u); // the same removal
  CHECK_EQ(fx.dma.live, 0);
  CHECK_EQ(fx.pool.available(), 64u);
  CHECK(io::testing::caught_from([&] { (void)fx.send(60, 3); }) == failed);
  fx.dev.opts().removed = false; // back on the bus: init starts it again
  REQUIRE(fx.drv.init(fx.dev.bus(), fx.dma, fx.mem, fx.rx_pool, small_config()).has_value());
  CHECK(fx.send(60, 4));
  const auto before = fx.dev.resets;
  fx.drv.shutdown(); // present again: shutdown resets it
  CHECK_EQ(fx.dev.resets, before + 1);
}
BOTH_CHIPS("a removed device fails receive and transmit with io_failure until init",
           removed_device_fails)

// Nobody called link_changed(): shutdown is the first to read all ones, before its reset or
// during it. The device is gone, so its DMA is too: the buffers go back, nothing panics.
template <class Chip>
void removal_found_by_shutdown() {
  for (const bool during : {false, true}) {
    fixture<Chip> fx;
    REQUIRE(fx.ok);
    (during ? fx.dev.opts().removed_by_reset : fx.dev.opts().removed) = true;
    fx.drv.shutdown();
    CHECK_EQ(fx.drv.stats().removals, 1u);
    CHECK_EQ(fx.drv.stats().master_disable_timeouts, 0u); // one read said it, not a wait
    CHECK(!fx.drv.link_up());
    CHECK_EQ(fx.dma.live, 0);
    CHECK_EQ(fx.rx_pool.available(), rx_count);
    const io::testing::caught failed{io::testing::thrown::io_failure, io::error::io_failure};
    CHECK(io::testing::caught_from([&] { (void)fx.send(60, 1); }) == failed);
  }
}
BOTH_CHIPS("a device that was removed unseen gives its buffers back at shutdown",
           removal_found_by_shutdown)

// P13B-13: one receive at a time. A second while one waits fails at once with its lease;
// the first stays the waiter and gets the next frame.
template <class Chip>
void second_receive_refused() {
  fixture<Chip> f;
  REQUIRE(f.ok);
  struct hook_t : detached_hook {
    bool done = false;
  } h1, h2;
  for (hook_t* h : {&h1, &h2})
    h->on_done = [](detached_hook* d) noexcept { static_cast<hook_t*>(d)->done = true; };
  io::completion<std::size_t> c1{std::unexpected(io::error::timed_out), {}};
  io::completion<std::size_t> c2{std::unexpected(io::error::timed_out), {}};
  start_detached(fixture<Chip>::receive_into(f.drv, f.pool.try_acquire(), {}, c1), &h1);
  start_detached(fixture<Chip>::receive_into(f.drv, f.pool.try_acquire(), {}, c2), &h2);
  CHECK(!h1.done);
  REQUIRE(h2.done);
  CHECK(!c2.status.has_value() && c2.status.error() == io::error::no_buffer_space);
  CHECK(!c2.buffer.empty());
  c2.buffer.reset();
  const auto frame = f.frame(100, 3);
  f.dev.deliver(frame);
  for (int i = 0; i < 1000 && !h1.done; ++i)
    f.drv.poll();
  REQUIRE(h1.done);
  REQUIRE(c1.status.has_value());
  CHECK_EQ(*c1.status, 100u);
  c1.buffer.reset();
}
BOTH_CHIPS("a second receive while one waits fails at once; the first gets the frame",
           second_receive_refused)

template <class Chip>
void stuck_reset_at_shutdown_panics() {
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(5);
    fixture<Chip> f;
    if (!f.ok)
      vtr::testing::exit_child(2);
    f.dev.opts().reset_sticks = true;
    f.drv.shutdown();
    vtr::testing::exit_child(0);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(WIFSIGNALED(status));
  CHECK_EQ(WIFSIGNALED(status) ? WTERMSIG(status) : 0, SIGABRT);
}
BOTH_CHIPS("a device that does not reset at shutdown is fatal, not a use after free",
           stuck_reset_at_shutdown_panics)

// --- PCI -----------------------------------------------------------------------------------

// A configuration space with BAR0 (registers), BAR3 (MSI-X: five entries, the table at 0)
// and an MSI-X capability, sized as BARs are.
struct fake_config {
  std::uint32_t cfg[1024]{};
  std::uint32_t bar_size[6]{};
  explicit fake_config(std::uint32_t bar0_size = 128 * 1024) {
    cfg[0] = 0x10d38086;
    cfg[1] = 1u << 20; // status: capability list
    cfg[0x34 / 4] = 0x40;
    cfg[4] = 0xfebc0000;
    bar_size[0] = bar0_size;
    cfg[7] = 0xfebe0000;
    bar_size[3] = 16 * 1024;
    cfg[0x40 / 4] = 0x11 | (4u << 16); // MSI-X, table size 5
    cfg[0x44 / 4] = 0x0000 | 3;
    cfg[0x48 / 4] = 0x2000 | 3;
  }
  std::uint32_t read32(pci::address a, std::uint16_t off) const noexcept {
    return a == pci::address{0, 2, 0} ? cfg[off / 4] : 0xffffffffu;
  }
  void write32(pci::address a, std::uint16_t off, std::uint32_t v) noexcept {
    if (a != pci::address{0, 2, 0})
      return;
    const unsigned i = off / 4;
    if (i >= 4 && i < 10 && bar_size[i - 4]) {
      cfg[i] = v == ~0u ? ~(bar_size[i - 4] - 1) : v & ~0xfu;
      return;
    }
    if (i == 1) {
      cfg[1] = (cfg[1] & 0xffff0000u) | (v & 0xffffu); // status is not written by 0s
      return;
    }
    cfg[i] = v;
  }
};

TEST_CASE("e1000 pci: probe maps BAR0 and the MSI-X table, enables bus mastering") {
  fake_config cfg;
  pci::device<fake_config> dev(cfg, {0, 2, 0});
  alignas(16) static std::uint32_t regs_mem[16];
  alignas(16) static std::uint32_t table_mem[5 * 4];
  unsigned maps = 0;
  auto map = [&](phys_addr p, std::uint64_t size) -> volatile void* {
    ++maps;
    if (p.value == 0xfebc0000 && size == e1000::register_bytes)
      return regs_mem;
    if (p.value == 0xfebe0000 && size == 5 * 16)
      return table_mem;
    return nullptr;
  };
  e1000::pci_function fn;
  REQUIRE(fn.probe(dev, pci::host_bridge::identity(), map));
  CHECK(fn.registers() == static_cast<volatile void*>(regs_mem));
  CHECK_EQ(fn.vectors(), 5u);
  CHECK((dev.read16(pci::reg::command) & (pci::cmd::memory | pci::cmd::bus_master)) ==
        (pci::cmd::memory | pci::cmd::bus_master));
  CHECK(dev.read16(0x42) & 0x8000); // MSI-X enabled
  CHECK(fn.set_msix(4, machine::msi_message{dma_addr{0xfee00000}, 0x41}));
  CHECK_EQ(table_mem[16], 0xfee00000u);
  CHECK_EQ(table_mem[18], 0x41u);
  CHECK_EQ(table_mem[19], 0u); // unmasked
  CHECK(!fn.set_msix(5, machine::msi_message{dma_addr{0xfee00000}, 0x42}));
  CHECK_EQ(maps, 2u);
}

TEST_CASE("e1000 pci: a BAR0 too small, or one the mapper refuses, fails the probe") {
  fake_config small(4096);
  pci::device<fake_config> d1(small, {0, 2, 0});
  auto map = [](phys_addr, std::uint64_t) -> volatile void* {
    alignas(16) static std::uint32_t mem[64];
    return mem;
  };
  e1000::pci_function f1;
  CHECK(!f1.probe(d1, pci::host_bridge::identity(), map));
  fake_config cfg;
  pci::device<fake_config> d2(cfg, {0, 2, 0});
  e1000::pci_function f2;
  CHECK(!f2.probe(
      d2, pci::host_bridge::identity(),
      [](phys_addr, std::uint64_t) -> volatile void* { return nullptr; }));
  // A table the mapper refuses: probed without MSI-X (the driver is polled).
  fake_config cfg3;
  pci::device<fake_config> d3(cfg3, {0, 2, 0});
  alignas(16) static std::uint32_t regs_mem[16];
  e1000::pci_function f3;
  CHECK(f3.probe(
      d3, pci::host_bridge::identity(), [&](phys_addr p, std::uint64_t) -> volatile void* {
        return p.value == 0xfebc0000 ? regs_mem : nullptr;
      }));
  CHECK_EQ(f3.vectors(), 0u);
  CHECK(!f3.set_msix(0, machine::msi_message{dma_addr{0xfee00000}, 0x41}));
}

// Two functions for one pci_function, the second without a usable MSI-X table, each with its
// own register and table memory.
struct two_functions {
  fake_config first_cfg, second_cfg;
  pci::device<fake_config> first{first_cfg, {0, 2, 0}}, second{second_cfg, {0, 2, 0}};
  std::uint32_t first_regs[16]{}, second_regs[16]{}, first_table[5 * 4]{};
  e1000::pci_function fn;
  two_functions() {
    second_cfg.cfg[4] = 0xfeac0000;
    second_cfg.cfg[0x44 / 4] = 0x8000 | 3; // the table is past the end of its BAR
  }
  auto map() {
    return [this](phys_addr p, std::uint64_t) -> volatile void* {
      return p.value == 0xfebc0000 ? first_regs : p.value == 0xfeac0000 ? second_regs : first_table;
    };
  }
  bool probe(pci::device<fake_config>& d) {
    return fn.probe(d, pci::host_bridge::identity(), map());
  }
};

TEST_CASE("e1000 pci: a second probe forgets the first function's MSI-X table") {
  two_functions two;
  REQUIRE(two.probe(two.first));
  REQUIRE(two.fn.vectors() == 5u);
  const regs::mmio_bus<> first_bus(two.fn.registers());
  REQUIRE(two.probe(two.second));
  CHECK(two.fn.registers() == static_cast<volatile void*>(two.second_regs));
  CHECK_EQ(two.fn.vectors(), 0u);
  CHECK(!two.fn.set_msix(0, machine::msi_message{dma_addr{0xfee00000}, 0x41}));
  CHECK_EQ(two.first_table[0], 0u); // nothing was written to the first one's table
  // A driver keeps the bus it was given: one on the first function still reaches it.
  first_bus.write<std::uint32_t>(4, 0x1234);
  CHECK_EQ(two.first_regs[1], 0x1234u);
  CHECK_EQ(two.second_regs[1], 0u);
}

TEST_CASE("e1000 pci: a refused probe leaves no function") {
  two_functions two;
  REQUIRE(two.probe(two.first));
  two.second_cfg.bar_size[0] = 4096;
  CHECK(!two.probe(two.second));
  CHECK(two.fn.registers() == nullptr);
  CHECK_EQ(two.fn.vectors(), 0u);
  CHECK(two.probe(two.first));
  CHECK_EQ(two.fn.vectors(), 5u);
}

} // namespace
