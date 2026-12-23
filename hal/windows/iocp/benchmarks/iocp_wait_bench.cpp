// How late port::wait returns after its deadline: the distribution, for each timer and
// several lengths of wait, which a mean cannot show. --quick makes few waits of each.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>
#include <vtr/allocators/pages.hpp>
#include <vtr/iocp/port.hpp>

using namespace vtr;

namespace {
void* take(void*, std::size_t bytes) noexcept { return alloc::pages::allocate(bytes); }
void give(void*, void* memory, std::size_t bytes) noexcept {
  alloc::pages::deallocate(memory, bytes);
}

void measure(iocp::wait_timer timer, time::duration length, std::size_t count) {
  iocp::port port(io::op_page_source{nullptr, &take, &give}, timer);
  const iocp::monotonic_clock clock;
  std::vector<double> late; // microseconds
  for (std::size_t i = 0; i < count; ++i) {
    const auto deadline = clock.now() + length;
    while (clock.now() < deadline) // the system tick may end a wait just before it
      port.wait(deadline);
    late.push_back(static_cast<double>((clock.now() - deadline).ns) / 1000);
  }
  std::sort(late.begin(), late.end());
  const auto at = [&](double part) {
    return late[static_cast<std::size_t>(part * static_cast<double>(late.size() - 1))];
  };
  std::printf("%-15s %6lld %6zu %9.1f %9.1f %9.1f %9.1f %9.1f\n",
              port.timer() == iocp::wait_timer::high_resolution ? "high resolution" : "system tick",
              static_cast<long long>(length.ns / 1000), count, at(0), at(0.5), at(0.9), at(0.99),
              at(1));
}
} // namespace

int main(int argc, char** argv) {
  const bool quick = argc > 1 && std::strcmp(argv[1], "--quick") == 0;
  std::printf("microseconds late\n%-15s %6s %6s %9s %9s %9s %9s %9s\n", "timer", "wait", "waits",
              "min", "median", "90%", "99%", "max");
  for (const auto timer : {iocp::wait_timer::high_resolution, iocp::wait_timer::system_tick})
    for (const int microseconds : {50, 1000, 5000, 20000})
      measure(timer, time::microseconds(microseconds), quick ? 5 : 1000);
}
