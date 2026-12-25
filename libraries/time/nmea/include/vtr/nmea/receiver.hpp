// Where am I, and what time is it: what a program wants of a GPS receiver, from the bytes
// that the receiver sends (decision 0249).
//
//   nmea::receiver gps({.released = {2026, 12, 24}});
//   if (gps.feed(bytes, now))                         // now: the machine's own clock
//     if (const auto at = gps.position(now)) ...      // or at.error(), and describe() of it
//
// Both answers say how good they are, and the truth is within that at least 19 times in 20.
//
// **The position** is where the receiver is now. `within_metres` has the receiver's own
// estimate where it sends one (GST), otherwise the spread of its satellites (HDOP) times
// 10 m; and how far it can have gone since, when the receiver tells its speed. An answer
// older than `keeps_for` is none.
//
// **The time** is UTC. A sentence names a second that began before it came, up to a second
// before, so the time is good to one second. The receiver's pulse makes it as good as the
// program catches it: see pulse(). Between sentences, and when they stop, the machine's
// clock goes on, and `good_to` grows by what that clock may be off (`clock`).
//   - A receiver just switched on may not know the leap seconds yet, and be off by a few
//     seconds. Until it does, `good_to` has 3 s more: until $PSTMUTC says that they are
//     valid, or after 12.5 minutes with a fix, which is how long GPS takes to send them,
//     or from the start with `knows_leap_seconds`.
//   - When a sentence disagrees with the time so far, the time stays, and `good_to` covers
//     both. After ten that agree with each other the time is theirs, and jumped() says so.
//   - A receiver that was wrong by a second from the start cannot be told from a right one.
//   - A sentence that comes more than a second after its second makes the time late by
//     as much. At 4800 baud with many sentences switched on, that happens.
//
// It reads RMC, GGA, GNS, GLL, ZDA, VTG, GST and $PSTMUTC, and passes over the rest. The
// date comes from RMC or ZDA; from ZDA only while another sentence says that there is a fix.
//
// Everything is in the object (about 1 KiB): nothing allocates. One context at a time
// calls it: a program that catches the pulse in an interrupt hands the moment over first.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>

#include <vtr/core/panic.hpp>
#include <vtr/nmea/decode.hpp>
#include <vtr/nmea/degrees.hpp>
#include <vtr/time/time.hpp>
#include <vtr/timebase/timescale.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::nmea {

// A day that no answer can be older than, such as the one your program was built on. GPS
// counts weeks to 1024, almost twenty years, and starts again; an old receiver then sends
// dates of twenty years ago, and this day corrects them. Not a date: a program stops.
class release_day {
public:
  constexpr release_day(int year, unsigned month, unsigned day) noexcept
      : days_(timebase::days_from_civil(year, month, day)) {
    VTR_ASSERT(year >= 1980 && year < 2080 && month >= 1 && month <= 12 && day >= 1 &&
               day <= days_in_month(static_cast<unsigned>(year), month));
  }
  [[nodiscard]] constexpr std::int64_t days_since_1970() const noexcept { return days_; }

private:
  std::int64_t days_;
};

// What a receiver object is told. Only `released` has no default.
struct receiver_config {
  release_day released;
  // For how long a position counts after it came.
  timebase::fine_duration keeps_for = timebase::s(5);
  // How fast or slow the machine's clock may run. The quartz of a PC or a board is better.
  timebase::parts clock = timebase::per_million(100);
  // The receiver has run before with this battery, or the program knows better.
  bool knows_leap_seconds = false;
  // For a table with a leap second that was announced after this library was made. It must
  // outlive the receiver. Without one, the library's own.
  const timebase::leap_table* leap_seconds = nullptr;

  // Not a `keeps_for` of zero or less, a negative `clock`, or a NaN in either.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return keeps_for.finite() && keeps_for > timebase::s(0) && clock.finite() &&
           clock.fraction() >= 0;
  }
};

// Why there is no answer.
enum class no_answer : std::uint8_t {
  nothing_yet, // not one byte
  no_sentence, // bytes, and no whole sentence among them
  no_fix,      // sentences, and the receiver says that it knows no position
  no_date,     // a position, and no sentence with a date
  silent,      // no sentence for longer than `keeps_for`
};

// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(no_answer why) noexcept {
  switch (why) {
  case no_answer::nothing_yet:
    return "nothing has come from the receiver yet: is its TX connected?";
  case no_answer::no_sentence:
    return "bytes come, but no sentence: is the port's speed the receiver's?";
  case no_answer::no_fix:
    return "the receiver has no fix: does its antenna see the sky?";
  case no_answer::no_date:
    return "the receiver sends no date: switch its RMC sentence on";
  case no_answer::silent:
    return "the receiver has gone silent: is its cable still in?";
  }
  return "unknown error";
}

// Where the receiver is. What it did not tell in the last `keeps_for` is empty.
struct place {
  double latitude = 0;  // degrees, south negative
  double longitude = 0; // degrees, west negative
  double within_metres = 0;
  bool reckoned = false; // within_metres is from HDOP, not from the receiver's own estimate
  std::optional<double> height_m; // above the mean sea level
  std::optional<double> kmh;
  std::optional<double> course; // degrees from north, to the east
};

