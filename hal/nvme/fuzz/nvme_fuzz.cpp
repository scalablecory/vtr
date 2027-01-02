// What an NVMe controller writes, against the driver. The first byte chooses the mode.
//
// Identify (bit 7 set): the rest is spread over an Identify Controller and an Identify
// Namespace page (the input repeated to fill them, so short inputs reach every field);
// both parsers run on them, and the driver initializes against a controller that returns
// them, with the doorbell stride (bits 3:0) and the mapped window (bit 4: 8 KiB, else
// 64 KiB) the first byte chooses. Whatever they say, init succeeds with a valid geometry
// or fails cleanly, the geometry's transfer limit stays within the PRP list and MDTS, and
// the doorbells are mapped.
//
// Completions (bit 7 clear): the input is a program mixing requests (reads, writes, FUA
// writes, flushes; detached tasks, some abandoned) with the controller's behaviour: forged
// completion entries (any identifier, queue, head pointer, status, phase), answers held and
// released in either order, the stale phase, any status, a stall, a fatal status. The
// driver must not crash, must not complete a request twice or never, must keep its DMA
// mappings balanced, and after shutdown every buffer is back in its pool.
#include <cstdint>
#include <vtr/coro/detached.hpp>
#include <vtr/nvme/nvme.hpp>
#include <vtr/nvme/testing/sim_controller.hpp>
#include <vtr/pools/buffer_pool.hpp>

using namespace vtr;
using nvme::testing::host_dma;
using nvme::testing::sim_controller;
using driver = nvme::device<sim_controller, host_dma, 8>;

