// A made-up board for a program that keeps a clock (decision 0249): a quartz, a timer that
// it drives, a receiver that sends sentences and a pulse, and a DAC that pulls the quartz.
// It has the calls that a board has, and two that no board has, truth() and off():
//
//   clocksim::bench board({.quartz = clocksim::quartz::ocxo}, 7);
//   while (board.next_second()) {
//     gps.feed(board.received(), board.now());
//     clock.second({.caught = board.caught(), .name = gps.second(board.now())},
//                  [&](std::int64_t code) { return board.set_dac(code); });
//   }
//
// Each next_second() goes on to 0.4 s after the next second of true time: by then its
// pulse was caught and its sentences are in. A new setting of the DAC counts from that
// pulse on, as if the program had answered at once.
//
// The receiver can be made to fail in the ways that receivers do: it loses the sky, its
// pulse jumps, it miscounts its seconds, a leap second comes. An error that lasts from
// pulse to pulse is in its receiver_params.
//
// For tests: nothing in a product needs it. It allocates nothing and reports nothing: a
// setting that the bench cannot keep answers false.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>

#include <vtr/clocksim/clocksim.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/nmea/writer.hpp>
#include <vtr/time/time.hpp>
#include <vtr/timebase/instant.hpp>
#include <vtr/timebase/timescale.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::clocksim {

// For a while the receiver names each second wrong, by so many seconds.
struct wrong_names {
  timebase::fine_duration from{}, lasting{};
  int by = 1;
};

// A receiver on a bench: its pulses, and what it says of the time.
class bench_receiver {
public:
  constexpr bench_receiver(const receiver_params& params, std::uint64_t seed) noexcept
      : pulses_(params, seed) {}

  // No pulse, and sentences without a fix. At most 8; false for more, or for one that
  // cannot be (see gnss_receiver::add_outage).
  [[nodiscard]] constexpr bool add_outage(const outage& gone) noexcept {
    return pulses_.add_outage(gone);
  }
  // At most 8; false for more.
  [[nodiscard]] constexpr bool add_jump(const pulse_jump& moved) noexcept {
    return pulses_.add_jump(moved);
  }
  // Only one; a new one takes its place.
  constexpr void miscount(const wrong_names& how) noexcept { wrong_ = how; }
  // Moves the bench's calendar, so that a second is inserted at this time after the start:
  // 31 December 2026 ends with 23:59:60. (No such leap second is planned.)
  constexpr void leap_second_at(timebase::fine_duration after_start) noexcept {
    start_ = new_year_2027 + 37 - whole(after_start);
    leaps_ = true;
  }

private:
  friend class bench;
  static constexpr std::int64_t new_year_2027 = timebase::days_from_civil(2027, 1, 1) * 86400;

  static constexpr std::int64_t whole(timebase::fine_duration time) noexcept {
    return static_cast<std::int64_t>(time.seconds() + 0.5);
  }
  // TAI at the bench's second k, and as the receiver has it.
  [[nodiscard]] constexpr std::int64_t tai(std::int64_t k) const noexcept { return start_ + k; }
  [[nodiscard]] constexpr std::int64_t named(std::int64_t k) const noexcept {
    const double since = static_cast<double>(k) - wrong_.from.seconds();
    return tai(k) + (since >= 0 && since < wrong_.lasting.seconds() ? wrong_.by : 0);
  }

  gnss_receiver pulses_;
  wrong_names wrong_{.by = 0};
  // Seconds of TAI when the bench starts: noon of 24 December 2026, UTC.
  std::int64_t start_ = timebase::days_from_civil(2026, 12, 24) * 86400 + 43200 + 37;
  bool leaps_ = false;
};

// What is on the board.
struct bench_config {
  clocksim::quartz quartz = clocksim::quartz::ocxo;
  receiver_params receiver{};
  double timer_hz = 240e6; // as many counts a second, if the quartz were right
  unsigned timer_bits = 32;
  double celsius = 25.0;

  // Not a timer of no speed or over 1 THz, or of no bits or more than 64, or a DAC whose
  // lowest code is above its highest.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return timer_hz > 0 && timer_hz <= 1e12 && timer_bits >= 1 && timer_bits <= 64 &&
           quartz.lowest <= quartz.highest;
  }
};

// The board: see the head of this file.
class bench {
public:
  // A configuration that is not valid() stops the program.
  constexpr bench(const bench_config& config, std::uint64_t seed) noexcept
      : config_(config), quartz_(config.quartz, seed), gps_(config.receiver, seed + 100) {
    VTR_ASSERT(config.valid());
  }

  constexpr bench_receiver& gps() noexcept { return gps_; }
  constexpr oscillator& quartz() noexcept { return quartz_; }
  // next_second() is false from this time on. Without it the bench goes on for ever.
  constexpr void stop_after(timebase::fine_duration time) noexcept { stop_ = time.seconds(); }

  // Goes on by a second. False when the time is up.
  constexpr bool next_second() noexcept {
    if (static_cast<double>(second_ + 1) > stop_)
      return false;
    if (second_ >= 0)
      quartz_.step(timebase::s(1), {.celsius = config_.celsius, .code = code_});
    ++second_;
    const pps_edge pulse = gps_.pulses_.pps(second_);
    caught_.reset();
    correction_.reset();
    if (pulse.valid) {
      caught_ = capture_count(static_cast<double>(second_) + pulse.error, quartz_.phase(),
                              config_.timer_hz, config_.timer_bits);
      if (config_.receiver.reports_qerr)
        correction_ = timebase::s(pulse.qerr);
    }
    write_sentences(pulse.valid);
    return true;
  }

