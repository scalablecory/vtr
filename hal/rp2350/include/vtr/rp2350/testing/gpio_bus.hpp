// The GPIO model's three blocks (IO_BANK0, PADS_BANK0, SIO) behind one bus type, the
// block chosen by `which`, as gpio<B> takes three buses of one type.
#pragma once

#include "models.hpp"
#include <cstdint>
#include <vtr/rp2350/gpio.hpp>

namespace vtr::rp2350::model {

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
  void write(std::uint32_t off, T v) noexcept {
    if (which == 0)
      m->io.bus().write<T>(off, v);
    else if (which == 1)
      m->pads.bus().write<T>(off, v);
    else
      m->sio.bus().write<T>(off, v);
  }
};
inline gpio<gbus> make_gpio(gpio_model& m) {
  return gpio<gbus>({gbus{&m, 0}, gbus{&m, 1}, gbus{&m, 2}});
}
inline unsigned faults(const gpio_model& m) {
  return m.io.faults() + m.pads.faults() + m.sio.faults() + m.io.alias_reads + m.pads.alias_reads;
}

} // namespace vtr::rp2350::model
