// Two structs of eight members compared through their tied members, and by hand: the first is to
// cost what the second does.
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <utility>
#include <vtr/bench/bench.hpp>
#include <vtr/members/members.hpp>

namespace {

struct sample {
  std::uint32_t id = 1, group = 2;
  double low = 3, high = 4;
  std::uint64_t first = 5, last = 6;
  bool open = true, late = false;
};

bool same_by_members(const sample& one, const sample& other) {
  constexpr std::size_t count = vtr::members::count_of<sample>;
  const auto left = vtr::members::tie_members<count>(one);
  const auto right = vtr::members::tie_members<count>(other);
  return [&]<std::size_t... I>(std::index_sequence<I...>) {
    return ((std::get<I>(left) == std::get<I>(right)) && ...);
  }(std::make_index_sequence<count>{});
}

bool same_by_hand(const sample& one, const sample& other) {
  return one.id == other.id && one.group == other.group && one.low == other.low &&
         one.high == other.high && one.first == other.first && one.last == other.last &&
         one.open == other.open && one.late == other.late;
}

template <class F>
void compare(std::uint64_t rounds, F same) {
  sample one, other;
  for (std::uint64_t i = 0; i < rounds; ++i) {
    vtr::bench::do_not_optimize(one);
    vtr::bench::do_not_optimize(other);
    bool answer = same(one, other);
    vtr::bench::do_not_optimize(answer);
  }
}

} // namespace

BENCHMARK("members: eight members compared, tied", n) { compare(n, same_by_members); }
BENCHMARK("members: eight members compared, by hand", n) { compare(n, same_by_hand); }

VTR_BENCH_MAIN
