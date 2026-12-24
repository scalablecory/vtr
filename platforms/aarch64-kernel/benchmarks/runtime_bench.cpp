// Board-path costs timed in the image on QEMU raspi3b: a generic-timer clock read, a
// system-timer clock read (three device reads), a firmware property round trip through
// the mailbox (with the cache maintenance), and an RNG word. Under TCG the times compare
// the paths with each other, not with a Cortex-A53.
#include <cstdint>
#include <vtr/bcm2835/firmware.hpp>
#include <vtr/bcm2835/rng.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/platform/platform.hpp>

using namespace vtr;
using bus = regs::mmio_bus<>;

namespace {
alignas(64) std::uint32_t words[32];

template <class F>
std::uint64_t ns_per_call(F&& f, unsigned iters) {
  std::uint64_t best = ~0ull;
  for (int round = 0; round < 3; ++round) {
    const auto t0 = platform::clock{}.now();
    for (unsigned i = 0; i < iters; ++i)
      f();
    const auto t1 = platform::clock{}.now();
    const auto per = static_cast<std::uint64_t>((t1.ns - t0.ns) / iters);
    best = per < best ? per : best;
  }
  return best;
}
void report(const char* what, std::uint64_t ns) {
  platform::print("%-28s %8llu ns\n", what, static_cast<unsigned long long>(ns));
}
} // namespace

int vtr::platform::app_main() noexcept {
  const auto& b = info().board;
  volatile std::uint64_t sink = 0;
  report("generic timer clock read", ns_per_call([&] { sink = clock{}.now().ns; }, 10000));
  if (b.system_timer && map_mmio(phys_addr{b.system_timer}, 0x1000)) {
    bcm2835::system_clock<bus> sc{bus(b.system_timer)};
    report("system timer clock read", ns_per_call([&] { sink = sc.now().ns; }, 10000));
  }
  if (b.mailbox && map_mmio(phys_addr{b.mailbox}, 0x40)) {
    bcm2835::firmware<bus, aarch64::noncoherent_memory, platform::clock> fw(bus(b.mailbox), words,
                                                                            b.mailbox_dma_offset);
    bool ok = true;
    report("mailbox round trip", ns_per_call([&] { ok &= fw.board_revision().has_value(); }, 200));
    if (!ok)
      return 1;
  }
  if (b.rng && map_mmio(phys_addr{b.rng}, 0x10)) {
    bcm2835::rng<bus> r(bus(b.rng));
    r.init();
    std::uint32_t v = 0;
    report("rng word", ns_per_call([&] { sink = r.read(v) ? v : 0; }, 1000));
  }
  (void)sink;
  print("runtime bench ok\n");
  return 0;
}
