#include <vtr/testing/testing.hpp>

#include <cstdio>
#include <cstring>

int main(int argc, char** argv) {
  // Line-buffered: a test's printf diagnostics reach the log even when a timeout kills
  // the run (review 2026-12-09, C-T3). stderr is unbuffered already.
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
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
