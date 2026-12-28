// Operations (decision 0244): what a log line that evolves is made of. An operation is a
// `start` record (its label), any number of `progress` records (its state now) and one end
// (`done`, `failed` or `cancelled`: its result), tied by an id; every one of them also
// carries the operation's parent's id and the instant it started (record::op_id, parent,
// started), so a renderer draws it from its records alone, even one whose start a full
// ring dropped.
//
//   auto query = lg.start<log::cat::ntp, "query {server}">(server);
//   query.progress<"request sent">();
//   query.done<"offset {offset}">(offset);    // or query.failed<"no reply">()
//
// What it waits on now (decision 0244 amendment A4) is a wait, with a deadline or an amount,
// and its end:
//
//   lookup.wait<"answer from {server}">(retry_at, server);
//   lookup.waited();
//
// The logger's start() returns the token; it is move-only, allocates nothing and lives
// where the caller keeps it (a coroutine frame, a connection's state). Its destructor ends
// an operation nothing ended as `cancelled`, so an exception or a stopped coroutine leaves
// no line open. A closed token (ended, moved from, default-constructed, or started while
// its category was off at run time) ignores every call.
//
// Filtering (decision 0244 items 5 and 7): the start's level and category decide. Compiled
// out, the token is an empty type and every call on it is nothing (no clock read, no copy);
// off at run time, it is closed (one branch per call). The progress and end records of an
// open operation are written whatever the level is by then, so an operation started while
// its category was on always ends.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/log/message.hpp>
#include <vtr/log/record.hpp>
#include <vtr/time/time.hpp>

namespace vtr::log {

// An operation's id, as a child's start names its parent (0: none).
struct op_id {
  std::uint32_t value = 0;
  constexpr bool operator==(const op_id&) const = default;
};

// The level a `failed` is written at by default: warning, or the start's when higher.
constexpr level failed_level(level start) noexcept {
  return start > level::warning ? start : level::warning;
}

// An open operation's parts, for a token that crosses a seam that cannot name its type (a
// context and a function pointer): operation::release() gives them, logger::resume() makes
// the token again. An id of 0: no open operation.
struct op_parts {
  std::uint32_t id = 0;
  std::uint32_t parent = 0;
  time::instant started{};
};

// What the logger stamps into an operation's record (logger::push): the id, the parent, the
// start and the record's own instant.
struct op_stamp {
  std::uint32_t id;
  std::uint32_t parent;
  time::instant started;
  time::instant at;
};

// The token of one operation of `Logger` at level L in category C (the header comment).
// `Active` is the compile-time filter's answer: false gives the empty type below.
template <class Logger, level L, category C, bool Active = Logger::template active<L, C>>
class operation {
public:
  // A closed token: every call is ignored.
  operation() noexcept = default;
  operation(operation&& other) noexcept
      : lg_(std::exchange(other.lg_, nullptr)), started_(other.started_), id_(other.id_),
        parent_(other.parent_) {}
  // Ends the operation this one held as cancelled, then takes `other`'s.
  operation& operator=(operation&& other) noexcept {
    if (this != &other) {
      cancel();
      lg_ = std::exchange(other.lg_, nullptr);
      started_ = other.started_;
      id_ = other.id_;
      parent_ = other.parent_;
    }
    return *this;
  }
  operation(const operation&) = delete;
  operation& operator=(const operation&) = delete;
  ~operation() { cancel(); }

  // The id its children's starts name as their parent; kept after the end, 0 when the
  // token never held an open operation.
  [[nodiscard]] op_id id() const noexcept { return {id_}; }
  // Whether it is open: its records are written.
  [[nodiscard]] bool open() const noexcept { return lg_ != nullptr; }
  // When it started (the instant of its start record); unset while it never was open.
  [[nodiscard]] time::instant started() const noexcept { return started_; }

