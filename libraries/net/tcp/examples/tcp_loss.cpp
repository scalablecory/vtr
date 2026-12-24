// What does a line that loses packets do to a download? A megabyte, twenty times over each.
#include <algorithm>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/tcp/testing/line.hpp>

using vtr::tcp::testing::line;

// Downloads `file` from the server and returns how long it took, or max() if it failed.
vtr::time::duration download(line& wire, std::span<const std::byte> file) {
  std::span<const std::byte> rest = file;
  std::vector<std::byte> room(64 * 1024);
  std::size_t arrived = 0;
  do {
    rest = rest.subspan(wire.server.write(rest)); // takes what it has room for
    while (const std::size_t n = wire.client.read(room))
      arrived += n;
    if (arrived == file.size())
      return wire.now.since_epoch();
  } while (wire.step());
  return vtr::time::duration::max();
}

int main() {
  const std::vector<std::byte> file(1'000'000);
  std::puts("lost  fastest   middle  slowest");
  for (const int percent : {0, 1, 3, 10}) {
    std::vector<vtr::time::duration> took;
    for (unsigned seed = 1; seed <= 20; ++seed) {
      line wire({.loss = percent / 100.0, .seed = seed}); // 20 ms each way
      took.push_back(download(wire, file));
    }
    std::ranges::sort(took);
    std::printf("%2d %%", percent);
    for (const auto time : {took.front(), took[10], took.back()})
      std::printf("  %5.1f s", static_cast<double>(time.count_ms()) / 1000);
    std::puts("");
  }
}