namespace {
// A buffer, or an empty lease when the pool has none left.
lease lent(buffer_pool& pool) { return pool.available() != 0 ? pool.try_acquire() : lease{}; }

alignas(4096) std::byte dma_memory[driver::memory_needed];
alignas(8) std::byte ctrl_page[nvme::page_size];
alignas(8) std::byte ns_page[nvme::page_size];
unsigned completions = 0;

nvme::config quick() {
  nvme::config c;
  c.ready_polls = 64;
  c.admin_polls = 64;
  c.shutdown_polls = 64;
  return c;
}

task<void> attempt(driver& d, lease buffer, std::uint8_t kind, std::uint64_t lba) {
  if (kind == 3) {
    (void)co_await d.flush();
  } else if (kind == 0) {
    auto c = co_await d.read_blocks(lba, 1, std::move(buffer));
    if (c.status && c.buffer.size() != *c.status)
      __builtin_trap();
    if (c.buffer.empty())
      __builtin_trap();
  } else {
    buffer.append(d.geometry().block_size);
    auto c = co_await d.write_blocks(lba, std::move(buffer), {},
                                     kind == 2 ? io::block_write::fua : io::block_write::none);
    if (c.buffer.empty())
      __builtin_trap(); // the lease comes back with every value
  }
}
// One request to completion. The kinds the driver documents (the README's Errors) are its
// failures, caught here (a fuzz entry's conversion boundary, decision 0096 item 17):
// io_failure for a failure status or a fatal controller, invalid_argument for a request
// refused or an invalid opcode, state_conflict for a write-protected namespace or once it
// was stopped. Any other exception escapes the detached task, which panics: a crash.
task<void> request(driver& d, lease buffer, std::uint8_t kind, std::uint64_t lba) {
  try {
    co_await attempt(d, std::move(buffer), kind, lba);
  } catch (const vtr::io_failure&) {
  } catch (const vtr::invalid_argument&) {
  } catch (const vtr::state_conflict&) {
  }
  ++completions;
}

void identify(const std::uint8_t* data, std::size_t size, std::uint8_t mode) {
  if (size == 0)
    return;
  for (std::size_t i = 0; i < nvme::page_size; ++i) {
    ctrl_page[i] = static_cast<std::byte>(data[i % size]);
    ns_page[i] = static_cast<std::byte>(data[(i * 7 + 3) % size]);
  }
  (void)nvme::parse_identify_controller(std::span<const std::byte, nvme::page_size>(ctrl_page));
  (void)nvme::parse_identify_namespace(std::span<const std::byte, nvme::page_size>(ns_page));
  sim_controller::options o;
  o.controller_page = ctrl_page;
  o.namespace_page = ns_page;
  o.blocks = 64;
  o.dstrd = mode & 0xf;
  o.window = (mode & 0x10) ? 0x2000 : 0x10000;
  sim_controller dev(o);
  host_dma dma;
  driver drv;
  if (auto r = drv.init(dev, dma, dma_memory, quick()); r) {
    const auto g = drv.geometry();
    if (!io::valid_geometry(g) ||
        std::uint64_t{g.max_transfer_blocks} * g.block_size > driver::max_transfer_limit)
      __builtin_trap();
    // Within MDTS, and every doorbell mapped.
    const std::uint8_t mdts = drv.controller().mdts;
    if (mdts != 0 && mdts < 32 &&
        std::uint64_t{g.max_transfer_blocks} * g.block_size >
            (std::uint64_t{nvme::page_size} << mdts))
      __builtin_trap();
    if (0x1000u + 3u * (4u << o.dstrd) + 4u > o.window)
      __builtin_trap();
  }
  drv.shutdown();
  if (dma.live_static != 0 || dev.dma_on)
    __builtin_trap();
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  if (data[0] & 0x80) {
    identify(data + 1, size - 1, data[0]);
    return 0;
  }
  sim_controller::options o;
  o.vwc = (data[0] & 1) == 0;
  if (data[0] & 2) {
    o.block_size = 4096;
    o.blocks = 64;
  }
  o.mqes = (data[0] & 4) ? 3 : 15;
  sim_controller dev(o);
  host_dma dma;
  fixed_buffer_pool<4096, 24> pool;
  completions = 0;
  unsigned started = 0;
  {
    driver drv;
    if (!drv.init(dev, dma, dma_memory, quick()))
      __builtin_trap();
    const std::uint64_t blocks = drv.geometry().block_count;
    for (std::size_t i = 1; i + 4 <= size; i += 4) {
      const std::uint8_t op = data[i] & 7;
      const std::uint16_t a = static_cast<std::uint16_t>(data[i + 1] | (data[i + 2] << 8));
      const std::uint8_t b = data[i + 3];
      switch (op) {
      case 0: // a forged completion entry
        dev.inject(a, b & 3, static_cast<std::uint16_t>(b >> 2),
                   static_cast<std::uint16_t>((b & 0x40) ? a >> 1 : 0), (b & 0x80) == 0);
        break;
      case 1: { // a request (kind b & 3), out of range now and then
        lease l = lent(pool);
        if (l.empty())
          break;
        ++started;
        start_detached(request(drv, std::move(l), b & 3, (b & 0x80) ? blocks + a : a % blocks));
        break;
      }
      case 2: { // an abandoned read
        auto aw = drv.read_blocks(a % blocks, 1, lent(pool));
        if (!aw.await_ready())
          (void)aw.await_suspend(std::noop_coroutine());
        break;
      }
      case 3:
        dev.hold = (b & 1) != 0;
        dev.reverse = (b & 2) != 0;
        dev.stale_phase = (b & 4) != 0;
        dev.stall = (b & 8) != 0;
        if (!dev.hold)
          dev.release();
        break;
      case 4:
        dev.force_status = (b & 0x80) ? -1 : static_cast<int>(a & 0x7fff);
        break;
      case 5:
        if (b == 0xff)
          dev.set_fatal();
        (void)drv.check_device();
        break;
      case 6:
        dev.rewind_completion_tail();
        break;
      default:
        drv.poll();
        break;
      }
      if (!(data[i] & 8))
        drv.poll();
    }
    dev.stall = false;
    dev.release();
    drv.poll();
    drv.shutdown(); // fails what is left, after the controller is stopped
    drv.poll();
    if (completions != started)
      __builtin_trap(); // a request completed twice, or never
  }
  if (pool.available() != 24 || dma.live != 0 || dma.live_static != 0 || dma.mismatched != 0 ||
      dev.dma_on)
    __builtin_trap();
  return 0;
}
