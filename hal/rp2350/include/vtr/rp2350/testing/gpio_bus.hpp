// The GPIO model's three blocks (IO_BANK0, PADS_BANK0, SIO) behind one bus type, the
// block chosen by `which`, as gpio<B> takes three buses of one type. Not for images.
#pragma once

#include <cstdint>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/testing/models.hpp>

namespace vtr::rp2350::testing {

// The bus of one of a gpio_model's blocks; make_gpio() makes the three.
struct gbus {
  gpio_model* m = nullptr;
  unsigned which = 0; // 0 io, 1 pads, 2 sio
  template <vtr::regs::word T>
  T read(std::uint32_t off) noexcept {
    return which == 0   ? m->io.bus().read<T>(off)
           : which == 1 ? m->pads.bus().read<T>(off)
                        : m->sio.bus().read<T>(off);
  }
  template <vtr::regs::word T>
  void write(std::uint32_t off, T value) noexcept {
    if (which == 0)
      m->io.bus().write<T>(off, value);
    else if (which == 1)
      m->pads.bus().write<T>(off, value);
    else
      m->sio.bus().write<T>(off, value);
  }
};
// The driver over `model`, which must outlive it.
inline gpio<gbus> make_gpio(gpio_model& model) {
  return gpio<gbus>({gbus{&model, 0}, gbus{&model, 1}, gbus{&model, 2}});
}
// Accesses that the blocks do not accept, and reads of an atomic alias.
inline unsigned faults(const gpio_model& model) {
  return model.io.faults() + model.pads.faults() + model.sio.faults() + model.io.alias_reads +
         model.pads.alias_reads;
}

} // namespace vtr::rp2350::testing
