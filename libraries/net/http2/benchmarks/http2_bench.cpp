// HTTP/2 costs: HPACK decoding of a browser-sized request block (Huffman, dynamic table
// references) and encoding of a response block; Huffman both ways; and the connection
// receiving a request HEADERS frame and writing the response HEADERS and DATA.
#include <string>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/http2/connection.hpp>
#include <vtr/http2/hpack.hpp>

using namespace vtr;
using namespace vtr::http2;

namespace {

const http::field browser[] = {
    {":method", "GET"},
    {":scheme", "https"},
    {":authority", "vtr.local"},
    {":path", "/static/app/main.css?v=20261207"},
    {"user-agent", "Mozilla/5.0 (X11; Linux x86_64; rv:140.0) Gecko/20100101 Firefox/140.0"},
    {"accept", "text/css,*/*;q=0.1"},
    {"accept-language", "en-US,en;q=0.5"},
    {"accept-encoding", "gzip, deflate, br, zstd"},
    {"referer", "https://vtr.local/"},
    {"cookie", "session=0123456789abcdef0123456789abcdef"},
    {"cookie", "theme=dark"},
    {"sec-fetch-dest", "style"},
    {"priority", "u=2"},
};

// The block as a browser's second request sends it: the first one filled the table.
struct encoded {
  std::vector<std::byte> first, second;
  encoded() {
    static char t[4096];
    static hpack::dynamic_table::slot s[128];
    hpack::dynamic_table table(t, s, 4096);
    hpack::encoder e(&table);
    for (auto* out : {&first, &second}) {
      out->resize(4096);
      std::size_t n = e.begin_block(out->data());
      for (const auto& f : browser)
        n += e.encode(out->data() + n, f.name, f.value);
      out->resize(n);
    }
  }
};
const encoded blocks;

std::vector<std::byte> frame(frame_type t, std::uint8_t fl, std::uint32_t id,
                             std::span<const std::byte> p) {
  std::vector<std::byte> b(frame_header_size + p.size());
  write_frame_header(b.data(), {static_cast<std::uint32_t>(p.size()), t, fl, id});
  std::copy(p.begin(), p.end(), b.begin() + frame_header_size);
  return b;
}

} // namespace

BENCHMARK("http2: HPACK decode a browser request block (table primed)", n) {
  static char t[4096];
  static hpack::dynamic_table::slot s[128];
  static char out[16384 + 4096];
  static http::field fields[64];
  for (std::uint64_t i = 0; i < n; ++i) {
    hpack::dynamic_table table(t, s, 4096);
    hpack::decoder d(table, 4096);
    bench::do_not_optimize(d.decode(blocks.first, {out, fields, 16384}));
    bench::do_not_optimize(d.decode(blocks.second, {out, fields, 16384}));
  }
}

BENCHMARK("http2: HPACK encode a response block (no dynamic table)", n) {
  const http::field resp[] = {{":status", "200"},
                              {"content-type", "text/html; charset=utf-8"},
                              {"server", "vtr"},
                              {"content-length", "4821"},
                              {"cache-control", "no-store"}};
  std::byte out[512];
  hpack::encoder e;
  for (std::uint64_t i = 0; i < n; ++i) {
    std::size_t m = e.begin_block(out);
    for (const auto& f : resp)
      m += e.encode(out + m, f.name, f.value, hpack::indexing::without);
    bench::do_not_optimize(m);
    bench::do_not_optimize(out[0]);
  }
}

BENCHMARK("http2: Huffman encode and decode a 72-octet user agent", n) {
  const std::string_view ua = browser[4].value;
  std::byte enc[128];
  char dec[128];
  for (std::uint64_t i = 0; i < n; ++i) {
    const std::size_t m = field_coding::huffman_encode(ua, enc);
    bench::do_not_optimize(field_coding::huffman_decode({enc, m}, dec));
  }
}

