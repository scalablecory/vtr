// Codes for gift vouchers that nobody can guess: the secret comes from Windows, once, and a
// generator makes every code from it.
#include <cstdio>
#include <vtr/random/bcrypt.hpp>
#include <vtr/random/generator.hpp>

int main() {
  vtr::random::bcrypt_source windows;
  vtr::random::generator codes(vtr::random::key{0, 0}); // the same codes for all, until seeded
  if (!vtr::random::seed_from(windows, codes)) {
    std::puts("Windows gives no random numbers, so there are no vouchers today");
    return 1;
  }
  for (int i = 0; i < 3; ++i)
    std::printf("voucher %016llx\n", static_cast<unsigned long long>(codes.next()));
}
