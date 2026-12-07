// random-linux: the Linux entropy source (getrandom(2)) behind the portable contract. A
// composition keys its root generator from it; every secret and seed is drawn from that.
#include <cstdio>
#include <vtr/random/generator.hpp>
#include <vtr/random/getrandom.hpp>

int main() {
  vtr::random::getrandom_source src;
  vtr::random::generator g(vtr::random::key{0, 0});
  if (!vtr::random::seed_from(src, g)) {
    std::fprintf(stderr, "getrandom failed\n");
    return 1;
  }
  std::printf("a TCP ISN key word %016llx, a DHCP xid %08x, a probe delay of %llu ms\n",
              static_cast<unsigned long long>(g.next()), g.next32(),
              static_cast<unsigned long long>(g.below(251)));
  return 0;
}
