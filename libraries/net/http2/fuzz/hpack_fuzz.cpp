// Fuzzes the HPACK decoder (RFC 7541) on a sequence of field blocks sharing one dynamic
// table, with a data-derived SETTINGS_HEADER_TABLE_SIZE and list limit (the Huffman
// decoder alone is field-coding's `field_coding_huffman_fuzz`). Every decoded field is
// re-encoded and decoded again by a second pair, which must give the same field back (a
// round-trip check).
#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/http2/hpack.hpp>

using namespace vtr::http2;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 3 || size > (1 << 16))
    return 0;
  const auto* in = reinterpret_cast<const std::byte*>(data);

  static char table[4096];
  static hpack::dynamic_table::slot slots[128];
  // SETTINGS_HEADER_TABLE_SIZE: 4096, or 0 to 4064 (then the first block must lower it).
  const std::uint32_t settings =
      (data[0] & 0x80) ? 4096u : static_cast<std::uint32_t>(data[0]) << 5;
  // With both upper bits the table grows from nothing, and the output has room for few octets.
  const bool grows = (data[0] & 0xc0) == 0xc0;
  hpack::dynamic_table t =
      grows ? hpack::dynamic_table(nullptr, 4096, 4096) : hpack::dynamic_table(table, slots, 4096);
  hpack::decoder d(t, 4096);
  d.set_settings_max(settings); // acknowledged before the first block: an update is required
  static char out[16384 + 4096];
  static vtr::http::field fields[64];
  const std::uint32_t max_list = 256u + static_cast<std::uint32_t>(data[1]) * 64u;
  const std::span<char> room = std::span(out).first(grows ? data[1] : sizeof out);
  // Blocks split at data-derived points.
  std::size_t at = 3;
  const std::size_t step = 1 + data[2];
  static char t2[4096], out2[16384 + 4096], t3[4096];
  static hpack::dynamic_table::slot s2[128], s3[128];
  hpack::dynamic_table enc_t(t2, s2, 4096), dec_t(t3, s3, 4096);
  hpack::encoder enc(&enc_t);
  hpack::decoder dec2(dec_t, 4096);
  static vtr::http::field f2[64];
  static std::byte blk[(16384 + 4096) * 2];
  while (at < size) {
    const std::size_t n = size - at < step ? size - at : step;
    const auto r = d.decode({in + at, n}, {room, fields, max_list});
    at += n;
    if (!r)
      continue; // a connection would end here; keep fuzzing the table's state
    if (r->list_size > max_list && !r->overflow)
      __builtin_trap();
    if (t.size() > t.max_size() || t.max_size() > settings)
      __builtin_trap();
    if (r->overflow)
      continue;
    // Round trip through our encoder (names lowercased, so compare lowercased).
    std::size_t m = enc.begin_block(blk);
    for (std::size_t i = 0; i < r->count; ++i)
      m += enc.encode(blk + m, fields[i].name, fields[i].value);
    const auto r2 = dec2.decode({blk, m}, {out2, f2, 0xffffffff});
    if (!r2 || r2->count != r->count)
      __builtin_trap();
    for (std::size_t i = 0; i < r->count; ++i) {
      if (f2[i].value != fields[i].value || f2[i].name.size() != fields[i].name.size())
        __builtin_trap();
      for (std::size_t k = 0; k < f2[i].name.size(); ++k)
        if (f2[i].name[k] != vtr::field_coding::lower(fields[i].name[k]))
          __builtin_trap();
    }
  }
  return 0;
}