// What time it is, on two scales, and how far from the truth that may be.
struct moment {
  timebase::utc_time utc;
  timebase::instant tai;
  timebase::fine_duration good_to;
};

// What a program says of a pulse that it caught.
struct pulse_quality {
  // How late or early the program may have caught it: an interrupt of a small chip some
  // microseconds, a line of a serial port read by a PC some milliseconds. Under 100 ms.
  timebase::required<timebase::fine_duration> caught_within;
};

// The object that a program feeds and asks: see the head of this file.
class receiver {
public:
  // A configuration that is not valid() stops the program.
  constexpr explicit receiver(const receiver_config& config) noexcept : config_(config) {
    VTR_ASSERT(config.valid());
  }

  // Takes what came from the receiver, in pieces of any size. True once for each time that
  // the receiver tells its state, which is usually once a second: ask then. A `now` before
  // an earlier one is counted in `went_back()`, and its bytes are not taken.
  constexpr bool feed(std::string_view bytes, time::instant now) noexcept {
    if (!moves_on(now))
      return false;
    bytes_ = bytes_ || !bytes.empty();
    bool news = false;
    framer_.feed_all(bytes, [&](const sentence& framed) { news = take(framed, now) || news; });
    return news;
  }
  constexpr bool feed(char byte, time::instant now) noexcept {
    return feed(std::string_view(&byte, 1), now);
  }
  bool feed(std::span<const std::byte> bytes, time::instant now) noexcept {
    return feed(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), now);
  }

  // The receiver's pulse began at `at` of the machine's clock. The sentences that come in
  // the second after it name it; from then on time() is as good as `caught_within`. The
  // pulse after a named one needs no sentence. One that comes at another part of the second
  // changes nothing, unless ten sentences agree with it.
  constexpr void pulse(time::instant at, const pulse_quality& how) noexcept;

  // Where the receiver is at `now`.
  [[nodiscard]] constexpr std::expected<place, no_answer>
  position(time::instant now) const noexcept;

  // The time at `now`. Once there has been one there always is, less and less sure.
  [[nodiscard]] constexpr std::expected<moment, no_answer> time(time::instant now) const noexcept;

  // The name of the pulse before the newest sentences, which is the second that they stand
  // for, in TAI. None when they came more than a second ago or gave no time, so a receiver
  // that stops does not name the next pulse too.
  [[nodiscard]] constexpr std::optional<timebase::instant>
  second(time::instant now) const noexcept {
    if (!named_.has || since(named_, now) >= 1 || named_ns_ != 0)
      return std::nullopt;
    return timebase::instant::from_seconds(named_tai_);
  }

  // By how much the time moved when it became another one: told once for each such step.
  [[nodiscard]] constexpr std::optional<timebase::offset> jumped() noexcept {
    const auto step = jumped_;
    jumped_.reset();
    return step;
  }

  // Whether the receiver knows the leap seconds, as far as can be told.
  [[nodiscard]] constexpr bool leaps_known() const noexcept {
    return config_.knows_leap_seconds || leap_state_ == leap_state::valid ||
           (leap_state_ == leap_state::unsaid && long_fix_);
  }
  // What the wire has lost: see framer_counters.
  [[nodiscard]] constexpr const framer_counters& counters() const noexcept {
    return framer_.counters();
  }
  // Calls whose `now` was before an earlier one's.
  [[nodiscard]] constexpr std::uint64_t went_back() const noexcept { return went_back_; }

