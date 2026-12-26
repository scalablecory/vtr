# qr: a QR code that a phone opens, with no heap

A device with a screen and a web page: a QR code beside the screen's text takes a phone
straight there, with nobody typing an address. Here you give the text and get the
modules; you draw them, as squares of any size, with light around them.

A link known while compiling costs the program only its modules, built by the compiler.
One that comes at run time (an address from DHCP) is encoded on the stack, in a symbol
whose largest size you choose, so it runs on a board without an operating system.

What you do not get here:

- One mode, bytes: a text of digits alone, or of capital letters, is a larger symbol than
  an encoder with the numeric and alphanumeric modes makes. For long texts of those, take
  [Nayuki's QR Code generator](https://github.com/nayuki/QR-Code-generator).
- No drawing and no reading of QR codes.

## A first program

A fixed link, then one made from an address that came at run time, printed as text.

<!-- example: examples/qr_first.cpp -->
```cpp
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
```

`qr::fixed<"...">` is a symbol made while compiling, at level M, of the smallest version
that holds the text, with the mask the standard's rules choose. `qr::encode<3>(text)`
makes one at run time: `3` is the largest version you take (29 modules a side, 42 bytes at
M, as the program's last line says), and sets the size of what it returns. A text that
does not fit is `std::nullopt`, not a symbol of another size. Four things to know:

- **Leave four light modules all around.** The symbol has none of its own, and a camera
  needs them (the program prints them above, below and at the left).
- **A level for a dirty or curved screen:** `{.level = qr::ecc::high}` restores 30 % of
  the codewords, `low` 7 %; the higher, the larger the symbol for the same text.
- **A fixed size:** `{.min_version = 3}` gives a symbol of version 3 also to a shorter
  text, so a screen's layout does not move when the address does.
- **A long fixed text:** Clang builds `fixed` up to version 4 (62 bytes at M) by default;
  past that, `encode` it at run time, or raise `-fconstexpr-steps`.

`<vtr/qr/qr.hpp>` has all that this page uses. Link `vtr::qr`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Testing your program

There is nothing to replace: a text goes in, modules come out, the same each time. A test
of your drawing compares the modules it draws with `dark(x, y)`, and checks a text one
byte past your version's capacity (`qr::byte_capacity(3, qr::ecc::medium)`).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

- Point 1: `qr::encode<3>(url)`: the version bound is the caller's to choose, a number a
  newcomer has to work out from the text's longest length (`qr::version_for`).
- Point 3: `qr::fixed<"...">` past version 4 needs a compiler option on Clang.

Its symbols match python-qrcode's module for module, and its masks are the standard's
rules' choice. It is experimental: a name may still change.
