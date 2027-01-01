// Prints the page of two runs that are made up, and keeps their file: load_result_test.py compares
// the two, and no computer has to be busy at the right moment for it.
//
//   load_played_page FILE PER_MILLE   of each 1,000 requests the first PER_MILLE were on time; of
//   the
//                                     others' milliseconds the tool's own delay took over half
#include <cstdint>
#include <cstdio>
#include <exception>
#include <string>
#include <vector>
#include <vtr/time/time.hpp>

#include "../options.hpp"
#include "../report.hpp"
#include "../result.hpp"
#include "../tally.hpp"

using namespace vtr::literals;

namespace {

load::tally a_run(std::uint64_t on_time) {
  load::tally seen;
  seen.asked = seen.right = seen.done_in_time = seen.due_in_time = seen.ended_in_time = 10'000;
  for (std::uint64_t i = 0; i < seen.right; ++i) {
    const bool late = i % 1000 >= on_time;
    seen.latency.add(late ? 5_ms : 1_ms);
    seen.lateness.add(late ? 3_ms : 1_us);
  }
  seen.used.computed = 100_ms;
  return seen;
}

} // namespace

int main(int count, char** words) {
  try {
    if (count != 3)
      return 2;
    const auto what = load::read_options(
        std::vector<const char*>{"http://localhost:8080/", "--rate=1000", "--seconds=10"});
    if (!what)
      return 2;
    load::kept::place there(words[1]);
    const std::uint64_t on_time = std::stoull(words[2]);
    const std::vector<load::tally> runs(2, a_run(on_time));
    const std::string page = load::report(*what, 1, true, runs, {});
    load::kept::file all;
    all.loads.push_back(load::kept::of(*what, 1, runs, {}, page, load::flaws(*what, 1, runs, {})));
    there.keep(all);
    std::fputs(page.c_str(), stdout);
    return 0;
  } catch (const std::exception& why) {
    std::fprintf(stderr, "%s\n", why.what());
    return 1;
  }
}
