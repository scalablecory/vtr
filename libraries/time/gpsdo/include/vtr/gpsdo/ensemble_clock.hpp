// Several receivers and clocks beside a gpsdo::clock (decision 0249), and three times apart:
// that of all of them together, that of the clock, and that of the raw receiver.
//
//   gpsdo::ensemble_clock<3> all({
//       .members = {gpsdo::receiver{.jitter = ns(2)}.under("roof"),   // the clock's own
//                   gpsdo::receiver{.jitter = ns(20)}.under("roof"),  // the same satellites
//                   gpsdo::second_clock{.quartz = gpsdo::quartz::tcxo, .jitter = ns(1)}},
//       .together = ns(3)});                 // how far both on the roof are off at once
//   // once a second:
//   clock.second(first, set_dac);
//   all.second(clock, {first, {.caught = second}, {.caught = third}});
//   all.times().quartz.off;   all.fault().member;
//
// Each member gives one pulse a second, caught by the timer of the clock. The clock follows
// one receiver and goes where that goes. The ensemble steers nothing and weighs all of them,
// each by what it is known to keep, so it tells when the clock's receiver leads it astray.
//
// It begins when the clock has locked, and again when the clock starts again. Two receivers
// under one sky count as one witness: what they agree on may be wrong in both.
//
// When only two receivers are left and part, the quartz is the third witness
// (detail/third_witness.hpp). If they part faster than its data sheet lets it run, one of
// them has a name. If not, fault() is `blame::either`: both keep their say, and `good_to` is
// as large as what lies between them.
//
// The filter below it is `clock_ensemble` (clock_ensemble.hpp). It allocates nothing, and
// keeps no pointer to the clock.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include <vtr/fmath/fmath.hpp>
#include <vtr/gpsdo/clock.hpp>
#include <vtr/gpsdo/clock_ensemble.hpp>
#include <vtr/gpsdo/detail/third_witness.hpp>
#include <vtr/gpsdo/lasting.hpp>
#include <vtr/gpsdo/quartz.hpp>
#include <vtr/timebase/instant.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::gpsdo {

// A clock that nothing steers and that gives a pulse each second, at any part of it.
struct second_clock {
  timebase::required<gpsdo::quartz> quartz;
  timebase::required<timebase::fine_duration> jitter; // of its pulse, one standard deviation

  // Not a jitter of zero or less, or no number.
  [[nodiscard]] constexpr bool valid() const noexcept {
    const timebase::fine_duration each = jitter;
    return each.finite() && each.seconds() > 0;
  }
};

// One of an ensemble: a receiver, a receiver under a sky, or a second clock.
class ensemble_member {
public:
  // NOLINTNEXTLINE(google-explicit-constructor): a list of members names what they are
  constexpr ensemble_member(const receiver& one, std::string_view sky = {}) noexcept
      : is_(one), sky_(sky) {}
  // NOLINTNEXTLINE(google-explicit-constructor)
  constexpr ensemble_member(const second_clock& one) noexcept
      : is_{.jitter = one.jitter}, quartz_(*one.quartz) {}

  [[nodiscard]] constexpr bool valid() const noexcept { return is_.valid(); }

private:
  template <std::size_t N>
  friend class ensemble_clock;
  template <std::size_t N>
  friend struct ensemble_clock_config;

  receiver is_;                           // for a second clock its jitter only
  std::string_view sky_;                  // empty: no other receiver is under it
  std::optional<gpsdo::quartz> quartz_{}; // a second clock's
};

constexpr ensemble_member receiver::under(std::string_view sky) const noexcept {
  return {*this, sky};
}

// Who is in the ensemble.
template <std::size_t N>
struct ensemble_clock_config {
  // In the order in which their pulses are given.
  std::array<ensemble_member, N> members;
  // How far receivers under one sky are off together, one standard deviation. To be told if
  // two of them share one.
  timebase::fine_duration together{};

  // Every member is valid, one at least is a receiver, and `together` is told if needed.
  [[nodiscard]] constexpr bool valid() const noexcept {
    bool receives = false, shared = false;
    for (std::size_t i = 0; i < N; ++i) {
      if (!members[i].valid())
        return false;
      receives = receives || !members[i].quartz_;
      shared = shared || first_under(i) != i;
    }
    return receives && together.finite() && together.seconds() >= 0 &&
           (!shared || together.seconds() > 0);
  }

private:
  friend class ensemble_clock<N>;
  // The first member under the sky of this one: itself, if it shares it with none before.
  [[nodiscard]] constexpr std::size_t first_under(std::size_t which) const noexcept {
    for (std::size_t i = 0; i < which; ++i)
      if (!members[which].sky_.empty() && members[i].sky_ == members[which].sky_)
        return i;
    return which;
  }
};

