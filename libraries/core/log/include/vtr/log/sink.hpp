// Sinks (decision 0108 item 22): where the drain writes records. A sink is one of
//   - a writing sink: `void write(const log::record&) noexcept`, called by the drain; it
//     does its output at once (the console, the display's grid, a recording) and never
//     suspends;
//   - a sending sink: `vtr::task<void> send(const log::record&, io::cancel_token)`, for a
//     sink with I/O of its own (a syslog, OTLP or Application Insights exporter). The
//     drain awaits it; the record stays valid until the send completes. What it throws
//     the drain counts (`logger_stats::sink_failures`) and pauses after, then goes on
//     with the next record: one failed send loses that record for that sink only.
// A type that has both is a writing sink. Several sinks are `log::sinks<A, B, ...>`, which
// the drain writes in order; an element may be a reference (`sinks<console&>`), so a
// sink can live where its owner wants. `log::sinks<>` is no sink: a logger with it
// compiles every call site to nothing.
#pragma once

#include <concepts>
#include <cstddef>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/log/record.hpp>

namespace vtr::log {

// A sink that writes a record at once and cannot fail.
template <class S>
concept writing_sink = requires(S& s, const record& r) {
  { s.write(r) } noexcept -> std::same_as<void>;
};

// A sink whose output is I/O the drain awaits.
template <class S>
concept sending_sink = requires(S& s, const record& r, io::cancel_token stop) {
  { s.send(r, stop) } -> std::same_as<vtr::task<void>>;
};

// Either kind of sink.
template <class S>
concept sink = writing_sink<S> || sending_sink<S>;

// The sinks one logger writes, in order. Static composition: a tuple, no type erasure.
template <class... S>
  requires(sink<std::remove_reference_t<S>> && ...)
class sinks {
public:
  static constexpr std::size_t count = sizeof...(S);
  // True when the drain may have to suspend for a sink.
  static constexpr bool any_sending = (!writing_sink<std::remove_reference_t<S>> || ...);

  template <class... A>
    requires(sizeof...(A) == count && count > 0 &&
             !(std::same_as<std::remove_cvref_t<A>, sinks> || ...))
  explicit constexpr sinks(A&&... each) noexcept((std::is_nothrow_constructible_v<S, A&&> && ...))
      : sinks_(std::forward<A>(each)...) {}
  constexpr sinks() noexcept
    requires(count == 0)
  = default;

  template <std::size_t I>
  [[nodiscard]] constexpr auto& get() noexcept {
    return std::get<I>(sinks_);
  }
  template <std::size_t I>
  [[nodiscard]] constexpr bool is_sending() const noexcept {
    return !writing_sink<std::remove_reference_t<std::tuple_element_t<I, std::tuple<S...>>>>;
  }

  // Writes `r` to every writing sink, in order (the drain's path when none sends).
  void write_all(const record& r) noexcept
    requires(!any_sending)
  {
    std::apply([&r](auto&... s) noexcept { (s.write(r), ...); }, sinks_);
  }

  // Sink `i`'s part for `r`: a writing sink writes and the result is an empty task; a
  // sending sink returns its send, for the drain to await. For the drain only.
  vtr::task<void> deliver(std::size_t i, const record& r, io::cancel_token stop) {
    vtr::task<void> pending;
    deliver_at(i, r, stop, pending, std::index_sequence_for<S...>{});
    return pending;
  }

private:
  template <std::size_t... I>
  void deliver_at(std::size_t i, const record& r, io::cancel_token stop, vtr::task<void>& out,
                  std::index_sequence<I...>) {
    (deliver_one<I>(i, r, stop, out), ...);
  }
  template <std::size_t I>
  void deliver_one(std::size_t i, const record& r, io::cancel_token stop, vtr::task<void>& out) {
    if (i != I)
      return;
    auto& s = std::get<I>(sinks_);
    if constexpr (writing_sink<std::remove_reference_t<decltype(s)>>)
      s.write(r);
    else
      out = s.send(r, stop);
  }

  std::tuple<S...> sinks_;
};

} // namespace vtr::log
