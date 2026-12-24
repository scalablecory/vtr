// In how many orders can a pack of cards lie? 52 factorial needs 226 bits. And the first
// factorial that 256 bits cannot hold.
#include <cstdio>
#include <vtr/wide/wide.hpp>

using vtr::wide::uint256;

// guide: print
void print(unsigned n, const uint256& value) {
  char digits[78]; // as many as the largest 256-bit number has
  const char* end = to_chars(digits, digits + sizeof digits, value);
  std::printf("%u! = %.*s\n", n, static_cast<int>(end - digits), digits);
}
// guide: end

int main() {
  // guide: overflow
  uint256 orders = 1u;
  for (unsigned n = 2;; ++n) {
    uint256 next;
    if (mul_overflow(orders, uint256(n), next)) {
      std::printf("%u! does not fit in 256 bits\n", n);
      break;
    }
    orders = next;
    if (n == 52)
      print(n, orders);
  }
  // guide: end
}
