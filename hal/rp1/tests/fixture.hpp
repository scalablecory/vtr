// The Pi 5's shape on the simulated bus: a host bridge, one root port and the RP1 model
// below it, assigned by pci::assign from a memory aperture starting at bus address 0 (where
// the Pi 5's tree puts BAR1), and platform interrupt lines that hand out GICv2m-like
// messages. Shared by rp1_test's files.
#pragma once

#include <cstdint>
#include <vtr/machine/machine.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/pci/testing/sim_config.hpp>
#include <vtr/pci/topology.hpp>
#include <vtr/rp1/rp1.hpp>
#include <vtr/rp1/testing/rp1_model.hpp>

namespace rp1_tests {

using sim = vtr::pci::testing::sim_config<4>;
using model = vtr::rp1::testing::rp1_model<4>;
using window = model::bus;
using chip = vtr::rp1::chip<window>;
// What `r.error_or(no_error)` gives for a result that holds a value: a check that a call
// failed with E is then false, never undefined, when the call succeeded.
inline constexpr auto no_error = static_cast<vtr::rp1::error>(0xff);
// A stepper's outcome while it has none: `s.outcome().value_or(still_waiting)`.
inline const vtr::rp1::result<void> still_waiting{std::unexpect, no_error};

// machine::interrupt_lines' message side: `count` lines, line L written as data 0x60 + L to
// a doorbell; `empty` gives {0, 0} as a platform without an MSI frame does.
struct msi_lines {
  unsigned count = 64;
  bool empty = false;
  static constexpr std::uint64_t doorbell = 0x0800'0040;
  [[nodiscard]] unsigned lines() const noexcept { return count; }
  [[nodiscard]] vtr::machine::msi_message message_for(unsigned line) const noexcept {
    if (empty)
      return {};
    return {vtr::dma_addr{doorbell}, 0x60 + line};
  }
};

inline std::size_t add_root_port(sim& s) {
  (void)s.add(sim::none, 0, 0, 0x14e4, 0x2712, 0x060000); // the host bridge
  const std::size_t port = s.add(sim::none, 1, 0, 0x14e4, 0x2712, 0x060400, 1);
  s.pcie(port, vtr::pci::port_type::root_port, 2, 4);
  return port;
}

struct fixture {
  sim cfg;
  std::size_t port;
  model rp1;
  vtr::pci::device<sim> dev;
  vtr::pci::topology<4> topo;
  vtr::pci::assign_result assigned;

  explicit fixture(const model::options& o = {})
      : port(add_root_port(cfg)), rp1(cfg, port, 0, o), dev(cfg, {1, 0, 0}),
        assigned(vtr::pci::assign(cfg, resources(), topo)) {}

  // Bus addresses from 0 for 256 MiB, buses 0 to 8.
  static constexpr vtr::pci::resources resources() noexcept {
    return {{}, {0, 0x1000'0000}, {}, 0, 8};
  }
  // identify, the model's windows, start: a chip ready to claim from.
  vtr::rp1::result<void> bring_up(chip& c) {
    const auto f = vtr::rp1::identify(dev);
    if (!f)
      return std::unexpected(f.error());
    return c.start(dev, *f, rp1.windows());
  }
};

} // namespace rp1_tests
