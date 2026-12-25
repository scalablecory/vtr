// Compiled only, one VTR_CASE at a time (telemetry_refused_N in CMakeLists.txt): numbers that
// would change on their way into a metric, an answer that nobody looks at, and a source that
// cannot be asked. Case 0 is what the headers take.
#include <array>
#include <vtr/telemetry/histogram.hpp>

using namespace vtr::telemetry;

struct forgot_const {
  void report(auto& emit) { emit("part", counter("sold", 7)); }
};
struct part {
  void report(auto& emit) const { emit("part", counter("sold", 7)); }
};

metric made(int number, [[maybe_unused]] double fraction, std::uint64_t unsigned_number) {
  histogram waited{10, 20};
#if VTR_CASE == 1
  return counter("sold", number);
#elif VTR_CASE == 2
  return peak("sold", fraction);
#elif VTR_CASE == 3
  return counter("sold", -1);
#elif VTR_CASE == 4
  return gauge("degrees", fraction);
#elif VTR_CASE == 5
  std::array<metric, 1> sum{counter("sold", unsigned_number)};
  accumulate(sum, sum);
  return sum[0];
#elif VTR_CASE == 6
  waited.add(number);
#elif VTR_CASE == 7
  waited.add(fraction);
#elif VTR_CASE == 8
  const forgot_const asked;
  report(text_emitter{}, asked);
#elif VTR_CASE == 9
  accumulate(waited, waited);
#else
  const std::array all{counter("sold", 7), counter("sold", unsigned_number),
                       gauge("degrees", number), peak("sold", 7u)};
  waited.add(unsigned_number);
  const part asked;
  report(text_emitter{}, asked);
  return all[0];
#endif
  return {};
}
