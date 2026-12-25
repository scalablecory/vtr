// How long has this clock been running? Its crystal swings 32,768 times in each second, and
// a counter counts that; people want nanoseconds.
#include <cstdint>
#include <cstdio>
#include <optional>
#include <utility>
#include <vtr/wide/wide.hpp>

namespace wide = vtr::wide;

constexpr std::uint64_t ticks_per_second = 32768;

std::uint64_t in_64_bits(std::uint64_t ticks) { return ticks * 1'000'000'000 / ticks_per_second; }

std::optional<std::uint64_t> nanoseconds(std::uint64_t ticks) {
  return wide::to<std::uint64_t>(wide::uint128(ticks) * 1'000'000'000 / ticks_per_second);
}

int main() {
  std::puts("after      in 64 bits            with uint128");
  for (const auto& [name, days] :
       {std::pair("6 days", 6), {"7 days", 7}, {"a year", 365}, {"600 years", 219145}}) {
    const std::uint64_t ticks = static_cast<std::uint64_t>(days) * 86400 * ticks_per_second;
    std::printf("%-10s %-21llu ", name, static_cast<unsigned long long>(in_64_bits(ticks)));
    if (const auto exact = nanoseconds(ticks))
      std::printf("%llu\n", static_cast<unsigned long long>(*exact));
    else
      std::puts("does not fit");
  }
}
