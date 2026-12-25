// A source of chance that has none to give, and a generator that was copied on purpose.
#include <cstddef>
#include <cstdio>
#include <span>
#include <vtr/random/generator.hpp>

using namespace vtr;

void three_throws(const char* who, random::generator& dice) {
  std::printf("%s:", who);
  for (int i = 0; i < 3; ++i)
    std::printf(" %d", dice.between(1, 6));
  std::printf("\n");
}

// guide: broken
struct broken_chip {
  bool fill(std::span<std::byte>) { return false; } // it has nothing to give
};

int main() {
  broken_chip chance;
  try {
    random::generator dice(random::make_key(chance));
    three_throws("nobody", dice);
  } catch (const io_failure&) {
    std::printf("no chance to be had, so no game\n");
  }

  random::generator ada(random::key{1, 2});
  random::generator bob = ada.copy(); // he will throw what she throws
  three_throws("Ada", ada);
  three_throws("Bob", bob);
}
// guide: end
