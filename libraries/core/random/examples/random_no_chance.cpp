// Two ways to be less random than you think.
#include <cstddef>
#include <cstdio>
#include <span>
#include <vtr/random/generator.hpp>

using namespace vtr;

void three_throws(const char* who, random::generator& dice) {
  std::printf("%s:", who);
  for (int i = 0; i < 3; ++i)
    std::printf(" %d", static_cast<int>(dice.between(1, 6)));
  std::printf("\n");
}

// guide: broken
struct broken_chip {
  bool fill(std::span<std::byte>) { return false; } // it has nothing to give
};

int main() {
  broken_chip chance;
  random::key secret{0, 0};
  if (!random::make_key(chance, secret))
    std::printf("no chance to be had, the secret is still 0, 0\n");

  random::generator ada(random::key{1, 2});
  random::generator bob = ada; // a copy: he will throw what she throws
  three_throws("Ada", ada);
  three_throws("Bob", bob);
}
// guide: end
