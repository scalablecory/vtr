// Storage on QEMU (decision 0051): a bootable image, x86-64 or AArch64, that drives every
// virtio-blk device it finds with the virtio-blk driver, polled, on one core.
//
//   - The boot ESP (a FAT superfloppy, no partition table): mounted read-only, and the
//     image's own boot file found and read.
//   - The test disk (the runner makes it: GPT, partition 1 FAT made by mkfs.fat holding
//     HELLO.TXT, partition 2 empty): the partition table read; the block contract run on
//     partition 2 through a slice; partition 1 mounted, HELLO.TXT read, a directory and a
//     file with a long name written, and the volume checked and unmounted. The runner then
//     checks the disk with fsck.fat and reads the guest's file with mtools.
//
//   - The NVMe disk, when the runner attaches one (QEMU's emulated controller, driven with
//     the NVMe driver): the block contract on its namespace, then a FAT volume formatted
//     on the whole namespace, a file written, checked and unmounted, and the controller
//     shut down. The runner checks it with fsck.fat and reads the file with mtools.
//
// A disk is written only if its owner marked it (vtr/block/testing/overwrite_mark.hpp): the
// test disk in its partition 2, for both partitions, and the NVMe disk at its start. The
// runner marks its own. Any other is only read, and the log says so; the mark is not put back.
//
// "storage demo: ok" on the serial console and exit status 0 mean every step passed.
#include <cstring>
#include <vtr/allocators/pages.hpp>
#include <vtr/block/slice.hpp>
#include <vtr/block/testing/overwrite_mark.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/nvme/legacy.hpp>
#include <vtr/partition/partition.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/virtio/legacy.hpp>
#include <vtr/virtio/pci_transport.hpp>

using namespace vtr;

