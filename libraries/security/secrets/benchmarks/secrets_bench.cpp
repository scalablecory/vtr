// What a start of a program pays for its secret, on the disk of the folder that this is started in
// (or that TEMP names): nearly all of it is the disk's. secrets-linux and secrets-windows measure
// the same.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vtr/bench/bench.hpp>
#include <vtr/secrets/system.hpp>

using namespace vtr;

namespace {

// On Windows in the user's folder for such files: a build folder may be on a disk without rights.
const std::string path = [] {
  const char* const folder = std::getenv("TEMP");
  return (folder == nullptr ? std::string() : std::string(folder) + "/") + "secrets_bench.key";
}();
constexpr std::array<std::byte, 32> key{std::byte{1}};

// The file, while a case runs.
struct on_disk {
  on_disk() { secrets::replace(path, key); }
  ~on_disk() { (void)std::remove(path.c_str()); }
};

} // namespace

BENCHMARK("secrets: a key read at the start, and its folder flushed", n) {
  const on_disk now;
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(secrets::read_or_make(path, [] { return key; }));
}

BENCHMARK("secrets: the same file read, with no flush", n) {
  const on_disk now;
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(secrets::read(path));
}

BENCHMARK("secrets: a key put in the place of the old one", n) {
  const on_disk now;
  for (std::uint64_t i = 0; i < n; ++i)
    secrets::replace(path, key);
}

VTR_BENCH_MAIN
