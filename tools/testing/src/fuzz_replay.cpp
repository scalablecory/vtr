// Replays every file in the directories or files given on the command line through
// LLVMFuzzerTestOneInput, so fuzz corpora run as ordinary tests in non-fuzz builds, then a
// fixed set of edge inputs. A path that does not exist, or a directory holding no file,
// fails the run, so a wrong corpus path cannot pass on the edge inputs alone. The last line
// counts the corpus files and the edge inputs apart. Tests: tools/tests/test_fuzz_replay.py.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

static void run_file(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  LLVMFuzzerTestOneInput(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
}

int main(int argc, char** argv) {
  std::size_t files = 0;
  for (int i = 1; i < argc; ++i) {
    std::filesystem::path p(argv[i]);
    std::error_code ec;
    if (std::filesystem::is_directory(p, ec)) {
      std::size_t here = 0;
      for (auto& e : std::filesystem::recursive_directory_iterator(p))
        if (e.is_regular_file()) {
          run_file(e.path());
          ++here;
        }
      if (here == 0) {
        std::fprintf(stderr, "fuzz_replay: %s holds no file: no corpus input ran\n", argv[i]);
        return 1;
      }
      files += here;
    } else if (std::filesystem::exists(p, ec)) {
      run_file(p);
      ++files;
    } else {
      std::fprintf(stderr, "fuzz_replay: %s does not exist (a wrong corpus path?)\n", argv[i]);
      return 1;
    }
  }
  // Also run a fixed set of edge inputs so the target is exercised without a corpus.
  std::size_t edges = 0;
  std::uint8_t buf[256];
  for (std::size_t len = 0; len <= sizeof buf; len += 7) {
    for (std::size_t i = 0; i < len; ++i)
      buf[i] = static_cast<std::uint8_t>(i * 37 + len);
    LLVMFuzzerTestOneInput(buf, len);
    ++edges;
  }
  std::fprintf(stderr, "replayed %zu corpus files and %zu edge inputs\n", files, edges);
  return 0;
}