private:
  static constexpr double unknown_hdop = 5;  // a poor sky, until the receiver has told
  static constexpr double leap_page_s = 750; // GPS sends the leap seconds once in this time
  static constexpr int enough_to_change = 10;
  static constexpr timebase::leap_table known_leaps = timebase::leap_table::builtin();

  // What $PSTMUTC said of the leap seconds.
  enum class leap_state : std::uint8_t { unsaid, unsure, valid };
  // The sentence that began the newest set, for receivers that send no time without a fix.
  enum class opener : std::uint8_t { none, rmc, gga, gns, gll, zda };
  // When something came, if it has.
  struct stamp {
    bool has = false;
    time::instant at{};
  };
  // The newest pulse.
  struct caught_pulse {
    bool has = false;
    time::instant at{};
    double within = 0; // seconds
  };
  // At `at` of the machine's clock it was this TAI second and `ns`. For a sentence, or up
  // to `good` seconds later; for a pulse, within `good` of it.
  struct reading {
    std::int64_t tai = 0;
    std::int64_t ns = 0;
    time::instant at{};
    double good = 1;
    bool from_pulse = false;
  };

  constexpr bool moves_on(time::instant now) noexcept {
    if (started_ && now < newest_) {
      ++went_back_;
      return false;
    }
    started_ = true;
    newest_ = now;
    return true;
  }
  static constexpr double since(const stamp& then, time::instant now) noexcept {
    return static_cast<double>((now - then.at).ns) / 1e9;
  }
  constexpr bool fresh(const stamp& then, time::instant now) const noexcept {
    return then.has && since(then, now) <= config_.keeps_for.seconds();
  }
  // What the machine's clock may be off by between two moments, in seconds.
  constexpr double drift(time::instant from, time::instant to) const noexcept {
    const double passed = static_cast<double>((to - from).ns) / 1e9;
    return (passed < 0 ? -passed : passed) * config_.clock.fraction();
  }
  constexpr const timebase::leap_table& leaps() const noexcept {
    return config_.leap_seconds != nullptr ? *config_.leap_seconds : known_leaps;
  }
  constexpr no_answer why_none(time::instant now, no_answer otherwise) const noexcept {
    if (!bytes_)
      return no_answer::nothing_yet;
    if (!sentence_at_.has)
      return no_answer::no_sentence;
    return fresh(sentence_at_, now) ? otherwise : no_answer::silent;
  }

  // Reads one sentence. True when it begins a new set.
  constexpr bool take(const sentence& framed, time::instant now) noexcept;
  // A sentence of `kind` with this time of day: whether it begins a new set.
  constexpr bool opens(opener kind, const std::optional<utc_time>& of_day,
                       time::instant now) noexcept {
    const std::int64_t key =
        of_day ? static_cast<std::int64_t>(of_day->second_of_day()) * 1'000'000'000 +
                     of_day->nanoseconds()
               : -1;
    const bool news = key >= 0 ? key != set_key_ : set_key_ >= 0 || kind == opener_;
    if (!news && opener_ != opener::none)
      return false;
    opener_ = kind;
    set_key_ = key;
    set_at_ = now;
    return true;
  }
  constexpr void take_place(const std::optional<coordinate>& lat,
                            const std::optional<coordinate>& lon, time::instant now) noexcept {
    if (!lat || !lon)
      return;
    latitude_ = degrees(*lat);
    longitude_ = degrees(*lon);
    if (!fresh(fix_at_, now))
      fix_since_ = {true, now};
    fix_at_ = {true, now};
    long_fix_ = long_fix_ || since(fix_since_, now) >= leap_page_s;
  }
  constexpr void take_time(const civil_date& date, const utc_time& of_day) noexcept;

  static constexpr double number(const decimal& sent) noexcept {
    double v = static_cast<double>(sent.units);
    for (std::uint8_t i = 0; i < sent.scale; ++i)
      v /= 10;
    return v;
  }
  static constexpr void keep(const std::optional<decimal>& sent, double& value, stamp& at,
                             time::instant now, double unit = 1) noexcept {
    at = {sent.has_value(), now};
    if (sent)
      value = number(*sent) * unit;
  }
  // The square root, by Newton's method from above.
  static constexpr double root(double of) noexcept {
    if (!(of > 0))
      return 0;
    double x = of > 1 ? of : 1;
    for (double next = (x + of / x) / 2; next < x; next = (x + of / x) / 2)
      x = next;
    return x;
  }

  // How far `b` is ahead of what `a` says for its moment, in seconds.
  static constexpr double ahead_of(const reading& a, const reading& b) noexcept {
    return static_cast<double>(b.tai - a.tai) +
           static_cast<double>(b.ns - a.ns - (b.at - a.at).ns) / 1e9;
  }
  constexpr bool agree(const reading& a, const reading& b) const noexcept;
  // Goes on from `next`, or counts it as one that disagrees.
  constexpr void settle(const reading& next) noexcept;

  receiver_config config_;
  basic_framer<256> framer_; // $PSTM sentences are longer than the standard's 82
  time::instant newest_{};   // the latest `now`
  std::uint64_t went_back_ = 0;
  stamp sentence_at_;
  bool started_ = false; // newest_ is set
  bool bytes_ = false;   // something has come

  // The set of sentences that one second's state comes in.
  opener opener_ = opener::none;
  std::int64_t set_key_ = -1; // its time of day in ns, -1 when it has none
  time::instant set_at_{};

  stamp fix_at_;          // of the newest position
  stamp fix_since_;       // of the first one without a gap of `keeps_for`
  bool long_fix_ = false; // there has been a fix for leap_page_s
  leap_state leap_state_ = leap_state::unsaid;
  double latitude_ = 0, longitude_ = 0;
  double height_ = 0, kmh_ = 0, course_ = 0, hdop_ = 0, own_error_m_ = 0;
  stamp height_at_, speed_at_, course_at_, hdop_at_, own_error_at_;

  stamp named_; // the newest second that sentences named
  std::int64_t named_tai_ = 0, named_ns_ = 0;
  caught_pulse pulse_;
  std::optional<reading> time_; // what time() goes on from
  reading other_;               // the newest of those that disagree with it
  int disagreeing_ = 0;         // how many in a row, which agree with each other
  double doubt_ = 0;            // the furthest that one of them was from time_, in seconds
  std::optional<timebase::offset> jumped_;
};

} // namespace vtr::nmea

#include <vtr/nmea/detail/receiver_impl.hpp> // IWYU pragma: export
