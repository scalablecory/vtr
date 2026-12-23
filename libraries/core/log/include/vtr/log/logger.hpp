// The logger (decision 0108 items 20 to 22): call sites put records in their core's ring;
// the drain (vtr/log/drain.hpp, or drain_some below) takes them out and writes the sinks.
//
//   log::logger<my_config, log::sinks<console>> lg(clock, log::sinks<console>(console{...}));
//   lg.info<log::cat::dhcp, "lease {addr} for {lease_s}s">(addr, seconds);
//
// A call never blocks, never fails and never throws: it reads the clock, copies its
// arguments into the ring's next slot, and returns; when the ring is full the record is
// dropped and counted, and the drain reports the count where the gap is (a `log` warning,
// "dropped {records} records on core {core}", before the next record from that core, or,
// when no record follows, as soon as the drain finds every ring empty, at that instant).
//
// Compile-time filtering: a call whose level is below `Config::min_level`, whose category
// `Config::enabled<C>` refuses, or that goes to `log::sinks<>`, is `if constexpr`'d away:
// no clock read, no copy, no code (the `log_call_site_footprint` gate). Its arguments are
// still evaluated, as any function's are: pass values, not computations.
//
// Config: derive from `log::config` and override what differs.
//   min_level        the lowest level kept
//   enabled<C>       false compiles category C out
//   ring_records     records per core's ring (a power of two)
//   cores            rings, one per core; 1 is the single-core form, with no atomics
//   core()           the calling core's index, below `cores` (multicore only)
//   remote_poll      multicore: how often an idle drain looks at the other cores' rings
//                    (only core 0's records wake it)
//   failure_pause    how long the drain waits after a sending sink's send throws
//
// Threads: each core logs only from task context on that core (interrupt handlers do not
// log); one drain, on core 0, consumes. With `cores` above 1 the rings are SPSC and the
// drain merges them by instant, ties by core; records already published are merged, a
// record another core publishes later than one already written is written when found.
#pragma once

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/io/cancel.hpp>
#include <vtr/log/message.hpp>
#include <vtr/log/record.hpp>
#include <vtr/log/ring.hpp>
#include <vtr/log/sink.hpp>
#include <vtr/time/time.hpp>

namespace vtr::log {

// The defaults; a configuration derives from it.
struct config {
  static constexpr level min_level = level::info;
  template <category C>
  static constexpr bool enabled = true;
  static constexpr std::size_t ring_records = 64;
  static constexpr std::size_t cores = 1;
  static std::size_t core() noexcept { return 0; }
  static constexpr time::duration remote_poll = time::milliseconds(50);
  static constexpr time::duration failure_pause = time::milliseconds(100);
};

// Whether configuration C's values are usable: `ring_records` a power of two of at least
// 2, `cores` 1 to 255, `remote_poll` and `failure_pause` above zero. A logger refuses
// any other at compile time.
template <std::derived_from<config> C>
constexpr bool valid(const C&) noexcept {
  return C::ring_records >= 2 && std::has_single_bit(C::ring_records) && C::cores >= 1 &&
         C::cores <= 255 && C::remote_poll > time::duration::zero() &&
         C::failure_pause > time::duration::zero();
}

// What a logger has done since construction.
struct logger_stats {
  std::uint64_t written = 0;       // records the drain handed to the sinks (warnings included)
  std::uint64_t dropped = 0;       // records refused by a full ring, every core
  std::uint64_t drop_reports = 0;  // drop warnings the drain wrote
  std::uint64_t sink_failures = 0; // sends a sending sink threw from
};

// The site of the drop warning (decision 0108 item 21).
inline constexpr const site& drop_site =
    site_of<level::warning, cat::log, "dropped {records} records on core {core}">;

// Call sites log into it; its drain writes `Sinks` (a log::sinks<...>); `Config` as the
// header comment says.
template <class Config, class Sinks>
class logger {
public:
  static constexpr std::size_t cores = Config::cores;
  static_assert(valid(Config{}), "an invalid log configuration (log::valid says which values)");
  using ring_type = ring<Config::ring_records, (cores > 1)>;
  using config_type = Config;
  using sinks_type = Sinks;

  // Whether a call at level L in category C makes a record.
  template <level L, category C>
  static constexpr bool active =
      (Sinks::count > 0) && (L >= Config::min_level) && Config::template enabled<C>;

  // `clock` stamps records; it must outlive the logger.
  logger(time::clock_ref clock, Sinks targets) noexcept
      : clock_(clock), sinks_(std::move(targets)) {}
  logger(const logger&) = delete;
  logger& operator=(const logger&) = delete;

