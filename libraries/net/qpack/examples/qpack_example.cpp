// An encoder and a decoder with 256-octet dynamic tables: a response encoded twice, the
// second time referencing the entries the first inserted, decoded both times.
#include <cstdio>
#include <vtr/qpack/decoder.hpp>
#include <vtr/qpack/encoder.hpp>

namespace qp = vtr::qpack;

namespace {

char enc_bytes[256], dec_bytes[256], scratch[256];
qp::dynamic_table::slot enc_slots[8], dec_slots[8];
qp::section_record records[4];

} // namespace

int main() {
  qp::dynamic_table enc_table(enc_bytes, enc_slots), dec_table(dec_bytes, dec_slots);
  qp::encoder enc(enc_table, records);
  qp::decoder dec(dec_table, scratch);
  std::byte stream[512], section[512];
  std::size_t stream_used = enc.configure(stream, 256, 1); // the peer's SETTINGS
  for (int round = 0; round < 2; ++round) {
    std::byte lines[256];
    std::size_t used = 0;
    enc.begin_section(0);
    for (const auto [name, value] :
         {qp::field_line{":status", "200"}, qp::field_line{"x-request-id", "a1b2"}}) {
      const qp::written w = enc.encode(lines + used, stream + stream_used, name, value);
      used += w.section;
      stream_used += w.stream;
    }
    std::size_t n = enc.end_section(section);
    for (std::size_t i = 0; i < used; ++i)
      section[n++] = lines[i];
    // The peer: its encoder stream first, then the section.
    if (!dec.on_encoder_stream({stream, stream_used}))
      return 1;
    stream_used = 0;
    char out[256];
    qp::field_line fields[8];
    const auto r = dec.decode({section, n}, {out, fields, 4096});
    if (!r || r->blocked || r->count != 2)
      return 1;
    std::printf("section %d: %zu octets, %llu table entries:", round, n,
                static_cast<unsigned long long>(dec_table.count()));
    for (std::size_t i = 0; i < r->count; ++i)
      std::printf(" %.*s=%.*s", static_cast<int>(fields[i].name.size()), fields[i].name.data(),
                  static_cast<int>(fields[i].value.size()), fields[i].value.data());
    std::printf("\n");
    std::byte ack[qp::decoder::max_instruction_size];
    if (r->required_insert_count &&
        !enc.on_decoder_stream({ack, dec.section_acknowledgment(ack, 0, r->required_insert_count)}))
      return 1;
  }
  return 0;
}
