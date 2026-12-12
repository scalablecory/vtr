// QUIC per-packet costs: protecting and opening a full 1200-byte 1-RTT packet (AEAD and
// header protection) under each suite, parsing a typical payload (ACK and STREAM), and
// a client's whole first datagram (connect and send).
#include <algorithm>
#include <array>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/quic/connection.hpp>
#include <vtr/quic/frame.hpp>
#include <vtr/quic/packet.hpp>
#include <vtr/quic/protection.hpp>

using namespace vtr;
using namespace vtr::quic;

namespace {

// The smoke run (ctest, possibly under a sanitizer on a loaded machine) only proves the
// cases run: 50 iterations instead of 1000. Measured runs are unchanged.
std::uint64_t iterations(std::uint64_t n) {
  return bench::smoke() ? std::min<std::uint64_t>(n, 50) : n;
}

void seal_open(cipher_suite s, std::uint64_t n) {
  n = iterations(n);
  std::array<std::byte, 48> secret{};
  secret[0] = std::byte{1};
  packet_key k;
  if (!k.install(s, std::span(secret.data(), secret_size(s))))
    return;
  std::array<std::byte, 1200> pkt{};
  pkt[0] = std::byte{0x43};
  const std::size_t hdr = 1 + 8 + 4, body = pkt.size() - hdr - 16;
  for (std::uint64_t i = 0; i < n; ++i) {
    const std::span<std::byte> b(pkt.data() + hdr, body + 16);
    bench::do_not_optimize(k.seal(i, std::span(pkt.data(), hdr), b.first(body), b));
    bench::do_not_optimize(protect_header(k, pkt, 9, 4));
    bench::do_not_optimize(unprotect_header(k, pkt, 9));
    bench::do_not_optimize(k.open(i, std::span(pkt.data(), hdr), b, b.first(body)));
  }
}

} // namespace

BENCHMARK("quic: seal and open a 1200-byte packet, AES-128-GCM", n) {
  seal_open(cipher_suite::aes128_gcm_sha256, n);
}

BENCHMARK("quic: seal and open a 1200-byte packet, ChaCha20-Poly1305", n) {
  seal_open(cipher_suite::chacha20_poly1305_sha256, n);
}

BENCHMARK("quic: parse an ACK (4 ranges) and a 1100-byte STREAM frame", n) {
  std::vector<std::byte> payload(1200);
  writer w(payload);
  const std::uint64_t ranges[] = {1000, 990, 980, 970, 960, 950, 940, 900};
  write_ack(w, 25, ranges);
  write_stream_header(w, 4, 123456, 1100, false);
  w.zeros(1100);
  payload.resize(w.size());
  for (std::uint64_t i = 0; i < n; ++i) {
    reader r(payload);
    frame f;
    while (!r.empty() && parse_frame(r, f) == transport_error::no_error)
      bench::do_not_optimize(f.offset);
  }
}

namespace {
class hello_tls final : public tls_session {
public:
  void set_transport_parameters(std::span<const std::byte>) noexcept override {}
  tls_status start(handshake_sink& s) noexcept override {
    static const std::array<std::byte, 300> hello{};
    return s.write_handshake(level::initial, hello) ? tls_status::ok() : tls_status::fail(80);
  }
  tls_status provide(level, std::span<const std::byte>, handshake_sink&) noexcept override {
    return tls_status::ok();
  }
  std::span<const std::byte> peer_transport_parameters() const noexcept override { return {}; }
  bool complete() const noexcept override { return false; }
};
} // namespace

BENCHMARK("quic: a client's first datagram (connect, keys, padded Initial)", n) {
  static connection_storage<4, 1024, 2048, 16> st;
  random::seeded_source ent(1);
  const std::array<std::byte, 32> key{};
  config cfg{.entropy = random::entropy_ref(ent), .static_key = key};
  cfg.max_streams_bidi = cfg.max_streams_uni = 2; // within the 4 slots
  hello_tls tls;
  path_address peer;
  peer.host_len = 4;
  std::array<std::byte, 1500> out{};
  n = iterations(n);
  for (std::uint64_t i = 0; i < n; ++i) {
    connection c(st.memory());
    if (!c.connect(cfg, tls, peer, time::instant{1}))
      return;
    bench::do_not_optimize(c.send(out, time::instant{1}).size);
  }
}

VTR_BENCH_MAIN
