// One bus type for a block and the clock manager, as on the board, where both are behind the
// same mmio bus: the two register models have spaces of different sizes, and a driver that
// takes a cprman<B> has its own block behind a B too. Not for images.
#pragma once

#include <cstdint>
#include <optional>
#include <vtr/bcm2835/testing/clock_models.hpp>
#include <vtr/regs/regs.hpp>

namespace vtr::bcm2835::testing {

// The bus of a block (a Space's) or of the clock manager, whichever it was made from.
template <class Space>
class routed_bus {
public:
  explicit routed_bus(Space& block) noexcept : block_(block.bus()) {}
  explicit routed_bus(cprman_model& clocks) noexcept : clocks_(clocks.s.bus()) {}
  template <class T>
  T read(std::uint32_t off) noexcept {
    return clocks_ ? clocks_->template read<T>(off) : block_->template read<T>(off);
  }
  template <class T>
  void write(std::uint32_t off, T value) noexcept {
    if (clocks_)
      clocks_->template write<T>(off, value);
    else
      block_->template write<T>(off, value);
  }

private:
  std::optional<typename Space::bus_type> block_;
  std::optional<cprman_model::space::bus_type> clocks_;
};

} // namespace vtr::bcm2835::testing
