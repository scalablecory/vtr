// A hostile 82574L or 82576: the input is a program of operations mixing legitimate traffic
// (frames delivered, frames sent, polls, link changes) with forged receive write-backs
// (any length, EOP or not, any error bits), done bits set on descriptors the device does
// not hold, frames spread over several buffers, a stalled transmit ring and a DMA domain
// that runs out of mappings. The first byte chooses the chip, the ring sizes and whether
// interrupts are wired. The driver must not crash or read past a buffer, every completed
// receive must hold the length it reports (at most a buffer), a refused send throws only
// invalid_argument and a receive nothing (the device stays on the bus), the model must see
// no access the hardware refuses, and after shutdown every buffer is back in its pool and
// every mapping given back.
#include <cstdint>
#include <vtr/coro/detached.hpp>
#include <vtr/e1000/testing/sim_nic.hpp>

using namespace vtr;

namespace {

template <class Driver>
struct receiver {
  Driver* d;
  buffer_pool* pool;
  buffer_pool* tiny;
  io::cancel_source stop;
  std::uint64_t frames = 0;
  bool done = false;
};

template <class Driver>
task<void> receive_loop(receiver<Driver>& r) {
  for (unsigned k = 0; !r.stop.requested(); ++k) {
    buffer_pool& p = (k % 4 == 3) ? *r.tiny : *r.pool;
    auto c = co_await r.d->receive(p.try_acquire(), r.stop.token());
    if (!c.status) {
      if (c.status.error() == io::error::message_too_long)
        continue;
      co_return;
    }
    if (c.buffer.size() != *c.status || *c.status == 0 || *c.status > e1000::rx_buffer_bytes)
      __builtin_trap();
    ++r.frames;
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
};

template <class Chip>
void run(reader& in, std::uint8_t setup) {
  using model = e1000::testing::sim_nic<Chip>;
  using driver = e1000::nic_device<typename model::space::bus_type, e1000::testing::host_dma, Chip>;
  alignas(128) static std::byte rings[driver::memory_needed(32, 32)];
  static fixed_buffer_pool<2048, 48> rx_pool;
  static fixed_buffer_pool<2048, 48> tx_pool;
  static fixed_buffer_pool<256, 4> tiny;
  e1000::testing::host_dma dma;
  model dev(dma);
  driver drv;
  e1000::nic_config c;
  const unsigned rx_shift = setup >> 1 & 3;
  c.rx_ring = static_cast<std::uint16_t>(rx_shift >= 2 ? 32 : 8u << rx_shift);
  c.tx_ring = (setup & 8) ? 32 : 8;
  if (setup & 0x20) {
    c.rx_vector = e1000::no_vector;
    c.link_vector = e1000::no_vector;
  } else {
    c.rx_vector = 0;
    c.link_vector = 1;
  }
  if (!drv.init(dev.bus(), dma, rings, rx_pool, c))
    __builtin_trap(); // the model is healthy at the start

  receiver<driver> r{&drv, &rx_pool, &tiny, {}, 0, false};
  struct hook_t : detached_hook {
    receiver<driver>* r;
  } hook;
  hook.r = &r;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->r->done = true; };
  start_detached(receive_loop(r), &hook);

  std::byte frame[4096];
  // A forged completion makes the model's own later DMA land where the driver no longer
  // maps (the device was told the buffer was done): its rule checks apply only to
  // programs without one.
  bool forged = false;
  for (unsigned steps = 0; in.n > 0 && steps < 512; ++steps) {
    const std::uint8_t op = in.byte();
    switch (op % 10) {
    case 0: { // a broadcast frame of 14 to 1514 bytes
      const std::size_t n = 14 + in.word() % 1501;
      std::memset(frame, 0xff, 6);
      std::memset(frame + 6, op, n - 6);
      dev.deliver(std::span<const std::byte>(frame, n));
      break;
    }
    case 1: { // longer than a buffer: spread over several descriptors
      const std::size_t n = 2049 + in.word() % 2047;
      std::memset(frame, 0xff, 6);
      std::memset(frame + 6, op, n - 6);
      dev.deliver(std::span<const std::byte>(frame, n));
      break;
    }
    case 2: { // a forged write-back at RDH
      const std::uint16_t len = in.word();
      const std::uint8_t e = in.byte();
      const std::uint32_t errors = model::igb ? std::uint32_t{e} << 24 : e;
      dev.forge_rx(len, (op & 0x10) != 0, errors);
      break;
    }
    case 3: // DD anywhere in either ring
      dev.forge_done((op & 0x10) != 0, in.byte() % 32);
      forged = true;
      break;
    case 4: { // a frame sent (0 to 1600 bytes: some refused, decision 0096's documented throw)
      if (tx_pool.available() != 0) {
        lease out = tx_pool.try_acquire();
        out.append(in.word() % 1601);
        try {
          (void)drv.try_transmit(std::move(out));
        } catch (const invalid_argument&) {
        }
      }
      break;
    }
    case 5:
      for (unsigned i = 0, k = in.byte() % 8 + 1; i < k; ++i)
        drv.poll();
      break;
    case 6:
      dev.tx_paused = !dev.tx_paused;
      if (!dev.tx_paused)
        dev.run_tx();
      break;
    case 7:
      dev.set_link(!dev.link_up());
      (void)drv.link_changed();
      break;
    case 8:
      dma.capacity = dma.capacity < 0 ? static_cast<long>(in.byte() % 4) : -1;
      break;
    default:
      drv.poll();
      break;
    }
  }
  dma.capacity = -1;
  dev.tx_paused = false;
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
  if (data[0] & 1)
    run<e1000::igb_chip>(in, data[0]);
  else
    run<e1000::e1000e_chip>(in, data[0]);
  return 0;
}