namespace {

// The drivers throw their failures (decision 0096); FAT and the partition reader take them
// in the old form (the legacy aliases) until 13j's E9 converts them. The block contract runs
// on the converted drivers (converted()).
using transport_type = virtio::pci_transport;
using blk_type = virtio::legacy::blk_device<transport_type, platform::identity_dma, 16>;
using blk_driver = virtio::blk_device<transport_type, platform::identity_dma, 16>;
using part_type = block::slice<blk_type>;
using contract_part = block::slice<blk_driver>;
using volume_type = fat::volume<part_type, 16>;
using esp_volume = fat::volume<blk_type, 16>;
using nvme_regs = nvme::pci_registers<platform::config_access>;
using nvme_type = nvme::legacy::device<nvme_regs, platform::identity_dma, 16>;
using nvme_driver = nvme::device<nvme_regs, platform::identity_dma, 16>;
using nvme_volume = fat::volume<nvme_type, 16>;

constexpr unsigned max_disks = 2;
constexpr std::uint16_t queue_size = 128;
constexpr std::uint32_t buf_size = 32768, buf_count = 8;

struct disk {
  transport_type transport;
  blk_type dev;
};
disk disks[max_disks];
unsigned disk_count = 0;
struct nvme_disk {
  nvme_regs regs;
  nvme_type dev;
};
nvme_disk nvme_disk0;
bool have_nvme = false;
platform::identity_dma dma;
buffer_pool* pool = nullptr;

// Drives every device until `done`, polled (no interrupts), with a bound.
void drive(const bool& done) noexcept {
  for (std::uint64_t spins = 0; !done && spins < (std::uint64_t{1} << 34); ++spins) {
    for (unsigned i = 0; i < disk_count; ++i)
      disks[i].dev.poll();
    if (have_nvme)
      nvme_disk0.dev.poll();
  }
}

// The contract on a converted block device (a partition, or the NVMe namespace), as the
// suite's fixture.
template <class D>
struct contract_fixture {
  using device_type = D;
  D& part;
  device_type& device() { return part; }
  lease buffer() { return pool->try_acquire(); }
  std::size_t buffers_free() { return pool->available(); }
  bool run(task<void> t) {
    bool done = false;
    struct hook_t : detached_hook {
      bool* done;
    } hook;
    hook.done = &done;
    hook.on_done = [](detached_hook* h) noexcept { *static_cast<hook_t*>(h)->done = true; };
    if (!start_detached(std::move(t), &hook)) // no memory for its frame
      return false;
    drive(done);
    return done;
  }
};

const char* boot_file() {
#if defined(__aarch64__)
  return "/EFI/BOOT/BOOTAA64.EFI";
#else
  return "/EFI/BOOT/BOOTX64.EFI";
#endif
}

task<bool> read_esp(blk_type& dev, std::span<std::byte> cache) {
  esp_volume v;
  if (auto m = co_await v.mount(dev, cache, {.read_only = true}); !m) {
    platform::print("esp: mount failed (%d)\n", static_cast<int>(m.error()));
    co_return false;
  }
  auto f = co_await v.open(boot_file(), {.write = false});
  if (!f) {
    platform::print("esp: %s not found (%d)\n", boot_file(), static_cast<int>(f.error()));
    co_return false;
  }
  // Read the whole file; it is a PE image: "MZ" first.
  std::uint64_t total = 0;
  bool mz = false;
  for (std::uint64_t at = 0; at < f->size;) {
    lease l = pool->try_acquire();
    auto [n, back] = co_await v.read(*f, at, std::move(l));
    if (!n || *n == 0)
      co_return false;
    if (at == 0)
      mz = back.bytes()[0] == std::byte{'M'} && back.bytes()[1] == std::byte{'Z'};
    at += *n;
    total += *n;
  }
  platform::print("esp: FAT%s, %s is %llu bytes, %s\n",
                  v.geometry().type == fat::fat_type::fat12   ? "12"
                  : v.geometry().type == fat::fat_type::fat16 ? "16"
                                                              : "32",
                  boot_file(), static_cast<unsigned long long>(total),
                  mz ? "a PE image" : "not a PE image");
  const bool unmounted = static_cast<bool>(co_await v.unmount());
  co_return unmounted&& mz&& total == f->size;
}

task<bool> use_fat(part_type& part, std::span<std::byte> cache, std::span<std::uint64_t> bitmap) {
  volume_type v;
  if (auto m = co_await v.mount(part, cache); !m) {
    platform::print("fat: mount failed (%d)\n", static_cast<int>(m.error()));
    co_return false;
  }
  auto hello = co_await v.open("/hello.txt", {.write = false});
  if (!hello) {
    platform::print("fat: HELLO.TXT not found\n");
    co_return false;
  }
  auto [n, text] = co_await v.read(*hello, 0, pool->try_acquire());
  if (!n)
    co_return false;
  // The text without its newline (the platform's print has no precision).
  char line[64]{};
  const std::size_t len = *n > 0 ? (*n - 1 < sizeof line - 1 ? *n - 1 : sizeof line - 1) : 0;
  std::memcpy(line, text.bytes().data(), len);
  platform::print("fat: HELLO.TXT says \"%s\"\n", line);
  if (!co_await v.mkdir("/Written by the guest"))
    co_return false;
  auto f = co_await v.open("/Written by the guest/A file with a long name.txt",
                           {.create = true, .truncate = true});
  if (!f)
    co_return false;
  // 40,000 bytes: several clusters and partial sectors.
  std::uint64_t at = 0;
  while (at < 40000) {
    lease w = pool->try_acquire();
    const std::uint32_t chunk =
        at + 10000 <= 40000 ? 10000 : static_cast<std::uint32_t>(40000 - at);
    std::byte* p = w.append(chunk).data();
    for (std::uint32_t i = 0; i < chunk; ++i)
      p[i] = static_cast<std::byte>('a' + (at + i) % 26);
    auto [wn, back] = co_await v.write(*f, at, std::move(w));
    if (!wn || *wn != chunk)
      co_return false;
    at += chunk;
  }
  auto report = co_await fat::check(v, bitmap);
  if (!report || !report->clean()) {
    platform::print("fat: the check found damage\n");
    co_return false;
  }
  platform::print("fat: %u files, %u directories, %u clusters used; clean\n", report->files,
                  report->directories, report->used_clusters);
  co_return static_cast<bool>(co_await v.unmount());
}

// The test disk and its two partitions, found by prepare().
struct layout_found {
  blk_type* test = nullptr;
  std::uint64_t first[2]{}, count[2]{};
};

// The ESP read, the test disk's partition table read.
task<void> prepare(std::span<std::byte> cache, layout_found& out, bool& ok) {
  ok = false;
  // The ESP is the smaller disk (8 MiB); the test disk is 64 MiB.
  blk_type* esp = nullptr;
  blk_type* test = nullptr;
  for (unsigned i = 0; i < disk_count; ++i) {
    blk_type& d = disks[i].dev;
    platform::print("virtio-blk %u: %llu blocks of %u bytes, %s cache\n", i,
                    static_cast<unsigned long long>(d.geometry().block_count),
                    d.geometry().block_size, d.geometry().volatile_cache ? "volatile" : "no");
    (d.geometry().block_count * d.geometry().block_size < (32u << 20) ? esp : test) = &d;
  }
  if (esp == nullptr || test == nullptr) {
    platform::print("need the ESP and the test disk\n");
    co_return;
  }
  if (!co_await read_esp(*esp, cache))
    co_return;
  lease scratch = pool->try_acquire();
  auto table = co_await partition::read_table(*test, scratch);
  if (!table || table->count != 2) {
    platform::print("partition: no table of two partitions\n");
    co_return;
  }
  const auto& p1 = table->parts[0];
  const auto& p2 = table->parts[1];
  platform::print(
      "partition: GPT, primary %s, backup %s; 1 at %llu (%llu blocks), 2 at %llu "
      "(%llu blocks)\n",
      partition::describe(table->primary), partition::describe(table->backup),
      static_cast<unsigned long long>(p1.first), static_cast<unsigned long long>(p1.count),
      static_cast<unsigned long long>(p2.first), static_cast<unsigned long long>(p2.count));
  if (table->primary != partition::copy_state::sound ||
      table->backup != partition::copy_state::sound)
    co_return;
  out = {test, {p1.first, p2.first}, {p1.count, p2.count}};
  ok = true;
}

task<void> write_fat(part_type& part, std::span<std::byte> cache, std::span<std::uint64_t> bitmap,
                     bool& ok) {
  ok = co_await use_fat(part, cache, bitmap);
}

// Whether `dev` (`name`, for the log) carries the mark, which every stage that writes needs. A
// read that fails is no mark (the legacy devices return their failures).
template <class D>
task<void> look_for_mark(D& dev, const char* name, bool& marked) {
  marked = co_await block::testing::has_overwrite_mark(dev, pool->try_acquire());
  if (!marked)
    platform::print("%s does not carry the mark: the disk was only read. To have it OVERWRITTEN, "
                    "put '%s' and zeros at its start (vtr/block/testing/overwrite_mark.hpp)\n",
                    name, block::testing::overwrite_mark.data());
}

struct done_hook : detached_hook {
  bool* done;
};

// Runs one stage to its end.
bool stage(task<void> t) noexcept {
  bool done = false;
  done_hook hook;
  hook.done = &done;
  hook.on_done = [](detached_hook* h) noexcept { *static_cast<done_hook*>(h)->done = true; };
  if (!start_detached(std::move(t), &hook)) {
    platform::print("no memory to start a stage\n");
    return false;
  }
  drive(done);
  return done;
}

// A file of 64 KiB written and read back through FAT, timed beside one request of that size
// to the device.
alignas(4096) std::byte big[65536];
constexpr std::byte big_byte(std::size_t i) { return static_cast<std::byte>(i * 7 + (i >> 9)); }
bool big_holds() {
  for (std::size_t i = 0; i < sizeof big; ++i)
    if (big[i] != big_byte(i))
      return false;
  return true;
}
task<bool> time_file(nvme_type& dev, nvme_volume& v) {
  const platform::clock clock{};
  auto f = co_await v.open("/64KIB.BIN", {.create = true, .truncate = true});
  if (!f)
    co_return false;
  for (std::size_t i = 0; i < sizeof big; ++i)
    big[i] = big_byte(i);
  lease w = lease::borrow(big);
  w.commit(sizeof big);
  const auto start = clock.now();
  const auto written = co_await v.write(*f, 0, std::move(w));
  const auto after_write = clock.now();
  if (!written.first || *written.first != sizeof big || !co_await v.sync())
    co_return false;
  std::memset(big, 0, sizeof big);
  const auto before_read = clock.now();
  const auto got = co_await v.read(*f, 0, lease::borrow(big));
  const auto after_read = clock.now();
  if (!got.first || *got.first != sizeof big || !big_holds())
    co_return false;
  const auto one =
      co_await dev.read_blocks(0, sizeof big / dev.geometry().block_size, lease::borrow(big));
  const auto end = clock.now();
  if (!one.status)
    co_return false;
  platform::print("nvme: 64 KiB of a file written in %lld us and read in %lld us; one request of "
                  "that size takes %lld us\n",
                  static_cast<long long>((after_write - start).ns / 1000),
                  static_cast<long long>((after_read - before_read).ns / 1000),
                  static_cast<long long>((end - after_read).ns / 1000));
  co_return true;
}

// The NVMe namespace: formatted FAT whole, a file written, the volume checked.
constexpr std::uint32_t nvme_file_bytes = 12345;
task<void> use_nvme(nvme_type& dev, std::span<std::byte> cache, std::span<std::uint64_t> bitmap,
                    bool& ok) {
  ok = false;
  {
    lease scratch = pool->try_acquire();
    auto l = co_await fat::format(dev, std::span<std::byte>(scratch.storage(), scratch.capacity()),
                                  {.label = "VTR NVME"});
    if (!l) {
      platform::print("nvme: format failed (%d)\n", static_cast<int>(l.error()));
      co_return;
    }
  }
  nvme_volume v;
  if (auto m = co_await v.mount(dev, cache); !m) {
    platform::print("nvme: mount failed (%d)\n", static_cast<int>(m.error()));
    co_return;
  }
  auto f = co_await v.open("/NVME.TXT", {.create = true, .truncate = true});
  if (!f)
    co_return;
  lease w = pool->try_acquire();
  std::byte* p = w.append(nvme_file_bytes).data();
  for (std::uint32_t i = 0; i < nvme_file_bytes; ++i)
    p[i] = static_cast<std::byte>('0' + i % 10);
  auto [wn, back] = co_await v.write(*f, 0, std::move(w));
  if (!wn || *wn != nvme_file_bytes)
    co_return;
  if (!co_await time_file(dev, v)) {
    platform::print("nvme: a 64 KiB file did not read back\n");
    co_return;
  }
  auto report = co_await fat::check(v, bitmap);
  if (!report || !report->clean()) {
    platform::print("nvme: the check found damage\n");
    co_return;
  }
  platform::print("nvme: FAT%s formatted, NVME.TXT written (%u bytes); clean\n",
                  v.geometry().type == fat::fat_type::fat12   ? "12"
                  : v.geometry().type == fat::fat_type::fat16 ? "16"
                                                              : "32",
                  nvme_file_bytes);
  ok = static_cast<bool>(co_await v.unmount());
}

struct found {
  pci::address addr[max_disks];
  unsigned count = 0;
  pci::address nvme_addr{};
  bool nvme = false;
};

} // namespace