  // A `progress` record: the operation's state now ("request sent").
  template <message_text S, field_arg... A>
  [[gnu::always_inline]] void progress(const A&... args) noexcept {
    write<kind::progress, L, S>(args...);
  }
  // A status (decision 0244 amendment A2): a progress record stating the operation's state
  // now ("HTTP/1.1 · 3 requests"), not a step in it. A sink that draws a line per operation
  // (canvas's zoned display) shows it as a progress; the sinks that print a line per record
  // (the console, and the sinks that print its lines: text_grid's, the web host's live log)
  // leave it out.
  template <message_text S, field_arg... A>
  [[gnu::always_inline]] void status(const A&... args) noexcept {
    write<kind::progress, L, S, true>(args...);
  }
  // An aside: a progress record the console and text_grid's log sink leave out, which the
  // sinks that keep every record (the web host's live log, canvas's zoned display) show
  // ("acked at 82.000 ms", after a request's end). For a step too frequent for the console's
  // reader that a feed's or a display's reader still wants.
  template <message_text S, field_arg... A>
  [[gnu::always_inline]] void aside(const A&... args) noexcept {
    write<kind::progress, L, S, false, true>(args...);
  }
  // A wait (decision 0244 amendment A4): what the operation waits on now, named as its
  // reader would ("DNS answer from {server}"), until `until` on the logger's clock: the
  // deadline of the timer actually armed. The record carries the time left at its instant
  // (record::wait_left), so a sink that draws the line counts down at each paint with no
  // record more. An aside marked site::wait: the console and text_grid's log sink leave it
  // out. One per wait, not per stall: a second call names another wait (another server,
  // the next retransmission's deadline).
  template <message_text S, field_arg... A>
  [[gnu::always_inline]] void wait(time::instant until, const A&... args) noexcept {
    static_assert(site_of<L, C, S, kind::progress, false, true, wait_mark::until>.field_count ==
                      sizeof...(A),
                  "one argument per {placeholder} in the message");
    if (lg_ != nullptr) {
      const time::instant now = lg_->clock().now();
      lg_->push(site_of<L, C, S, kind::progress, false, true, wait_mark::until>,
                op_stamp{id_, parent_, started_, now}, args..., until - now);
    }
  }
  // A wait with no deadline: what it waits for is an amount the message names ("window 0,
  // {queued} queued").
  template <message_text S, field_arg... A>
  [[gnu::always_inline]] void wait(const A&... args) noexcept {
    write<kind::progress, L, S, false, true, wait_mark::amount>(args...);
  }
  // The operation's wait is over: it resumed. A sink that shows the wait drops it then, and
  // at the operation's next progress or end too.
  [[gnu::always_inline]] void waited() noexcept {
    write<kind::progress, L, "resumed", false, true, wait_mark::over>();
  }
  // The `done` end, at the start's level or at E (a colour, not a filter).
  template <message_text S, field_arg... A>
  [[gnu::always_inline]] void done(const A&... args) noexcept {
    end<kind::done, L, S>(args...);
  }
  template <level E, message_text S, field_arg... A>
  [[gnu::always_inline]] void done(const A&... args) noexcept {
    end<kind::done, E, S>(args...);
  }
  // The `failed` end, at failed_level(L) or at E.
  template <message_text S, field_arg... A>
  [[gnu::always_inline]] void failed(const A&... args) noexcept {
    end<kind::failed, failed_level(L), S>(args...);
  }
  template <level E, message_text S, field_arg... A>
  [[gnu::always_inline]] void failed(const A&... args) noexcept {
    end<kind::failed, E, S>(args...);
  }
  // Ends it as `cancelled` now (what the destructor does).
  void cancel() noexcept {
    if (lg_ != nullptr)
      end<kind::cancelled, L, "cancelled">();
  }
  // Closes the token without an end and gives the open operation's parts (op_parts), which
  // the logger's resume() makes a token again; a closed token gives id 0. Whoever holds the
  // parts owes the operation its end: parts dropped leave its line open.
  [[nodiscard]] op_parts release() noexcept {
    if (lg_ == nullptr)
      return {};
    lg_ = nullptr;
    return {id_, parent_, started_};
  }

private:
  friend Logger;
  operation(Logger* lg, std::uint32_t id, std::uint32_t parent, time::instant started) noexcept
      : lg_(lg), started_(started), id_(id), parent_(parent) {}

