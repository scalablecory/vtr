// A clock that follows a GPS receiver, whole (decision 0249): a quartz, a DAC that pulls it,
// and a timer, run by the quartz, that catches the receiver's pulse.
//
//   gpsdo::clock clock({.quartz = gpsdo::quartz::ovenized,
//                       .receiver = {.jitter = ns(5)},
//                       .timer_hz = 240'000'000,
//                       .knob = {.lowest = 0, .highest = 65535, .pull = per_million(0.1)}});
//   // once a second, with or without a pulse:
//   clock.second({.caught = count, .name = tai_of_the_pulse}, [&](auto code) { set_dac(code); });
//   clock.status().good_to;   clock.time_at(any_count_of_the_timer);
//
// It finds out by itself how the DAC pulls, how large an error of the receiver is that lasts,
// and whether to believe a pulse. Without pulses it goes on, with the ageing that it learned.
//
// `good_to` is a promise that holds 19 times in 20, against the receiver's pulse without its
// jitter. A clock with one receiver is as good as the receiver is: one that drifts slowly
// takes the clock with it, and the cable of its antenna is in it, 5 ns for each metre, unless
// `.cable` says so.
//
// The loop below it is `discipline` (discipline.hpp). It keeps no pointer and allocates
// nothing. Seconds are TAI, in which there are no leap seconds.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <type_traits>

#include <vtr/core/panic.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/gpsdo/discipline.hpp>
#include <vtr/gpsdo/lasting.hpp>
#include <vtr/gpsdo/pps.hpp>
#include <vtr/gpsdo/quartz.hpp>
#include <vtr/servo/between_steps.hpp>
#include <vtr/servo/knob.hpp>
#include <vtr/timebase/instant.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::gpsdo {

class ensemble_member;
template <std::size_t N>
class ensemble_clock;

// A receiver, by its data sheet.
struct receiver {
  // How far a pulse is off, one standard deviation, with its correction if it reports one.
  timebase::required<timebase::fine_duration> jitter;
  // How large its error is that lasts for minutes, one standard deviation. Left out, a clock
  // whose quartz is steady for that long finds it, in some hours. Until then, and with a
  // lesser quartz always, it is taken to be as large as the jitter.
  std::optional<timebase::fine_duration> lasting{};
  // How long the pulse is on its way from the antenna to the timer. For a receiver that
  // reports no correction add half a tick of its clock: its pulses wait for the next tick.
  timebase::fine_duration cable{};

  // Not a jitter of zero, or a time that is negative or no number.
  [[nodiscard]] constexpr bool valid() const noexcept {
    const timebase::fine_duration each = jitter;
    return each.finite() && each.seconds() > 0 && cable.finite() &&
           (!lasting || (lasting->finite() && lasting->seconds() >= 0));
  }
  // For an ensemble_clock (ensemble_clock.hpp): receivers under a sky of the same name hear
  // the same satellites, and err together.
  [[nodiscard]] constexpr ensemble_member under(std::string_view sky) const noexcept;
};

// The board.
struct clock_config {
  timebase::required<gpsdo::quartz> quartz;
  gpsdo::receiver receiver;
  timebase::required<std::uint64_t> timer_hz; // its counts a second, by its name
  unsigned timer_bits = 32;                   // after which it starts again at 0
  servo::knob_config knob;                    // the DAC that pulls the quartz

  // Not a timer that wraps within four seconds, or counts faster than 10 GHz.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return receiver.valid() && knob.valid() && *timer_hz > 0 && *timer_hz <= 10'000'000'000 &&
           timer_bits >= 2 && timer_bits <= 63 && (std::uint64_t{1} << timer_bits) / 4 > *timer_hz;
  }
};

// What the board saw in a second. What there was not is left out.
struct clock_reading {
  std::optional<std::uint64_t> caught{};               // the timer's count at the pulse
  std::optional<timebase::fine_duration> correction{}; // the receiver's word on that pulse
  std::optional<timebase::instant> name{};             // the pulse's second, in TAI
  std::optional<double> celsius{};                     // the quartz's temperature
};

// What happened in a second.
enum class event : std::uint8_t {
  none,
  pulses_stopped,
  pulses_back,
  pulse_refused,
  jumped,
  settled,
  followed,
  started_again,
  other_name,
  same_name,
  renamed,
  dac_refused,
  dac_at_its_end,
};

// In words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(event what) noexcept;
[[nodiscard]] constexpr const char* describe(mode now) noexcept;

// How the clock is after its last second.
struct clock_status {
  gpsdo::mode mode = gpsdo::mode::warmup;
  gpsdo::event event = gpsdo::event::none; // in the last second; one that matters most
  std::int64_t seconds = 0;                // since the first call
  // How far the clock is off at most, 19 times in 20. Infinite before the first pulse.
  timebase::fine_duration good_to = timebase::s(fmath::inf);
  // How far off it is as far as it can tell. It is on its way to zero.
  timebase::offset off{};
  timebase::fine_duration lasting{};     // the receiver's error that lasts, one deviation
  timebase::fine_duration blind_below{}; // it may take a smaller jump of the pulse for true
  double knob_used = 0.0;                // the DAC: 0 in the middle, 1 at one of its ends
  std::uint32_t refused = 0;             // pulses that were not believed, since the start
};

