// Which model stands at which address of the simulated Pico 2 (RP2350 datasheet, 2.2). A part of
// testing/sim_pico.hpp, which includes it.
#pragma once

#include <cstdint>
#include <vtr/pico2/testing/sim_pico.hpp> // IWYU pragma: keep
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/usb_device.hpp>

namespace vtr::pico2::testing {

template <class F>
void sim_pico::with(std::uintptr_t base, F&& act) noexcept {
  namespace at = rp2350::base;
  using rp2350::block_reset;
  const auto bit = [](block_reset b) { return static_cast<unsigned>(b); };
  switch (base) {
  case at::resets:
    return act(clocks.resets.bus(), no_reset);
  case at::clocks:
    return act(clocks.clocks.bus(), no_reset);
  case at::xosc:
    return act(clocks.xosc.bus(), no_reset);
  case at::rosc:
    return act(clocks.rosc.bus(), no_reset);
  case at::pll_sys:
    return act(clocks.pll_sys.bus(), bit(block_reset::pll_sys));
  case at::pll_usb:
    return act(clocks.pll_usb.bus(), bit(block_reset::pll_usb));
  case at::io_bank0:
    return act(pins.io.bus(), bit(block_reset::io_bank0));
  case at::pads_bank0:
    return act(pins.pads.bus(), bit(block_reset::pads_bank0));
  case at::sio:
    return act(pins.sio.bus(), no_reset);
  case at::timer0:
    return act(timer.s.bus(), bit(block_reset::timer0));
  case at::i2c0:
  case at::i2c1: {
    const unsigned n = base == at::i2c1 ? 1 : 0;
    i2c[n].before(now_ns_, clocks.sys_hz(), pins);
    return act(i2c[n].model.s.bus(), bit(block_reset::i2c0) + n);
  }
  case at::spi0:
  case at::spi1: {
    const unsigned n = base == at::spi1 ? 1 : 0;
    spi[n].before(now_ns_, clocks.peri_hz());
    return act(spi[n].model.s.bus(), bit(block_reset::spi0) + n);
  }
  case at::adc:
    if (!held(bit(block_reset::adc)) && clocks.adc_hz() == 0)
      adc.model.bus_fault();
    if (clocks.adc_hz() != 48'000'000 && !held(bit(block_reset::adc)))
      ++adc.unclocked;
    return act(adc.model.registers.bus(), bit(block_reset::adc));
  case at::pwm:
    return act(pwm.registers.bus(), bit(block_reset::pwm));
  case at::pio0:
    return act(sound.pio.s.bus(), bit(block_reset::pio0));
  case at::dma:
    return act(sound.dma.s.bus(), bit(block_reset::dma));
  case at::watchdog:
    return act(dog.registers.bus(), no_reset);
  case at::psm:
    return act(dog.psm.bus(), no_reset);
  case at::powman:
    return act(dog.powman.bus(), no_reset);
  case at::uart0:
    return act(uart[0].model.bus(), bit(block_reset::uart0));
  case at::uart1:
    return act(uart[1].model.bus(), bit(block_reset::uart1));
  case at::usb:
  case at::usb_memory:
    if (clocks.usb_hz() != 48'000'000 && !held(bit(block_reset::usbctrl)))
      ++usb.unclocked;
    if (base == at::usb)
      return act(usb.model.registers(), bit(block_reset::usbctrl));
    return act(usb.model.memory(), bit(block_reset::usbctrl));
  default:
    ++unknown;
  }
}

} // namespace vtr::pico2::testing
