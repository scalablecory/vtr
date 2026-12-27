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
//   level_slots      run-time levels (decision 0244 item 6): a table of this many minimum
//                    levels, one per category id below it, which set_level changes while
//                    the program runs; a kept call then makes one compare against its
//                    category's. 0 (the default): no table, no compare. With slots, a call
//                    in a category whose id is not below level_slots does not compile.
//
// Operations (vtr/log/operation.hpp, decision 0244): start() returns a token whose
// progress and end records are tied to the start by an id, a parent and the start's instant.
//
// Threads: each core logs only from task context on that core (interrupt handlers do not
// log); one drain, on core 0, consumes. With `cores` above 1 the rings are SPSC and the
// drain merges them by instant, ties by core; records already published are merged, a
// record another core publishes later than one already written is written when found.
#pragma once

#include <atomic>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/io/cancel.hpp>
#include <vtr/log/message.hpp>
#include <vtr/log/operation.hpp>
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
  static constexpr std::size_t level_slots = 0;
};

// Whether configuration C's values are usable: `ring_records` a power of two of at least
// 2, `cores` 1 to 255, `remote_poll` and `failure_pause` above zero, `level_slots` at most
// 65536. A logger refuses any other at compile time.
template <std::derived_from<config> C>
constexpr bool valid(const C&) noexcept {
  return C::ring_records >= 2 && std::has_single_bit(C::ring_records) && C::cores >= 1 &&
         C::cores <= 255 && C::remote_poll > time::duration::zero() &&
         C::failure_pause > time::duration::zero() && C::level_slots <= 0x10000;
}

// The run-time minimum levels of a logger with `N` level slots (Config::level_slots), one
// byte per category id below N: a level's value, or `off` (above every level). `Shared`
// (multicore): relaxed atomic bytes, which any core reads and the setter's core writes.
template <std::size_t N, bool Shared, level Initial>
class level_table {
  template <class T>
  using cell = std::conditional_t<Shared, std::atomic<T>, T>;

public:
  static constexpr std::uint8_t off = static_cast<std::uint8_t>(level::error) + 1;

  level_table() noexcept {
    for (cell<std::uint8_t>& each : min_)
      store(each, static_cast<std::uint8_t>(Initial));
  }
  // Whether a record at `lvl` in category `id` (below N) is made now.
  [[nodiscard]] bool allows(std::uint16_t id, level lvl) const noexcept {
    return static_cast<std::uint8_t>(lvl) >= load(min_[id]);
  }
  // The minimum of category `id` (below N): a level's value or `off`.
  [[nodiscard]] std::uint8_t get(std::uint16_t id) const noexcept { return load(min_[id]); }
  void set(std::uint16_t id, std::uint8_t min) noexcept { store(min_[id], min); }

private:
  static std::uint8_t load(const cell<std::uint8_t>& c) noexcept {
    if constexpr (Shared)
      return c.load(std::memory_order_relaxed);
    else
      return c;
  }
  static void store(cell<std::uint8_t>& c, std::uint8_t v) noexcept {
    if constexpr (Shared)
      c.store(v, std::memory_order_relaxed);
    else
      c = v;
  }

  cell<std::uint8_t> min_[N]; // per category id; changed by set
};
// No level slots: no table.
template <bool Shared, level Initial>
class level_table<0, Shared, Initial> {};

// What a logger has done since construction.
struct logger_stats {
  std::uint64_t written = 0;       // records the drain handed to the sinks (warnings included)
  std::uint64_t dropped = 0;       // records refused by a full ring, every core
  std::uint64_t drop_reports = 0;  // drop warnings the drain wrote
  std::uint64_t sink_failures = 0; // sends a sending sink threw from
};

// The site of the drop warning (decision 0108 item 21).
inline constexpr const site& drop_site =
    site_of<level::warning, cat::log, "dropped {records} records on core {core}", kind::drops>;

