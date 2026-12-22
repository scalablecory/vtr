// What a server pays per request and response in QPACK: decoding a browser's request
// section (static references and Huffman literals, no dynamic table, as from a peer that
// gives us none), decoding one that references the dynamic table, and encoding a
// response with the static table and a 4 KiB dynamic table.
#include <cstdint>
#include <string_view>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/qpack/decoder.hpp>
#include <vtr/qpack/encoder.hpp>

using namespace vtr;

namespace {

struct request_field {
  std::string_view name, value;
};

constexpr request_field request[] = {
    {":method", "GET"},
    {":scheme", "https"},
    {":authority", "www.example.com"},
    {":path", "/static/app.js?v=20261222"},
    {"user-agent", "Mozilla/5.0 (X11; Linux x86_64; rv:140.0) Gecko/20100101 Firefox/140.0"},
    {"accept", "*/*"},
    {"accept-language", "en-US,en;q=0.5"},
    {"accept-encoding", "gzip, deflate, br"},
    {"referer", "https://www.example.com/"},
    {"cookie", "session=0123456789abcdef0123456789abcdef; theme=dark"},
};

constexpr request_field response[] = {
    {":status", "200"},
    {"content-type", "application/javascript"},
    {"content-length", "48213"},
    {"cache-control", "public, max-age=31536000"},
    {"date", "Tue, 22 Dec 2026 08:00:00 GMT"},
    {"server", "vtr"},
};

// An encoder and the decoder it writes to, both with `capacity`.
struct pair {
  std::vector<char> enc_bytes, dec_bytes, scratch;
  std::vector<qpack::dynamic_table::slot> enc_slots, dec_slots;
  std::vector<qpack::section_record> records = std::vector<qpack::section_record>(16);
  qpack::dynamic_table enc_table, dec_table;
  qpack::encoder enc;
  qpack::decoder dec;

  explicit pair(std::size_t capacity)
      : enc_bytes(capacity), dec_bytes(capacity), scratch(capacity), enc_slots(capacity / 32),
        dec_slots(capacity / 32), enc_table(enc_bytes, enc_slots), dec_table(dec_bytes, dec_slots),
        enc(enc_table, records), dec(dec_table, scratch) {
    std::byte setup[16];
    const std::size_t n = enc.configure(setup, capacity, 100);
    (void)dec.on_encoder_stream({setup, n});
  }

  // Encodes `fields` as one section into `out` (and applies its instructions to the
  // decoder, then acknowledges it); returns the section's size.
  template <std::size_t N>
  std::size_t encode(std::uint64_t stream, const request_field (&fields)[N], std::byte* out) {
    std::byte body[2048], ins[2048];
    std::size_t lines = 0, stream_octets = 0;
    enc.begin_section(stream);
    for (const auto& f : fields) {
      const qpack::written w = enc.encode(body + lines, ins + stream_octets, f.name, f.value);
      lines += w.section;
      stream_octets += w.stream;
    }
    const std::size_t prefix = enc.end_section(out);
    for (std::size_t i = 0; i < lines; ++i)
      out[prefix + i] = body[i];
    (void)dec.on_encoder_stream({ins, stream_octets});
    if (enc.unacknowledged()) { // the section referenced the table: acknowledge it
      std::byte ack[16];
      const std::size_t k = dec.section_acknowledgment(ack, stream, dec.insert_count());
      (void)enc.on_decoder_stream({ack, k});
    }
    return prefix + lines;
  }
};

} // namespace

BENCHMARK("qpack: decode a 10-field browser request, static table and literals", n) {
  pair p(0);
  std::byte section[2048];
  const std::size_t size = p.encode(0, request, section);
  char out[2048];
  qpack::field_line fields[32];
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(section[0]);
    bench::do_not_optimize(p.dec.decode({section, size}, {out, fields, 1u << 16}));
  }
}

BENCHMARK("qpack: decode the same request once its fields are in the dynamic table", n) {
  pair p(4096);
  p.enc.set_max_insert(4096);
  std::byte section[2048];
  (void)p.encode(0, request, section);
  const std::size_t size = p.encode(4, request, section);
  char out[2048];
  qpack::field_line fields[32];
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(section[0]);
    bench::do_not_optimize(p.dec.decode({section, size}, {out, fields, 1u << 16}));
  }
}

BENCHMARK("qpack: encode a 6-field response with a 4 KiB dynamic table", n) {
  pair p(4096);
  std::byte section[2048];
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(p.encode(4 * (i % 64), response, section));
}

VTR_BENCH_MAIN
