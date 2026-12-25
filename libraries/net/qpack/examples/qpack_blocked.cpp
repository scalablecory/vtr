// QUIC delivers each stream in order, but not the streams in order among themselves: a
// response's section can come before the encoder stream that inserts its entries. The browser's
// side holds such a section, and decodes it once the entries are there. The encoder stream itself
// comes in two pieces, cut inside an instruction.
#include <algorithm>
#include <cstdio>
#include <span>
#include <vtr/qpack/decoder.hpp>
#include <vtr/qpack/encoder.hpp>

namespace qpack = vtr::qpack;

constexpr std::size_t table_bytes = 1024;

struct side {
  char bytes[table_bytes];
  qpack::dynamic_table::slot slots[table_bytes / 32];
  qpack::dynamic_table table{bytes, slots};
};

int main() {
  static side server, browser;
  qpack::section_record unacknowledged[4];
  qpack::encoder encoder(server.table, unacknowledged);
  char scratch[table_bytes];
  qpack::decoder decoder(browser.table, scratch);

  // The server: one response whose fields are new to the table. With a blocked stream allowed,
  // it may refer to the entries it inserts in the same breath.
  std::byte encoder_stream[256], lines[256], section[300];
  std::size_t stream_used = encoder.configure(encoder_stream, table_bytes, /*blocked=*/1);
  std::size_t lines_used = 0;
  encoder.begin_section(/*stream=*/0);
  for (const auto& [name, value] : {qpack::field_line{"content-type", "image/avif"},
                                    qpack::field_line{"x-shard", "eu-west-3"}}) {
    const auto made = encoder.encode(lines + lines_used, encoder_stream + stream_used, name, value);
    lines_used += made.section;
    stream_used += made.stream;
  }
  std::size_t section_used = encoder.end_section(section);
  for (std::size_t i = 0; i < lines_used; ++i)
    section[section_used++] = lines[i];

  // guide: blocked
  constexpr std::size_t list_bytes = 4096;
  char strings[list_bytes];
  qpack::field_line fields[list_bytes / 32];
  const qpack::decode_output out{strings, fields, list_bytes};
  const std::size_t offered_blocked = 1; // our SETTINGS_QPACK_BLOCKED_STREAMS
  std::size_t held = 0;                  // sections held, which the decoder does not count

  // The section first: nothing to decode it with yet.
  auto got = decoder.decode({section, section_used}, out);
  if (!got) {
    std::printf("section error, close with 0x%llx\n",
                static_cast<unsigned long long>(qpack::error_code(got.error())));
    return 1;
  }
  if (got->blocked) {
    if (++held > offered_blocked) { // RFC 9204 2.2.1: more blocked than we allowed
      std::puts("too many blocked streams, close with 0x200");
      return 1;
    }
    std::printf("blocked: it needs %llu entries, the table has %llu\n",
                static_cast<unsigned long long>(got->required_insert_count),
                static_cast<unsigned long long>(decoder.insert_count()));
  }

  // The encoder stream, in two pieces. A piece is applied where it lies; what it leaves of a
  // cut instruction (at most max_partial of the capacity we offered) is kept, and the next
  // piece goes behind it a part at a time, as much as there is room for.
  std::byte pending[qpack::decoder::max_partial(table_bytes) + 64];
  std::size_t pending_used = 0;
  const std::size_t cut = stream_used / 2;
  for (auto piece :
       {std::span(encoder_stream, cut), std::span(encoder_stream + cut, stream_used - cut)}) {
    const std::size_t piece_size = piece.size();
    while (!piece.empty()) {
      std::span<const std::byte> in = piece;
      if (pending_used != 0) {
        const std::size_t part = std::min(piece.size(), sizeof pending - pending_used);
        for (std::size_t i = 0; i < part; ++i)
          pending[pending_used++] = piece[i];
        piece = piece.subspan(part);
        in = {pending, pending_used};
      } else {
        piece = {};
      }
      const auto applied = decoder.on_encoder_stream(in);
      if (!applied) {
        std::printf("encoder stream error, close with 0x%llx\n",
                    static_cast<unsigned long long>(qpack::error_code(applied.error())));
        return 1;
      }
      const auto rest = in.subspan(*applied); // a cut instruction
      for (std::size_t i = 0; i < rest.size(); ++i)
        pending[i] = rest[i];
      pending_used = rest.size();
    }
    const auto entries = decoder.insert_count();
    std::printf("a piece of %zu octets: %llu entr%s, %zu octets kept for the next\n", piece_size,
                static_cast<unsigned long long>(entries), entries == 1 ? "y" : "ies", pending_used);
  }

  // Now the held section decodes.
  got = decoder.decode({section, section_used}, out);
  if (!got || got->blocked || got->overflow)
    return 1;
  --held;
  // guide: end
  for (std::size_t i = 0; i < got->count; ++i)
    std::printf("  %.*s: %.*s\n", static_cast<int>(fields[i].name.size()), fields[i].name.data(),
                static_cast<int>(fields[i].value.size()), fields[i].value.data());
}
