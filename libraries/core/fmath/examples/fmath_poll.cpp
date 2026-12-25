// 52 of 100 people prefer tea. What does that say about everybody? And 520 of 1000?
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
}
