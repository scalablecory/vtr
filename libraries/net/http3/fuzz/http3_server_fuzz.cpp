// Fuzzes HTTP/3's server connection over a real QUIC connection: quic's in-memory harness
// (vtr/quic/testing/harness.hpp) completes a handshake, the server side gets a
// server_connection, and the input becomes what the client writes on its streams: request
// streams (frames, QPACK field sections, trailers, bodies) and unidirectional streams
// (control, QPACK encoder and decoder, unknown types). The server answers each request in
// the way the input selects: whole, in steps with trailers, read as a pulled body, reset,
// or left alone; the client reads all it is sent.
//
// The input is records, each [control][length][bytes], read as raw octets, or, when the
// first octet is 'X', as the hex text after it (whitespace ignored: the hand-written
// seeds). The first octet of the records sets config::offer_heads (bit 0). Control bits
// 0-3: the stream: 0 to 7 request streams, 8 the client's control stream (its type and
// SETTINGS already sent), 9 and 10 its QPACK encoder and decoder streams (their types
// sent), 11 to 15 other unidirectional streams (nothing sent: the bytes start with its
// type); each opened at its first record. Bit 4: the stream ends after the bytes. Bit 5:
// the link runs before the next record. Bits 6-7: how requests offered from then on are
// answered: 0 respond(), 1 in steps with two trailers, 2 reset (H3_REQUEST_CANCELLED),
// 3 left offered until the end. At most 64 records.
//
// Invariants: no reads outside the input or the buffers (the sanitizers), no leak (every
// request is released at the end), and neither side floods the link or keeps events due
// without end (the harness's settle).
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>
#include <vtr/http3/connection.hpp>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/quic/varint.hpp>

namespace h3 = vtr::http3;
namespace qt = vtr::quic::testing;
using vtr::quic::stream_id;

