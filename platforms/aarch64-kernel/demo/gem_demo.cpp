// The Cadence GEM driver against QEMU's model (xlnx-zcu102, phase 13b): the shared packet
// contract (vtr/io/testing/packet_contract.hpp), run on the device QEMU emulates rather
// than on the register model of the unit tests. The board has no peer, so the PHY is put
// in loopback over MDIO: every frame sent comes back to the receive ring, and the
// contract's two ends are the driver's own (inject: a frame sent; capture: the next frame
// received). The GEM's interrupt is a GIC-400 SPI bound from the tree: the run loop sleeps
// in WFI and wakes on it, the cause register is read and the line rearmed, so the frames
// arrive by interrupt. Then a ring's worth of frames goes around twice (the device's
// receive pointer wraps), and the PHY's ID is printed.
// Every receive and try_transmit outside the contract's own checks is caught, as a service
// loop's is (decision 0096 item 16): the failure is printed with its kind and code and the
// demo ends as failed. Two checks show the catches work on the device: a frame longer than
// the MTU is refused (invalid_argument), and a receive after shutdown() throws
// state_conflict (closed).
#include "catching.hpp"

#include <cstring>
#include <vtr/cadence/gem.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/phy/phy.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using namespace vtr;

namespace {
using bus = regs::mmio_bus<>;
using nic_type = cadence::gem_device<bus, platform::identity_dma>;
constexpr unsigned gem_line = 0;
constexpr std::uint16_t ring = 32;

// Both pools from the system pages as they are used (decision 0113 item 7).
paged_buffer_pool<> rx_pool{2048};
// Frames sent, and the leases given to receive: each receive leaves its lease on the ring
// (the one returned is the ring's), so up to a ring's worth stays posted.
paged_buffer_pool<> pool{2048};
alignas(64) std::byte rings[nic_type::memory_needed(ring, ring)];
nic_type nic;

// The NIC's receive and try_transmit through catching.hpp's catches.
bool transmit(lease frame) { return demo::transmit("gem", nic, std::move(frame)); }
task<io::completion<std::size_t>> receive(lease buffer) {
  return demo::receive("gem", nic, std::move(buffer));
}

// The line (level): read and clear the causes, before the next wait opens it again; the work
// is in poll().
task<void> service(platform::interrupt_source& irq, io::cancel_token stop) {
  while (co_await irq.wait(gem_line, stop))
    (void)nic.acknowledge();
}

task<void> deadline(exec::executor& ex, bool& expired, io::cancel_token stop) {
  if (co_await ex.sleep_for(time::seconds(10), stop))
    expired = true;
}

struct fixture {
  using device_type = nic_type;
  // QEMU's GEM cannot be made to fail: the contract's failed_device_throws runs on the
  // register model (gem_test).
  static constexpr bool no_fault_switch = true;
  exec::executor& ex;
  platform::interrupt_source& irq;
  platform::idle_source& idle;
  nic_type& device() { return nic; }
  task<void> inject(std::span<const std::byte> f) {
    // Not from `pool`, whose buffers the contract counts: a sent one is out until the next poll().
    lease l = rx_pool.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    (void)transmit(std::move(l)); // looped back by the PHY
    co_return;
  }
  task<std::size_t> capture(std::span<std::byte> out) {
    auto c = co_await receive(pool.try_acquire());
    if (!c.status)
      co_return 0;
    std::memcpy(out.data(), c.buffer.bytes().data(), *c.status);
    co_return *c.status;
  }
  lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  bool run(task<void> t) {
    io::cancel_source stop;
    ex.spawn(service(irq, stop.token()));
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    // Bounded: a case that stalls ends the loop after 10 s (the timer wakes the core).
    bool expired = false;
    ex.spawn(deadline(ex, expired, stop.token()));
    exec::event_loop(ex, [&] { return hook.done || expired; }, idle, irq, nic);
    stop.request_cancel();
    exec::drain(ex, idle, irq, nic);
    return hook.done;
  }
};

task<void> wrap_rings(int& bad) {
  for (unsigned k = 0; k < 2u * ring + 3; ++k) {
    lease l = pool.try_acquire();
    const std::size_t n = 60 + (k * 97) % 1400;
    auto s = l.append(static_cast<std::uint32_t>(n));
    std::memset(s.data(), 0xff, 6);
    for (std::size_t i = 6; i < n; ++i)
      s[i] = static_cast<std::byte>(k + i);
    if (!transmit(std::move(l))) {
      ++bad;
      co_return;
    }
    auto c = co_await receive(pool.try_acquire());
    if (!c.status || *c.status != n || c.buffer.bytes()[n - 1] != static_cast<std::byte>(k + n - 1))
      ++bad;
  }
}

// More frames than the receive ring holds, sent before any is received: the device fills
// the ring and stops at a descriptor it does not own, which it caches; the frames after
// are dropped (QEMU's loopback drops what the device cannot take, as an overrun would).
// The ring's frames arrive in order, and then a new frame arrives too: without the
// driver's restart the device would keep the stale descriptor and drop it.
constexpr unsigned overfill = ring + 8;
bool send_marked(unsigned k) {
  lease l = pool.try_acquire();
  auto s = l.append(64);
  std::memset(s.data(), 0xff, 6);
  s[14] = static_cast<std::byte>(k);
  return transmit(std::move(l)); // QEMU sends at once
}
task<void> fill_ring(int& bad) {
  for (unsigned k = 0; k < overfill; ++k)
    if (!send_marked(k)) {
      ++bad;
      co_return;
    }
  for (unsigned k = 0; k < ring; ++k) {
    auto c = co_await receive(pool.try_acquire());
    if (!c.status || c.buffer.bytes()[14] != static_cast<std::byte>(k))
      ++bad;
  }
  if (!send_marked(0xab)) {
    ++bad;
    co_return;
  }
  auto c = co_await receive(pool.try_acquire());
  if (!c.status || c.buffer.bytes()[14] != std::byte{0xab})
    ++bad;
}

// After shutdown(): one receive, which must throw (caught by receive()).
task<void> receive_after_shutdown() { (void)co_await receive(pool.try_acquire()); }
} // namespace

