// Replays every file in the directories or files given on the command line through
// LLVMFuzzerTestOneInput, so fuzz corpora run as ordinary tests in non-fuzz builds.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

static void run_file(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  LLVMFuzzerTestOneInput(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
}

int main(int argc, char** argv) {
  std::size_t n = 0;
  for (int i = 1; i < argc; ++i) {
    std::filesystem::path p(argv[i]);
    if (std::filesystem::is_directory(p)) {
      for (auto& e : std::filesystem::recursive_directory_iterator(p))
        if (e.is_regular_file()) {
          run_file(e.path());
          ++n;
        }
    } else if (std::filesystem::exists(p)) {
      run_file(p);
      ++n;
    }
  }
  // Also run a fixed set of edge inputs so the target is exercised without a corpus.
  std::uint8_t buf[256];
  for (std::size_t len = 0; len <= sizeof buf; len += 7) {
    for (std::size_t i = 0; i < len; ++i)
      buf[i] = static_cast<std::uint8_t>(i * 37 + len);
    LLVMFuzzerTestOneInput(buf, len);
    ++n;
  }
  std::fprintf(stderr, "replayed %zu inputs\n", n);
  return 0;
}
