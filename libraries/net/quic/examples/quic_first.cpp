// A question over QUIC on this machine: a thermometer answers on a stream, through UDP sockets of
// io_uring, with TLS 1.3 from vtr's TLS library. A second client asks for a server by another name,
// and the handshake refuses it; a third asks where nobody serves, and gives up when the handshake's
// time is out. The credentials are the TLS examples' own (tls/examples/credentials.hpp), at their
// fixed clock.
#include "credentials.hpp"
#include "thermometer.hpp"

#include <array>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/quic/adapter.hpp>
#include <vtr/quic/tls_adapter.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/legacy.hpp>

namespace quic = vtr::quic;
namespace io = vtr::io;
using provider = vtr::tls::default_provider;
using signer = vtr::crypto::ecdsa_p256_sha256::signer;
using client_tls = quic::tls_client_session<provider>;
using server_tls = quic::tls_server_session<provider, signer>;
// A connection's memory, fixed when it is made: 4 streams of 4 KiB each way here (the
// default, 16 of 16 KiB, takes 623 KiB a connection).
using storage = quic::connection_storage<4, 4096>;
using driver = quic::driver<vtr::uring::legacy::udp_socket, vtr::exec::executor>;

namespace {

using thermometer_example::asker;
using thermometer_example::thermometer;

// guide: ending
// What the connection said of its end. The timers and a reset come first: they leave
// `local` true and the code 0. A transport code from 0x100 to 0x1ff is a TLS alert (RFC
// 9001 4.8): the handshake refused the peer.
std::string ending(const quic::connection& c) {
  const quic::close_info& why = c.close_reason();
  char text[96];
  if (why.handshake_timeout)
    std::snprintf(text, sizeof text, "no handshake in time: nobody answers there");
  else if (why.idle)
    std::snprintf(text, sizeof text, "nothing heard for the idle timeout");
  else if (why.reset)
    std::snprintf(text, sizeof text, "reset: the server lost the connection");
  else if (why.version_negotiation)
    std::snprintf(text, sizeof text, "the server speaks no version we do");
  else if (!why.app && why.code >= 0x100 && why.code <= 0x1ff)
    std::snprintf(text, sizeof text, "the handshake refused by %s: %s",
                  why.local ? "us" : "the peer",
                  vtr::tls::alert_name(static_cast<vtr::tls::alert>(why.code - 0x100)));
  else
    std::snprintf(text, sizeof text, "closed by %s, code 0x%llx%s", why.local ? "us" : "the peer",
                  static_cast<unsigned long long>(why.code), why.app ? " (the application's)" : "");
  return text;
}
// guide: end

// guide: ask
// One client connection to `to`: the handshake, the question, the answer, the close.
vtr::task<void> ask(vtr::uring::ring& ring, vtr::exec::executor& loop, io::ipv4_endpoint to,
                    const quic::config& qcfg, const client_tls::config& tcfg,
                    vtr::buffer_pool& datagrams) {
  auto socket = vtr::uring::legacy::bind(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  if (!socket)
    co_return;
  // The connection, its streams' and packets' storage and its TLS session: on the heap, not
  // in this coroutine's frame, which the connection and the session alone make 50 KiB.
  auto memory = std::make_unique<storage>();
  auto connection = std::make_unique<quic::connection>(memory->memory());
  auto tls = std::make_unique<client_tls>(tcfg);
  asker app;
  quic::driver_stats stats;
  driver client(*socket, loop, datagrams, stats);
  if (!connection->connect(qcfg, *tls, quic::to_path(to), loop.now())) {
    std::puts("connect refused: a config the storage cannot hold, or TLS failed to start");
    co_return;
  }
  io::cancel_source stop;
  co_await client.run(*connection, app, stop.token());
  const std::string_view name = tcfg.server_name;
  if (app.answer.empty())
    std::printf("%.*s: no answer, %s\n", static_cast<int>(name.size()), name.data(),
                ending(*connection).c_str());
  else
    std::printf("%.*s says: %s\n", static_cast<int>(name.size()), name.data(), app.answer.c_str());
}
// guide: end

vtr::task<void> morning(vtr::uring::ring& ring, vtr::exec::executor& loop, io::ipv4_endpoint at,
                        const quic::config& qcfg, client_tls::config tcfg,
                        vtr::buffer_pool& datagrams, io::cancel_source& server_stop) {
  co_await ask(ring, loop, at, qcfg, tcfg, datagrams);
  tcfg.server_name = "elsewhere.test"; // the certificate names server.test
  co_await ask(ring, loop, at, qcfg, tcfg, datagrams);
  server_stop.request_cancel();
  // A port where nobody serves (9, discard), with a short wait for the handshake.
  quic::config impatient = qcfg;
  impatient.handshake_timeout = vtr::time::milliseconds(300);
  tcfg.server_name = "nobody.test";
  co_await ask(ring, loop, {at.address(), 9}, impatient, tcfg, datagrams);
}

// The server's two connection slots: each its storage, its connection and the TLS session of
// its handshake. Two, so a second client need not wait for the first one's slot to drain.
struct server_slots {
  storage memory[2];
  quic::connection first{memory[0].memory()}, second{memory[1].memory()};
  quic::connection* slots[2] = {&first, &second};
  const server_tls::config* tls_config = nullptr;
  std::optional<server_tls> tls[2];
  static quic::tls_session* make(void* self, std::size_t i) noexcept {
    auto* s = static_cast<server_slots*>(self);
    s->tls[i].emplace(*s->tls_config); // a fresh handshake for each connection
    return &*s->tls[i];
  }
};

} // namespace

int main() {
  vtr::uring::ring ring;
  if (const auto ready = ring.init(); !ready) {
    std::printf("no io_uring here: %s\n", io::to_string(ready.error()).data());
    return 1;
  }
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> datagrams{2048};

  // guide: secrets
  vtr::random::getrandom_source entropy;
  std::array<std::byte, 32> reset_key{};
  auto server_random =
      vtr::crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(entropy)});
  auto client_random =
      vtr::crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(entropy)});
  if (!entropy.fill(reset_key) || !server_random || !client_random) {
    std::puts("no entropy");
    return 1;
  }
  // The streams a peer may open fit the storage's four: two to ask on, none one-way.
  const quic::config qcfg{.entropy = vtr::random::entropy_ref(entropy),
                          .static_key = reset_key,
                          .max_streams_bidi = 2,
                          .max_streams_uni = 0};
  // guide: end

  // guide: server
  example::fixed_clock certificate_clock; // the examples' certificate is valid on this day
  const auto leaf = example::unhex(example::leaf_hex);
  const auto root = example::unhex(example::root_hex);
  const std::span<const std::byte> chain[] = {leaf};
  auto key = signer::from_private(example::leaf_key());
  auto anchor = vtr::x509::parse_trust_anchor(root);
  if (!key || !anchor)
    return 1;
  constexpr std::string_view alpn[] = {"thermometer"};
  const server_tls::config scfg{.random = *server_random,
                                .clock = vtr::tls::clock_ref(certificate_clock),
                                .certificates = chain,
                                .key = *key,
                                .alpn = alpn};
  auto server = std::make_unique<server_slots>();
  server->tls_config = &scfg;
  quic::endpoint door(
      quic::endpoint_config{.connection = qcfg, .tls = {server.get(), &server_slots::make}},
      server->slots);
  auto socket = vtr::uring::legacy::bind(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  if (!socket)
    return 1;
  thermometer app;
  quic::driver_stats server_stats;
  driver serving(*socket, loop, datagrams, server_stats);
  io::cancel_source server_stop;
  if (!loop.spawn(serving.serve(door, app, server_stop.token())))
    return 1;
  // guide: end

  const vtr::x509::certificate anchors[] = {*anchor};
  vtr::tls::x509_authenticator<provider::schemes> trust(anchors);
  const client_tls::config ccfg{.random = *client_random,
                                .clock = vtr::tls::clock_ref(certificate_clock),
                                .authenticator = trust,
                                .server_name = "server.test",
                                .alpn = alpn};
  vtr::exec::run(loop,
                 morning(ring, loop, socket->local_endpoint(), qcfg, ccfg, datagrams, server_stop),
                 ring);
  vtr::exec::drain(loop, ring);
}
