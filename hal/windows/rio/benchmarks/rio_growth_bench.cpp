// How long the port's thread is held when an engine's buffers run out: the time of the one
// take that registers a new region, for each size of region from the first to the largest,
// and of a take that finds a buffer. No socket is opened. --quick grows two engines.
//
// Every region measured is memory the program has not used before, as in a server that
// grows for the first time. The page heap would hand the small regions of an engine that is
// gone to the next one, already in RAM; so the engines with small regions stay until all
// of them are measured. The large ones come from Windows each time.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <vector>
#include <vtr/iocp/port.hpp>
#include <vtr/rio/engine.hpp>

using namespace vtr;

namespace {
constexpr std::uint32_t buffer_bytes = 65536;
constexpr std::size_t small_region = std::size_t{1} << 20; // the largest the page heap keeps
using times = std::vector<double>;                         // microseconds

struct measured {
  std::map<std::size_t, times> growing; // by the size of the region that the take registered
  times ready;
};

void print(const char* what, std::size_t kibibytes, times& all) {
  std::sort(all.begin(), all.end());
  const auto at = [&](double part) {
    return all[static_cast<std::size_t>(part * static_cast<double>(all.size() - 1))];
  };
  std::printf("%-12s %8zu %7zu %10.2f %10.2f %10.2f %10.2f\n", what, kibibytes, all.size(), at(0),
              at(0.5), at(0.9), at(1));
}

// An engine and the buffers taken from it.
struct grown {
  rio::engine on;
  std::vector<lease> held; // goes before the engine does

  explicit grown(iocp::port& port)
      : on{port, {.buffer_size = buffer_bytes, .close_wait = time::seconds(1)}} {
    held.reserve(2 * rio::registered_pool::largest_region / buffer_bytes);
  }
  // Takes buffers until one registers a region of `last` bytes, and notes the takes that
  // register `first` bytes or more. False when Windows refuses one.
  bool grow(std::size_t first, std::size_t last, measured& out) {
    const iocp::monotonic_clock clock;
    for (std::size_t added = 0; added < last;) {
      const std::size_t before = on.locked_bytes();
      const auto start = clock.now();
      lease one = on.buffers().try_acquire();
      const auto took = static_cast<double>((clock.now() - start).ns) / 1000;
      if (one.empty())
        return false;
      held.push_back(std::move(one));
      added = on.locked_bytes() - before;
      if (added == 0)
        out.ready.push_back(took);
      else if (added >= first)
        out.growing[added].push_back(took);
    }
    return true;
  }
};

bool measure(int engines, measured& out) {
  iocp::port port;
  std::vector<std::unique_ptr<grown>> small;
  for (int i = 0; i < engines; ++i) {
    small.push_back(std::make_unique<grown>(port));
    if (!small.back()->grow(0, small_region, out))
      return false;
  }
  for (int i = 0; i < engines; ++i)
    if (!grown(port).grow(small_region + 1, rio::registered_pool::largest_region, out))
      return false;
  return true;
}
} // namespace

int main(int argc, char** argv) {
  const bool quick = argc > 1 && std::strcmp(argv[1], "--quick") == 0;
  measured all;
  if (!measure(quick ? 2 : 100, all)) {
    std::printf("Windows refused a buffer\n");
    return 1;
  }
  std::printf("microseconds for a take\n%-12s %8s %7s %10s %10s %10s %10s\n", "", "KiB", "takes",
              "min", "median", "90%", "max");
  print("ready", 0, all.ready);
  for (auto& [bytes, each] : all.growing)
    print("new region", bytes / 1024, each);
}
