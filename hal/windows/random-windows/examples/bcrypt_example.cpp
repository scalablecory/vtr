// random-windows: the Windows entropy source behind the portable contract. A composition keys
// its root generator from it; every secret and seed is drawn from that.
#include <cstdio>
#include <vtr/random/bcrypt.hpp>
#include <vtr/random/generator.hpp>

int main() {
  vtr::random::bcrypt_source source;
  vtr::random::generator root(vtr::random::key{0, 0});
  if (!vtr::random::seed_from(source, root)) {
    std::fprintf(stderr, "BCryptGenRandom failed\n");
    return 1;
  }
  std::printf("a TCP ISN key word %016llx, a DHCP xid %08x, a probe delay of %llu ms\n",
              static_cast<unsigned long long>(root.next()), root.next32(),
              static_cast<unsigned long long>(root.below(251)));
  return 0;
}
