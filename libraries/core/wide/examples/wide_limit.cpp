// In how many orders can a pack of cards lie? 52 factorial needs 226 bits. And the first
// factorial that 256 bits cannot hold.
#include <cstdio>
#include <vtr/wide/text.hpp>

using vtr::wide::uint256;

int main() {
  // guide: overflow
  uint256 orders = 1;
  for (unsigned n = 2;; ++n) {
    uint256 next;
    if (mul_overflow(orders, n, next)) {
      std::printf("%u! does not fit in 256 bits\n", n);
      break;
    }
    orders = next;
    if (n == 52)
      std::printf("52! = %s\n", vtr::wide::text(orders).c_str());
  }
  // guide: end
}
