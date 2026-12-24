// How long has this machine been running? A processor's counter says 3,417,600,000 for each
// second; people want nanoseconds.
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vtr/wide/wide.hpp>

using vtr::wide::uint128;

constexpr std::uint64_t ticks_per_second = 3'417'600'000;

std::uint64_t in_64_bits(std::uint64_t ticks) { return ticks * 1'000'000'000 / ticks_per_second; }

std::uint64_t nanoseconds(std::uint64_t ticks) {
  return (uint128(ticks) * 1'000'000'000u / ticks_per_second).low64();
}

int main() {
  std::puts("after      in 64 bits            with uint128");
  for (const auto& [name, seconds] :
       {std::pair("5 seconds", 5), {"6 seconds", 6}, {"a day", 86400}, {"a year", 31536000}}) {
    const std::uint64_t ticks = static_cast<std::uint64_t>(seconds) * ticks_per_second;
    std::printf("%-10s %-21llu %llu\n", name, static_cast<unsigned long long>(in_64_bits(ticks)),
                static_cast<unsigned long long>(nanoseconds(ticks)));
  }
}
