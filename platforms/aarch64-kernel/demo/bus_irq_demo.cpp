// The BCM2837's buses and DMA engine by interrupt on QEMU raspi3b: the BSC, SPI0 and a DMA
// channel with their `Interrupts` argument on, each bound to its line of the device tree
// through the BCM2835 controller. Every address, clock, line and mask is from the tree.
//
// A driver is polled once to start and then only when its line fires, never at next_due(). QEMU
// ends every one of these operations inside the register access that starts it, so the first
// poll() finds it done: that an operation can be waited for by its interrupt is shown on the
// register models, not here. What this shows is the line: it reaches the driver, and is low
// once the driver was polled. One that never fires leaves the demo waiting, and its test
// fails by its timeout.
// - BSC1 writes a page of QEMU's at24c-eeprom (0x50) and reads it back; its line fires.
// - SPI0 reads the JEDEC identity of a w25q80 flash on chip select 0, and more bytes than its
//   FIFO holds. It turns its interrupts on when it first has to wait, which is never here.
// - DMA channel 4 copies memory in a chain of three control blocks; its line fires.
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <vtr/bcm2835/bsc.hpp>
#include <vtr/bcm2835/dma.hpp>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/bcm2835/spi0.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using namespace vtr;
using namespace vtr::platform;

namespace {
using bus = regs::mmio_bus<>;
using bsc_t = bcm2835::bsc<bus, platform::clock, 8, 8, true>;
using spi_t = bcm2835::spi0<bus, platform::clock, 8, true>;
using domain_t = machine::linear_dma_domain<aarch64::noncoherent_memory>;
using channel_t = bcm2835::dma_channel<bus, domain_t, platform::clock, 4, true>;

constexpr unsigned bsc_line = 4, spi_line = 5, dma_line = 6, dma_number = 4;

// Slots that share no cache line, for the non-coherent domain (as bus_demo.cpp's).
paged_buffer_pool<> pool{4096};
bcm2835::dma_cb blocks[4];
bool ok = true;

void check(bool passed, const char* what) {
  if (!passed) {
    print("bus irq demo: FAILED: %s\n", what);
    ok = false;
  }
}

struct block { // a device tree node's registers and interrupt
  devicetree::node node;
  bus registers;
};
std::optional<block> find(const char* compatible) {
  std::optional<block> found;
  tree().each_compatible(compatible, [&](const devicetree::node& node) {
    const auto reg = tree().cpu_reg(node, 0);
    if (reg && map_mmio(phys_addr{reg->address}, 0x1000))
      found = block{node, bus(reg->address)};
    return false;
  });
  check(found.has_value(), compatible);
  return found;
}
// What every check runs on.
struct loop {
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  platform::interrupt_source irq{ex};
};
bool bind(loop& on, const devicetree::node& node, std::size_t index, unsigned line) {
  const auto spec = tree().interrupt(node, index);
  return spec && bind_irq(on.irq, *spec, line);
}

struct work_done : detached_hook {
  bool done = false;
  work_done() noexcept {
    on_done = [](detached_hook* h) noexcept { static_cast<work_done*>(h)->done = true; };
  }
};

// Polls `driver` once, then when its line fires, until the work has ended and the line has
// fired `least` times.
template <class Driver>
task<void> service(Driver& driver, platform::interrupt_source& irq, unsigned line,
                   const work_done& work, unsigned least) {
  (void)driver.poll();
  for (unsigned fired = 0; !work.done || fired < least; ++fired) {
    (void)co_await irq.wait(line);
    (void)driver.poll();
  }
}
// Runs `work`, `driver` serviced as above. Afterwards the line is opened, as a next wait would:
// a level that poll() left high would fire again.
template <class Driver>
void run(loop& on, Driver& driver, unsigned line, task<void> work, unsigned least) {
  interrupt_lines lines;
  lines.set_sink(&on.irq);
  idle_source idle;
  work_done hook;
  start_detached(std::move(work), &hook);
  exec::run(on.ex, service(driver, on.irq, line, hook, least), idle, on.irq);
  const auto taken = interrupts_taken().device;
  rearm_irq(line);
  for (const time::instant end = on.clock.now() + time::milliseconds(2); on.clock.now() < end;)
    ;
  check(interrupts_taken().device == taken, "the line is low once the driver was polled");
}

lease bytes(std::initializer_list<std::uint8_t> values, std::uint32_t zeros = 0) {
  lease made = pool.try_acquire();
  for (const std::uint8_t value : values)
    made.append(1)[0] = static_cast<std::byte>(value);
  for (std::byte& zero : made.append(zeros))
    zero = std::byte{0};
  return made;
}

// --- BSC1 and the EEPROM ---------------------------------------------------------------
task<void> eeprom(bsc_t& controller) {
  auto rom = controller.attach({i2c::address::seven(0x50), 100'000});
  check(rom.has_value(), "attach the EEPROM");
  if (!rom)
    co_return;
  const auto wrote = co_await rom->transfer(bytes({0x20, 0xc0, 0xff, 0xee, 5, 6, 7, 8, 9}),
                                            i2c::message::write(9));
  check(wrote.status.has_value(), "page write");
  // A real EEPROM answers nothing while it stores a page, for 5 ms or less.
  platform::clock clock;
  for (const time::instant end = clock.now() + time::milliseconds(10); clock.now() < end;)
    ;
  const auto read = co_await rom->transfer(bytes({0x20}, 8), i2c::message::write_read(1, 8));
  bool same = read.status.has_value();
  const std::uint8_t want[] = {0xc0, 0xff, 0xee, 5, 6, 7, 8, 9};
  for (std::size_t i = 0; same && i < 8; ++i)
    same = read.buffer.bytes()[1 + i] == static_cast<std::byte>(want[i]);
  check(same, "read back what was written");
}
void i2c_check(loop& on, bcm2835::gpio_bank<bus>& pins) {
  const auto at = find("brcm,bcm2835-i2c");
  const auto core = at ? tree().clock_rate(at->node, 0) : std::nullopt;
  if (!core || !bcm2835::route(pins, bcm2835::pin_groups::bsc1) ||
      !bind(on, at->node, 0, bsc_line)) {
    check(false, "BSC1's clock, pins and interrupt");
    return;
  }
  platform::clock clock;
  // The flag is for QEMU, whose controller always sends STOP and START where a repeated
  // START is asked for. Take it out for a real board, unless every chip on the bus allows
  // that (this EEPROM does): others may then answer with the wrong register.
  bsc_t controller(
      at->registers, clock,
      {.core_hz = static_cast<std::uint32_t>(*core), .restart_may_become_stop_start = true});
  run(on, controller, bsc_line, eeprom(controller), 1);
  print("i2c: an EEPROM page written and read back, and the line fired\n");
}

// --- SPI0 and the flash ----------------------------------------------------------------
task<void> flash(spi_t& controller) {
  auto chip = controller.attach({.chip_select = 0, .max_hz = 10'000'000});
  check(chip.has_value(), "attach the flash");
  if (!chip)
    co_return;
  // Three bytes of identity; the rest only make the transfer longer than the FIFO.
  const auto read = co_await chip->transfer(bytes({0x9f}, 150), spi::message::write_read(1, 150));
  check(read.status.has_value() && read.transferred == 151, "read the identity");
  if (!read.status)
    co_return;
  const auto id = read.buffer.bytes().subspan(1);
  print("spi: flash identity %02x %02x %02x\n", static_cast<unsigned>(id[0]),
        static_cast<unsigned>(id[1]), static_cast<unsigned>(id[2]));
}
void spi_check(loop& on, bcm2835::gpio_bank<bus>& pins) {
  const auto at = find("brcm,bcm2835-spi");
  const auto core = at ? tree().clock_rate(at->node, 0) : std::nullopt;
  if (!core || !bcm2835::route(pins, bcm2835::pin_groups::spi0) ||
      !bind(on, at->node, 0, spi_line)) {
    check(false, "SPI0's clock, pins and interrupt");
    return;
  }
  platform::clock clock;
  spi_t controller(at->registers, clock, {.core_hz = static_cast<std::uint32_t>(*core)});
  run(on, controller, spi_line, flash(controller), 0);
}

// --- DMA -------------------------------------------------------------------------------
task<void> copy(channel_t& channel, std::uint32_t size) {
  lease source = pool.try_acquire(), destination = pool.try_acquire();
  const auto from = source.append(size);
  for (std::uint32_t i = 0; i < size; ++i)
    from[i] = static_cast<std::byte>(i ^ (i >> 8));
  (void)destination.append(size);
  const auto done = co_await channel.copy(std::move(source), std::move(destination));
  bool same = done.status.has_value() && done.transferred == size;
  for (std::uint32_t i = 0; same && i < size; ++i)
    same = done.destination.bytes()[i] == static_cast<std::byte>(i ^ (i >> 8));
  check(same, "a chained copy");
}
void dma_check(loop& on) {
  const auto at = find("brcm,bcm2835-dma");
  const auto bus_zero = at ? tree().dma_address(at->node, 0) : std::nullopt;
  const auto property = at ? at->node.find("brcm,dma-channel-mask") : std::nullopt;
  const auto mask = property ? property->cell(0) : std::nullopt;
  if (!bus_zero || !mask || !bind(on, at->node, dma_number, dma_line)) {
    check(false, "the DMA engine's ranges, mask and channel 4's interrupt");
    return;
  }
  domain_t domain(domain_t::window{phys_addr{0}, dma_addr{*bus_zero}, std::uint64_t{1} << 30});
  platform::clock clock;
  channel_t channel(at->registers, domain, clock, blocks,
                    {.channel = dma_number, .channel_mask = *mask, .max_block_bytes = 1024});
  if (!channel.init()) {
    check(false, "channel 4");
    return;
  }
  run(on, channel, dma_line, copy(channel, 3072), 1);
  print("dma: 3072 bytes copied in 3 control blocks, and the line fired\n");
}
} // namespace

int vtr::platform::app_main() noexcept {
  loop on;
  if (const auto gpio = find("brcm,bcm2835-gpio")) {
    bcm2835::gpio_bank<bus> pins(gpio->registers);
    i2c_check(on, pins);
    spi_check(on, pins);
  }
  dma_check(on);
  if (ok)
    print("bus irq demo ok\n");
  return ok ? 0 : 1;
}
