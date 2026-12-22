// Fuzzes the decoder's encoder-stream instructions and field sections, and the encoder's
// decoder-stream instructions. The first octet picks the decoder's maximum capacity and
// the encoder's blocked streams; then chunks of a tag octet (its low two bits: 0 encoder
// stream, 1 a section, 2 decoder stream for the encoder), a length octet and the data.
// Every section the decoder reads is encoded again by an encoder whose peer says what the
// input says, and its mirror decoder must read the same lines (qpack_fuzz_check.hpp).
#include "qpack_fuzz_check.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace qp = vtr::qpack;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 1)
    return 0;
  static constexpr std::size_t capacities[] = {0, 64, 256, 4096};
  const std::size_t capacity = capacities[data[0] & 3];
  std::vector<char> bytes(capacity), scratch(capacity);
  std::vector<qp::dynamic_table::slot> slots(capacity / 32);
  qp::dynamic_table table(bytes, slots);
  qp::decoder dec(table, scratch);
  qpack_fuzz::encoder_pair pair(256, (data[0] & 4) ? 100 : 0);
  std::vector<char> out(1024);
  std::vector<qp::field_line> fields(32);
  std::vector<std::byte> pending;
  std::uint64_t stream = 0;
  std::size_t at = 1;
  while (at + 2 <= size) {
    const unsigned kind = data[at] & 3;
    const std::size_t len = data[at + 1] < size - at - 2 ? data[at + 1] : size - at - 2;
    const auto* chunk = reinterpret_cast<const std::byte*>(data + at + 2);
    at += 2 + len;
    if (kind == 0) {
      pending.insert(pending.end(), chunk, chunk + len);
      const auto used = dec.on_encoder_stream(pending);
      if (!used)
        return 0; // the connection closes
      pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(*used));
      if (pending.size() > qp::decoder::max_partial(table.capacity()))
        __builtin_trap(); // a partial instruction past its bound was not refused
    } else if (kind == 1) {
      const auto r = dec.decode({chunk, len}, {out, fields, 4096});
      if (!r)
        return 0;
      if (r->count > fields.size() || r->bytes > out.size() ||
          (r->blocked && (r->count != 0 || r->required_insert_count <= dec.insert_count())))
        __builtin_trap();
      if (!r->blocked && !r->overflow &&
          !pair.round_trips(stream++, std::span(fields).first(r->count)))
        __builtin_trap();
    } else if (kind == 2) {
      (void)pair.peer_says({chunk, len});
    }
  }
  return 0;
}