// The clock: see the head of this file.
class clock {
public:
  // A configuration that is not valid() stops the program.
  explicit clock(const clock_config& config) noexcept;

  // Call it once a second, with or without a pulse. `set` is called with the DAC's code when
  // there is a new one, and in the first call with the middle. It returns nothing, or false
  // when the DAC did not take the code. A call that was missed, or made twice, is noticed at
  // the next pulse if that comes within a half turn of the timer.
  template <class Set>
  void second(const clock_reading& seen, Set&& set) {
    const std::int64_t code = take(seen);
    if (has_code_ && code == code_)
      return;
    bool taken = true;
    if constexpr (std::is_void_v<std::invoke_result_t<Set&, std::int64_t>>)
      set(code);
    else
      taken = static_cast<bool>(set(code));
    if (taken)
      now_at(code);
    else
      tell(event::dac_refused);
  }

  [[nodiscard]] const clock_status& status() const noexcept { return status_; }
  // How far it may be off if the pulses stopped now and stayed away for this long.
  [[nodiscard]] timebase::fine_duration after(timebase::fine_duration time) const noexcept;
  // The time at a count of the timer, from half a turn before the last second to half a turn
  // after it, for a time stamp. Nothing until a pulse has had a name. While the clock is
  // closing in it may step, by at most as much as it was off; after that it never does.
  [[nodiscard]] std::optional<timebase::instant> time_at(std::uint64_t count) const noexcept;

private:
  template <std::size_t N>
  friend class ensemble_clock; // reads other pulses against the same timer

  // What the DAC did to the rate between two codes, and how unsure that is.
  struct pulled {
    double change, doubt;
  };
  [[nodiscard]] pulled between(std::int64_t before, std::int64_t code) const noexcept;
  [[nodiscard]] std::int64_t take(const clock_reading& seen) noexcept; // the code to set
  [[nodiscard]] phase_sample sample(const clock_reading& seen) noexcept;
  void name(timebase::instant pulse) noexcept;
  void judge(const phase_sample& pulse, const discipline_output& out, source_state before,
             double surprise) noexcept;
  void learn_knob(gpsdo::mode before, bool used) noexcept;
  void now_at(std::int64_t code) noexcept;
  void start_again() noexcept;
  void tell(event what) noexcept {
    if (status_.event == event::none)
      status_.event = what;
  }
  // Two standard deviations of what the filter does not know, given its own variance.
  [[nodiscard]] timebase::fine_duration promise(double variance) const noexcept;
  [[nodiscard]] std::int64_t hz() const noexcept {
    return static_cast<std::int64_t>(*config_.timer_hz);
  }
  [[nodiscard]] double step() const noexcept { return 1 / static_cast<double>(hz()); }
  [[nodiscard]] std::uint64_t mask() const noexcept {
    return (std::uint64_t{1} << config_.timer_bits) - 1;
  }
  [[nodiscard]] std::int64_t middle() const noexcept {
    return *config_.knob.lowest + (*config_.knob.highest - *config_.knob.lowest) / 2;
  }
  [[nodiscard]] double half_range() const noexcept {
    return static_cast<double>(*config_.knob.highest - *config_.knob.lowest) / 2;
  }
  // The receiver's error that lasts, in seconds: what the program told, or `found`, or its
  // jitter if the quartz is too restless to find it.
  [[nodiscard]] double lasting_or(double found) const noexcept {
    if (config_.receiver.lasting)
      return config_.receiver.lasting->seconds();
    return steady_ ? found : (*config_.receiver.jitter).seconds();
  }
  [[nodiscard]] double lasting() const noexcept { return lasting_or(lasting_.found()); }
  // The signed distance of two counts of the timer.
  [[nodiscard]] std::int64_t apart(std::uint64_t count, std::int64_t from) const noexcept;

  clock_config config_;
  discipline loop_;
  pps_phase<63> pulses_;
  servo::knob knob_;
  servo::between_steps dac_;
  lasting_error lasting_;
  bool steady_; // the quartz is steadier than the pulses for five minutes and more
  clock_status status_{};

  std::int64_t second_ = -1;     // the timer's second now: 0 at the first pulse
  std::int64_t anchor_ = 0;      // the count at which second 0 began
  std::int64_t last_pulse_ = -1; // the second of the last pulse that was taken,
  std::int64_t last_count_ = 0;  // and its count, unwrapped
  bool started_ = false;         // a pulse was caught
  bool silent_ = false;          // the pulses have stopped
  bool locked_once_ = false;
  int astray_ = 0;                           // pulses in a row that were at no second's place
  std::optional<timebase::instant> zero_{};  // the name of second 0
  std::optional<timebase::instant> other_{}; // what it would be by the names that disagree
  int others_ = 0;                           // how many of them in a row agree on that
  bool has_code_ = false;                    // the DAC took a code:
  std::int64_t code_ = 0;                    // this one; the middle until then
  int closing_in_ = 0;                       // seconds since the DAC first moved
};

} // namespace vtr::gpsdo

#include <vtr/gpsdo/detail/clock_impl.hpp> // IWYU pragma: export
