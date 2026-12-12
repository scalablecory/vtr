// A hostile Cadence GEM: the input is a program of operations mixing legitimate traffic
// (frames delivered, frames sent, polls, interrupts, the receive ring filled until the
// device stops) with forged receive write-backs (any length, start and end of frame bits
// in any combination), used bits set on descriptors in either ring, frames spread over
// several buffers (the device's buffer size changed under the driver), a stalled transmit
// ring, PHY loopback and a DMA domain that runs out of mappings. The first byte chooses
// the ring sizes, whether interrupts are wired and the priority queues. The driver must
// not crash or read past a buffer, every completed receive must hold the length it
// reports (at most a buffer), the register model must see no access the hardware
// refuses, and after shutdown every buffer is back in its pool and every mapping given
// back.
#include "sim_gem.hpp"

#include <cstdint>
#include <vtr/coro/detached.hpp>

using namespace vtr;

namespace {

using driver = cadence::gem_device<cadence::testing::sim_gem::space::bus_type,
                                   cadence::testing::host_dma>;

struct receiver {
  driver* d;
  buffer_pool* pool;
  buffer_pool* tiny;
  io::cancel_source stop;
  bool done = false;
};

task<void> receive_loop(receiver& r) {
  for (unsigned k = 0; !r.stop.requested(); ++k) {
    buffer_pool& p = (k % 4 == 3) ? *r.tiny : *r.pool;
    auto c = co_await r.d->receive(p.try_acquire(), r.stop.token());
    if (!c.status) {
      if (c.status.error() == io::error::message_too_long)
        continue;
      co_return;
    }
    if (c.buffer.size() != *c.status || *c.status == 0 ||
        *c.status > cadence::gem_rx_buffer_bytes)
      __builtin_trap();
  }
}

struct reader {
  const std::uint8_t* p;
  std::size_t n;
  std::uint8_t byte() noexcept {
    if (n == 0)
      return 0;
    --n;
    return *p++;
  }
  std::uint16_t word() noexcept { return static_cast<std::uint16_t>(byte() | (byte() << 8)); }
  std::uint32_t dword() noexcept { return word() | (std::uint32_t{word()} << 16); }
};

void run(reader& in, std::uint8_t setup) {
  alignas(64) static std::byte rings[driver::memory_needed(32, 32)];
  static fixed_buffer_pool<2048, 48> rx_pool;
  static fixed_buffer_pool<2048, 48> tx_pool;
  static fixed_buffer_pool<256, 4> tiny;
  cadence::testing::host_dma dma;
  cadence::testing::sim_gem::options o;
  o.queues = (setup & 0x40) ? 8 : 2;
  cadence::testing::sim_gem dev(dma, o);
  driver drv;
  cadence::gem_config c;
  c.rx_ring = static_cast<std::uint16_t>((setup & 2) ? 32 : 2 + (setup >> 2 & 7));
  c.tx_ring = (setup & 0x20) ? 32 : 4;
  c.interrupts = setup & 1;
  if (!drv.init(dev.bus(), dma, rings, rx_pool, c))
    __builtin_trap(); // the model is healthy at the start

  receiver r{&drv, &rx_pool, &tiny, {}, false};
  struct hook_t : detached_hook {
    receiver* r;
  } hook;
  hook.r = &r;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->r->done = true; };
  start_detached(receive_loop(r), &hook);

  std::byte frame[4096];
  bool forged = false; // a forged completion lets the model's DMA miss the driver's mappings
  for (unsigned steps = 0; in.n > 0 && steps < 512; ++steps) {
    const std::uint8_t op = in.byte();
    switch (op % 11) {
    case 0: { // a broadcast frame of 14 to 1514 bytes
      const std::size_t n = 14 + in.word() % 1501;
      std::memset(frame, 0xff, 6);
      std::memset(frame + 6, op, n - 6);
      dev.deliver(std::span<const std::byte>(frame, n));
      break;
    }
    case 1: { // over several buffers: the device's buffer size lowered for one frame
      const std::uint32_t d = dev.reg32(cadence::gem_reg::dmacfg::offset);
      dev.s.poke(cadence::gem_reg::dmacfg::offset, (d & ~(0xffu << 16)) | ((op % 31 + 1u) << 16));
      const std::size_t n = 14 + in.word() % 1501;
      std::memset(frame, 0xff, 6);
      std::memset(frame + 6, op, n - 6);
      dev.deliver(std::span<const std::byte>(frame, n));
      dev.s.poke(cadence::gem_reg::dmacfg::offset, d);
      break;
    }
    case 2: // a forged write-back at the device's pointer
      dev.forge_rx(in.dword());
      break;
    case 3: // used anywhere in either ring
      dev.forge_used((op & 0x10) != 0, in.byte() % ((op & 0x10) ? c.rx_ring : c.tx_ring));
      forged = true;
      break;
    case 4: { // a frame sent (0 to 1600 bytes: some refused)
      lease l = tx_pool.try_acquire();
      if (!l.empty()) {
        l.append(in.word() % 1601);
        (void)drv.try_transmit(std::move(l));
      }
      break;
    }
    case 5:
      for (unsigned i = 0, k = in.byte() % 8 + 1; i < k; ++i)
        drv.poll();
      break;
    case 6:
      dev.opts().tx_paused = !dev.opts().tx_paused;
      if (!dev.opts().tx_paused)
        dev.run_tx();
      break;
    case 7:
      (void)drv.acknowledge();
      break;
    case 8:
      dma.capacity = dma.capacity < 0 ? static_cast<long>(in.byte() % 4) : -1;
      break;
    case 9: { // the PHY in or out of loopback
      auto m = drv.mdio();
      phy::c22_phy p(m, cadence::testing::sim_gem::phy_address);
      (void)p.set_loopback(op & 0x10);
      break;
    }
    default:
      drv.poll();
      break;
    }
  }
  dma.capacity = -1;
  dev.opts().tx_paused = false;
  dev.run_tx();
  for (int i = 0; i < 8; ++i)
    drv.poll();
  r.stop.request_cancel();
  drv.poll();
  if (!r.done)
    __builtin_trap();
  drv.shutdown();
  if (rx_pool.available() != 48 || tx_pool.available() != 48 || tiny.available() != 4)
    __builtin_trap(); // a buffer kept, or handed out twice
  if (dma.live != 0 || dma.live_static != 0 || dma.mismatched != 0)
    __builtin_trap();
  if (dev.s.faults() != 0 || (!forged && !dev.violations.empty()))
    __builtin_trap();
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  reader in{data + 1, size - 1};
  run(in, data[0]);
  return 0;
}