// Declared for the tests only, which define it to set a logger's operation counters.
template <class>
struct logger_test_access;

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
    if constexpr (active<L, C>) {
      if (!on_now<L, C>())
        return;
      push(site_of<L, C, S>, no_stamp{}, args...);
    }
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

  // An event that is an aside (site::aside, as operation::aside's progress is) stamped `when`,
  // not now: a step that happened before it could be recorded (one the platform took before
  // the logger was built), or one stamped with the instant it happened. The console and
  // text_grid's log sink leave it out; the sinks that keep every record (the web host's live
  // log, canvas's zoned display) show it. A ring keeps the order of its pushes, so a record
  // stamped earlier than the one pushed before it is written after that one.
  template <level L, category C, message_text S, field_arg... A>
  [[gnu::always_inline]] void aside_at(time::instant when, const A&... args) noexcept {
    static_assert(site_of<L, C, S, kind::event, false, true>.field_count == sizeof...(A),
                  "one argument per {placeholder} in the message");
    if constexpr (active<L, C>) {
      if (!on_now<L, C>())
        return;
      push(site_of<L, C, S, kind::event, false, true>, at_stamp{when}, args...);
    }
  }

  // An operation's token at level L (info by default) in category C, after its `start`
  // record, whose message S is its label (vtr/log/operation.hpp): with no parent, or
  // under `parent` (another operation's id()). At most max_fields - 1 placeholders.
  template <level L, category C, message_text S, field_arg... A>
  [[gnu::always_inline]] operation<logger, L, C> start(op_id parent, const A&... args) noexcept {
    static_assert(site_of<L, C, S, kind::start>.field_count == sizeof...(A),
                  "one argument per {placeholder} in the message");
    if constexpr (active<L, C>) {
      if (!on_now<L, C>())
        return {};
      const time::instant now = clock_.now();
      const std::uint32_t id = next_id();
      push(site_of<L, C, S, kind::start>, op_stamp{id, parent.value, now, now}, args...);
      return operation<logger, L, C>(this, id, parent.value, now);
    } else {
      return {};
    }
  }
  template <level L, category C, message_text S, field_arg... A>
  [[gnu::always_inline]] operation<logger, L, C> start(const A&... args) noexcept {
    return start<L, C, S>(op_id{}, args...);
  }
  template <category C, message_text S, field_arg... A>
  [[gnu::always_inline]] operation<logger, level::info, C> start(op_id parent,
                                                                 const A&... args) noexcept {
    return start<level::info, C, S>(parent, args...);
  }
  template <category C, message_text S, field_arg... A>
  [[gnu::always_inline]] operation<logger, level::info, C> start(const A&... args) noexcept {
    return start<level::info, C, S>(op_id{}, args...);
  }

  // The token of the open operation `parts` describe (operation::release), at level L in
  // category C as it was started; closed when the parts' id is 0. Not filtered again: an
  // operation started while on ends whatever the level is now.
  template <level L, category C>
  [[nodiscard]] operation<logger, L, C> resume(const op_parts& parts) noexcept {
    if constexpr (active<L, C>) {
      if (parts.id == 0)
        return {};
      return operation<logger, L, C>(this, parts.id, parts.parent, parts.started);
    } else {
      return {};
    }
  }

  // Run-time levels (Config::level_slots above 0; decision 0244 item 6). From now on records
  // of category `which` below `min` are not made (those in the rings stay); set_off makes
  // none of `which`, set_all sets every slot. Each returns false, changing nothing, when
  // `which`'s id has no slot. On one core at a time (with several, the bytes are relaxed
  // atomics: a call on another core sees the change soon, not at once).
  bool set_level(const category& which, level min) noexcept
    requires(Config::level_slots > 0)
  {
    return set_slot(which, static_cast<std::uint8_t>(min));
  }
  bool set_off(const category& which) noexcept
    requires(Config::level_slots > 0)
  {
    return set_slot(which, levels_type::off);
  }
  void set_all(level min) noexcept
    requires(Config::level_slots > 0)
  {
    for (std::size_t id = 0; id < Config::level_slots; ++id)
      levels_.set(static_cast<std::uint16_t>(id), static_cast<std::uint8_t>(min));
  }
  // Category `which`'s minimum level now: nullopt when it is off or has no slot.
  [[nodiscard]] std::optional<level> level_of(const category& which) const noexcept
    requires(Config::level_slots > 0)
  {
    if (which.id >= Config::level_slots || levels_.get(which.id) == levels_type::off)
      return std::nullopt;
    return static_cast<level>(levels_.get(which.id));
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
  template <class, level, category, bool>
  friend class operation;
  template <class>
  friend struct logger_test_access; // the tests' reach into the id counters
  using levels_type = level_table<Config::level_slots, (cores > 1), Config::min_level>;
  // What an event's push stamps: nothing (the record's instant is read after its slot).
  struct no_stamp {};
  // What aside_at's push stamps: the instant it was given.
  struct at_stamp {
    time::instant at;
  };

  static std::size_t calling_core() noexcept {
    if constexpr (cores > 1)
      return Config::core();
    else
      return 0;
  }
  // The run-time filter for a call the compile-time one kept: true without level slots.
  template <level L, category C>
  [[gnu::always_inline]] bool on_now() const noexcept {
    if constexpr (Config::level_slots > 0) {
      static_assert(C.id < Config::level_slots,
                    "a category's id is below Config::level_slots when the logger has slots");
      return levels_.allows(C.id, L);
    } else {
      return true;
    }
  }
  bool set_slot(const category& c, std::uint8_t min) noexcept {
    if (c.id >= Config::level_slots)
      return false;
    levels_.set(c.id, min);
    return true;
  }
  // The next operation id on the calling core (decision 0244 item 3): never 0.
  std::uint32_t next_id() noexcept;
  // Puts a record of `where` in the calling core's ring: an event (`no_stamp`, or `at_stamp`
  // at its instant) or an operation's record (`op_stamp`).
  template <class Stamp, class... A>
  void push(const site& where, const Stamp& stamp, const A&... args) noexcept;
  // Builds the warning for `count` drops on `core` at `at` in warning_, for next().
  const record* drop_warning(std::size_t core, time::instant at, std::uint64_t count) noexcept;

  time::clock_ref clock_;
  Sinks sinks_;
  ring_type rings_[cores];
  io::cancel_source* waker_ = nullptr; // set by the drain while it waits; core 0's only
  record warning_;                     // the drop warning next() returns, built in place
  std::uint8_t taken_ = 0;             // the ring next() took from
  std::uint32_t started_[cores] = {};  // per core: operations started there (next_id)
  std::uint64_t warning_count_ = 0;    // nonzero: next() returned warning_, for this many drops
  logger_stats stats_;                 // the drain's counters (dropped is summed in stats())
  [[no_unique_address]] levels_type levels_; // the run-time levels; set_level changes them
};

} // namespace vtr::log

#include <vtr/log/detail/logger_impl.hpp>
