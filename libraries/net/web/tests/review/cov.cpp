// Review WEB-5: a gcov replay of web_match_fuzz's seeds, the target and web's and uri's
// sources in one unit.
//   tools/probe.py libraries/net/web/tests/review/cov.cpp --flags="--coverage -O0" --no-run
//   (cd build/probe && ./cov ../../libraries/net/web/fuzz/corpus/* && gcov-14 -m cov.gcda)
#include "../../../uri/src/percent.cpp"
#include "../../../uri/src/uri.cpp"
#include "../../fuzz/match_fuzz.cpp"
#include "../../src/negotiate.cpp"
#include "../../src/respond.cpp"
#include <cstdio>
#include <vector>

int main(int argc, char** argv) {
  for (int i = 1; i < argc; ++i) {
    std::FILE* f = std::fopen(argv[i], "rb");
    if (f == nullptr)
      continue;
    std::vector<std::uint8_t> d;
    int c;
    while ((c = std::fgetc(f)) != EOF)
      d.push_back(static_cast<std::uint8_t>(c));
    std::fclose(f);
    LLVMFuzzerTestOneInput(d.data(), d.size());
  }
  std::printf("replayed %d\n", argc - 1);
}
