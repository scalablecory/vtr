// All RAM goes through the processor's caches, on every core, and no device does. VTR_DEMO_HYPERV:
// the image links hal/hyperv's timer, without which it does not start there.
// Firmware may put RAM up to just below 4 GiB, into the GiB where a PC has its devices: Hyper-V
// does, and QEMU's `pc` machine with enough memory. What fails the demo is a page of RAM that the
// page tables call uncached, or a core with other tables or settings; the times are printed for
// who reads them: a load that waits for the one before it, in 32 KiB, takes some 1 to 2 ns from a
// cache and 50 to 100 ns from memory that is not cached.
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/platform/platform.hpp>
#include <vtr/uefi/memory_map.hpp>
#ifdef VTR_DEMO_HYPERV
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/timer.hpp>
#endif

using namespace vtr;

namespace {

#ifdef VTR_DEMO_HYPERV
hyperv::page reference_page, message_page, event_page;
#endif

using platform::print;
using platform::detail::page_uncached;
namespace cpu = platform::cpu;

constexpr std::size_t line = 64, small_walk = 32u << 10, most_windows = 64;
constexpr std::uint64_t window_bytes = 256ull << 20;
constexpr std::size_t most_chunks = 256; // of the longest walk
constexpr std::uint32_t ia32_pat = 0x277;

// Lines spread over chunks that need not lie beside each other.
struct lines {
  std::byte* const* chunks;
  std::size_t chunk_bytes, count; // a power of two of lines
  std::uint64_t* operator[](std::size_t i) const noexcept {
    const std::size_t at = i * line;
    return reinterpret_cast<std::uint64_t*>(chunks[at / chunk_bytes] + at % chunk_bytes);
  }
};

// Each line names the next, in an order that a prefetcher does not guess and that takes every line
// once; the second time around is measured. In hundredths of a nanosecond for a load.
std::uint64_t load_time(const lines& in) noexcept {
  for (std::size_t i = 0, next = 0; i < in.count; ++i) {
    const std::size_t here = next;
    next = (here * 1'664'525 + 1'013'904'223) % in.count;
    *in[here] = reinterpret_cast<std::uint64_t>(in[next]);
  }
  const auto around = [&](const std::uint64_t* at) {
    for (std::size_t i = 0; i < in.count; ++i)
      at = reinterpret_cast<const std::uint64_t*>(*static_cast<const volatile std::uint64_t*>(at));
    return at;
  };
  const std::uint64_t* const warm = around(in[0]);
  const std::uint64_t from = cpu::rdtsc();
  const std::uint64_t* const last = around(warm);
  const std::uint64_t ticks = cpu::rdtsc() - from;
  asm volatile("" ::"r"(last));
  return x86_64::tsc_to_ns(ticks) * 100 / in.count;
}

unsigned long long number(std::uint64_t value) noexcept { return value; }
std::uint64_t address_of(const void* at) noexcept { return reinterpret_cast<std::uint64_t>(at); }

void print_memory_types() noexcept {
  constexpr std::uint32_t mtrr_cap = 0xfe, mtrr_default = 0x2ff, mtrr_first = 0x200;
  print("cached ram demo: PAT %016llx\n", number(cpu::rdmsr(ia32_pat)));
  if (!(cpu::cpuid(1).edx & (1u << 12))) {
    print("cached ram demo: no MTRRs\n");
    return;
  }
  const auto variable = static_cast<std::uint32_t>(cpu::rdmsr(mtrr_cap) & 0xff);
  print("cached ram demo: MTRR default type %llx, %u variable\n", number(cpu::rdmsr(mtrr_default)),
        variable);
  for (std::uint32_t i = 0; i < variable; ++i)
    print("cached ram demo: MTRR %u base %llx mask %llx\n", i,
          number(cpu::rdmsr(mtrr_first + 2 * i)), number(cpu::rdmsr(mtrr_first + 2 * i + 1)));
}

// What decides on a core whether its loads go through the caches, besides the MTRRs.
struct memory_settings {
  std::uint64_t tables = 0, pat = 0, caches_off = 0;
  bool operator==(const memory_settings&) const = default;
};
memory_settings settings_here() noexcept {
  std::uint64_t cr0 = 0, cr3 = 0;
  asm volatile("mov %%cr0, %0" : "=r"(cr0));
  asm volatile("mov %%cr3, %0" : "=r"(cr3));
  constexpr std::uint64_t cache_disable = 1ull << 30, not_write_through = 1ull << 29;
  return {cr3, cpu::rdmsr(ia32_pat), cr0 & (cache_disable | not_write_through)};
}

struct core_result {
  memory_settings settings;
  std::uint64_t time = 0;
  bool own_stack_uncached = false;
};
core_result results[platform::max_cores];
std::byte* for_core[platform::max_cores]; // a chunk for each, set before `go`
std::atomic<bool> go{false};
std::atomic<unsigned> done{0};

void core_work(unsigned core) noexcept {
  while (!go.load(std::memory_order_acquire))
    cpu::pause();
  const int on_stack = 0;
  results[core] = {settings_here(), load_time({&for_core[core], small_walk, small_walk / line}),
                   page_uncached(address_of(&on_stack))};
  done.fetch_add(1, std::memory_order_acq_rel);
}

bool every_core_caches(unsigned running, std::span<std::byte* const> chunks) noexcept {
  for (unsigned core = 0; core < running; ++core)
    for_core[core] = chunks[core % chunks.size()] + core * small_walk;
  go.store(true, std::memory_order_release);
  core_work(0);
  const auto deadline = platform::clock{}.now() + time::seconds(10);
  while (done.load(std::memory_order_acquire) < running && platform::clock{}.now() < deadline)
    cpu::pause();
  if (done.load(std::memory_order_acquire) != running) {
    print("cached ram demo: a core did not answer\n");
    return false;
  }
  bool good = true;
  for (unsigned core = 0; core < running; ++core) {
    const auto& of = results[core];
    const bool same = of.settings == results[0].settings && of.settings.caches_off == 0;
    print("cached ram demo: core %u at %llx: %llu.%02llu ns a load, settings %s\n", core,
          number(address_of(for_core[core])), number(of.time / 100), number(of.time % 100),
          same ? "good" : "WRONG");
    good = good && same && !of.own_stack_uncached;
  }
  return good;
}

// Each page of the firmware's map, not only of what the platform gives out: RAM is cached, and in
// the GiB of the devices nothing else is. The pages are counted, not the ranges that the platform
// made of them.
bool every_page_right() noexcept {
  constexpr std::uint64_t from = 3ull << 30, to = 4ull << 30;
  std::uint64_t ram = 0, slow = 0, ram_there = 0, cached_there = 0;
  unsigned descriptors = 0;
  platform::info().memory_map->each([&](const uefi::memory_descriptor& d) {
    ++descriptors;
    const std::uint64_t end = d.physical_start + (d.pages << 12);
    if (!uefi::ram_type(d.type) || end > x86_64::max_mapped_ram)
      return;
    ram += d.pages;
    for (std::uint64_t at = d.physical_start; at < end; at += 4096) {
      slow += page_uncached(at);
      ram_there += at >= from && at < to;
    }
  });
  for (std::uint64_t at = from; at < to; at += 4096)
    cached_there += !page_uncached(at);
  print("cached ram demo: %u ranges, %llu pages of RAM, %llu of them uncached\n", descriptors,
        number(ram), number(slow));
  print("cached ram demo: from 3 to 4 GiB %llu pages of RAM, %llu pages cached\n",
        number(ram_there), number(cached_there));
  return ram != 0 && slow == 0 && ram_there == cached_there;
}

} // namespace

int vtr::platform::app_main() noexcept {
#ifdef VTR_DEMO_HYPERV
  const hyperv::features offered = hyperv::require_hyperv();
  const hyperv::reference_clock clock{offered, reference_page};
  hyperv::synic synic{offered, message_page, event_page};
  const hyperv::idle_source idle{offered, clock, synic};
#endif
  const bool pages_right = every_page_right(); // before the devices of a program are mapped
  print_memory_types();
  // Before all memory is taken: the cores' stacks need some.
  const unsigned running = platform::start_cores(platform::cores(), &core_work);
  auto& memory = platform::memory();
  const std::size_t chunk = memory.chunk_size();
  std::array<std::byte*, most_windows> in_window{};
  std::array<std::byte*, most_chunks> newest{};
  std::size_t chunks = 0, uncached = 0;
  std::uint64_t highest_low = 0; // the end of what lies below 4 GiB
  while (auto one = memory.allocate(chunk, chunk)) {
    std::byte* const at = one->data();
    const std::uint64_t address = address_of(at);
    newest[chunks++ % most_chunks] = at;
    if (address < 1ull << 32 && address + chunk > highest_low)
      highest_low = address + chunk;
    for (std::size_t in = 0; in < chunk; in += 4096)
      uncached += page_uncached(address + in);
    const std::uint64_t window = address / window_bytes;
    if (window < most_windows && in_window[window] == nullptr) {
      in_window[window] = at;
      print("cached ram demo: chunk %zu is the first at %llu MiB\n", chunks - 1,
            number(window * 256));
    }
  }
  if (chunks < most_chunks / 2) {
    print("cached ram demo FAILED: %zu chunks of memory\n", chunks);
    return 1;
  }
  std::byte* highest = nullptr; // the chunk just below the devices
  for (std::size_t window = 0; window < most_windows; ++window) {
    std::byte* const at = in_window[window];
    if (at == nullptr)
      continue;
    if (window < 16) // below 4 GiB
      highest = at;
    const std::uint64_t time = load_time({&at, chunk, small_walk / line});
    print("cached ram demo: at %llx: %s, %llu.%02llu ns a load in 32 KiB\n", number(address_of(at)),
          page_uncached(address_of(at)) ? "UNCACHED" : "cached", number(time / 100),
          number(time % 100));
  }
  for (const std::size_t kib : {32u, 256u, 8u << 10, 512u << 10}) {
    if ((kib << 10) > chunk * (chunks < most_chunks ? chunks : most_chunks))
      break;
    const std::uint64_t time = load_time({newest.data(), chunk, (kib << 10) / line});
    print("cached ram demo: the last chunks, %zu KiB: %llu.%02llu ns a load\n", kib,
          number(time / 100), number(time % 100));
  }
  const bool cores_good = every_core_caches(running, {&highest, 1});
  // The image's own variables and stack may lie up there too, and beside them the devices that
  // every PC has just below 4 GiB: the I/O APIC, and the local one.
  const bool own = page_uncached(address_of(results)) || page_uncached(address_of(&memory)) ||
                   page_uncached(address_of(&chunks));
  const bool devices = page_uncached(0xfec0'0000) && page_uncached(0xfee0'0000);
  print("cached ram demo: %zu chunks of %zu KiB, below 4 GiB up to %llx, %zu pages uncached\n",
        chunks, chunk >> 10, number(highest_low), uncached);
  print("cached ram demo: %u of %u cores, the image %s, the devices %s\n", running,
        platform::cores(), own ? "UNCACHED" : "cached", devices ? "uncached" : "CACHED");
  const bool good =
      pages_right && uncached == 0 && cores_good && !own && devices && running == platform::cores();
  print(good ? "cached ram demo ok\n" : "cached ram demo FAILED\n");
  return good ? 0 : 1;
}
