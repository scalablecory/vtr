// Telemetry: counters and gauges, composed at compile time and written as text into a string
// or through a caller-supplied sink (stderr on Linux, the serial console on bare metal).
// Nothing is registered globally and nothing runs unless the composition asks for a dump.
//
// Text format, version 3 (stable: the soak tools and /stats readers parse it; version 2
// added the peak kind, so a version 1 reader sees a peak line as unknown, never as a
// counter; version 3 added the sign, which only a gauge has):
//   <group>.<name> <value>\n          a counter: only grows while the program runs
//   <group>.<name> <value> gauge\n    a gauge: a level that rises and falls
//   <group>.<name> -<value> gauge\n   a gauge below zero
//   <group>.<name> <value> peak\n     a high-water mark: the largest level seen
// Group and name use [a-z0-9_.] (a group may have parts: `pool.conn`); any other byte is
// written as '_' so a line always parses. A value is a decimal of at most 20 digits. A
// line is at most `max_line` bytes: a longer name is cut, never the value or the kind.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>

namespace vtr::telemetry {

inline constexpr unsigned format_version = 3;
inline constexpr std::size_t max_line = 128;

// gauge_below_zero is a gauge whose value says how far below zero it is.
enum class kind : std::uint8_t { counter, gauge, peak, gauge_below_zero };

// The value of a counter or a peak: an unsigned number, or a constant that is not negative.
// A signed variable or a fraction does not compile, for it would become another number.
struct count {
  std::uint64_t value = 0;
  template <std::unsigned_integral T>
  constexpr count(T number) noexcept : value(number) {}
  template <std::signed_integral T>
  consteval count(T constant) : value(static_cast<std::uint64_t>(constant)) {
    if (constant < 0)
      throw "a counter and a peak are never below zero";
  }
  template <std::floating_point T>
  count(T) = delete; // a fraction: count a smaller unit
};

// A number and its name, which has to live until it is written. `{name, value}` is a counter.
struct metric {
  std::string_view name;
  std::uint64_t value = 0;
  telemetry::kind kind = kind::counter;

  constexpr metric() noexcept = default;
  constexpr metric(std::string_view what, count number,
                   telemetry::kind how = kind::counter) noexcept
      : name(what), value(number.value), kind(how) {}