int vtr::platform::app_main() noexcept {
  platform::config_access cfg = platform::pci_config();
  found f;
  pci::enumerate(cfg, [&](pci::device<platform::config_access>& d) {
    if (f.count < max_disks && d.vendor() == virtio::pci_vendor &&
        (d.device_id() == virtio::pci_device_blk_modern ||
         d.device_id() == virtio::pci_device_blk_transitional))
      f.addr[f.count++] = d.addr();
    if (!f.nvme && nvme_regs::is_nvme(d)) {
      f.nvme_addr = d.addr();
      f.nvme = true;
    }
  });
  for (unsigned i = 0; i < f.count; ++i) {
    pci::device<platform::config_access> pdev(cfg, f.addr[i]);
    disk& d = disks[disk_count];
    if (!d.transport.probe(pdev, platform::pci_bridge(), platform::mmio{})) {
      platform::print("virtio-blk: no modern interface\n");
      return 1;
    }
    auto mem = alloc::pages_provider::allocate(blk_type::memory_needed(queue_size), 4096);
    if (!mem)
      return 1;
    if (auto r = d.dev.init(d.transport, dma, *mem, {.queue_size = queue_size}); !r) {
      platform::print("virtio-blk: init failed (%d)\n", static_cast<int>(r.error()));
      return 1;
    }
    ++disk_count;
  }
  if (f.nvme) {
    pci::device<platform::config_access> pdev(cfg, f.nvme_addr);
    if (!nvme_disk0.regs.probe(pdev, platform::pci_bridge(), platform::mmio{})) {
      platform::print("nvme: BAR0 not usable\n");
      return 1;
    }
    auto mem = alloc::pages_provider::allocate(nvme_type::memory_needed, 4096);
    if (!mem)
      return 1;
    if (auto r = nvme_disk0.dev.init(nvme_disk0.regs, dma, *mem); !r) {
      platform::print("nvme: init failed (%d)\n", static_cast<int>(r.error()));
      return 1;
    }
    const auto g = nvme_disk0.dev.geometry();
    platform::print("nvme: namespace %u, %llu blocks of %u bytes, %u per transfer, depth %u, "
                    "%s cache\n",
                    nvme_disk0.dev.nsid(), static_cast<unsigned long long>(g.block_count),
                    g.block_size, g.max_transfer_blocks, g.queue_depth,
                    g.volatile_cache ? "volatile" : "no");
    have_nvme = true;
  }
  // Pages, not a whole chunk of platform::memory() each (decision 0113).
  auto pool_mem =
      alloc::pages_provider::allocate(buffer_pool::memory_required(buf_size, buf_count), 4096);
  auto cache_mem = alloc::pages_provider::allocate(16 * 4096, 4096);
  auto bitmap_mem = alloc::pages_provider::allocate((std::size_t{1} << 20) / 8 + 64, 64);
  if (!pool_mem || !cache_mem || !bitmap_mem)
    return 1;
  buffer_pool buffers(*pool_mem, buf_size, buf_count);
  pool = &buffers;
  std::span<std::uint64_t> bitmap(reinterpret_cast<std::uint64_t*>(bitmap_mem->data()),
                                  bitmap_mem->size() / 8);
  // Each stage is driven to its end before the next starts: the contract's fixture drives
  // the devices itself, so it runs here, not inside a coroutine the drive loop resumes.
  bool ok = false;
  layout_found found_layout;
  bool marked = false;
  const bool prepared = stage(prepare(*cache_mem, found_layout, ok)) && ok;
  if (prepared) {
    part_type second(*found_layout.test, found_layout.first[1], found_layout.count[1]);
    ok = stage(look_for_mark(second, "the test disk's partition 2", marked));
  }
  if (prepared && ok && marked) {
    contract_part scratch_part(found_layout.test->converted(), found_layout.first[1],
                               found_layout.count[1]);
    contract_fixture<contract_part> fixture{scratch_part};
    const auto r = io::testing::run_block_contract(fixture);
    if (r.ok()) {
      platform::print("contract: every block case passed on partition 2\n");
      part_type fat_part(*found_layout.test, found_layout.first[0], found_layout.count[0]);
      ok = stage(write_fat(fat_part, *cache_mem, bitmap, ok)) && ok;
    } else {
      platform::print("contract: case %s failed at line %d: %s\n", r.suite_case, r.line, r.expr);
      ok = false;
    }
  } else {
    ok = prepared && ok;
  }
  marked = false;
  if (ok && have_nvme)
    ok = stage(look_for_mark(nvme_disk0.dev, "the NVMe namespace", marked));
  if (ok && marked) {
    contract_fixture<nvme_driver> fixture{nvme_disk0.dev.converted()};
    const auto r = io::testing::run_block_contract(fixture);
    if (r.ok()) {
      platform::print("nvme: every block case passed on the namespace\n");
      ok = stage(use_nvme(nvme_disk0.dev, *cache_mem, bitmap, ok)) && ok;
    } else {
      platform::print("nvme: contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                      r.expr);
      ok = false;
    }
    const auto& s = nvme_disk0.dev.stats();
    platform::print(
        "nvme: %llu reads, %llu writes (%llu FUA), %llu flushes; %llu bad completions\n",
        static_cast<unsigned long long>(s.reads), static_cast<unsigned long long>(s.writes),
        static_cast<unsigned long long>(s.fua_writes), static_cast<unsigned long long>(s.flushes),
        static_cast<unsigned long long>(s.bad_cid + s.bad_sq_id + s.bad_sq_head));
  }
  if (have_nvme)
    nvme_disk0.dev.shutdown();
  for (unsigned i = 0; i < disk_count; ++i)
    disks[i].dev.shutdown();
  platform::print("storage demo: %s\n", ok ? "ok" : "FAILED");
  return ok ? 0 : 1;
}
