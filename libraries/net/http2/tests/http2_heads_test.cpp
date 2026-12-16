// Prepared heads on HTTP/2 (server.hpp's header comment; decisions 0028 and 0048): a
// response that uses an http::prepared_head its handler lists (prepared_heads) goes out as
// that head's HPACK image (http2::prepared_head), :status included, and decodes to the
// fields the same response gets without it; one its handler does not list is encoded field
// by field. Where the encoder has no dynamic table (the default storage) the two are the
// same bytes; with one, a run-time field is indexed and the image is told apart.
#include "adapter_fixture.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include <vtr/http/prepared.hpp>
#include <vtr/http2/prepared.hpp>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// 200 with the default text Content-Type (an http::head_type).
struct text_ok {
  static constexpr std::uint16_t status = 200;
  static constexpr auto fields() noexcept {
    return std::array{http::field{"Content-Type", http::default_content_type()}};
  }
};

// 410 with an HTML Content-Type: a head no handler here lists.
struct gone_html {
  static constexpr std::uint16_t status = 410;
  static constexpr auto fields() noexcept {
    return std::array{http::field{"Content-Type", "text/html"}};
  }
};

// /head uses text_ok's prepared head, /gone gone_html's and /gone-runtime the same at run
// time; anything else gets text_ok's status and fields at run time.
struct unlisted_h {
  void operator()(const http::request& rq, http::response& rs) {
    if (rq.path() == "/head")
      CHECK(rs.use(http::prepared_head<text_ok>));
    if (rq.path() == "/gone")
      CHECK(rs.use(http::prepared_head<gone_html>));
    if (rq.path() == "/gone-runtime") {
      rs.status = 410;
      rs.content_type = "text/html";
    }
    (void)rs.write("same");
  }
};
// The same, listing text_ok.
struct listed_h : unlisted_h {
  using prepared_heads = http::head_list<text_ok>;
};

// A raw client's GET of `path` on a new connection: the HEADERS block the server answered
// it with (its frame's payload), from the bytes as they came.
task<void> headers_block(raw_peer& p, std::string_view path, io::cancel_token stop,
                         std::vector<std::byte>* block) {
  const http::field pseudo[] = {
      {":method", "GET"}, {":scheme", "http"}, {":path", path}, {":authority", "h"}};
  p.used += p.c.write_control(p.spare()); // the preface and SETTINGS
  std::uint32_t id = 0;
  auto w = p.c.write_request({pseudo, {}, {}}, true, p.spare(), id);
  CHECK(w.has_value());
  if (!w)
    co_return;
  p.used += *w;
  std::vector<std::byte> wire;
  bool ended = false;
  while (!ended) {
    if (!co_await flush(p))
      break;
    const std::size_t before = p.have;
    if (!co_await read_some(p, stop))
      break;
    wire.insert(wire.end(), p.in.begin() + static_cast<std::ptrdiff_t>(before),
                p.in.begin() + static_cast<std::ptrdiff_t>(p.have));
    for (;;) {
      const http2::receive_result r = p.c.receive(std::span(p.in.data(), p.have));
      if (r.ev.kind == http2::event_kind::none) {
        p.take(r.consumed);
        break;
      }
      if (r.ev.stream == id && r.ev.kind == http2::event_kind::data)
        p.c.consume(id, r.ev.data.size());
      if (r.ev.stream == id)
        ended = r.ev.end_stream || r.ev.kind == http2::event_kind::reset;
      p.take(r.consumed);
    }
  }
  // The frames as sent (RFC 9113 4.1): the first HEADERS (type 1) of stream `id`.
  auto octet = [&](std::size_t i) { return static_cast<std::uint32_t>(wire[i]); };
  for (std::size_t at = 0; at + 9 <= wire.size();) {
    const std::size_t length = (octet(at) << 16) | (octet(at + 1) << 8) | octet(at + 2);
    const std::uint32_t stream = ((octet(at + 5) & 0x7f) << 24) | (octet(at + 6) << 16) |
                                 (octet(at + 7) << 8) | octet(at + 8);
    if (octet(at + 3) == 1 && stream == id && at + 9 + length <= wire.size()) {
      block->assign(wire.begin() + static_cast<std::ptrdiff_t>(at + 9),
                    wire.begin() + static_cast<std::ptrdiff_t>(at + 9 + length));
      co_return;
    }
    at += 9 + length;
  }
}

