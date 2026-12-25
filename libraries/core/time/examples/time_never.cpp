// What happens at the ends of time.
#include <cstdio>
#include <vtr/time/time.hpp>

using namespace vtr;

int main() {
  // guide: never
  const time::instant now{5'000'000'000};
  const time::instant never = now + time::duration::max();
  std::printf("never is the last instant: %s\n", never == time::instant::max() ? "yes" : "no");
  std::printf("an hour later it still is: %s\n", never + 1_h == never ? "yes" : "no");

  std::printf("1.9 ms in whole ms: %lld\n", static_cast<long long>((1900_us).count_ms()));
  // guide: end
}
