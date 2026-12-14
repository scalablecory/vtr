// The NVMe driver over the simulated controller: initialize, write a block with FUA,
// flush, read it back, shut down. On hardware or QEMU the controller is reached through
// nvme::pci_registers instead (examples/storage-demo).
#include "sim_controller.hpp"

#include <cstdio>
#include <cstring>
#include <vtr/coro/detached.hpp>
#include <vtr/nvme/nvme.hpp>
#include <vtr/pools/buffer_pool.hpp>

using namespace vtr;
using driver = nvme::device<nvme::testing::sim_controller, nvme::testing::host_dma, 8>;

namespace {
alignas(4096) std::byte dma_memory[driver::memory_needed];

task<void> round_trip(driver& d, buffer_pool& pool, bool& ok) {
  lease w = pool.try_acquire();
  std::memcpy(w.append(512).data(), "hello, namespace", 17);
  auto wc = co_await d.write_blocks(7, std::move(w), {}, io::block_write::fua);
  auto fl = co_await d.flush();
  auto rc = co_await d.read_blocks(7, 1, pool.try_acquire());
  ok = wc.status && fl && rc.status &&
       std::memcmp(rc.buffer.bytes().data(), "hello, namespace", 17) == 0;
}
// A failed request throws (decision 0096): io_failure from the controller, state_conflict
// once it is stopped; canceled stays a value.
task<void> demo(driver& d, buffer_pool& pool, bool& ok) {
  try {
    co_await round_trip(d, pool, ok);
  } catch (const vtr::failure&) {
    ok = false;
  }
}
} // namespace

int main() {
  nvme::testing::sim_controller ctrl;
  nvme::testing::host_dma dma;
  fixed_buffer_pool<4096, 4> pool;
  driver d;
  if (auto r = d.init(ctrl, dma, dma_memory); !r) {
    std::printf("init failed (%d)\n", static_cast<int>(r.error()));
    return 1;
  }
  std::printf("namespace %u: %llu blocks of %u bytes, %s cache\n", d.nsid(),
              static_cast<unsigned long long>(d.geometry().block_count), d.geometry().block_size,
              d.geometry().volatile_cache ? "volatile" : "no");
  bool ok = false;
  start_detached(demo(d, pool, ok));
  for (int i = 0; i < 100 && d.poll(); ++i) {
  }
  d.shutdown();
  std::printf("%s\n", ok ? "read back what was written" : "FAILED");
  return ok ? 0 : 1;
}
