// 52 of 100 people prefer tea. What does that say about everybody? And do two towns differ?
#include <cstdio>
#include <vtr/fmath/statistics.hpp>

// guide: poll
void show(int yes, int asked) {
  if (const auto share = vtr::fmath::share_interval(yes, asked))
    std::printf("%5d of %5d: between %2.0f%% and %2.0f%%\n", yes, asked, 100 * share->from,
                100 * share->to);
}
// guide: end

int main() {
  show(52, 100);
  show(520, 1000);
  show(5200, 10000);
  show(3, 3);

  // guide: towns
  // 52 of 100 people here, 61 of 100 there; then ten times as many.
  if (const auto towns = vtr::fmath::compare_shares(52, 100, 61, 100))
    std::printf("luck alone puts two towns so far apart in %.2f of all cases\n", towns->p_value);
  if (const auto towns = vtr::fmath::compare_shares(520, 1000, 610, 1000))
    std::printf("with ten times as many people, in %.5f\n", towns->p_value);
  // guide: end
}
