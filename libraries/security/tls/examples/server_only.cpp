// Standalone example: a server-only composition (decision 0045's pay-for-use): it links
// the server's state machine and signing, and nothing of the client's (no chain
// validation, no signature verification); tls_footprint_server_only checks it. It answers
// a ClientHello that offers nothing it supports with handshake_failure.
#include "credentials.hpp"
#include <cstdio>
#include <vector>
#include <vtr/random/entropy.hpp>
#include <vtr/tls/server.hpp>

int main() {
  using namespace vtr;
  using provider =
      tls::provider<tls::suite_list<tls::aes_128_gcm_sha256>, tls::group_list<tls::x25519>,
                    tls::scheme_list<tls::ecdsa_secp256r1_sha256>>;
  using signer = crypto::ecdsa_p256_sha256::signer;
  random::seeded_source entropy(3);
  auto drbg = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy)});
  auto key = signer::from_private(example::leaf_key());
  if (!drbg || !key)
    return 1;
  example::fixed_clock clock;
  const std::vector<std::byte> leaf = example::unhex(example::leaf_hex);
  const std::span<const std::byte> chain[] = {leaf};
  tls::ticket_keys<> tickets;
  if (!tickets.rotate(*drbg))
    return 1;
  const tls::server_config<provider, signer> cfg{.random = *drbg,
                                                 .clock = tls::clock_ref(clock),
                                                 .certificates = chain,
                                                 .key = *key,
                                                 .tickets = tls::ticket_ref(tickets)};
  std::vector<std::byte> storage(4096), out(2 * tls::max_record + 4096);
  tls::server<provider, signer> server(cfg, storage);

  // A TLS 1.3 ClientHello offering only TLS_CHACHA20_POLY1305_SHA256.
  std::vector<std::byte> hello(512);
  const std::span<std::byte> body = std::span(hello).subspan(tls::record_header_size);
  tls::writer w(body);
  const auto m = tls::begin_message(w, tls::handshake_type::client_hello);
  w.u16(tls::tls12);
  const std::byte random[32] = {};
  w.bytes(random);
  w.u8(0);
  w.u16(2);
  w.u16(tls::chacha20_poly1305_sha256::code);
  w.u8(1);
  w.u8(0);
  const auto e = w.open(2);
  const std::uint16_t versions[] = {tls::tls13, tls::tls12}; // extensions<8..2^16-1>
  tls::write_supported_versions_list(w, versions);
  w.close(e, 0, 0xffff);
  tls::end_message(w, m);
  if (!w.ok())
    return 1;
  auto n = tls::write_plaintext_record(tls::content_type::handshake,
                                       std::span(hello).subspan(tls::record_header_size, w.size()),
                                       hello);
  if (!n)
    return 1;
  const tls::step st = server.receive(std::span(hello).first(*n), out);
  std::printf("server: %s, alert %d, %zu bytes to send\n",
              st.what == tls::event::failed ? "refused" : "answered", static_cast<int>(st.error),
              st.written);
  return st.what == tls::event::failed && st.error == tls::alert::handshake_failure ? 0 : 1;
}
