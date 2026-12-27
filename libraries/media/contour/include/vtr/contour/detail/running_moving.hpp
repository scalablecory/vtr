// What runs in a chain for `moving` (moving.hpp, which includes this at its end): the filter that
// moves, and the three of an enhancer behind it.
#pragma once
#include <expected>
#include <span>
#include <vtr/audio/error.hpp>
#include <vtr/contour/enhancer.hpp>
#include <vtr/contour/moving.hpp>

namespace vtr::contour::detail {
// The calls are those of `audio::described`.
template <unsigned Room>
class running_moving {
public:
  std::expected<void, audio::error> start(const moving& how, double rate,
                                          unsigned channels) noexcept {
    if (const auto done = moves_.start(how, rate, channels); !done)
      return std::unexpected(done.error() == error::invalid_rate ? audio::error::rate
                                                                 : audio::error::setting);
    asked_ = how;
    return still_.start({how.bass, how.treble}, rate, channels);
  }
  std::expected<void, audio::error> change(const moving& how) noexcept {
    if (how == asked_)
      return {};
    if (!circuit::numbers(how))
      return std::unexpected(audio::error::setting);
    // Another bass is heard only after a while, when its filters have settled. Until then the
    // knob goes back to where it rests: a way that begins at one bass is too long from another.
    waits_ = waits_ || how.bass != asked_.bass;
    asked_ = how;
    (void)moves_.change(waits_ ? moving{.bass = how.bass} : how);
    return still_.change({how.bass, how.treble});
  }
  void process(std::span<double> frames) noexcept {
    moves_.process(frames);
    still_.process(frames);
  }
  void settle() noexcept {
    moves_.settle();
    still_.settle();
    if (waits_ && !still_.changing()) {
      waits_ = false;
      (void)moves_.change(asked_);
    }
  }
  // As that of `movement_filter`; from a chain, `sound.running<contour::moving>().place()`.
  [[nodiscard]] double place() const noexcept { return moves_.place(); }

private:
  moving asked_{};     // the last setting that was taken
  bool waits_ = false; // the movement, for the filters of another bass
  movement_filter<Room> moves_;
  running_enhancer<Room> still_;
};
} // namespace vtr::contour::detail
