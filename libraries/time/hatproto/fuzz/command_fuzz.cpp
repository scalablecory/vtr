// Fuzzes the $PVTRC parser with arbitrary lines: a line it accepts must format back to
// the same sentence (up to the checksum's letter case and the line ending) and parse to
// the same fields. The input's bytes also fill $PVTRT, $PVTRS and $PVTRX fields: whatever
// the formatter accepts must be at most 82 characters, end in CR LF, and carry the
// checksum of what it wrote.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vtr/hatproto/text.hpp>

using namespace vtr::hatproto;

namespace {

void check_sentence(const std::array<char, 128>& buf, size_result n) {
  if (!n)
    return;
  const std::string_view s(buf.data(), *n);
  if (s.size() > max_sentence || s.size() < 6 || s[0] != '$' || !s.ends_with("\r\n") ||
      s[s.size() - 5] != '*')
    __builtin_trap();
  unsigned sum = 0;
  for (const char c : s.substr(1, s.size() - 6)) {
    if (c == '*' || c == '$' || c < 0x20 || c > 0x7e)
      __builtin_trap();
    sum ^= static_cast<unsigned char>(c);
  }
  const char hex[] = "0123456789ABCDEF";
  if (s[s.size() - 4] != hex[sum >> 4] || s[s.size() - 3] != hex[sum & 15])
    __builtin_trap();
}

template <class T>
T fill(const std::uint8_t* data, std::size_t size) {
  T t{};
  std::memcpy(&t, data, size < sizeof t ? size : sizeof t);
  return t;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size > 4096)
    return 0;
  const std::string_view line(reinterpret_cast<const char*>(data), size);
  if (const auto c = parse_command(line)) {
    if (c->name.empty() || c->arg_count > command::max_args)
      __builtin_trap();
    std::array<char, 128> buf{};
    const auto n = format_command(buf, c->name, std::span(c->args.data(), c->arg_count));
    if (!n)
      __builtin_trap();
    const std::string_view out(buf.data(), *n);
    std::string_view in = line;
    if (in.ends_with("\r\n"))
      in.remove_suffix(2);
    else if (in.ends_with('\n'))
      in.remove_suffix(1);
    // The same up to the checksum digits, which may differ in case only.
    if (out.size() != in.size() + 2 || out.substr(0, in.size() - 2) != in.substr(0, in.size() - 2))
      __builtin_trap();
    for (std::size_t i = in.size() - 2; i < in.size(); ++i)
      if ((in[i] | 0x20) != (out[i] | 0x20))
        __builtin_trap();
    const auto again = parse_command(out);
    if (!again || again->name != c->name || again->arg_count != c->arg_count)
      __builtin_trap();
    for (std::size_t i = 0; i < c->arg_count; ++i)
      if (again->args[i] != c->args[i])
        __builtin_trap();
  }

  // The formatters, with field values from the input. The optionals are set apart from
  // the memcpy so their engaged flags stay valid.
  std::array<char, 128> buf{};
  pvtrt t{};
  t.time = fill<utc_time>(data, size);
  t.mode = static_cast<mode>(size > 8 ? data[8] % 6 : 0);
  if (size >= 48) {
    std::int64_t v[4];
    std::memcpy(v, data + 16, sizeof v);
    if (data[9] & 1)
      t.gnss_offset = v[0];
    if (data[9] & 2)
      t.ocxo_offset = v[1];
    if (data[9] & 4)
      t.ensemble_offset = v[2];
    if (data[9] & 8)
      t.uncertainty = static_cast<std::uint64_t>(v[3]);
  }
  check_sentence(buf, format_sentence(buf, t));

  pvtrs s{};
  if (size >= 40) {
    s.mode = static_cast<mode>(data[0] % 6);
    s.fix = data[1] % 5;
    s.satellites = data[2];
    std::memcpy(&s.receiver_resets, data + 3, 2);
    std::uint64_t h;
    std::memcpy(&h, data + 8, 8);
    if (data[5] & 1)
      s.holdover_1h = h;
    std::int32_t temp;
    std::memcpy(&temp, data + 16, 4);
    if (data[5] & 2)
      s.ocxo_temperature_mc = temp;
    std::memcpy(&s.coarse, data + 20, 4);
    std::memcpy(&s.fine, data + 24, 4);
    std::memcpy(&s.alarms, data + 28, 4);
  }
  check_sentence(buf, format_sentence(buf, s));

  pvtrx x{};
  x.time = fill<utc_time>(data, size);
  if (size >= 32) {
    std::memcpy(&x.count.cycles, data + 16, 8);
    std::memcpy(&x.count.fraction, data + 24, 4);
  }
  check_sentence(buf, format_sentence(buf, x));
  return 0;
}