// How good a time is.
struct time_quality {
  timebase::offset off{}; // against the time of the ensemble
  // How far it is off at most, 19 times in 20. Infinite before the ensemble has begun.
  timebase::fine_duration good_to = timebase::s(fmath::inf);
};

// The three times apart, after a second.
struct ensemble_times {
  time_quality ensemble;                  // off by nothing, as far as it knows
  time_quality quartz;                    // what the clock's time_at() says
  std::optional<time_quality> receiver{}; // the first receiver's pulse, if it came
};

// In words, for ensemble_clock::fault().
[[nodiscard]] constexpr const char* describe(blame who) noexcept;

// The ensemble: see the head of this file.
template <std::size_t N>
class ensemble_clock {
  static_assert(N >= 2, "an ensemble of one is that one");

public:
  // A configuration that is not valid() stops the program.
  explicit ensemble_clock(const ensemble_clock_config<N>& config) noexcept;

  // Call it once a second after clock.second(), always with the same clock, with what each
  // member gave since the last call, in the order of the configuration. The names and the
  // temperatures in them are not used. Give a count once: a second time it passes for a
  // pulse of the next second.
  void second(const clock& steered, const clock_reading (&seen)[N]) noexcept;

  [[nodiscard]] const ensemble_times& times() const noexcept { return times_; }
  // The pulse of any member in the last second. A second clock's comes at any part of the
  // second: `off` is then where, and what counts is how it changes.
  [[nodiscard]] std::optional<time_quality> pulse_of(std::size_t which) const noexcept;
  // Who was off in the last second: `member` is the place in the list, or -1. describe() has
  // the words.
  [[nodiscard]] attribution fault() const noexcept { return fault_; }
  // Whether that member had a say in the last second. A receiver that went wrong while
  // another was right has none until it agrees with the rest again for a minute.
  [[nodiscard]] bool trusts(std::size_t which) const noexcept {
    return running_ && filter_.status(which).used;
  }
  // The ensemble's own time at a count of the timer, as clock::time_at() is the clock's.
  // Nothing before it has begun. It may step when a member is found to be wrong.
  [[nodiscard]] std::optional<timebase::instant> time_at(const clock& steered,
                                                         std::uint64_t count) const noexcept;

private:
  using filter = clock_ensemble<N, N / 2>; // so many skies can be shared
  // What is kept of a member.
  struct kept {
    double jitter, cable;
    std::optional<double> lasting; // as it was told
    bool receives;
    std::size_t sky; // the place of the first member under it
    lasting_error finds;
    std::int64_t last = 0; // where in the second its pulse was, in counts, going on past 1 s
    std::optional<double> phase{}; // the timer's time at its pulse less the second's
    double allowed = 0;            // what it may be off by for long and be right
    int missed = 0;                // seconds since its last pulse
    bool wild = false;             // the filter refused its last one, or refuses it since one, as
                                   // far off at once
    bool doubted = false;          // it has no say
    int minute = 0;                // and how far it was from the rest in these seconds, on average
    double apart = 0;
  };

  template <std::size_t... I>
  ensemble_clock(const ensemble_clock_config<N>& config, std::index_sequence<I...>) noexcept;
  static typename filter::config filter_config(const ensemble_clock_config<N>& config) noexcept;
  static kept keep(const ensemble_clock_config<N>& config, std::size_t which) noexcept;
  void begin(const clock& steered) noexcept;
  void weigh(const clock& steered, const clock_reading (&seen)[N]) noexcept;
  void compare() noexcept;
  void doubt() noexcept;
  void part() noexcept;
  // Whether it is one of the only two receivers that have a say.
  [[nodiscard]] bool paired(std::size_t which) const noexcept {
    const int one = static_cast<int>(which);
    return pair_[0] == one || pair_[1] == one;
  }
  [[nodiscard]] double halfway() const noexcept { return pair_[1] < 0 ? 0 : between_.apart() / 2; }
  [[nodiscard]] int under_its_sky(std::size_t which, const clock_reading (&seen)[N]) const noexcept;
  [[nodiscard]] time_quality quality(double off) const noexcept;

  filter filter_;
  std::array<kept, N> members_;
  double together_;   // the error that receivers under one sky share, s
  double unsure_ = 0; // the variance that the filter does not know of: errors that last
  std::size_t first_receiver_ = 0;
  bool running_ = false;
  std::int64_t second_ = 0; // the clock's second, and its DAC's code, at the last call
  std::int64_t code_ = 0;
  double turned_ = 0;               // by how much the DAC changed the rate then
  detail::third_witness between_;   // of the only two receivers that have a say, if two have:
  std::array<int, 2> pair_{-1, -1}; // their places
  attribution fault_{};
  ensemble_times times_{};
};

} // namespace vtr::gpsdo

#include <vtr/gpsdo/detail/ensemble_clock_impl.hpp> // IWYU pragma: export
