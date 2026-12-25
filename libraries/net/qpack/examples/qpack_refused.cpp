// What a peer can send that QPACK refuses, and what the program then closes the connection with;
// and a section with more than the program kept room for, which is no error.
#include <cstdio>
#include <span>
#include <vtr/qpack/decoder.hpp>
#include <vtr/qpack/encoder.hpp>

namespace qpack = vtr::qpack;

// One connection's receiving side. After an error the connection is over, so each case below
// takes a new one.
struct receiver {
  char bytes[256], scratch[256];
  qpack::dynamic_table::slot slots[8];
  qpack::dynamic_table table{bytes, slots};
  qpack::decoder decoder{table, scratch};
  receiver() = default;
  receiver(const receiver&) = delete;
};

// guide: refused
// The errors have no texts of their own: the program gives them words.
const char* in_words(qpack::error why) {
  switch (why) {
  case qpack::error::decompression_failed:
    return "a section that cannot be decoded";
  case qpack::error::encoder_stream_error:
    return "an encoder instruction that cannot be applied";
  case qpack::error::decoder_stream_error:
    return "a decoder instruction that cannot be applied";
  }
  return "?";
}

void report(const char* what, qpack::error why) {
  std::printf("%s: %s, close the connection with 0x%llx\n", what, in_words(why),
              static_cast<unsigned long long>(qpack::error_code(why)));
}

int main() {
  char strings[64];
  qpack::field_line fields[4];
  const qpack::decode_output out{strings, fields, /*max_list_size=*/1024};

  { // A section that refers to entry 0 of a table that has none.
    receiver browser;
    const std::byte ghost[] = {std::byte{0x00}, std::byte{0x00}, std::byte{0x80}};
    if (const auto got = browser.decoder.decode(ghost, out); !got)
      report("a reference to nothing", got.error());
  }
  { // An insertion into a table whose capacity the peer never set: there is no room at all.
    receiver browser;
    const std::byte insert[] = {std::byte{0x41}, std::byte{'a'}, std::byte{0x01}, std::byte{'b'}};
    if (const auto applied = browser.decoder.on_encoder_stream(insert); !applied)
      report("an entry larger than the table", applied.error());
  }
  { // The browser acknowledges a section on stream 7, which the server never sent.
    qpack::encoder server;
    const std::byte ack[] = {std::byte{0x87}};
    if (const auto applied = server.on_decoder_stream(ack); !applied)
      report("an acknowledgment of nothing", applied.error());
  }
  { // Five fields where the program kept room for four: four are kept, and it says so.
    qpack::encoder server; // the static table and literals only
    std::byte section[qpack::encoder::max_prefix_size + 128], no_inserts[64];
    std::byte* const lines = section + qpack::encoder::max_prefix_size;
    std::size_t lines_used = 0;
    server.begin_section(0);
    for (const char* name : {"a", "b", "c", "d", "e"})
      lines_used += server.encode(lines + lines_used, no_inserts, name, "1").section;
    std::byte prefix[qpack::encoder::max_prefix_size];
    const std::size_t prefix_used = server.end_section(prefix);
    std::byte* const start = lines - prefix_used;
    for (std::size_t i = 0; i < prefix_used; ++i)
      start[i] = prefix[i];

    receiver browser;
    const auto got = browser.decoder.decode({start, prefix_used + lines_used}, out);
    if (got && got->overflow && got->list_size <= out.max_list_size)
      std::printf("five lines, %zu kept: past this program's room, not past the limit\n",
                  got->count);
    else if (got && got->overflow)
      std::puts("past the limit we advertised: answer 431");
  }
}
// guide: end
