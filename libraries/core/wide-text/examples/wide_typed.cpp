// Is there a wrong digit in this account number? An IBAN is checked so: its first four
// characters go to the end, each letter becomes a number (A is 10, Z is 35), and the whole,
// too long for 64 bits, leaves 1 when it is divided by 97.
//
//   wide_typed 3214282912345698765432161182
#include <cstdio>
#include <vtr/wide/text.hpp>

namespace wide = vtr::wide;

// guide: check
void check(const char* typed) {
  const auto number = wide::from_text<wide::uint256>(typed);
  if (!number) {
    std::printf("\"%s\": %s\n", typed, vtr::charconv::describe(number.error()));
    return;
  }
  const bool correct = *number % 97 == 1;
  std::printf("%s: %s\n", wide::text(*number).c_str(), correct ? "correct" : "a wrong digit");
}
// guide: end

int main(int count, char** words) {
  if (count > 1) {
    check(words[1]);
    return 0;
  }
  check("3214282912345698765432161182"); // GB82 WEST 1234 5698 7654 32: W is 32
  check("3214282912345698765432161128"); // two digits swapped
  check("32142829 12345698765432161182");
  check("");
  check("1000000000000000000000000000000000000000000000000000000000000000000000000000000");
}