int vtr::platform::app_main() noexcept {
  // The first GEM the tree enables, its PHY from its phy-handle, its pclk (P13BG-3).
  const auto g = platform::board::find_gem(platform::tree());
  if (!g || !g->irq || g->phy == -2 || g->pclk_hz > 0xffffffffu ||
      !platform::map_mmio(phys_addr{g->base}, 0x1000)) {
    platform::print("gem: no usable GEM in the tree\n");
    return 1;
  }
  const auto& spec = g->irq;
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  platform::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  if (!platform::bind_irq(irq, *spec, gem_line)) {
    platform::print("gem: interrupt <%u %u> cannot be bound\n", spec->cells[0], spec->cells[1]);
    return 1;
  }
  platform::identity_dma dma;
  cadence::gem_config c;
  c.rx_ring = ring;
  c.tx_ring = ring;
  c.pclk_hz = static_cast<std::uint32_t>(g->pclk_hz);
  if (auto r = nic.init(bus(g->base), dma, rings, rx_pool, clock, c); !r) {
    platform::print("gem: init failed (%d)\n", static_cast<int>(r.error()));
    return 1;
  }
  auto mdio = nic.mdio();
  const auto addr = g->phy >= 0
                        ? std::expected<std::uint8_t, phy::error>(static_cast<std::uint8_t>(g->phy))
                        : phy::find_c22(mdio);
  if (!addr) {
    platform::print("gem: no PHY\n");
    return 1;
  }
  phy::c22_phy p(mdio, *addr);
  const auto id = p.identify();
  if (!id || !p.set_loopback(true)) {
    platform::print("gem: the PHY at %u does not answer\n", *addr);
    return 1;
  }
  const auto mac = nic.mac();
  platform::print("gem: 0x%llx, MAC %02x:%02x:%02x:%02x:%02x:%02x, PHY %u ID 0x%08x, loopback\n",
                  static_cast<unsigned long long>(g->base), mac.bytes[0], mac.bytes[1],
                  mac.bytes[2], mac.bytes[3], mac.bytes[4], mac.bytes[5], *addr, id->raw);

  platform::idle_source idle;
  fixture cases{ex, irq, idle};
  int failed = 0;
  for (const char* name : io::testing::packet_case_names) {
    const auto r = io::testing::run_packet_case(cases, name);
    if (r.ok()) {
      platform::print("contract %s: ok\n", name);
    } else {
      platform::print("contract %s: FAILED (%s)\n", name, r.expr);
      ++failed;
    }
  }
  int bad = 0;
  if (!cases.run(wrap_rings(bad)) || bad != 0) {
    platform::print("gem: ring wrap FAILED (%d)\n", bad);
    ++failed;
  } else {
    platform::print("gem: %u frames around rings of %u\n", 2u * ring + 3, ring);
  }
  bad = 0;
  const auto restarts = nic.stats().rx_restarts;
  if (!cases.run(fill_ring(bad)) || bad != 0 || nic.stats().rx_restarts == restarts) {
    platform::print("gem: full ring FAILED (%d bad, %llu restarts)\n", bad,
                    static_cast<unsigned long long>(nic.stats().rx_restarts - restarts));
    ++failed;
  } else {
    platform::print("gem: %u frames sent at a ring of %u: %u received in order, then one more "
                    "after the restart\n",
                    overfill, ring, ring);
  }
  const auto& s = nic.stats();
  platform::print(
      "gem: rx %llu tx %llu interrupts %llu restarts %llu errors %llu/%llu/%llu\n",
      static_cast<unsigned long long>(s.rx_frames), static_cast<unsigned long long>(s.tx_frames),
      static_cast<unsigned long long>(s.interrupts), static_cast<unsigned long long>(s.rx_restarts),
      static_cast<unsigned long long>(s.tx_errors),
      static_cast<unsigned long long>(s.rx_fragmented),
      static_cast<unsigned long long>(s.rx_bad_length));
  if (s.interrupts == 0) {
    platform::print("gem: no interrupt taken\n");
    ++failed;
  }
  using io::testing::thrown;
  if (demo::device_threw.kind != thrown::none) {
    ++failed; // printed where it was caught
    demo::device_threw = {};
  }
  // The catches on the device: a frame one byte over the MTU and header is refused.
  lease too_long = pool.try_acquire();
  std::memset(too_long.append(nic.capabilities().mtu + 15u).data(), 0xff, 6);
  const bool refused = !transmit(std::move(too_long)) &&
                       demo::caught_once(thrown::invalid_argument, vtr::errc::invalid_argument);
  (void)p.set_loopback(false);
  nic.shutdown();
  // And a receive after shutdown() throws state_conflict (closed).
  const bool closed = cases.run(receive_after_shutdown()) &&
                      demo::caught_once(thrown::state_conflict, vtr::errc::closed);
  if (refused && closed) {
    platform::print("gem: caught a refused frame and a receive after shutdown\n");
  } else {
    platform::print("gem: catches FAILED (refused %d, closed %d)\n", refused, closed);
    ++failed;
  }
  if (rx_pool.available() != rx_pool.count() || pool.available() != pool.count()) {
    platform::print("gem: buffers not returned (%u, %u)\n", rx_pool.available(), pool.available());
    ++failed;
  }
  platform::print(failed ? "gem demo FAILED\n" : "gem demo ok\n");
  return failed ? 1 : 0;
}
