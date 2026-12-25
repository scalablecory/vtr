// Standalone example: a client-only composition (decision 0045's pay-for-use): it links the
// client's state machine, chain validation and signature verification, and nothing of the
// server's (no signing, no ticket sealing); tls_footprint_client_only checks it. It writes
// a ClientHello and reads a server's handshake_failure alert.
#include "credentials.hpp"
#include <cstdio>
#include <vector>
#include <vtr/random/entropy.hpp>
#include <vtr/tls/client.hpp>

int main() {
  using namespace vtr;
  using provider =
      tls::provider<tls::suite_list<tls::aes_128_gcm_sha256>, tls::group_list<tls::x25519>,
                    tls::scheme_list<tls::ecdsa_secp256r1_sha256>>;
  random::seeded_source entropy(4);
  auto drbg = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy)});
  if (!drbg)
    return 1;
  example::fixed_clock clock;
  const std::vector<std::byte> root = example::unhex(example::root_hex);
  auto anchor = x509::parse_trust_anchor(root);
  if (!anchor)
    return 1;
  const x509::certificate anchors[] = {*anchor};
  tls::x509_authenticator<provider::schemes> auth(anchors);
  const tls::client_config<provider, tls::x509_authenticator<provider::schemes>> cfg{
      .random = *drbg,
      .clock = tls::clock_ref(clock),
      .authenticator = auth,
      .server_name = "server.test"};
  std::vector<std::byte> storage(16384), out(2 * tls::max_record + 4096);
  tls::client<provider> client(cfg, storage);
  auto n = client.start(out);
  if (!n)
    return 1;
  std::printf("client: ClientHello, %zu bytes\n", *n);
  // guide: refused
  // The server's answer: an alert record (21), fatal (2), handshake_failure (40): it shares
  // no suite, group or scheme with this client.
  std::byte alert[] = {std::byte{21}, std::byte{3}, std::byte{3}, std::byte{0},
                       std::byte{2},  std::byte{2}, std::byte{40}};
  const tls::step st = client.receive(alert, out);
  if (st.what == tls::event::failed)
    std::printf("client: %s, %s\n", st.from_peer ? "the server refused" : "we refused",
                tls::alert_name(st.error));
  // Every receive from now on fails the same and writes nothing (write and close return
  // internal_error): close the transport.
  const tls::step again = client.receive(alert, out);
  std::printf("again: %s, %zu bytes written\n", again.what == tls::event::failed ? "failed" : "?",
              again.written);
  // guide: end
  return st.what == tls::event::failed && st.from_peer && st.error == tls::alert::handshake_failure
             ? 0
             : 1;
}
