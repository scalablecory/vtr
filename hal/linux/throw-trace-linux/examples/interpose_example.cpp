// A bakery's program finds out which price was asked for in vain, although the exception comes
// from inside std::vector and is caught far away.
#include <cstddef>
#include <cstdio>
#include <elf.h>
#include <exception>
#include <link.h>
#include <sys/auxv.h>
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

// Prints places in this program's file, for addr2line.
static void print_trace(const std::exception& e) {
  // Linux says where the program's segments are listed: right behind its first header.
  const std::size_t start = getauxval(AT_PHDR) - sizeof(ElfW(Ehdr));
  if (const auto trace = vtr::throw_trace::find(e))
    for (int i = 0; i < trace->count; ++i)
      std::printf("  0x%zx\n", trace->frames[i] - 1 - start); // the call is before its return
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
