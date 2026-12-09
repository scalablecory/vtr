#include <vtr/testing/testing.hpp>

#include <cstdio>
#include <cstring>

int main(int argc, char** argv) {
  // Line-buffered: a test's printf diagnostics reach the log even when a timeout kills
  // the run (review 2026-12-09, C-T3). stderr is unbuffered already.
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  std::string_view filter;
  bool list = false;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--list") == 0)
      list = true;
    else
      filter = argv[i];
  }
  return vtr::testing::exit_status(vtr::testing::run_all(filter, list), list);
}