  // The timer's count at this second's pulse, if there was one.
  [[nodiscard]] constexpr std::optional<std::uint64_t> caught() const noexcept { return caught_; }
  // What the receiver says that its pulse was off by, for those that tell.
  [[nodiscard]] constexpr std::optional<timebase::fine_duration> correction() const noexcept {
    return correction_;
  }
  // What the receiver has sent since the last second. Until the next one.
  [[nodiscard]] constexpr std::string_view received() const noexcept {
    return {text_.data(), length_};
  }
  // The board's own clock, not a good one: it runs fast by 20 parts in a million.
  [[nodiscard]] constexpr time::instant now() const noexcept {
    const std::int64_t since_start = second_ * 1'000'000'000 + 400'000'000; // ns
    return {since_start + since_start / 50'000};
  }
  // Sets the DAC. False if the code is out of its range; the DAC then stays as it is.
  constexpr bool set_dac(std::int64_t code) noexcept {
    if (code < config_.quartz.lowest || code > config_.quartz.highest)
      return false;
    code_ = code;
    return true;
  }
  // The timer's count at true second `seconds()`.
  [[nodiscard]] constexpr std::uint64_t count() const noexcept {
    return capture_count(static_cast<double>(second_), quartz_.phase(), config_.timer_hz,
                         config_.timer_bits);
  }
  // The same at another moment, so long after the second: for the pulse of a receiver or a
  // clock that is not the bench's own. The quartz's rate within the second does not matter
  // to a nanosecond for a moment close to it, and is left out.
  [[nodiscard]] constexpr std::uint64_t count_after(timebase::fine_duration time) const noexcept {
    return capture_count(static_cast<double>(second_) + time.seconds(), quartz_.phase(),
                         config_.timer_hz, config_.timer_bits);
  }
  // The number of the second, from 0.
  [[nodiscard]] constexpr std::int64_t seconds() const noexcept { return second_; }

  // What no board tells: the true time at now(), in TAI.
  [[nodiscard]] constexpr timebase::instant truth() const noexcept {
    return timebase::instant::from_seconds(gps_.tai(second_)) +
           timebase::duration::nanoseconds(400'000'000);
  }
  // Nor this: how far off a clock is that says `said` for the count of count().
  [[nodiscard]] constexpr timebase::offset off(timebase::instant said) const noexcept {
    const double counts = (static_cast<double>(second_) + quartz_.phase()) * config_.timer_hz;
    const double whole = static_cast<double>(static_cast<std::int64_t>(counts));
    // The count began this long before the second.
    const double before = (counts - whole) / config_.timer_hz;
    const auto apart = said - timebase::instant::from_seconds(gps_.tai(second_));
    return timebase::ahead(timebase::s(apart.seconds_double() + before));
  }

private:
  constexpr void write_sentences(bool fix) noexcept {
    length_ = 0;
    auto leaps = timebase::leap_table::builtin();
    if (gps_.leaps_)
      static_cast<void>(leaps.add(bench_receiver::new_year_2027, 38));
    const auto utc = leaps.to_utc(timebase::instant::from_seconds(gps_.named(second_)));
    if (!utc)
      return;
    const auto date = timebase::civil_from_days(utc->posix / 86400);
    const auto of_day = static_cast<std::uint32_t>(utc->posix % 86400);
    const nmea::utc_time time{static_cast<std::uint8_t>(of_day / 3600),
                              static_cast<std::uint8_t>(of_day / 60 % 60),
                              static_cast<std::uint8_t>(of_day % 60 + (utc->leap ? 1 : 0)), 0, 0};
    const std::uint32_t day =
        date.day * 10'000u + date.month * 100u + static_cast<std::uint32_t>(date.year % 100);
    std::array<char, 6> ddmmyy{};
    for (std::uint32_t i = 0, rest = day; i < 6; ++i, rest /= 10)
      ddmmyy[5 - i] = static_cast<char>('0' + rest % 10);

    nmea::writer rmc(room());
    rmc.address("GPRMC").field(time).field(fix ? 'A' : 'V');
    place(rmc, fix);
    rmc.field(fix ? "0.0" : "").field(fix ? "0.0" : "");
    rmc.field(std::string_view(ddmmyy.data(), ddmmyy.size())).field_empty().field_empty();
    rmc.field(fix ? 'A' : 'N');
    keep(rmc);
    nmea::writer gga(room());
    gga.address("GPGGA").field(time);
    place(gga, fix);
    gga.field(fix ? '1' : '0').field(fix ? "09" : "00").field(fix ? "0.9" : "99.9");
    gga.field(fix ? "47.0" : "").field('M').field(fix ? "45.0" : "").field('M');
    gga.field_empty().field_empty();
    keep(gga);
  }
  // Greenwich, for want of a better place.
  static constexpr void place(nmea::writer& out, bool fix) noexcept {
    out.field(fix ? "5128.6671" : "").field(fix ? "N" : "");
    out.field(fix ? "00000.0250" : "").field(fix ? "E" : "");
  }
  constexpr std::span<char> room() noexcept { return std::span(text_).subspan(length_); }
  constexpr void keep(nmea::writer& written) noexcept {
    if (const auto sentence = written.finish())
      length_ += sentence->size();
  }

  bench_config config_;
  oscillator quartz_;
  bench_receiver gps_;
  double stop_ = std::numeric_limits<double>::infinity();
  std::int64_t second_ = -1;
  std::optional<std::int64_t> code_; // what the DAC was set to; until then it is in the middle
  std::optional<std::uint64_t> caught_;
  std::optional<timebase::fine_duration> correction_;
  std::array<char, 200> text_{}; // two sentences of at most 82
  std::size_t length_ = 0;
};

} // namespace vtr::clocksim
