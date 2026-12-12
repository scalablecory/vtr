// The SD card on QEMU raspi3b (phase 13b, decision 0080): the Arasan SD host controller
// (hal/sdhci) at the tree's `brcm,bcm2835-sdhci` node, its base clock from the node's clock
// (the BCM2835's capabilities register does not give one), its interrupt bound through
// the BCM2835 controller, and the card driver (libraries/storage/sd) over it. The card
// pins (GPIO 48 to 53) are given to the Arasan block (ALT3), as the `mmc` overlay does on a
// Pi 3B; QEMU's model routes the card to the SDHCI unless they are set to ALT0 (SDHOST).
//
// The demo identifies the card, reads blocks across it one, eight and 128 at a time,
// checks each against the pattern qemu_run.py's --sd-pattern wrote (block i starts with i,
// then ((i * 131) ^ (j * 7) ^ (j >> 8)) & 0xff), writes two blocks and reads them back, and
// prints "sd demo ok". Without a card it reports that and exits with status 2.
#include <cstring>
#include <optional>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/sdhci/sdhci.hpp>

namespace {
using namespace vtr;
using bus = regs::mmio_bus<>;
using host_t = sdhci::host<bus>;
using card_t = sd::card<host_t, exec::executor>;

constexpr unsigned sd_line = 4;
// 64 KiB leases: up to 128 blocks per request (the card driver's limit).
alignas(64) fixed_buffer_pool<65536, 2> pool;
host_t hc;
bool all_ok = false;
int exit_status = 1;

task<void> service(exec::interrupt_source& irq, io::cancel_token stop) {
  for (;;) {
    auto r = co_await irq.wait(sd_line, stop);
    hc.poll();
    platform::rearm_irq(sd_line);
    if (!r)
      co_return;
  }
}

bool is_pattern(std::span<const std::byte> b, std::uint32_t lba) {
  std::uint32_t head = 0;
  std::memcpy(&head, b.data(), 4);
  if (head != lba)
    return false;
  for (std::uint32_t j = 4; j < 512; ++j)
    if (b[j] != static_cast<std::byte>(((lba * 131) ^ (j * 7) ^ (j >> 8)) & 0xff))
      return false;
  return true;
}

// Reads [first, first + count) in requests of `per` blocks and checks every block.
task<bool> read_check(card_t& c, std::uint64_t first, std::uint32_t count, std::uint32_t per) {
  for (std::uint32_t done = 0; done < count; done += per) {
    auto r = co_await c.read_blocks(first + done, per, pool.try_acquire());
    if (!r.status) {
      platform::print("sd: read of %u blocks at %llu failed (%d)\n", per,
                      static_cast<unsigned long long>(first + done),
                      static_cast<int>(r.status.error()));
      co_return false;
    }
    for (std::uint32_t i = 0; i < per; ++i)
      if (!is_pattern(r.buffer.bytes().subspan(std::size_t{i} * 512, 512),
                      static_cast<std::uint32_t>(first + done + i))) {
        platform::print("sd: block %llu does not hold its pattern\n",
                        static_cast<unsigned long long>(first + done + i));
        co_return false;
      }
  }
  co_return true;
}

task<void> app(exec::executor& ex, exec::interrupt_source& irq) {
  io::cancel_source stop;
  exec::task_scope s(ex);
  s.spawn(service(irq, stop.token()));
  card_t card(hc, ex);
  const auto start = ex.now();
  if (auto r = co_await card.init({}); !r) {
    platform::print("sd: no card (%d)\n", static_cast<int>(r.error()));
    exit_status = 2;
  } else {
    const auto& i = card.info();
    const auto id = sd::parse_cid(i.cid);
    char name[9] = {}; // the OEM's two characters, a space, the product's five
    name[0] = id.oem[0];
    name[1] = id.oem[1];
    name[2] = ' ';
    std::memcpy(name + 3, id.product, 5);
    for (char& ch : name)
      if (ch != 0 && (ch < 0x20 || ch > 0x7e))
        ch = '?';
    platform::print("sd: %s card %s, %llu blocks, RCA %x, %u-bit bus at %u Hz, "
                    "identified in %u ms\n",
                    i.high_capacity ? "SDHC/SDXC" : (i.version2 ? "SDSC v2" : "SDSC v1"), name,
                    static_cast<unsigned long long>(i.blocks), static_cast<unsigned>(i.rca),
                    static_cast<unsigned>(i.bus_width), static_cast<unsigned>(i.clock_hz),
                    static_cast<unsigned>((ex.now() - start).ns / 1'000'000));
    const std::uint64_t last = i.blocks - 1;
    bool ok = co_await read_check(card, 0, 16, 1);
    ok = ok && co_await read_check(card, 64, 64, 8);
    ok = ok && co_await read_check(card, 1024, 256, 128);
    ok = ok && co_await read_check(card, last, 1, 1);
    if (ok)
      platform::print("sd: blocks read and checked: 337 (single, 8 and 128 per request)\n");
    // A write and its read-back: two blocks near the end, written with block 10's
    // pattern renumbered as theirs.
    if (ok) {
      lease w = pool.try_acquire();
      for (std::uint32_t b = 0; b < 2; ++b) {
        std::byte* p = w.append(512).data();
        const auto lba = static_cast<std::uint32_t>(last - 2 + b);
        std::memcpy(p, &lba, 4);
        for (std::uint32_t j = 4; j < 512; ++j)
          p[j] = static_cast<std::byte>(((lba * 131) ^ (j * 7) ^ (j >> 8)) & 0xff);
      }
      const auto wr = co_await card.write_blocks(last - 2, std::move(w));
      ok = wr.status.has_value() && co_await read_check(card, last - 2, 2, 2);
      platform::print("sd: write and read-back of 2 blocks %s\n", ok ? "ok" : "FAILED");
    }
    const auto& cs = card.stats();
    const auto& hs = hc.stats();
    platform::print("sd: %llu reads, %llu writes, %llu blocks; %llu commands, %llu data blocks "
                    "through the port, %llu errors\n",
                    static_cast<unsigned long long>(cs.reads),
                    static_cast<unsigned long long>(cs.writes),
                    static_cast<unsigned long long>(cs.blocks_read + cs.blocks_written),
                    static_cast<unsigned long long>(hs.commands),
                    static_cast<unsigned long long>(hs.data_blocks),
                    static_cast<unsigned long long>(hs.command_errors + hs.data_errors +
                                                    hs.command_timeouts + hs.data_timeouts));
    all_ok = ok;
    exit_status = ok ? 0 : 1;
  }
  stop.request_cancel();
  co_await s.join();
}

std::optional<devicetree::node> node_of(const char* compatible) {
  std::optional<devicetree::node> found;
  platform::tree().each_compatible(compatible, [&](const devicetree::node& n) {
    found = n;
    return false;
  });
  return found;
}

// GPIO 48 to 53 to ALT3 (the Arasan block's SD1 signals): GPFSEL4 holds pins 40 to 49,
// GPFSEL5 pins 50 to 59, three bits each (BCM2835 ARM Peripherals 6.1).
bool route_card_pins() {
  const auto& t = platform::tree();
  const auto g = node_of("brcm,bcm2835-gpio");
  const auto reg = g ? t.cpu_reg(*g, 0) : std::nullopt;
  if (!reg || !platform::map_mmio(phys_addr{reg->address}, 0x1000))
    return false;
  bus gpio(reg->address);
  constexpr std::uint32_t alt3 = 7, gpfsel4 = 0x10, gpfsel5 = 0x14;
  std::uint32_t f4 = gpio.read<std::uint32_t>(gpfsel4);
  for (unsigned pin : {48u, 49u})
    f4 = (f4 & ~(7u << (3 * (pin - 40)))) | (alt3 << (3 * (pin - 40)));
  gpio.write<std::uint32_t>(gpfsel4, f4);
  std::uint32_t f5 = gpio.read<std::uint32_t>(gpfsel5);
  for (unsigned pin : {50u, 51u, 52u, 53u})
    f5 = (f5 & ~(7u << (3 * (pin - 50)))) | (alt3 << (3 * (pin - 50)));
  gpio.write<std::uint32_t>(gpfsel5, f5);
  return true;
}
} // namespace

