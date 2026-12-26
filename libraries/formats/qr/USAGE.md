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

<!-- output: examples/qr_first.out -->
```text
version 2, mask 6, 25 x 25 modules




        ##############  ##        ######    ##############
        ##          ##  ####  ##  ######    ##          ##
        ##  ######  ##  ####  ##  ####      ##  ######  ##
        ##  ######  ##    ########  ######  ##  ######  ##
        ##  ######  ##  ##  ########  ##    ##  ######  ##
        ##          ##            ####  ##  ##          ##
        ##############  ##  ##  ##  ##  ##  ##############
                                ##  ##  ##
        ##    ################    ####  ####    ##  ######
          ####  ####    ##      ##  ####  ##  ##########
        ######      ##  ##    ####  ##########  ####    ##
          ####  ##              ##  ##  ####  ##  ########
          ####      ##  ########  ############          ##
        ##      ####  ######    ##    ####      ##    ##
        ######      ##  ##  ##      ####  ##  ############
        ##    ##                ##########    ####  ##  ##
        ##  ##########      ######    ############  ####
                        ####  ##        ##      ##    ##
        ##############  ##  ##  ######  ##  ##  ####    ##
        ##          ##  ####  ##  ##  ####      ##      ##
        ##  ######  ##  ####  ##  ##  ##############    ##
        ##  ######  ##  ######  ####  ##  ######  ##  ####
        ##  ######  ##    ##  ##  ##    ####  ####  ######
        ##          ##      ########          ####  ######
        ##############  ##    ######    ######    ##    ##




http://192.168.100.31: version 2, mask 6




        ##############  ##  ####  ##    ##  ##############
        ##          ##  ##    ##  ####      ##          ##
        ##  ######  ##  ######    ##  ####  ##  ######  ##
        ##  ######  ##    ##  ########      ##  ######  ##
        ##  ######  ##  ####    ######      ##  ######  ##
        ##          ##    ##  ########      ##          ##
        ##############  ##  ##  ##  ##  ##  ##############
                          ####  ######
        ##    ############    ##      ##  ##    ##  ######
        ##    ##  ##  ##  ######      ######    ########
        ####  ####  ####      ##  ######  ##########    ##
          ####    ##  ##  ##        ####  ##    ##########
              ##  ##########  ####  ##  ######          ##
        ######        ##          ##  ##      ####    ##
        ######      ##      ########  ######      ########
        ##  ########    ########        ##      ##  ##  ##
        ##  ##    ####  ##          ##  ##########  ####
                        ##    ######  ####      ##    ##
        ##############  ####  ##        ##  ##  ####    ##
        ##          ##  ##      ##  ##  ##      ##    ####
        ##  ######  ##  ##      ####################  ####
        ##  ######  ##  ##  ##      ##      ####  ##  ####
        ##  ######  ##    ##    ##  ##          ##  ######
        ##          ##    ##        ####  ########  ######
        ##############  ##        ########  ##    ##    ##




a symbol<3> holds up to 42 bytes at M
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

## A code for an address that changes

A device's address comes from DHCP and may change while it runs. Keep the last address
beside the symbol, and encode again when the address differs: an encode at version 2
takes about a tenth of a millisecond on a laptop ([measured](README.md#benchmarks)), so
checking once a second costs nothing worth counting. Give it a fixed size, so whatever is
drawn around it stays where it is: every `http://` and IPv4 address fits version 2 at M
(22 bytes of its 26), so `qr::encode<2>(url, {.min_version = 2})` always gives 25 modules
a side. hello-web's display does this, with the name its mDNS answers printed under the
code for a phone that resolves `.local` names.

<!-- example: examples/qr_lease.cpp#lease -->
```cpp
// The code of http:// and the address, kept with the address it was made for.
class address_code {
public:
  // Whether the code changed: false when `address` is the one it holds already.
  bool update(std::uint32_t address) {
    if (address == address_)
      return false;
    address_ = address;
    char url[24]; // "http://255.255.255.255" and its end
    std::snprintf(url, sizeof url, "http://%u.%u.%u.%u", address >> 24, (address >> 16) & 0xff,
                  (address >> 8) & 0xff, address & 0xff);
    // Every such URL fits version 2 at M: always 25 x 25 modules.
    code_ = qr::encode<2>(url, {.min_version = 2});
    return true;
  }
  [[nodiscard]] const qr::symbol<2>& code() const { return *code_; }

private:
  std::uint32_t address_ = 0; // none yet
  std::optional<qr::symbol<2>> code_;
};
```

A lease, the same lease renewed, then a new one:

<!-- output: examples/qr_lease.out -->
```text
c0a8641f: version 2, 25 x 25, mask 6
c0a8641f: unchanged
0a000207: version 2, 25 x 25, mask 2
```

## When it goes wrong

Nothing throws. A text longer than your version holds is `std::nullopt`, as the program
above checks: give the user a shorter link, or take a larger version, whose symbol costs
`(17 + 4 V)^2` bits. Options out of range (a mask past 7, a `min_version` past your
version) are a mistake in the program, and stop it with a panic that says where. A fixed
text too long for every version does not compile.

## Testing your program

There is nothing to replace: a text goes in, modules come out, the same each time. A test
of your drawing compares the modules it draws with `dark(x, y)`, and checks a text one
byte past your version's capacity (`qr::byte_capacity(3, qr::ecc::medium)`).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const std::optional<qr::symbol<3>> lease = qr::encode<3>(url);` breaks 1: the version
  bound is the caller's to choose, a number a newcomer works out from the text's longest
  length (`qr::version_for`).
- `constexpr const auto& name = qr::fixed<"http://vtr.local">;` breaks 3: past version 4,
  Clang needs `-fconstexpr-steps` raised.

Its symbols match python-qrcode's module for module, and its masks are the standard's
rules' choice. It is experimental: a name may still change.
