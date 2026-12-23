#include <vtr/testing/testing.hpp>

#include <cstdio>
#include <cstring>
#ifdef _WIN32
#include "child_windows.hpp"
#endif

int main(int argc, char** argv) {
  // Line-buffered: a test's printf diagnostics reach the log even when a timeout kills
  // the run. stderr is unbuffered already. Windows' C library has no line buffering.
#ifdef _WIN32
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  vtr::testing::quiet_failures();
  if (unsigned position = 0; argc == 2 && vtr::testing::parse_child(argv[1], &position)) {
    vtr::testing::run_child_case(position);
    std::fputs("a test case made other child calls when it was run again (panics.hpp)\n", stderr);
    return 1;
  }
#else
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
#endif
  std::string_view filter;
  bool list = false;
  unsigned shard = 0, shards = 1;
  for (int i = 1; i < argc; ++i) {
    unsigned k = 0, n = 0;
    if (std::strcmp(argv[i], "--list") == 0) {
      list = true;
    } else if (std::sscanf(argv[i], "--shard=%u/%u", &k, &n) == 2) {
      // --shard=K/N (K from 1): the K-th of N ctest tests made from this binary.
      if (n == 0 || k == 0 || k > n) {
        std::fprintf(stderr, "bad %s: want --shard=K/N with 1 <= K <= N\n", argv[i]);
        return 1;
      }
      shard = k - 1;
      shards = n;
    } else {
      filter = argv[i];
    }
  }
  return vtr::testing::exit_status(vtr::testing::run_all(filter, list, shard, shards), list);
}
