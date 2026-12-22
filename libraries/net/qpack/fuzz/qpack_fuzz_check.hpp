// The fuzz target's oracle (tested by qpack_test): an encoder and a mirror decoder that
// gets every encoder instruction at once must agree on every section, whatever the
// encoder's peer acknowledges.
#pragma once

#include <vtr/qpack/decoder.hpp>
#include <vtr/qpack/encoder.hpp>

#include <span>
#include <string>
#include <vector>
#include <vtr/field_coding/huffman.hpp>

namespace qpack_fuzz {

namespace qp = vtr::qpack;

// An encoder and the decoder it writes to, over vectors.
class encoder_pair {
public:
  explicit encoder_pair(std::size_t capacity, std::size_t blocked)
      : enc_bytes_(capacity), dec_bytes_(capacity), scratch_(capacity), enc_slots_(capacity / 32),
        dec_slots_(capacity / 32), records_(8), enc_table_(enc_bytes_, enc_slots_),
        dec_table_(dec_bytes_, dec_slots_), enc_(enc_table_, records_), dec_(dec_table_, scratch_) {
    std::byte setup[16];
    const std::size_t n = enc_.configure(setup, capacity, blocked);
    (void)dec_.on_encoder_stream({setup, n});
  }

  // Encodes `lines` as one section of `stream` and decodes it with the mirror: false
  // when the decoder refuses it, blocks, or reads other lines.
  bool round_trips(std::uint64_t stream, std::span<const qp::field_line> lines) {
    std::vector<std::byte> section(qp::encoder::max_prefix_size), instructions;
    std::vector<std::byte> body;
    enc_.begin_section(stream);
    for (const qp::field_line& f : lines) {
      const std::size_t room = qp::encoder::max_line_size(f.name, f.value);
      const std::size_t at = body.size(), at_stream = instructions.size();
      body.resize(at + room);
      instructions.resize(at_stream + room);
      const qp::written w =
          enc_.encode(body.data() + at, instructions.data() + at_stream, f.name, f.value);
      body.resize(at + w.section);
      instructions.resize(at_stream + w.stream);
    }
    section.resize(enc_.end_section(section.data()));
    section.insert(section.end(), body.begin(), body.end());
    const auto used = dec_.on_encoder_stream(instructions);
    if (!used || *used != instructions.size())
      return false;
    std::vector<char> out(64 + body.size() * 8);
    std::vector<qp::field_line> fields(lines.size() + 1);
    const auto r = dec_.decode(section, {out, fields, ~std::uint64_t{0}});
    if (!r || r->blocked || r->overflow || r->count != lines.size())
      return false;
    for (std::size_t i = 0; i < lines.size(); ++i) {
      std::string lowered(lines[i].name);
      for (char& c : lowered)
        c = vtr::field_coding::lower(c);
      if (fields[i].name != lowered || fields[i].value != lines[i].value)
        return false;
    }
    return true;
  }

  // The encoder's peer's decoder instructions (any octets): what on_decoder_stream says.
  bool peer_says(std::span<const std::byte> in) { return enc_.on_decoder_stream(in).has_value(); }

private:
  std::vector<char> enc_bytes_, dec_bytes_, scratch_;
  std::vector<qp::dynamic_table::slot> enc_slots_, dec_slots_;
  std::vector<qp::section_record> records_;
  qp::dynamic_table enc_table_, dec_table_;
  qp::encoder enc_;
  qp::decoder dec_;
};

} // namespace qpack_fuzz
