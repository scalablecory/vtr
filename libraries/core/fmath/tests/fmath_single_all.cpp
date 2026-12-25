// Compares each function of one argument of single.hpp with `long double` at every float there
// is, or at one in STEP: fmath_single_all [STEP [THREADS [NAME]]]. All of them take about 1.5
// hours of processor time, so this is not a test; the README has its results.
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <thread>
#include <vector>

#include "single_errors.hpp"

int main(int count, char** words) {
  const std::uint64_t step = count > 1 ? std::strtoull(words[1], nullptr, 10) : 1;
  const unsigned threads = count > 2 ? static_cast<unsigned>(std::atoi(words[2])) : 1;
  for (const auto& f : single_errors::functions) {
    if (count > 3 && std::string_view(words[3]) != f.name)
      continue;
    std::vector<single_errors::worst> found(threads);
    {
      std::vector<std::jthread> workers;
      for (unsigned i = 0; i < threads; ++i)
        workers.emplace_back([&, i] {
          found[i] = single_errors::scan(f, i * step, std::uint64_t{1} << 32, threads * step);
        });
    }
    single_errors::worst all;
    for (const auto& one : found)
      if (one.error > all.error)
        all = one;
    std::printf("%-7s %.4f at 0x%08x = %a\n", f.name, all.error, all.at,
                static_cast<double>(std::bit_cast<float>(all.at)));
    std::fflush(stdout);
  }
}