  // A record at level L, category C, message S, with one argument per placeholder
  // (field types: vtr/log/message.hpp). noexcept: logging never fails the caller.
  template <level L, category C, message_text S, field_arg... A>
  [[gnu::always_inline]] void at(const A&... args) noexcept {
    static_assert(site_of<L, C, S>.field_count == sizeof...(A),
                  "one argument per {placeholder} in the message");
    if constexpr (active<L, C>)
      push(site_of<L, C, S>, args...);
  }
  template <category C, message_text S, field_arg... A>
  [[gnu::always_inline]] void debug(const A&... args) noexcept {
    at<level::debug, C, S>(args...);
  }
  template <category C, message_text S, field_arg... A>
  [[gnu::always_inline]] void info(const A&... args) noexcept {
    at<level::info, C, S>(args...);
  }
  template <category C, message_text S, field_arg... A>
  [[gnu::always_inline]] void notice(const A&... args) noexcept {
    at<level::notice, C, S>(args...);
  }
  template <category C, message_text S, field_arg... A>
  [[gnu::always_inline]] void warning(const A&... args) noexcept {
    at<level::warning, C, S>(args...);
  }
  template <category C, message_text S, field_arg... A>
  [[gnu::always_inline]] void error(const A&... args) noexcept {
    at<level::error, C, S>(args...);
  }

  // A group: records a caller logs one after another as one entry (a list over several
  // lines) are written whole or not at all when it asks room() first and, when the room is
  // less than the group, refuses the group with refuse(count) instead of logging it. Both
  // are called as a call site is, on the calling core. With one core nothing comes between
  // a group's records, which the caller makes with no suspension between; with several,
  // another core's record of the same instant may.
  // How many records the calling core's ring takes now (it only grows until this core
  // logs again).
  [[nodiscard]] std::size_t room() const noexcept { return rings_[calling_core()].room(); }
  // Counts `count` records refused on the calling core, which the drain reports as drops
  // where the group would have been.
  void refuse(std::size_t count) noexcept { rings_[calling_core()].drop(count); }

  // Writes up to `max` records to the sinks, on core 0, and returns how many it wrote. For
  // a logger whose sinks all write (no sending sink): a test, a shutdown flush, or a host
  // without a drain task.
  std::size_t drain_some(std::size_t max) noexcept
    requires(!Sinks::any_sending)
  {
    std::size_t n = 0;
    for (; n < max; ++n) {
      const record* r = next();
      if (r == nullptr)
        break;
      sinks_.write_all(*r);
      consume();
    }
    return n;
  }

  // The next record to write, merged across cores (a drop warning first when one is due),
  // or null when every ring is empty; it stays valid until consume(). For the drain only.
  const record* next() noexcept;
  // Takes the record next() returned out of its ring. For the drain only.
  void consume() noexcept;
  // The drain's wake-up: while it waits with every ring empty, a record committed on core
  // 0 requests cancellation of `src` (null: none). For the drain only.
  void set_waker(io::cancel_source* src) noexcept { waker_ = src; }
  // For the drain only.
  void count_sink_failure() noexcept { ++stats_.sink_failures; }

  [[nodiscard]] logger_stats stats() const noexcept {
    logger_stats s = stats_;
    for (const ring_type& r : rings_)
      s.dropped += r.dropped();
    return s;
  }
  [[nodiscard]] Sinks& sinks() noexcept { return sinks_; }
  [[nodiscard]] time::clock_ref clock() const noexcept { return clock_; }

private:
  static std::size_t calling_core() noexcept {
    if constexpr (cores > 1)
      return Config::core();
    else
      return 0;
  }
  template <class... A>
  void push(const site& where, const A&... args) noexcept;
  // Builds the warning for `count` drops on `core` at `at` in warning_, for next().
  const record* drop_warning(std::size_t core, time::instant at, std::uint64_t count) noexcept;

  time::clock_ref clock_;
  Sinks sinks_;
  ring_type rings_[cores];
  io::cancel_source* waker_ = nullptr; // set by the drain while it waits; core 0's only
  record warning_;                     // the drop warning next() returns, built in place
  std::uint8_t taken_ = 0;             // the ring next() took from
  std::uint64_t warning_count_ = 0;    // nonzero: next() returned warning_, for this many drops
  logger_stats stats_;                 // the drain's counters (dropped is summed in stats())
};

} // namespace vtr::log

#include <vtr/log/detail/logger_impl.hpp>