  // The same name, kind and number: `number == gauge("celsius", -18)`.
  friend constexpr bool operator==(const metric&, const metric&) noexcept = default;
};
using counter = metric;
// A level, below zero too: `gauge("celsius", -18)`. A fraction does not compile: take a
// smaller unit.
template <std::unsigned_integral Number>
constexpr metric gauge(std::string_view name, Number level) noexcept {
  return {name, level, kind::gauge};
}
template <std::signed_integral Number>
constexpr metric gauge(std::string_view name, Number level) noexcept {
  const auto bits = static_cast<std::uint64_t>(level);
  if (level < 0)
    return {name, 0 - bits, kind::gauge_below_zero};
  return {name, bits, kind::gauge};
}
template <std::floating_point Number>
metric gauge(std::string_view name, Number level) = delete; // take a smaller unit
constexpr metric peak(std::string_view name, count level) noexcept {
  return {name, level, kind::peak};
}

using sink_fn = void (*)(void* ctx, std::string_view text) noexcept;

namespace detail {
constexpr char name_char(char c) noexcept {
  return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ? c : '_';
}
constexpr bool is_gauge(kind k) noexcept { return k == kind::gauge || k == kind::gauge_below_zero; }
} // namespace detail

// Formats one metric of `group` into `out` (at least max_line bytes); returns the length.
inline std::size_t format_line(std::string_view group, const metric& m, char* out) noexcept {
  // Room kept for " -" + 20 digits + " gauge" + "\n".
  constexpr std::size_t tail = 2 + 20 + 6 + 1;
  std::size_t n = 0;
  auto put_name = [&](std::string_view s) {
    for (char ch : s)
      if (n < max_line - tail)
        out[n++] = detail::name_char(ch);
  };
  put_name(group);
  if (n < max_line - tail)
    out[n++] = '.';
  put_name(m.name);
  out[n++] = ' ';
  if (m.kind == kind::gauge_below_zero)
    out[n++] = '-';
  char d[20];
  int k = 0;
  std::uint64_t v = m.value;
  do
    d[k++] = static_cast<char>('0' + v % 10);
  while (v /= 10);
  while (k)
    out[n++] = d[--k];
  const std::string_view suffix = detail::is_gauge(m.kind) ? std::string_view(" gauge")
                                  : m.kind == kind::peak   ? std::string_view(" peak")
                                                           : std::string_view();
  for (char ch : suffix)
    out[n++] = ch;
  out[n++] = '\n';
  return n;
}

// Writes one line per metric through the sink.
inline void dump(std::string_view group, std::span<const metric> metrics, sink_fn sink,
                 void* ctx) noexcept {
  for (const metric& m : metrics) {
    char line[max_line];
    sink(ctx, {line, format_line(group, m, line)});
  }
}

// An emitter that dumps each group it is given: emit(group, span<const metric>).
struct text_emitter {
  sink_fn sink;
  void* ctx;
  void operator()(std::string_view group, std::span<const metric> metrics) const noexcept {
    dump(group, metrics, sink, ctx);
  }
};

// The emitter that text() makes. It is not noexcept: it throws what the text's append does.
template <class Text>
struct text_appender {
  Text* to;
  void operator()(std::string_view group, std::span<const metric> metrics) const {
    for (const metric& m : metrics) {
      char line[max_line];
      to->append(std::string_view(line, format_line(group, m, line)));
    }
  }
  template <std::same_as<metric>... Metric>
    requires(sizeof...(Metric) > 0)
  void operator()(std::string_view group, const Metric&... metrics) const {
    const metric all[] = {metrics...};
    (*this)(group, std::span<const metric>(all));
  }
};
// An emitter that appends each line to `page`: a std::string, or anything else with
// append(std::string_view). The page has to outlive it. For report(), or by itself:
// `text(page)("tickets", counter("sold", sold));`.
// Throws: what `page.append` throws, a std::string std::bad_alloc when its memory is
// refused; it goes through report() to the caller, and the page keeps the lines before it.
template <class Text>
  requires requires(Text& page, std::string_view line) { page.append(line); }
[[nodiscard]] text_appender<Text> text(Text& page) noexcept {
  return {&page};
}

// What report() hands to each source: `emit(group, numbers)` for a list, and
// `emit(group, counter("sold", sold), gauge("free", free))` for numbers named on the spot.
// Either way the program's emitter gets one list.
template <class Emit>
struct group_emitter {
  Emit* emit;
  void operator()(std::string_view group, std::span<const metric> metrics) const {
    (*emit)(group, metrics);
  }
  template <std::same_as<metric>... Metric>
    requires(sizeof...(Metric) > 0)
  void operator()(std::string_view group, const Metric&... metrics) const {
    const metric all[] = {metrics...};
    (*this)(group, std::span<const metric>(all));
  }
};

// Compile-time composition: each source has a member `report(emit)`, or is a callable that
// takes the emitter, and calls it for the groups it reports. The list is fixed in the
// composition; there is no registry and nothing is stored.
template <class Emit, class... Sources>
void report(Emit&& emit, Sources&&... sources) {
  group_emitter<std::remove_reference_t<Emit>> each{&emit};
  const auto ask = [&each](auto& source) {
    if constexpr (requires { source.report(each); })
      source.report(each);
    else {
      static_assert(
          requires { source(each); },
          "a source has a member `void report(auto& emit) const`, or is called as source(emit)");
      source(each);
    }
  };
  (ask(sources), ...);
}

namespace detail {
// Adds two counters, or two gauges on either side of zero, and stays at the end of 64 bits.
constexpr void add(metric& into, const metric& from) noexcept {
  if (into.kind == from.kind) {
    if (__builtin_add_overflow(into.value, from.value, &into.value))
      into.value = ~std::uint64_t{0};
  } else if (into.value > from.value) {
    into.value -= from.value;
  } else {
    // The other side of zero is further away; two that cancel out are a plain 0.
    into.kind = into.value == from.value ? kind::gauge : from.kind;
    into.value = from.value - into.value;
  }
}
} // namespace detail

// Per-core aggregation: adds `from` into `into`, metric by metric (same names in the same
// order, as the same reporter produces on every core). Counters and gauges add (a sum
// saturates instead of wrapping); a peak takes the larger value, since per-core peaks
// need not have happened at the same time and their sum was never observed. A gauge is
// summed only when the sum means something (bytes in use, queued items); a statistic such
// as stability's deviations is a gauge that must not be accumulated.
// Returns false, changing nothing, if the lists differ.
[[nodiscard]] inline bool accumulate(std::span<metric> into,
                                     std::span<const metric> from) noexcept {
  if (into.size() != from.size())
    return false;
  for (std::size_t i = 0; i < into.size(); ++i)
    if (into[i].name != from[i].name ||
        (into[i].kind != from[i].kind &&
         !(detail::is_gauge(into[i].kind) && detail::is_gauge(from[i].kind))))
      return false;
  for (std::size_t i = 0; i < into.size(); ++i) {
    if (into[i].kind == kind::peak)
      into[i].value = into[i].value < from[i].value ? from[i].value : into[i].value;
    else
      detail::add(into[i], from[i]);
  }
  return true;
}

} // namespace vtr::telemetry
