// Codes for gift vouchers that nobody can guess: the secret comes from Windows, once, and a
// generator makes every code from it.
#include <cstdio>
#include <vtr/random/bcrypt.hpp>
#include <vtr/random/generator.hpp>

int main() try {
  auto codes = vtr::random::generator::from(vtr::random::bcrypt_source{});
  for (int i = 0; i < 3; ++i)
    std::printf("voucher %016llx\n", static_cast<unsigned long long>(codes.next()));
} catch (const vtr::io_failure&) {
  std::puts("Windows gives no random numbers, so there are no vouchers today");
  return 1;
}