// Storage whose encoder has a dynamic table: a field encoded at run time is then indexed
// (RFC 7541 6.2.1), so it differs from a prepared image's literal without indexing.
using indexing_storage = http2::connection_storage<100, 4096, 4096>;

// The block for `path` from a handler of type H, on a connection of its own with `Storage`
// (the default's encoder has no dynamic table).
template <class H, class Storage = http2::connection_storage<>>
std::vector<std::byte> block_of(std::string_view path) {
  fixture_t<H> f;
  auto [client, server] = sim::legacy::make_stream_pair(f.b, f.stream_cfg);
  f.ex.spawn(http2::serve_connection<Storage>(std::move(server), f.ex, f.conn_pool, f.resp_pool,
                                              f.h, f.scfg, f.sstats, f.stop.token()));
  auto s = std::move(client);
  raw_peer p(s, http2::role::client);
  std::vector<std::byte> block;
  CHECK(f.run(headers_block(p, path, f.stop.token(), &block)));
  return block;
}

// The decoded fields ("name: value\n" each) and status of `path` from a handler of type H.
template <class H>
std::string fields_of(std::string_view path) {
  fixture_t<H> f;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const http2::client_request rq[] = {{.authority = "a", .path = path}};
  slot sl;
  http2::client_response rs[] = {sl.r};
  bool ok = false;
  CHECK(f.run(exchange(c, rq, rs, &ok)));
  CHECK(f.run(close(c)));
  return std::to_string(rs[0].status) + "\n" + head(rs[0]);
}

bool starts_with_image(const std::vector<std::byte>& block) {
  const auto& image = http2::prepared_head<text_ok>.bytes;
  return block.size() >= image.size() && std::equal(image.begin(), image.end(), block.begin());
}

} // namespace

TEST_CASE("h2 heads: a listed prepared head goes as its HPACK image, :status first") {
  const std::vector<std::byte> block = block_of<listed_h, indexing_storage>("/head");
  CHECK(starts_with_image(block));
  CHECK_EQ(static_cast<unsigned>(block.at(0)), 0x88u); // :status 200, static index 8
}

TEST_CASE("h2 heads: a head the handler does not list, or none, is encoded field by field") {
  CHECK(!starts_with_image(block_of<unlisted_h, indexing_storage>("/head")));
  CHECK(!starts_with_image(block_of<listed_h, indexing_storage>("/runtime")));
}

TEST_CASE("h2 heads: without an encoder table a prepared head is byte for byte the head "
          "encoded at run time") {
  const std::vector<std::byte> runtime = block_of<listed_h>("/runtime");
  CHECK(starts_with_image(runtime));
  CHECK(block_of<listed_h>("/head") == runtime);
  CHECK(block_of<unlisted_h>("/head") == runtime);
}

TEST_CASE("h2 heads: a prepared head decodes to the fields written without it, in order") {
  const std::string runtime = fields_of<listed_h>("/runtime");
  CHECK_EQ(fields_of<listed_h>("/head"), runtime);
  CHECK_EQ(fields_of<unlisted_h>("/head"), runtime);
  CHECK(runtime.starts_with("200\ncontent-type: text/plain; charset=utf-8\nserver: vtr\n"));
}

TEST_CASE("h2 heads: a head the handler does not list keeps its own fields beside a listed one") {
  const std::string runtime = fields_of<listed_h>("/gone-runtime");
  CHECK(runtime.starts_with("410\ncontent-type: text/html\n"));
  CHECK_EQ(fields_of<listed_h>("/gone"), runtime);
}
