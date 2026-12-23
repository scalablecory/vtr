// Serial NOR flash on QEMU's sifive_u: the FU540's first SPI controller (hal/sifive) and the
// 32 MiB part on it (libraries/storage/spi-nor), opened from its own table, then erased,
// programmed and read back (flash_check.hpp). qemu_run.py's --flash-check gives the part old
// data and looks at its file afterwards.
#include "flash_check.hpp"

#include <vtr/exec/event_loop.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/sifive/spi.hpp>
#include <vtr/spi_nor/device.hpp>

namespace {
using namespace vtr;

constexpr std::uintptr_t qspi0 = 0x10040000;         // QEMU hw/riscv/sifive_u.c
constexpr std::uint32_t peripheral_hz = 500'000'000; // tlclk: half of the core's 1 GHz
} // namespace

int vtr::platform::app_main() noexcept {
  paged_buffer_pool<> bounce{512}; // spi_nor::whole_page_buffer, rounded up
  paged_buffer_pool<> pool{1024};
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  sifive::spi_controller controller(regs::mmio_bus<>(qspi0), clock,
                                    {.input_hz = peripheral_hz, .flash_interface = true});
  auto line = controller.attach({.max_hz = 50'000'000});
  if (!line) {
    platform::print("flash: the controller does not take the part's configuration\n");
    return 1;
  }
  // QEMU's part never clears its write enable latch, which a real one does when it has
  // programmed or erased: with the check on, every program here would be a failure.
  spi_nor::device part(ex, *line, bounce, {.clears_write_latch = false});
  bool ok = false;
  // No interrupt says that a transfer has moved on, so the core sleeps only between them.
  struct idle_between_transfers {
    platform::idle_source source;
    decltype(controller)& transfers;
    bool poll() noexcept { return source.poll(); }
    void wait(time::instant until) noexcept {
      if (transfers.in_flight() == 0)
        source.wait(until);
    }
  } idle{{}, controller};
  exec::run(ex, flash_demo::run(part, pool, &platform::print, ok), idle, controller);
  return ok ? 0 : 1;
}
