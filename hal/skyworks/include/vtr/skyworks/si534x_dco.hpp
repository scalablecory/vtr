// A fractional output divider of an Si5340/Si5341 as an oscillator that is steered: `dco`,
// over a `synth` (si534x.hpp, which includes this). f = Fvco Nx_DEN / (Rx Nx_NUM), so an
// offset y from the nominal frequency needs NUM' = NUM / (1 + y).
#pragma once

#include <cstdint>
#include <vtr/serial_bus/serial_bus.hpp>
#include <vtr/skyworks/si534x_registers.hpp>

namespace vtr::skyworks::si534x {

namespace sb = vtr::serial_bus;

// A fractional output divider used as a DCO: offsets from its nominal numerator.
template <class Synth>
class dco {
public:
  // Reads the divider's numerator and denominator as the nominal; refuses a divider that
  // cannot be fractional, and a chip that has started anew (`restarted`:
  // synth::check_running). No offset set later is larger than `max_offset`, either way.
  static sb::result<dco> open(Synth& chip, unsigned divider, double max_offset) noexcept {
    if (!(max_offset > 0 && max_offset < 1e-3))
      return std::unexpected(sb::device_error::out_of_range);
    if (auto r = chip.check_dco(divider); !r)
      return std::unexpected(r.error());
    const auto d = chip.read_divider(divider);
    if (!d)
      return std::unexpected(d.error());
    if (d->den == 0 || d->num < std::uint64_t{10} * d->den || d->num > std::uint64_t{4095} * d->den)
      return std::unexpected(sb::device_error::bad_value);
    return dco(chip, divider, *d, max_offset);
  }

  // Sets the output to nominal x (1 + part), as near as the numerator's step allows; returns
  // the offset applied (nominal / numerator - 1). On an error the output may hold either
  // numerator: known() is false until a later call succeeds. `restarted`: the chip lost its
  // power and its registers, and got no numerator. Call bring_up, then this again.
  sb::result<double> set_offset(double part) noexcept {
    if (!(part >= -max_ && part <= max_))
      return std::unexpected(sb::device_error::out_of_range);
    const double delta = static_cast<double>(nominal_.num) * part / (1.0 + part);
    const auto dn = static_cast<std::int64_t>(delta < 0 ? delta - 0.5 : delta + 0.5);
    return set_numerator(static_cast<std::uint64_t>(static_cast<std::int64_t>(nominal_.num) - dn));
  }

  sb::result<double> set_numerator(std::uint64_t num) noexcept {
    if (num == 0 || num > num_max)
      return std::unexpected(sb::device_error::out_of_range);
    // The bound, plus the rounding of an offset at the bound to a whole numerator step.
    const double applied = offset_of(num);
    const double limit = max_ + 2.0 / static_cast<double>(num);
    if (!(applied >= -limit && applied <= limit))
      return std::unexpected(sb::device_error::out_of_range);
    known_ = false;
    if (auto r = s_->write_numerator(n_, num); !r)
      return std::unexpected(r.error());
    num_ = num;
    known_ = true;
    return applied;
  }

  [[nodiscard]] constexpr const n_divider& nominal() const noexcept { return nominal_; }
  [[nodiscard]] constexpr std::uint64_t numerator() const noexcept { return num_; }
  [[nodiscard]] constexpr bool known() const noexcept { return known_; }
  [[nodiscard]] constexpr double offset() const noexcept { return offset_of(num_); }
  // The offset of one numerator step at the nominal: about 1 / NUM.
  [[nodiscard]] constexpr double resolution() const noexcept {
    return 1.0 / static_cast<double>(nominal_.num);
  }

private:
  constexpr dco(Synth& s, unsigned n, n_divider d, double max_offset) noexcept
      : s_(&s), n_(n), nominal_(d), num_(d.num), max_(max_offset) {}
  [[nodiscard]] constexpr double offset_of(std::uint64_t num) const noexcept {
    return static_cast<double>(static_cast<std::int64_t>(nominal_.num) -
                               static_cast<std::int64_t>(num)) /
           static_cast<double>(num);
  }

  Synth* s_;
  unsigned n_;
  n_divider nominal_;
  std::uint64_t num_;
  double max_;
  bool known_ = true;
};

} // namespace vtr::skyworks::si534x
