// A bakery's program finds out which price was asked for in vain, although the exception comes
// from inside std::vector and is caught far away.
#include <cstddef>
#include <cstdio>
#include <exception>
#include <execinfo.h>
#include <unistd.h>
#include <vector>
#include <vtr/throw_trace/trace.hpp>

// guide: bakery
// noinline: or the compiler makes one function of these, and the trace shows only that one.
[[gnu::noinline]] static double price_of(const std::vector<double>& prices, std::size_t cake) {
  return prices.at(cake);
}

[[gnu::noinline]] static double add_up(const std::vector<double>& prices) {
  return price_of(prices, 0) + price_of(prices, 7);
}

// Prints a line for each function: its file, and the place in it.
static void print_trace(const std::exception& e) {
  std::fflush(stdout); // the lines below pass printf's buffer
  if (const auto trace = vtr::throw_trace::find(e))
    for (int i = 0; i < trace->count; ++i) {
      void* const call = reinterpret_cast<void*>(trace->frames[i] - 1); // a frame is one further
      ::backtrace_symbols_fd(&call, 1, STDOUT_FILENO);
    }
}

int main() {
  try {
    std::printf("%.2f euros\n", add_up({3.20, 2.80}));
  } catch (const std::exception& e) {
    std::printf("%s\n", e.what());
    print_trace(e);
  }
}
// guide: end
