// Telemetry: counters and gauges, composed at compile time and written as text through a
// caller-supplied sink (stderr on Linux, the serial console on bare metal). Nothing is
// registered globally and nothing runs unless the composition asks for a dump.
//
// Text format, version 2 (stable: the soak tools and /stats readers parse it; version 2
// added the peak kind, so a version 1 reader sees a peak line as unknown, never as a
// counter):
//   <group>.<name> <value>\n          a counter: only grows while the program runs
//   <group>.<name> <value> gauge\n    a gauge: a level that rises and falls
//   <group>.<name> <value> peak\n     a high-water mark: the largest level seen
// Group and name use [a-z0-9_.] (a group may have parts: `pool.conn`); any other byte is
// written as '_' so a line always parses. A value is an unsigned decimal of at most 20 digits. A
// line is at most `max_line` bytes: a longer name is cut, never the value or the kind.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace vtr::telemetry {

inline constexpr unsigned format_version = 2;
inline constexpr std::size_t max_line = 128;

enum class kind : std::uint8_t { counter, gauge, peak };

struct metric {
  std::string_view name;
  std::uint64_t value = 0;
  telemetry::kind kind = kind::counter;
};
// `{name, value}` is a counter (the first cut's type, kept for its callers).
using counter = metric;
constexpr metric gauge(std::string_view name, std::uint64_t value) noexcept {
  return {name, value, kind::gauge};
}
constexpr metric peak(std::string_view name, std::uint64_t value) noexcept {
  return {name, value, kind::peak};
}

using sink_fn = void (*)(void* ctx, std::string_view text) noexcept;

namespace detail {
constexpr char name_char(char c) noexcept {
  return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ? c : '_';
}
} // namespace detail

// Formats one metric of `group` into `out` (at least max_line bytes); returns the length.
inline std::size_t format_line(std::string_view group, const metric& m, char* out) noexcept {
  // Room kept for " " + 20 digits + " gauge" + "\n".
  constexpr std::size_t tail = 1 + 20 + 6 + 1;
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
  char d[20];
  int k = 0;
  std::uint64_t v = m.value;
  do
    d[k++] = static_cast<char>('0' + v % 10);
  while (v /= 10);
  while (k)
    out[n++] = d[--k];
  const std::string_view suffix = m.kind == kind::gauge  ? std::string_view(" gauge")
                                  : m.kind == kind::peak ? std::string_view(" peak")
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

// Compile-time composition: each source is a callable taking the emitter (it calls
// emit(group, metrics) for the groups it reports). The list is fixed in the composition;
// there is no registry and nothing is stored.
template <class Emit, class... Sources>
void report(Emit&& emit, Sources&&... sources) {
  (sources(emit), ...);
}

// Per-core aggregation: adds `from` into `into`, metric by metric (same names in the same
// order, as the same reporter produces on every core). Counters and gauges add (a sum
// saturates instead of wrapping); a peak takes the larger value, since per-core peaks
// need not have happened at the same time and their sum was never observed. A gauge is
// summed only when the sum means something (bytes in use, queued items); a statistic such
// as stability's deviations is a gauge that must not be accumulated (review M3T-11).
// Returns false, changing nothing, if the lists differ.
inline bool accumulate(std::span<metric> into, std::span<const metric> from) noexcept {
  if (into.size() != from.size())
    return false;
  for (std::size_t i = 0; i < into.size(); ++i)
    if (into[i].name != from[i].name || into[i].kind != from[i].kind)
      return false;
  for (std::size_t i = 0; i < into.size(); ++i) {
    if (into[i].kind == kind::peak) {
      into[i].value = into[i].value < from[i].value ? from[i].value : into[i].value;
      continue;
    }
    std::uint64_t s = 0;
    into[i].value =
        __builtin_add_overflow(into[i].value, from[i].value, &s) ? ~std::uint64_t{0} : s;
  }
  return true;
}

} // namespace vtr::telemetry