namespace {

using storage = vtr::quic::connection_storage<32, 8192, 4096, 64>;
constexpr std::size_t max_records = 64;
constexpr std::size_t slots = 16;

int hex_digit(std::uint8_t c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

// The records' octets: `in` itself, or its hex text decoded (a digit left over is dropped).
std::vector<std::byte> records_of(std::span<const std::uint8_t> in) {
  if (in.empty() || in[0] != 'X')
    return {reinterpret_cast<const std::byte*>(in.data()),
            reinterpret_cast<const std::byte*>(in.data()) + in.size()};
  std::vector<std::byte> out;
  int high = -1;
  for (std::size_t i = 1; i < in.size(); ++i) {
    const int digit = hex_digit(in[i]);
    if (digit < 0)
      continue;
    if (high < 0) {
      high = digit;
    } else {
      out.push_back(static_cast<std::byte>(high * 16 + digit));
      high = -1;
    }
  }
  return out;
}

void append_varint(std::vector<std::byte>& out, std::uint64_t v) {
  std::array<std::byte, 8> b{};
  const std::size_t n = vtr::quic::varint_size(v);
  vtr::quic::put_varint_at(b.data(), v, n);
  out.insert(out.end(), b.begin(), b.begin() + static_cast<std::ptrdiff_t>(n));
}

// One run: the pair, the server connection, the client's streams and what they still
// have to write.
struct run {
  explicit run(bool offer_heads) : net(qt::harness_options{.seed = 1}) {
    net.scfg->max_streams_bidi = 12;
    net.scfg->max_streams_uni = 8;
    net.ccfg->max_streams_uni = 4;
    net.reconfigure_server();
    h3::config cfg;
    cfg.offer_heads = offer_heads;
    server.emplace(net.server, memory, cfg);
  }

  qt::basic_harness<storage> net;
  vtr::alloc::arena_memory memory{.page_bytes = 1024};
  std::optional<h3::server_connection> server;
  std::array<std::optional<stream_id>, slots> ids{};
  std::array<std::vector<std::byte>, slots> pending{};
  std::array<bool, slots> pending_fin{};
  std::vector<stream_id> held; // requests left offered, released at the end
  unsigned answer = 0;

  // The client's stream in `slot`, opened at first use (nullopt: QUIC refused one).
  std::optional<stream_id> stream(std::size_t slot) {
    if (ids[slot])
      return ids[slot];
    const auto id = net.client.open_stream(slot < 8 ? vtr::quic::stream_kind::bidi
                                                    : vtr::quic::stream_kind::uni);
    if (!id)
      return std::nullopt;
    ids[slot] = *id;
    if (slot == 8) {
      append_varint(pending[slot], h3::stream_type::control);
      const h3::settings ours{.qpack_max_table_capacity = 4096, .qpack_blocked_streams = 8};
      std::vector<std::byte> s(h3::settings_frame_size(ours));
      h3::write_settings(s.data(), ours);
      pending[slot].insert(pending[slot].end(), s.begin(), s.end());
    } else if (slot == 9) {
      append_varint(pending[slot], h3::stream_type::qpack_encoder);
    } else if (slot == 10) {
      append_varint(pending[slot], h3::stream_type::qpack_decoder);
    }
    return ids[slot];
  }

  void answer_request(stream_id id) {
    static constexpr std::array<std::byte, 5> body{std::byte{'h'}, std::byte{'e'}, std::byte{'l'},
                                                   std::byte{'l'}, std::byte{'o'}};
    if (server->body_pulled(id)) {
      std::array<std::byte, 64> b{};
      for (int i = 0; i < 64; ++i) {
        const h3::body_piece piece = server->read_body(id, b);
        if (piece.size > b.size())
          __builtin_trap();
        if (piece.ended || piece.failed || piece.size == 0)
          break;
      }
    }
    switch (answer) {
    case 0:
      (void)server->respond(id, 200, {}, body);
      return;
    case 1: {
      static constexpr std::array<vtr::http::field, 2> trailers{
          {{"x-sum", "1"}, {"x-note", "fuzz"}}};
      if (!server->respond_head(id, 200, {}) || !server->respond_data(id, body, false) ||
          !server->respond_trailers(id, trailers))
        server->abandon(id);
      else
        server->release(id);
      return;
    }
    case 2:
      server->reset(id, h3::error_code::request_cancelled);
      server->release(id);
      return;
    default:
      held.push_back(id);
      return;
    }
  }

  // Moves events on: the server's into the server_connection (and its requests answered),
  // the client's read and dropped, and the client's pending bytes into QUIC.
  void pump() {
    vtr::quic::event e;
    while (net.server.poll_event(e))
      server->on_quic_event(e);
    h3::event ev;
    while (server->poll(ev)) {
      if (ev.kind == h3::event_kind::request)
        answer_request(ev.stream);
      else if (ev.kind == h3::event_kind::reset)
        server->release(ev.stream);
    }
    while (net.client.poll_event(e)) {
      if (e.kind != vtr::quic::event_kind::readable)
        continue;
      std::array<std::byte, 2048> b{};
      for (int i = 0; i < 64; ++i) {
        bool fin = false;
        const auto r = net.client.read(e.stream, b, fin);
        if (!r || *r == 0 || fin)
          break;
      }
    }
    for (std::size_t slot = 0; slot < slots; ++slot) {
      if (!ids[slot] || (pending[slot].empty() && !pending_fin[slot]))
        continue;
      const auto w =
          net.client.write(*ids[slot], pending[slot],
                           pending_fin[slot] ? vtr::io::write_option::flush_and_shutdown_write
                                             : vtr::io::write_option::flush);
      if (!w)
        continue;
      pending[slot].erase(pending[slot].begin(),
                          pending[slot].begin() + static_cast<std::ptrdiff_t>(*w));
      if (pending[slot].empty())
        pending_fin[slot] = false;
    }
  }

  // Runs the link through what is due within `limit` (the harness's settle).
  void go(vtr::quic::duration limit) {
    if (!net.settle(limit, [this] { pump(); }))
      __builtin_trap(); // a flood, or events due without end: a bug either way
  }
};

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::vector<std::byte> in = records_of({data, size});
  if (in.empty())
    return 0;
  run r((static_cast<std::uint8_t>(in[0]) & 1) != 0);
  if (!r.net.handshake())
    __builtin_trap(); // the double's handshake on a clean link always completes
  r.pump();
  for (std::size_t slot = 8; slot <= 10; ++slot)
    (void)r.stream(slot);
  r.go(vtr::time::milliseconds(50));
  std::size_t at = 1;
  for (std::size_t n = 0; n < max_records && at + 2 <= in.size(); ++n) {
    const auto control = static_cast<std::uint8_t>(in[at]);
    const std::size_t length =
        std::min<std::size_t>(static_cast<std::uint8_t>(in[at + 1]), in.size() - at - 2);
    const std::span<const std::byte> bytes(in.data() + at + 2, length);
    at += 2 + length;
    r.answer = control >> 6;
    const std::size_t slot = control & 0x0f;
    if (r.stream(slot)) {
      r.pending[slot].insert(r.pending[slot].end(), bytes.begin(), bytes.end());
      if ((control & 0x10) != 0)
        r.pending_fin[slot] = true;
    }
    r.pump();
    if ((control & 0x20) != 0)
      r.go(vtr::time::milliseconds(50));
  }
  r.go(vtr::time::milliseconds(300));
  for (const stream_id id : r.held)
    r.server->release(id);
  r.held.clear();
  r.go(vtr::time::milliseconds(50));
  return 0;
}