int vtr::platform::app_main() noexcept {
  const auto& t = platform::tree();
  const auto n = node_of("brcm,bcm2835-sdhci");
  const auto reg = n ? t.cpu_reg(*n, 0) : std::nullopt;
  const auto spec = n ? t.interrupt(*n, 0) : std::nullopt;
  const auto rate = n ? t.clock_rate(*n, 0) : std::nullopt;
  if (!reg || !spec || !rate || !platform::map_mmio(phys_addr{reg->address}, 0x1000)) {
    platform::print("sd: no SD host controller in the tree\n");
    return 1;
  }
  if (!route_card_pins()) {
    platform::print("sd: no GPIO controller in the tree\n");
    return 1;
  }
  sdhci::options o;
  o.base_clock_hz = static_cast<std::uint32_t>(*rate);
  o.card_detect_broken = true; // the BCM2835's slot has no card detect to the controller
  if (auto r = hc.init(bus(reg->address), o); !r) {
    platform::print("sd: SDHCI init failed (%d)\n", static_cast<int>(r.error()));
    return 1;
  }
  platform::print("sd: SDHCI spec version %u at 0x%llx, base clock %u Hz\n", hc.spec_version() + 1,
                  static_cast<unsigned long long>(reg->address), hc.base_clock());
  platform::clock clock;
  exec::fixed_executor<16> ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  if (!platform::bind_irq(*spec, sd_line)) {
    platform::print("sd: interrupt <%u %u> cannot be bound\n", spec->cells[0], spec->cells[1]);
    return 1;
  }
  platform::idle_source idle;
  exec::run(ex, app(ex, irq), idle, irq, hc);
  hc.shutdown();
  if (!all_ok)
    return exit_status;
  platform::print("sd demo ok\n");
  return 0;
}
