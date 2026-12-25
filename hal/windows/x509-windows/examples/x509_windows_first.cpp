// Before an update service goes to a customer's PC: whom does this Windows trust for servers,
// and is the authority that signed our update server among them?
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/x509/system_anchors.hpp>

namespace x509 = vtr::x509;

int main(int argc, char** argv) try {
  const x509::certificate_list trusted = x509::system_anchors();
  std::printf("%zu authorities are trusted here for servers\n", trusted.certificates().size());
  if (argc < 2)
    return 0;
  std::ifstream file(argv[1], std::ios::binary);
  if (!file) {
    std::fprintf(stderr, "cannot read %s\n", argv[1]);
    return 2;
  }
  const auto ours = x509::read_pem(std::string(std::istreambuf_iterator<char>(file), {}));
  if (!ours) {
    std::fprintf(stderr, "%s: %s\n", argv[1], x509::describe(ours.error()).data());
    return 2;
  }
  const bool there = std::ranges::any_of(trusted.encoded(), [&](x509::bytes known) {
    return std::ranges::equal(known, ours->encoded()[0]);
  });
  std::puts(there ? "ours is one of them" : "ours is NOT among them: bring it along");
  return there ? 0 : 1;
} catch (const vtr::failure& e) { // no list: every server would look like a false one
  std::fprintf(stderr, "%s\n", e.what());
  return 2;
}
