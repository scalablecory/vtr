// A hostile virtio-blk device: the input is a program of operations mixing requests
// (reads, writes, FUA writes, flushes; each a detached task, abandoned or not) with the
// device's answers: held back and released in either order, any status byte, a used
// length cut short, and forged used entries (any id, any length). The first byte chooses
// the features (event index, FLUSH, 4 KiB blocks). The driver must not crash, must not
// complete a request twice, must keep its DMA mappings balanced, and after shutdown every
// buffer is back in its pool.
#include <cstdint>
#include <vtr/coro/detached.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/virtio/blk.hpp>
#include <vtr/virtio/testing/sim_blk_device.hpp>

using namespace vtr;
using driver = virtio::blk_device<virtio::testing::sim_blk_device, virtio::testing::host_dma, 8>;

namespace {
// A buffer, or an empty lease when the pool has none left.
lease lent(buffer_pool& pool) { return pool.available() != 0 ? pool.try_acquire() : lease{}; }

alignas(64) std::byte dma_memory[driver::memory_needed(32)];
unsigned completions = 0;

task<void> attempt(driver& d, lease buffer, std::uint8_t kind, std::uint64_t lba) {
  if (kind == 3) {
    (void)co_await d.flush();
  } else if (kind == 0) {
    auto c = co_await d.read_blocks(lba, 1, std::move(buffer));
    if (c.status && c.buffer.size() != *c.status)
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
// failures, caught here (a fuzz entry's boundary, decision 0096 item 17): io_failure for the
// device's answers, invalid_argument for a request refused or UNSUPP, state_conflict once it was
// stopped. Any other exception escapes the detached task, which panics: a crash.
task<void> request(driver& d, lease buffer, std::uint8_t kind, std::uint64_t lba) {
  try {
    co_await attempt(d, std::move(buffer), kind, lba);
  } catch (const vtr::io_failure&) {
  } catch (const vtr::invalid_argument&) {
  } catch (const vtr::state_conflict&) {
  }
  ++completions;
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  virtio::testing::sim_blk_device::options o;
  if (size && (data[0] & 1))
    o.features &= ~virtio::feature::ring_event_idx;
  if (size && (data[0] & 2))
    o.features &= ~virtio::blk_feature::flush;
  if (size && (data[0] & 4)) {
    o.blk_size = 4096;
    o.capacity_sectors = 64 * 8;
  }
  virtio::testing::sim_blk_device dev(o);
  virtio::testing::host_dma dma;
  fixed_buffer_pool<4096, 24> pool;
  completions = 0;
  unsigned started = 0;
  {
    driver drv;
    virtio::blk_config c;
    c.queue_size = 32;
    if (!drv.init(dev, dma, dma_memory, c))
      __builtin_trap();
    const std::uint64_t blocks = drv.geometry().block_count;
    for (std::size_t i = 1; i + 4 <= size; i += 4) {
      const std::uint8_t op = data[i] & 7;
      const std::uint16_t a = static_cast<std::uint16_t>(data[i + 1] | (data[i + 2] << 8));
      const std::uint8_t b = data[i + 3];
      switch (op) {
      case 0: // a forged used entry
        dev.inject_used(a, static_cast<std::uint32_t>(b) * 37);
        break;
      case 1: { // a request (kind b & 3), out of range now and then
        lease l = lent(pool);
        if (l.empty())
          break;
        ++started;
        start_detached(request(drv, std::move(l), b & 3, (b & 0x80) ? blocks + a : a % blocks));
        break;
      }
      case 2: // an abandoned read
      {
        auto aw = drv.read_blocks(a % blocks, 1, lent(pool));
        if (!aw.await_ready())
          (void)aw.await_suspend(std::noop_coroutine());
        break;
      }
      case 3:
        dev.hold = (b & 1) != 0;
        dev.reverse = (b & 2) != 0;
        if (!dev.hold)
          dev.release();
        break;
      case 4:
        dev.force_status = (b & 0x80) ? -1 : b & 7;
        break;
      case 5:
        dev.short_used = (b & 1) != 0;
        break;
      default:
        drv.poll();
        break;
      }
      if (!(data[i] & 8))
        drv.poll();
    }
    dev.release();
    drv.poll();
    drv.shutdown(); // fails what is left, after the reset
    drv.poll();
    if (completions != started)
      __builtin_trap(); // a request completed twice, or never
  }
  if (pool.available() != 24 || dma.live != 0 || dma.live_static != 0 || dma.mismatched != 0)
    __builtin_trap();
  return 0;
}
