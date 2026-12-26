// Says how long web pages took, for the usual visitor and for the unlucky ones, without keeping
// the times. Reads a time in milliseconds on each line.
#include <algorithm>
#include <cstdio>
#include <vector>
#include <vtr/robust/moments.hpp>
#include <vtr/robust/quantile.hpp>

namespace robust = vtr::robust;

int main() {
  std::vector<double> kept; // to compare with

  // guide: slow
  robust::weighted_moments every;
  robust::p2_quantile half(0.5), most(0.99);
  for (double ms; std::scanf("%lf", &ms) == 1;) {
    every.add(ms);
    half.add(ms);
    most.add(ms);
    kept.push_back(ms);
  }
  if (!std::feof(stdin) || kept.empty())
    return std::fprintf(stderr, "time %zu is no number\n", kept.size() + 1), 1;
  std::printf("average              %6.1f ms\n", every.mean());
  std::printf("half were faster than %5.1f ms\n", half.value());
  std::printf("99%% were faster than %6.1f ms\n", most.value());
  // guide: end

  std::sort(kept.begin(), kept.end());
  std::printf("sorted, it is %.1f and %.1f ms\n", kept[kept.size() / 2],
              kept[kept.size() * 99 / 100]);
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the times"), 1;
}