  template <kind K, level E, message_text S, bool Quiet = false, bool Aside = false,
            wait_mark W = wait_mark::none, class... A>
  void write(const A&... args) noexcept {
    static_assert(site_of<E, C, S, K, Quiet, Aside, W>.field_count == sizeof...(A),
                  "one argument per {placeholder} in the message");
    if (lg_ != nullptr)
      lg_->push(site_of<E, C, S, K, Quiet, Aside, W>,
                op_stamp{id_, parent_, started_, lg_->clock().now()}, args...);
  }
  template <kind K, level E, message_text S, class... A>
  void end(const A&... args) noexcept {
    write<K, E, S>(args...);
    lg_ = nullptr;
  }

  Logger* lg_ = nullptr;     // null: closed; set by the logger's start, cleared by an end
  time::instant started_{};  // the start record's instant
  std::uint32_t id_ = 0;     // the logger's id for it (never 0 once started)
  std::uint32_t parent_ = 0; // the parent's id, 0 for none
};

// The token of an operation the compile-time filter removed: empty, every call nothing.
template <class Logger, level L, category C>
class operation<Logger, L, C, false> {
public:
  [[nodiscard]] static constexpr op_id id() noexcept { return {}; }
  [[nodiscard]] static constexpr bool open() noexcept { return false; }
  [[nodiscard]] static constexpr time::instant started() noexcept { return {}; }
  template <message_text S, field_arg... A>
  [[gnu::always_inline]] void progress(const A&... /*args*/) const noexcept {
    static_assert(site_of<L, C, S, kind::progress>.field_count == sizeof...(A),
                  "one argument per {placeholder} in the message");
  }
  template <message_text S, field_arg... A>
  [[gnu::always_inline]] void status(const A&... /*args*/) const noexcept {
    static_assert(site_of<L, C, S, kind::progress, true>.field_count == sizeof...(A),
                  "one argument per {placeholder} in the message");
  }
  template <message_text S, field_arg... A>
  [[gnu::always_inline]] void aside(const A&... /*args*/) const noexcept {
    static_assert(site_of<L, C, S, kind::progress, false, true>.field_count == sizeof...(A),
                  "one argument per {placeholder} in the message");
  }
  template <message_text S, field_arg... A>
  [[gnu::always_inline]] void wait(time::instant /*until*/, const A&... /*args*/) const noexcept {
    static_assert(site_of<L, C, S, kind::progress, false, true, wait_mark::until>.field_count ==
                      sizeof...(A),
                  "one argument per {placeholder} in the message");
  }
  template <message_text S, field_arg... A>
  [[gnu::always_inline]] void wait(const A&... /*args*/) const noexcept {
    static_assert(site_of<L, C, S, kind::progress, false, true, wait_mark::amount>.field_count ==
                      sizeof...(A),
                  "one argument per {placeholder} in the message");
  }
  void waited() const noexcept {}
  template <message_text S, field_arg... A>
  [[gnu::always_inline]] void done(const A&... /*args*/) const noexcept {
    static_assert(site_of<L, C, S, kind::done>.field_count == sizeof...(A),
                  "one argument per {placeholder} in the message");
  }
  template <level E, message_text S, field_arg... A>
  [[gnu::always_inline]] void done(const A&... /*args*/) const noexcept {
    static_assert(site_of<E, C, S, kind::done>.field_count == sizeof...(A),
                  "one argument per {placeholder} in the message");
  }
  template <message_text S, field_arg... A>
  [[gnu::always_inline]] void failed(const A&... /*args*/) const noexcept {
    static_assert(site_of<L, C, S, kind::failed>.field_count == sizeof...(A),
                  "one argument per {placeholder} in the message");
  }
  template <level E, message_text S, field_arg... A>
  [[gnu::always_inline]] void failed(const A&... /*args*/) const noexcept {
    static_assert(site_of<E, C, S, kind::failed>.field_count == sizeof...(A),
                  "one argument per {placeholder} in the message");
  }
  void cancel() const noexcept {}
  [[nodiscard]] static constexpr op_parts release() noexcept { return {}; }
};

} // namespace vtr::log
