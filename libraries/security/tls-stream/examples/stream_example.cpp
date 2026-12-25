// Standalone example: TLS over a byte stream. A client and a server, each a
// tls::stream_state over one end of a simulated stream pair (any io::byte_stream works:
// a uring or native-stack TCP stream in a real program), run the handshake, the client
// sends a line and shuts down its side (close_notify rides with the line), the server
// answers and shuts down too. Both read to EOF.
#include "credentials.hpp"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls/server.hpp>
#include <vtr/tls_stream/stream.hpp>

using namespace vtr;
using bytes = std::vector<std::byte>;
using provider = tls::default_provider;
using signer = crypto::ecdsa_p256_sha256::signer;
using auth_t = tls::x509_authenticator<provider::schemes>;

namespace {

// One side's buffers: received records, records to send, held plaintext, the handshake's
// reassembly storage.
struct buffers {
  bytes in = bytes(tls::max_record), out = bytes(2 * tls::max_record), plain = bytes(4096),
        storage = bytes(16384);
  tls::stream_buffers spans() { return {.in = in, .out = out, .plain = plain}; }
};

template <class State>
task<void> say(State& s, std::string_view text, io::write_option o, bool* ok) {
  bytes b(text.size());
  std::memcpy(b.data(), text.data(), text.size());
  auto l = lease::borrow(b);
  l.set_region(0, static_cast<std::uint32_t>(b.size()));
  auto w = co_await s.write(std::move(l), {}, o);
  *ok = w.status.has_value() && *w.status == text.size();
}

template <class State>
task<void> hear(State& s, std::string* got, bool* eof) {
  bytes b(1024);
  for (;;) {
    auto r = co_await s.read(lease::borrow(b), {});
    if (!r.status)
      co_return; // canceled
    if (*r.status == 0) {
      *eof = true; // the peer's close_notify
      co_return;
    }
    got->append(reinterpret_cast<const char*>(r.buffer.bytes().data()), r.buffer.size());
  }
}

// A failure (a refused certificate, a broken peer, the transport's) is thrown; each side
// catches it at its top and reports it (decision 0096).
template <class C>
task<void> client_side(C& c, bool* ok, std::string* got, bool* eof) {
  try {
    if (!co_await c.handshake())
      co_return; // canceled
    std::printf("client: connected\n");
    co_await say(c, "hello over tls\n", io::write_option::flush_and_shutdown_write, ok);
    co_await hear(c, got, eof);
  } catch (const vtr::failure& f) {
    std::printf("client: failed: %s\n", f.what());
  }
}

// guide: serve
template <class S>
task<void> server_side(S& s, bool* ok, std::string* got, bool* eof) {
  try {
    if (!co_await s.handshake())
      co_return; // canceled
    std::printf("server: connected\n");
    co_await hear(s, got, eof); // to the client's close_notify
    co_await say(s, "hello back\n", io::write_option::flush_and_shutdown_write, ok);
  } catch (const vtr::failure& f) {
    std::printf("server: failed: %s\n", f.what());
  }
}
// guide: end

template <class C, class S>
task<void> both(C& c, S& s, bool* oks, std::string* got, bool* eofs) {
  co_await when_all(client_side(c, &oks[0], &got[0], &eofs[0]),
                    server_side(s, &oks[1], &got[1], &eofs[1]));
  c.close();
  s.close();
  co_await c.quiesce();
  co_await s.quiesce();
}

} // namespace

int main() {
  // Deterministic generators for the example; a real composition seeds them from the
  // platform entropy source.
  random::seeded_source ce(1), se(2);
  auto cd = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(ce)});
  auto sd = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(se)});
  if (!cd || !sd)
    return 1;
  example::fixed_clock clock;
  // guide: credentials
  const bytes leaf = example::unhex(example::leaf_hex), root = example::unhex(example::root_hex);
  const std::span<const std::byte> chain[] = {leaf};    // DER, the leaf first
  auto key = signer::from_private(example::leaf_key()); // the P-256 key's 32 bytes
  auto anchor = x509::parse_trust_anchor(root);
  if (!key || !anchor)
    return 1;
  const x509::certificate anchors[] = {*anchor};
  auth_t auth(anchors);
  const tls::client_config<provider, auth_t> ccfg{.random = *cd,
                                                  .clock = tls::clock_ref(clock),
                                                  .authenticator = auth,
                                                  .server_name = "server.test"};
  const tls::server_config<provider, signer> scfg{
      .random = *sd, .clock = tls::clock_ref(clock), .certificates = chain, .key = *key};
  // guide: end

  // guide: pair
  sim::world w(1);
  sim::io_backend b(w);
  auto [x, y] = sim::make_stream_pair(b);
  buffers cb, sb;
  tls::client<provider> client(ccfg, cb.storage);
  tls::server<provider, signer> server(scfg, sb.storage);
  tls::stream_state cs(client, std::move(x), cb.spans());
  tls::stream_state ss(server, std::move(y), sb.spans());

  bool oks[2] = {}, eofs[2] = {};
  std::string got[2];
  if (!w.run(both(cs, ss, oks, got, eofs)))
    return 1;
  // guide: end
  std::printf("server read: %s", got[1].c_str());
  std::printf("client read: %s", got[0].c_str());
  std::printf("close_notify both ways: %s\n", eofs[0] && eofs[1] ? "yes" : "no");
  return oks[0] && oks[1] && eofs[0] && eofs[1] && got[1] == "hello over tls\n" &&
                 got[0] == "hello back\n"
             ? 0
             : 1;
}
