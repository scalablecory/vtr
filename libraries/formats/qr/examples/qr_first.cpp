// Two QR codes a phone's camera opens: a fixed address built at compile time, and one made
// at run time from an address known only then, each printed with its quiet zone, two
// characters a module.
#include <cstdio>
#include <optional>
#include <vtr/qr/qr.hpp>

namespace qr = vtr::qr;

// Light modules are spaces, so a line ends at its last dark module; the four light rows
// and columns of the quiet zone (ISO/IEC 18004 5.3.8) are above, below and to the left.
template <int V>
void print(const qr::symbol<V>& code) {
  const int quiet = 4;
  for (int y = -quiet; y < code.size() + quiet; ++y) {
    int last = -1; // the line's last dark module
    for (int x = 0; x < code.size(); ++x)
      if (y >= 0 && y < code.size() && code.dark(x, y))
        last = x;
    if (last >= 0)
      std::fputs("        ", stdout);
    for (int x = 0; x <= last; ++x)
      std::fputs(code.dark(x, y) ? "##" : "  ", stdout);
    std::fputs("\n", stdout);
  }
}

int main() {
  // Built by the compiler: the program holds the modules, 82 bytes.
  constexpr const auto& name = qr::fixed<"http://vtr.local">;
  static_assert(sizeof name <= 82);
  std::printf("version %d, mask %d, %d x %d modules\n", name.version(), name.mask(), name.size(),
              name.size());
  print(name);

  // An address that came at run time (a DHCP lease), in a symbol of at most version 3.
  char url[32];
  std::snprintf(url, sizeof url, "http://%d.%d.%d.%d", 192, 168, 100, 31);
  const std::optional<qr::symbol<3>> lease = qr::encode<3>(url);
  if (!lease) {
    std::printf("%s does not fit version 3\n", url);
    return 1;
  }
  std::printf("%s: version %d, mask %d\n", url, lease->version(), lease->mask());
  print(*lease);
  std::printf("a symbol<3> holds up to %zu bytes at M\n", qr::byte_capacity(3, qr::ecc::medium));
  return 0;
}
