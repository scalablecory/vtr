// Telemetry, first cut: named counters dumped as text through a caller-supplied sink
// (stderr on Linux, the serial console on bare metal), so the network stack can be
// diagnosed without the network. Nothing is registered globally and nothing runs unless
// dump() is called.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace vtr::telemetry {

struct counter {
  std::string_view name;
  std::uint64_t value;
};

using sink_fn = void (*)(void* ctx, std::string_view text) noexcept;

// Writes "<group>.<name> <value>\n" for every counter.
inline void dump(std::string_view group, std::span<const counter> counters, sink_fn sink,
                 void* ctx) noexcept {
  for (const counter& c : counters) {
    char line[128];
    std::size_t n = 0;
    auto put = [&](std::string_view s) {
      for (char ch : s)
        if (n < sizeof line - 22)
          line[n++] = ch;
    };
    put(group);
    put(".");
    put(c.name);
    put(" ");
    char d[20];
    int k = 0;
    std::uint64_t v = c.value;
    do
      d[k++] = static_cast<char>('0' + v % 10);
    while (v /= 10);
    while (k)
      line[n++] = d[--k];
    line[n++] = '\n';
    sink(ctx, {line, n});
  }
}

} // namespace vtr::telemetry
