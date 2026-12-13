// Fuzzes the converter's device input: a channel's six result bytes (decode_result), then
// the conversion of the decoded result against a coarse window and a converter
// configuration taken from the rest of the input, and a calibration table fed the codes.
// Checks: an accepted time has REFID's low bits and lies in its window; a table's
// fractions are monotonic in the code and within [0, 1].
#include <cstdint>
#include <cstring>
#include <span>

#include <vtr/gpsdo/capture.hpp>

namespace {

template <class T>
T take(const std::uint8_t*& p, const std::uint8_t* end) {
  T v{};
  const auto n =
      static_cast<std::size_t>(end - p) < sizeof v ? static_cast<std::size_t>(end - p) : sizeof v;
  std::memcpy(&v, p, n);
  p += n;
  return v;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  using namespace vtr::gpsdo;
  if (size < 6)
    return 0;
  const std::uint8_t* p = data + 6;
  const std::uint8_t* end = data + size;
  converter_config c;
  c.divisions = 2 + take<std::uint32_t>(p, end) % ((1u << 20) - 1);
  c.refid_bits = 2 + take<std::uint8_t>(p, end) % 23;
  c.coarse_per_ref = 1 + take<std::uint16_t>(p, end) % 1024;
  c.coarse_at_zero = take<std::int64_t>(p, end) >> 3; // within +-2^60
  coarse_window w{take<std::int64_t>(p, end), take<std::int32_t>(p, end)};

  const auto raw = decode_result(std::span<const std::uint8_t, 6>(data, 6), c);
  if (!raw)
    return 0;
  if (raw->stop >= c.divisions || (raw->refid >> c.refid_bits) != 0)
    __builtin_trap();
  const tdc_converter conv(c);
  const auto t = conv.convert(*raw, w);
  if (t) {
    const std::uint64_t mask = (std::uint64_t{1} << c.refid_bits) - 1;
    if (((static_cast<std::uint64_t>(t->period) - raw->refid) & mask) != 0)
      __builtin_trap();
    // In the window: (period + frac) K - (earliest - at_zero) in [0, span], in doubles
    // with a margin for their rounding.
    const double pos = (static_cast<double>(t->period) + t->frac * 0x1p-32) *
                           static_cast<double>(c.coarse_per_ref) -
                       (static_cast<double>(w.earliest) - static_cast<double>(c.coarse_at_zero));
    const double slack =
        1e-3 +
        1e-15 * (static_cast<double>(t->period < 0 ? -t->period : t->period) * c.coarse_per_ref);
    if (pos < -slack || pos > static_cast<double>(w.span) + slack)
      __builtin_trap();
  }

  // A small table fed codes from the rest of the input.
  if (c.divisions >= 16) {
    code_density<16> cal(density_config{c.divisions, 4, 64});
    while (end - p >= 4)
      cal.add(take<std::uint32_t>(p, end) % (c.divisions + 2));
    cal.update();
    std::uint64_t last = 0;
    for (std::uint32_t code = 0; code < c.divisions; code += 1 + c.divisions / 97) {
      const std::uint64_t f = cal.fraction(code);
      if (f < last || f > q32_one)
        __builtin_trap();
      last = f;
    }
    (void)conv.convert(*raw, w, cal);
  }
  return 0;
}
