// The BCM2837's buses of phase 13f on QEMU raspi3b, every address, clock and mask from the
// device tree:
// - BSC1 (the Pi's header I2C) routed to GPIO 2 and 3, with QEMU's at24c-eeprom at 0x50 on
//   its bus: an absent address is nack_address, the EEPROM answers a probe, takes a page
//   (its address byte, then the data) and reads it back through write_read. QEMU's
//   controller finishes a transfer the moment DLEN reaches 0, so the write's repeated
//   START becomes STOP and START (allowed here, and counted: missed_restarts);
// - the legacy DMA engine: a channel the tree's brcm,dma-channel-mask allows copies
//   memory to memory through the non-coherent domain of the tree's dma-ranges (the
//   VideoCore bus view at 0xc0000000), in one control block and in a chain of three.
#include <cstdint>
#include <vtr/bcm2835/bsc.hpp>
#include <vtr/bcm2835/dma.hpp>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using namespace vtr;
using namespace vtr::platform;

namespace {
using ull = unsigned long long;
using bus = regs::mmio_bus<>;
using bsc_t = bcm2835::bsc<bus, platform::clock>;
using dma_t = machine::linear_dma_domain<aarch64::noncoherent_memory>;
using chan_t = bcm2835::dma_channel<bus, dma_t, platform::clock>;

// 64-byte aligned slots: the non-coherent domain's maintenance shares no line with other
// data. From the system pages on first use (decision 0113 item 7).
paged_buffer_pool<> pool{4096};
bcm2835::dma_cb blocks[4];
bool ok = true;

void check(bool c, const char* what) {
  if (!c) {
    print("bus demo: FAILED: %s\n", what);
    ok = false;
  }
}

std::optional<devicetree::node> node_of(const char* compatible) {
  std::optional<devicetree::node> found;
  tree().each_compatible(compatible, [&](const devicetree::node& n) {
    found = n;
    return false;
  });
  return found;
}

std::optional<bus> map_node(const devicetree::node& n, std::uint64_t size) {
  const auto r = tree().cpu_reg(n, 0);
  if (!r || !map_mmio(phys_addr{r->address}, size))
    return std::nullopt;
  return bus(r->address);
}

struct done_hook : detached_hook {
  bool done = false;
  done_hook() noexcept {
    on_done = [](detached_hook* h) noexcept { static_cast<done_hook*>(h)->done = true; };
  }
};

// Runs a task against a polled driver until it ends; the driver's own bound ends every
// transfer, so this ends too (the step limit is a backstop).
template <class Driver>
bool run(Driver& d, task<void> t) {
  done_hook hook;
  start_detached(std::move(t), &hook);
  for (std::uint64_t i = 0; i < 100'000'000 && !hook.done; ++i)
    (void)d.poll();
  return hook.done;
}

lease bytes(std::initializer_list<std::uint8_t> v) {
  lease l = pool.try_acquire();
  auto s = l.append(static_cast<std::uint32_t>(v.size()));
  std::size_t i = 0;
  for (std::uint8_t b : v)
    s[i++] = static_cast<std::byte>(b);
  return l;
}

// --- BSC1 and the EEPROM ---------------------------------------------------------------
// A real EEPROM answers nothing while it stores a page, for 5 ms or less; QEMU's needs no time.
void write_cycle() {
  platform::clock clock;
  for (const time::instant end = clock.now() + time::milliseconds(10); clock.now() < end;)
    ;
}

task<void> eeprom(bsc_t& ctl) {
  auto absent = ctl.attach({i2c::address::seven(0x60), 100'000});
  auto rom = ctl.attach({i2c::address::seven(0x50), 100'000});
  check(absent.has_value() && rom.has_value(), "attach");
  if (!absent || !rom)
    co_return;
  auto p = co_await absent->transfer(pool.try_acquire(), i2c::message::probe());
  check(!p.status && p.status.error() == i2c::error::nack_address, "absent: nack_address");
  print("i2c: 0x60 absent: nack_address\n");
  p = co_await rom->transfer(pool.try_acquire(), i2c::message::probe());
  check(p.status.has_value(), "the EEPROM answers a probe");
  // Bytes 0x10..0x17 of the EEPROM: its address byte, then eight bytes.
  auto w = co_await rom->transfer(bytes({0x10, 0xde, 0xad, 0xbe, 0xef, 1, 2, 3, 4}),
                                  i2c::message::write(9));
  check(w.status.has_value() && w.transferred == 9, "page write");
  write_cycle();
  lease rl = bytes({0x10, 0, 0, 0, 0, 0, 0, 0, 0});
  auto r = co_await rom->transfer(std::move(rl), i2c::message::write_read(1, 8));
  check(r.status.has_value() && r.transferred == 9, "write_read");
  bool same = r.status.has_value();
  const std::uint8_t want[] = {0xde, 0xad, 0xbe, 0xef, 1, 2, 3, 4};
  for (std::size_t i = 0; same && i < 8; ++i)
    same = r.buffer.bytes()[1 + i] == static_cast<std::byte>(want[i]);
  check(same, "read back what was written");
  if (same)
    print("i2c: at24c at 0x50: 8 bytes written at 0x10 and read back\n");
  print("i2c: %llu repeated STARTs became STOP and START\n",
        static_cast<ull>(ctl.missed_restarts()));
}

void i2c_check() {
  const auto g = node_of("brcm,bcm2835-gpio");
  const auto n = node_of("brcm,bcm2835-i2c");
  const auto gb = g ? map_node(*g, 0x1000) : std::nullopt;
  const auto b = n ? map_node(*n, 0x1000) : std::nullopt;
  const auto core = n ? tree().clock_rate(*n, 0) : std::nullopt;
  if (!gb || !b || !core) {
    check(false, "BSC1, its clock and the GPIO block in the tree");
    return;
  }
  bcm2835::gpio_bank<bus> bank(*gb);
  check(bcm2835::route(bank, bcm2835::pin_groups::bsc1).has_value(), "GPIO 2 and 3 to ALT0");
  const auto f2 = bank.function(2), f3 = bank.function(3);
  check(f2 && f3 && *f2 == bcm2835::gpio_function::alt0 && *f3 == bcm2835::gpio_function::alt0,
        "SDA1 and SCL1 read back as ALT0");
  platform::clock clock;
  // The flag is for QEMU, whose controller always sends STOP and START where a repeated
  // START is asked for. Take it out for a real board, unless every chip on the bus allows
  // that (this EEPROM does): others may then answer with the wrong register.
  bsc_t ctl(*b, clock,
            {.core_hz = static_cast<std::uint32_t>(*core), .restart_may_become_stop_start = true});
  print("i2c: BSC1, core clock %llu Hz\n", static_cast<ull>(*core));
  check(run(ctl, eeprom(ctl)), "the EEPROM task ends");
}

// --- DMA -------------------------------------------------------------------------------
task<void> copies(chan_t& ch, std::uint32_t big) {
  lease src = pool.try_acquire(), dst = pool.try_acquire();
  auto s = src.append(256);
  for (std::uint32_t i = 0; i < 256; ++i)
    s[i] = static_cast<std::byte>(i * 7 + 3);
  (void)dst.append(256);
  auto c = co_await ch.copy(std::move(src), std::move(dst));
  bool same = c.status.has_value() && c.transferred == 256;
  for (std::uint32_t i = 0; same && i < 256; ++i)
    same = c.destination.bytes()[i] == static_cast<std::byte>(i * 7 + 3);
  check(same, "a 256-byte copy");
  if (same)
    print("dma: 256 bytes copied in one control block\n");
  // A chain: the transfer split into control blocks of `big` bytes.
  lease a = pool.try_acquire(), z = pool.try_acquire();
  const std::uint32_t n = 3 * big;
  auto as = a.append(n);
  for (std::uint32_t i = 0; i < n; ++i)
    as[i] = static_cast<std::byte>(i ^ 0x5a);
  (void)z.append(n);
  auto d = co_await ch.copy(std::move(a), std::move(z));
  same = d.status.has_value() && d.transferred == n;
  for (std::uint32_t i = 0; same && i < n; ++i)
    same = d.destination.bytes()[i] == static_cast<std::byte>(i ^ 0x5a);
  check(same, "a chained copy");
  if (same)
    print("dma: %u bytes copied in a chain of 3 control blocks\n", n);
}

void dma_check() {
  const auto n = node_of("brcm,bcm2835-dma");
  const auto b = n ? map_node(*n, 0x1000) : std::nullopt;
  const auto bus_zero = n ? tree().dma_address(*n, 0) : std::nullopt;
  const auto maskp = n ? n->find("brcm,dma-channel-mask") : std::nullopt;
  const auto mask = maskp ? maskp->cell(0) : std::nullopt;
  if (!b || !bus_zero || !mask) {
    check(false, "the DMA block, its dma-ranges and channel mask in the tree");
    return;
  }
  dma_t dom(dma_t::window{phys_addr{0}, dma_addr{*bus_zero}, std::uint64_t{1} << 30});
  platform::clock clock;
  chan_t refused(*b, dom, clock, blocks, {.channel = 1, .channel_mask = *mask});
  check(refused.init().error() == bcm2835::dma_error::in_use, "channel 1 is the firmware's");
  // A chain needs a full channel with a small per-block limit: QEMU has no lite channels
  // (its DEBUG reads 0), so the chain is forced by blocks of at most 1 KiB.
  chan_t ch(*b, dom, clock, blocks, {.channel = 4, .channel_mask = *mask, .max_block_bytes = 1024});
  const auto r = ch.init();
  check(r.has_value(), "channel 4 init");
  if (!r)
    return;
  print("dma: channel 4 of mask 0x%x, bus address of RAM 0x%llx, %s\n", *mask,
        static_cast<ull>(*bus_zero), ch.lite() ? "lite" : "full");
  check(run(ch, copies(ch, 1024)), "the DMA task ends");
}
} // namespace

int vtr::platform::app_main() noexcept {
  i2c_check();
  dma_check();
  if (ok)
    print("bus demo ok\n");
  return ok ? 0 : 1;
}
