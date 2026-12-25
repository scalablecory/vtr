// Three responses of a web server, compressed for HTTP/3 and read back by the browser's side:
// the first teaches the browser's table its fields, the next two refer to them.
#include <cstdio>
#include <span>
#include <vtr/qpack/decoder.hpp>
#include <vtr/qpack/encoder.hpp>

namespace qpack = vtr::qpack;

// What the browser offers in its SETTINGS_QPACK_MAX_TABLE_CAPACITY, and the largest header
// list either side takes (SETTINGS_MAX_FIELD_SECTION_SIZE).
constexpr std::size_t table_bytes = 4096;
constexpr std::size_t list_bytes = 16384;

// The server's side: its copy of the browser's table, and the sections it has not heard back
// about yet. The encoder points into the table, and the table into the arrays: it stays where
// it is.
struct server_side {
  char bytes[table_bytes];
  qpack::dynamic_table::slot slots[table_bytes / 32];
  qpack::dynamic_table table{bytes, slots};
  qpack::section_record unacknowledged[16];
  qpack::encoder encoder{table, unacknowledged};
  server_side() = default;
  server_side(const server_side&) = delete;
};

// The browser's side: its table, and room to decode a new entry's strings.
struct browser_side {
  char bytes[table_bytes];
  qpack::dynamic_table::slot slots[table_bytes / 32];
  qpack::dynamic_table table{bytes, slots};
  char scratch[table_bytes];
  qpack::decoder decoder{table, scratch};
  browser_side() = default;
  browser_side(const browser_side&) = delete;
};

int main() {
  static server_side server;
  static browser_side browser;
  std::byte to_browser[2048]; // the encoder stream, which carries new table entries
  std::size_t stream_used = server.encoder.configure(to_browser, table_bytes, /*blocked=*/16);

  const char* ids[] = {"7f3a", "9c21", "04be"};
  for (std::uint64_t n = 0; n < 3; ++n) {
    const std::uint64_t stream = 4 * n; // the request's QUIC stream
    const qpack::field_line response[] = {
        {":status", "200"},
        {"content-type", "text/html; charset=utf-8"},
        {"cache-control", "max-age=600"},
        {"server", "vtr"},
        {"x-request-id", ids[n]},
    };
    // Write the field lines behind room for the prefix, which comes last.
    std::byte section[qpack::encoder::max_prefix_size + 2048];
    std::byte* const lines = section + qpack::encoder::max_prefix_size;
    std::size_t lines_used = 0, text = 0;
    server.encoder.begin_section(stream);
    for (const auto& [name, value] : response) {
      // encode() checks no room: each buffer must have max_line_size octets free.
      const std::size_t most = qpack::encoder::max_line_size(name, value);
      if (most > sizeof section - qpack::encoder::max_prefix_size - lines_used ||
          most > sizeof to_browser - stream_used) {
        std::puts("the headers are too large for this program");
        return 1;
      }
      // A value that is new each time is not worth a table entry.
      const auto keep =
          name == "x-request-id" ? qpack::indexing::without : qpack::indexing::incremental;
      const auto made =
          server.encoder.encode(lines + lines_used, to_browser + stream_used, name, value, keep);
      lines_used += made.section;
      stream_used += made.stream;
      text += name.size() + value.size() + 4; // "name: value\r\n" in HTTP/1.1
    }
    std::byte prefix[qpack::encoder::max_prefix_size];
    const std::size_t prefix_used = server.encoder.end_section(prefix);
    std::byte* const start = lines - prefix_used;
    for (std::size_t i = 0; i < prefix_used; ++i)
      start[i] = prefix[i];
    const std::span<const std::byte> whole(start, prefix_used + lines_used);

    // The browser: the encoder stream's bytes first, then the response's section. Here each
    // arrives whole; over QUIC either can come cut, as the next section shows.
    const auto applied = browser.decoder.on_encoder_stream({to_browser, stream_used});
    if (!applied) {
      std::printf("encoder stream error, close with 0x%llx\n",
                  static_cast<unsigned long long>(qpack::error_code(applied.error())));
      return 1;
    }
    char strings[list_bytes];
    qpack::field_line fields[list_bytes / 32]; // a line takes at least 32 of the list's size
    const auto got = browser.decoder.decode(whole, {strings, fields, list_bytes});
    if (!got || got->blocked || got->overflow) {
      std::puts("the section did not decode");
      return 1;
    }
    std::printf("response %llu: %zu octets of headers in %zu, and %zu on the encoder stream\n",
                static_cast<unsigned long long>(n + 1), text, whole.size(), stream_used);
    // The fields that refer to the table point into it until the next on_encoder_stream.
    if (n == 2)
      for (std::size_t i = 0; i < got->count; ++i)
        std::printf("  %.*s: %.*s\n", static_cast<int>(fields[i].name.size()),
                    fields[i].name.data(), static_cast<int>(fields[i].value.size()),
                    fields[i].value.data());
    stream_used = 0; // sent

    // The browser's decoder stream: it has the entries the section used, and any others.
    std::byte to_server[2 * qpack::decoder::max_instruction_size];
    std::size_t back = 0;
    if (got->required_insert_count != 0)
      back += browser.decoder.section_acknowledgment(to_server, stream, got->required_insert_count);
    back += browser.decoder.insert_count_increment(to_server + back);
    if (back != 0) {
      const auto heard = server.encoder.on_decoder_stream({to_server, back});
      if (!heard) {
        std::printf("decoder stream error, close with 0x%llx\n",
                    static_cast<unsigned long long>(qpack::error_code(heard.error())));
        return 1;
      }
    }
  }
  std::printf("the browser's table: %llu entries, %llu of %zu octets\n",
              static_cast<unsigned long long>(browser.table.count()),
              static_cast<unsigned long long>(browser.table.size()), table_bytes);
}
