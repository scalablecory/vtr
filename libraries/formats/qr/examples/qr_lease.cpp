// A QR code that follows a device's address: encoded again when the address changes, at a
// fixed size, so what is drawn around it stays where it is.
#include <cstdint>
#include <cstdio>
#include <optional>
#include <vtr/qr/qr.hpp>

namespace qr = vtr::qr;

// guide: lease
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
// guide: end

int main() {
  address_code shown;
  // A lease, the same lease renewed, then a new one.
  for (const std::uint32_t address : {0xc0a8641fu, 0xc0a8641fu, 0x0a000207u}) {
    if (!shown.update(address)) {
      std::printf("%08x: unchanged\n", address);
      continue;
    }
    std::printf("%08x: version %d, %d x %d, mask %d\n", address, shown.code().version(),
                shown.code().size(), shown.code().size(), shown.code().mask());
  }
  return 0;
}