BENCHMARK("http2: connection receives a request and writes a 1 KiB response", n) {
  std::vector<std::byte> setup;
  for (char c : client_preface)
    setup.push_back(static_cast<std::byte>(c));
  const auto settings = frame(frame_type::settings, 0, 0, {});
  setup.insert(setup.end(), settings.begin(), settings.end());
  static std::byte out[4096];
  static const std::byte body[1024] = {};
  const http::field status[] = {{":status", "200"}};
  const http::field fields[] = {{"content-type", "text/plain"}, {"content-length", "1024"}};
  // Each request is the first block again (no table state needed: literals only).
  std::vector<std::byte> lit(4096);
  {
    hpack::encoder e;
    std::size_t m = 0;
    for (const auto& f : browser)
      m += e.encode(lit.data() + m, f.name, f.value, hpack::indexing::without);
    lit.resize(m);
  }
  // 50 requests per connection: 50 KiB of responses stay within the peer's 65535-octet
  // connection window, which this benchmark never reopens.
  std::vector<std::vector<std::byte>> frames;
  for (std::uint32_t id = 1; id < 100; id += 2)
    frames.push_back(frame(frame_type::headers, flags::end_headers | flags::end_stream, id, lit));
  std::uint64_t done = 0;
  while (done < n) {
    config cfg;
    stats s;
    connection c(cfg, s);
    (void)c.receive(setup);
    (void)c.write_control(out);
    for (std::uint32_t k = 0; k < frames.size() && done < n; ++k, ++done) {
      const std::uint32_t id = 2 * k + 1;
      bench::do_not_optimize(c.receive(frames[k]).ev.kind);
      auto w = c.write_headers(id, {status, {}, fields}, false, out);
      bench::do_not_optimize(w);
      bench::do_not_optimize(c.write_data(id, body, true, out).written);
      (void)c.write_control(out);
    }
  }
}

namespace {

// Requests, `Streams` of them at once: all arrive, all have an answer of `piece` bytes to send,
// and the connection says each time whose turn it is. Beside them `Waiting` older streams are open
// that have nothing to send (events). An operation is one request.
template <std::uint32_t Streams, std::uint32_t Waiting = 0>
void answers_at_once(std::uint64_t n) {
  static constexpr std::size_t piece = 100;
  static std::byte out[4096];
  static const std::byte body[piece] = {};
  const http::field status[] = {{":status", "200"}};
  const http::field request[] = {
      {":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":authority", "h"}};
  std::vector<std::byte> setup;
  for (char c : client_preface)
    setup.push_back(static_cast<std::byte>(c));
  const auto settings = frame(frame_type::settings, 0, 0, {});
  setup.insert(setup.end(), settings.begin(), settings.end());
  std::vector<std::byte> block(256);
  hpack::encoder e;
  std::size_t size = 0;
  for (const auto& f : request)
    size += e.encode(block.data() + size, f.name, f.value, hpack::indexing::without);
  block.resize(size);
  std::byte whole[4];
  write_u32(whole, Streams * piece);
  const auto window = frame(frame_type::window_update, 0, 0, whole);
  auto head = frame(frame_type::headers, flags::end_headers | flags::end_stream, 1, block);
  std::uint32_t id = 1;
  const config cfg;
  stats s;
  connection c(cfg, s);
  (void)c.receive(setup);
  (void)c.receive(window); // room for all of them beside what each has left
  (void)c.write_control(out);
  const auto asked = [&] { // and the head of its answer is out
    write_frame_header(head.data(), {static_cast<std::uint32_t>(size), frame_type::headers,
                                     flags::end_headers | flags::end_stream, id});
    (void)c.receive(head);
    c.release_fields();
    (void)c.write_headers(id, {status, {}, {}}, false, out);
  };
  for (std::uint32_t k = 0; k < Waiting; ++k, id += 2)
    asked();
  for (std::uint64_t done = 0; done < n; done += Streams) {
    for (std::uint32_t k = 0; k < Streams; ++k, id += 2) {
      asked();
      c.set_pending(id, piece, true);
    }
    std::uint32_t sent = 0;
    while (const std::uint32_t next = c.next_stream()) {
      bench::do_not_optimize(c.write_data(next, body, true, out).written);
      ++sent;
    }
    if (sent != Streams)
      __builtin_trap();
    (void)c.receive(window);
    (void)c.write_control(out);
  }
}

} // namespace

BENCHMARK("http2: a request and its answer of 100 bytes, one at a time", n) {
  answers_at_once<1>(n);
}
BENCHMARK("http2: a request and its answer of 100 bytes, of 8 at once", n) {
  answers_at_once<8>(n);
}
BENCHMARK("http2: a request and its answer of 100 bytes, of 64 at once", n) {
  answers_at_once<64>(n);
}
BENCHMARK("http2: a request and its answer of 100 bytes, of 100 at once", n) {
  answers_at_once<100>(n);
}
BENCHMARK("http2: a request and its answer of 100 bytes, of 10000 at once", n) {
  answers_at_once<10000>(n);
}
BENCHMARK("http2: a request and its answer of 100 bytes, beside 7 that wait", n) {
  answers_at_once<1, 7>(n);
}
BENCHMARK("http2: a request and its answer of 100 bytes, beside 99 that wait", n) {
  answers_at_once<1, 99>(n);
}
BENCHMARK("http2: a request and its answer of 100 bytes, beside 9999 that wait", n) {
  answers_at_once<1, 9999>(n);
}

VTR_BENCH_MAIN
