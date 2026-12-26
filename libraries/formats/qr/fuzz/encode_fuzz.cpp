// Fuzzes qr's encoder with any bytes as the text, the first byte choosing the level (bits 0
// and 1), the mask (bits 2 to 5: 0 to 7, else the penalty rules' choice) and whether the
// text is held to the smallest version (bit 6) or allowed up to 40. It checks only that the
// encoder never fails: a text within the capacity gives a symbol of the smallest version
// that holds it, at the level and mask asked for, and one past it gives none. Nothing here
// throws: encode returns values and panics only on options out of range, which this never
// passes.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/qr/qr.hpp>

namespace qr = vtr::qr;

namespace {

void check(bool ok) {
  if (!ok)
    __builtin_trap();
}

template <int MaxVersion>
void encode_and_check(std::span<const std::uint8_t> text, qr::options opts) {
  const std::optional<qr::symbol<MaxVersion>> s = qr::encode<MaxVersion>(text, opts);
  const int wanted = qr::version_for(text.size(), opts.level);
  if (wanted == 0 || wanted > MaxVersion) {
    check(!s.has_value());
    return;
  }
  check(s.has_value());
  check(s->version() == wanted && s->level() == opts.level);
  check(opts.mask == qr::chosen_mask ? s->mask() >= 0 && s->mask() < 8 : s->mask() == opts.mask);
  // The finder pattern's dark centre and light separator, and the dark module.
  check(s->dark(3, 3) && !s->dark(7, 7) && s->dark(8, s->size() - 8));
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const std::uint8_t choice = data[0];
  const std::span<const std::uint8_t> text(data + 1, size - 1);
  const int mask = (choice >> 2) & 15;
  const qr::options opts{.level = static_cast<qr::ecc>(choice & 3),
                         .mask = mask < 8 ? mask : qr::chosen_mask};
  if ((choice & 64) != 0)
    encode_and_check<4>(text, opts);
  else
    encode_and_check<40>(text, opts);
  return 0;
}
