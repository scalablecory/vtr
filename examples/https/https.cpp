// HTTPS on io_uring kernel sockets: the HTTP server and client over tls::stream over
// uring::legacy::tcp_stream (https_app.hpp, which the simulated twin sim.cpp runs on the native
// stack).
//
//   https --self-test           serve on loopback in this process with the examples'
//                               credentials (tls/examples/credentials.hpp, at their fixed
//                               clock), fetch from it twice on one connection, check the
//                               answers and the close_notify
//   https serve --chain LEAF.der --key-file KEY [--connections N] [--tickets N]
//                               serve HTTPS on a loopback port (printed first) with this
//                               P-256 credential (KEY: the private key's 32 bytes,
//                               big-endian) at the wall clock; exit after N connections
//                               (default 1); with --tickets, N session tickets after each
//                               full handshake (none by default); https_h2 also takes
//                               --streams N, the most requests at once that an HTTP/2
//                               client is allowed (no limit by default)
//   https get PORT --anchor CA.der [--host NAME] [--path P]
//                               GET https://NAME/P from 127.0.0.1:PORT (default server.test,
//                               /), verifying the chain against the anchor at the wall
//                               clock; the status to stderr, the body to stdout
//
// Secrets come from getrandom(2). The interop test (interop_test.py) runs curl against
// `serve` and `get` against openssl s_server -www.
#include "credentials.hpp"
#include "https_app.hpp"
#ifdef HTTPS_H2
#include "https_h2.hpp"
#endif

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/secret.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/web_host/crypto_features.hpp>

using namespace vtr;
using bytes = std::vector<std::byte>;

namespace {

#ifdef HTTPS_H2
// h2spec opens a connection per test, and a connection it ends with an error lingers
// for a second (http2's linger) before it frees its TLS slot.
constexpr std::size_t slot_count = 16;
#else
constexpr std::size_t slot_count = 4;
#endif
https_app::slots<slot_count> server_slots;
https_app::slot client_slot;

// Every pool takes slabs from the system pages as it is used and gives them back with one
// spare (decision 0113 item 7): the TLS slots and HTTP/2's stream limit bound them.
paged_buffer_pool<> client_pool{16384};
// The connections' pools, which HTTP/1.1 and HTTP/2 share. A buffer holds a request's head and body
// (http's rule: 64 KiB bodies). HTTP/1.1 takes one per connection; an HTTP/2 connection takes one
// for input, one for output while it writes, and one per request body it buffers (https_h2.hpp);
// when the pages refuse one its connection closes or its stream is refused at once (decision 0124,
// as on the web hosts). A response holds one 4096-octet buffer while it is written, so up to 100
// streams of one HTTP/2 connection (SETTINGS_MAX_CONCURRENT_STREAMS) are open at once instead of
// answered 503.
paged_buffer_pool<> conn_pool{65536 + 4096};
paged_buffer_pool<> resp_pool{4096};

#ifdef HTTPS_H2
// HTTP/2 (the https_h2 build): ALPN offers "h2" first.
paged_buffer_pool<> h2_client_pool{32768};
https_app::h2_server h2;
https_app::h2_server* h2_ptr = &h2;
void offer_h2(https_app::server_context& ctx) { ctx.tls.alpn = https_app::server_alpn_h2; }
#else
https_app::no_h2* h2_ptr = nullptr;
void offer_h2(https_app::server_context&) {}
#endif

struct wall_clock {
  std::uint64_t unix_ms() const noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
  }
};

std::optional<bytes> read_file(const char* path) {
  std::ifstream f(path, std::ios::binary);
  if (!f)
    return std::nullopt;
  const std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  bytes b(s.size());
  std::memcpy(b.data(), s.data(), s.size());
  return b;
}

const char* option(int argc, char** argv, const char* name, const char* fallback = nullptr) {
  for (int i = 1; i + 1 < argc; ++i)
    if (std::strcmp(argv[i], name) == 0)
      return argv[i + 1];
  return fallback;
}

// The P-256 private key from a file of its 32 bytes (big-endian): read unbuffered into a
// secret, which is wiped when it goes, so the only copy left is the signer's. A key on
// the command line would be in /proc/PID/cmdline for every local user to read.
std::optional<https_app::signer> load_key(const char* path) {
  std::FILE* f = std::fopen(path, "rb");
  if (f == nullptr)
    return std::nullopt;
  (void)std::setvbuf(f, nullptr, _IONBF, 0);
  crypto::secret<33> raw; // one more than a key: a longer file is refused
  const std::size_t n = std::fread(raw.data(), 1, raw.size(), f);
  (void)std::fclose(f);
  if (n != 32)
    return std::nullopt;
  auto key = https_app::signer::from_private(raw.view().first<32>());
  if (!key)
    return std::nullopt;
  return std::move(*key);
}

std::optional<crypto::hmac_drbg> drbg(random::getrandom_source& src) {
  auto d = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src)});
  if (!d)
    return std::nullopt;
  return std::move(*d);
}

// SIGTERM or SIGINT: stop serving, end the open connections and report (serve's last line). A
// second one ends those that still send.
volatile std::sig_atomic_t terminate_requested = 0; // how often, 2 at most
extern "C" void on_terminate(int) { terminate_requested = terminate_requested == 0 ? 1 : 2; }

// Serves until `connections` have been handshaken or refused, or a SIGTERM, then stops. Who still
// reads an answer then has the server's own limits for it, until a second signal asks for `cut`.
task<void> serve_for(uring::legacy::tcp_listener& l, exec::executor& ex,
                     https_app::server_context& ctx, io::cancel_source& stop,
                     io::cancel_source& cut, std::uint64_t connections) {
  ctx.http.cut = cut.token();
  ex.spawn(https_app::serve(l, ex, ex, server_slots, ctx, stop.token(), h2_ptr));
  while ((ctx.handshakes + ctx.handshake_failures + ctx.refused < connections ||
          server_slots.in_use() != 0) &&
         terminate_requested == 0)
    (void)co_await io::pause_until(ex, ex.now() + time::milliseconds(20), {});
  stop.request_cancel();
  while (server_slots.in_use() != 0 && terminate_requested != 2)
    (void)co_await io::pause_until(ex, ex.now() + time::milliseconds(20), {});
  cut.request_cancel();
}

task<void> self_test(uring::ring& ring, exec::executor& ex, io::ipv4_endpoint server,
                     const tls::client_config<https_app::provider, https_app::auth_t>& cfg,
                     https_app::exchange_result* r) {
  auto s = co_await uring::legacy::connect(ring, server);
  if (!s)
    co_return;
  co_await https_app::exchange(std::move(*s), client_slot, ex, client_pool, cfg, "server.test",
                               "twelve bytes", r);
}

#ifdef HTTPS_H2
task<void> self_test_h2(uring::ring& ring, exec::executor& ex, io::ipv4_endpoint server,
                        const tls::client_config<https_app::provider, https_app::auth_t>& cfg,
                        https_app::exchange_result* r, std::string* alpn) {
  auto s = co_await uring::legacy::connect(ring, server);
  if (!s)
    co_return;
  co_await https_app::exchange_h2(std::move(*s), client_slot, ex, h2_client_pool, cfg,
                                  "server.test", "twelve bytes", r, alpn);
}

// The HTTP/2 half of the self test: a client offering "h2" gets HTTP/2 (both requests on
// one connection, as two streams); the HTTP/1.1 exchange before it offered no ALPN and
// got HTTP/1.1 from the same server.
bool self_test_h2_part(uring::ring& ring, exec::executor& ex, io::ipv4_endpoint server,
                       tls::client_config<https_app::provider, https_app::auth_t> cfg,
                       const https_app::server_context& ctx) {
  cfg.alpn = https_app::client_alpn_h2;
  https_app::exchange_result r;
  std::string alpn;
  exec::run(ex, self_test_h2(ring, ex, server, cfg, &r, &alpn), ring);
  std::printf("h2: alpn %s, handshake %d, %d %s, %d %s\n", alpn.c_str(), r.handshake,
              r.first_status, r.first.c_str(), r.second_status, r.second.c_str());
  return alpn == "h2" && r.handshake && r.ok && r.first_status == 200 &&
         r.first == "hello GET /first 0" && r.second_status == 200 &&
         r.second == "hello POST /second 12" && ctx.h2_connections == 1 &&
         h2.stats.connections == 1;
}
#endif

int run_self_test(uring::ring& ring, exec::executor& ex) {
  random::getrandom_source entropy;
  auto server_drbg = drbg(entropy), client_drbg = drbg(entropy);
  if (!server_drbg || !client_drbg)
    return 2;
  example::fixed_clock clock; // inside the examples' certificates' validity
  const bytes leaf = example::unhex(example::leaf_hex), root = example::unhex(example::root_hex);
  const std::span<const std::byte> chain[] = {leaf};
  auto key = https_app::signer::from_private(example::leaf_key());
  auto anchor = x509::parse_trust_anchor(root);
  if (!key || !anchor)
    return 2;
  const x509::certificate anchors[] = {*anchor};
  https_app::auth_t auth(anchors);
  https_app::server_context ctx{.tls = {.random = *server_drbg,
                                        .clock = tls::clock_ref(clock),
                                        .certificates = chain,
                                        .key = *key,
                                        .cpu = web_host::cpu_crypto_features()},
                                .http = {},
                                .stats = {},
                                .conn_pool = &conn_pool,
                                .resp_pool = &resp_pool};
  const tls::client_config<https_app::provider, https_app::auth_t> ccfg{
      .random = *client_drbg,
      .clock = tls::clock_ref(clock),
      .authenticator = auth,
      .server_name = "server.test",
      .cpu = web_host::cpu_crypto_features()};
  auto l = uring::legacy::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  if (!l)
    return 2;
  offer_h2(ctx);
  io::cancel_source stop;
  ex.spawn(https_app::serve(*l, ex, ex, server_slots, ctx, stop.token(), h2_ptr));
  https_app::exchange_result r;
  exec::run(ex, self_test(ring, ex, l->local_endpoint(), ccfg, &r), ring);
  bool h2_ok = true;
#ifdef HTTPS_H2
  h2_ok = self_test_h2_part(ring, ex, l->local_endpoint(), ccfg, ctx);
#endif
  stop.request_cancel(); // the server's tasks end before their state goes
  exec::drain(ex, ring);
  std::printf("handshake %d, %d %s, %d %s, close_notify %d\n", r.handshake, r.first_status,
              r.first.c_str(), r.second_status, r.second.c_str(), r.clean_close);
  return r.handshake && r.ok && r.first_status == 200 && r.first == "hello GET /first 0" &&
                 r.second_status == 200 && r.second == "hello POST /second 12" && r.clean_close &&
                 ctx.stats.connections == 1 && h2_ok &&
                 ctx.handshakes == (h2_ptr != nullptr ? 2u : 1u)
             ? 0
             : 1;
}

int run_serve(uring::ring& ring, exec::executor& ex, int argc, char** argv) {
  const char* chain_path = option(argc, argv, "--chain");
  const char* key_path = option(argc, argv, "--key-file");
  if (!chain_path || !key_path)
    return 2;
  auto leaf = read_file(chain_path);
  if (!leaf)
    return 2;
  auto key = load_key(key_path);
  random::getrandom_source entropy;
  auto server_drbg = drbg(entropy);
  if (!key || !server_drbg)
    return 2;
  wall_clock clock;
  const std::span<const std::byte> chain[] = {*leaf};
  https_app::server_context ctx{.tls = {.random = *server_drbg,
                                        .clock = tls::clock_ref(clock),
                                        .certificates = chain,
                                        .key = *key,
                                        .cpu = web_host::cpu_crypto_features()},
                                .http = {},
                                .stats = {},
                                .conn_pool = &conn_pool,
                                .resp_pool = &resp_pool};
  offer_h2(ctx);
#ifdef HTTPS_H2
  if (const char* n = option(argc, argv, "--streams"))
    h2.cfg.protocol.max_concurrent_streams = static_cast<std::uint32_t>(std::atoi(n));
#endif
  // --tickets N: N session tickets after each full handshake, for resumption (RFC 8446
  // 4.6.1), sealed with a key made now from the DRBG.
  tls::ticket_keys<> tickets{web_host::cpu_crypto_features()};
  if (const char* n = option(argc, argv, "--tickets")) {
    if (!tickets.rotate(*server_drbg))
      return 2;
    ctx.tls.tickets = tls::ticket_ref(tickets);
    ctx.tls.tickets_per_handshake = static_cast<std::uint8_t>(std::atoi(n));
  }
  auto l = uring::legacy::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  if (!l)
    return 2;
  (void)std::signal(SIGTERM, on_terminate);
  (void)std::signal(SIGINT, on_terminate);
  std::printf("%u\n", static_cast<unsigned>(l->local_endpoint().port()));
  std::fflush(stdout);
  io::cancel_source stop, cut;
  const auto n = static_cast<std::uint64_t>(std::atoi(option(argc, argv, "--connections", "1")));
  exec::run(ex, serve_for(*l, ex, ctx, stop, cut, n), ring);
  exec::drain(ex, ring);
  // The exit status is 1 when any TLS handshake failed or any connection ended with a TLS
  // alert other than close_notify (sent or received): what the interop tests check.
  std::printf("handshakes=%llu failures=%llu requests=%llu h2=%llu refused=%llu "
              "alerts_sent=%llu alerts_received=%llu\n",
              static_cast<unsigned long long>(ctx.handshakes),
              static_cast<unsigned long long>(ctx.handshake_failures),
              static_cast<unsigned long long>(ctx.stats.requests),
              static_cast<unsigned long long>(ctx.h2_connections),
              static_cast<unsigned long long>(ctx.refused),
              static_cast<unsigned long long>(ctx.tls_alerts_sent),
              static_cast<unsigned long long>(ctx.tls_alerts_received));
  return ctx.handshake_failures == 0 && ctx.tls_alerts_sent == 0 && ctx.tls_alerts_received == 0
             ? 0
             : 1;
}

task<void> get_once(uring::ring& ring, exec::executor& ex, io::ipv4_endpoint to,
                    const tls::client_config<https_app::provider, https_app::auth_t>& cfg,
                    std::string_view host, std::string_view path, int* result) {
  auto s = co_await uring::legacy::connect(ring, to);
  if (!s) {
    std::fprintf(stderr, "connect: %s\n", io::to_string(s.error()).data());
    co_return;
  }
  using conn_t = tls::client<https_app::provider>;
  conn_t conn(cfg, client_slot.storage);
  tls::stream_state<conn_t, uring::tcp_stream> st(conn, std::move(*s), client_slot.spans());
  const bool shaken = co_await https_app::handshake_ended(st);
  if (!shaken) {
    std::fprintf(stderr, "handshake failed, alert %d\n",
                 st.failure() ? static_cast<int>(*st.failure()) : -1);
  } else {
    auto ts = https_app::legacy_handle(st);
    http::client_config hc;
    http::client_stats hs;
    http::client<decltype(ts), exec::executor> c(ts, ex, client_pool, hc, hs);
    std::string body;
    int status = 0;
    const bool ok = co_await https_app::fetch(c, "GET", path, host, {}, &body, &status);
    std::fprintf(stderr, "status %d\n", status);
    std::fwrite(body.data(), 1, body.size(), stdout);
    *result = ok && status == 200 ? 0 : 1;
  }
  st.close();
  co_await st.quiesce();
}

int run_get(uring::ring& ring, exec::executor& ex, int argc, char** argv) {
  const char* anchor_path = option(argc, argv, "--anchor");
  if (argc < 3 || !anchor_path)
    return 2;
  auto root = read_file(anchor_path);
  if (!root)
    return 2;
  auto anchor = x509::parse_trust_anchor(*root);
  random::getrandom_source entropy;
  auto client_drbg = drbg(entropy);
  if (!anchor || !client_drbg)
    return 2;
  const x509::certificate anchors[] = {*anchor};
  https_app::auth_t auth(anchors);
  wall_clock clock;
  const char* host = option(argc, argv, "--host", "server.test");
  const tls::client_config<https_app::provider, https_app::auth_t> cfg{
      .random = *client_drbg,
      .clock = tls::clock_ref(clock),
      .authenticator = auth,
      .server_name = host,
      .cpu = web_host::cpu_crypto_features()};
  const auto port = static_cast<std::uint16_t>(std::atoi(argv[2]));
  int result = 1;
  exec::run(ex,
            get_once(ring, ex, {io::ipv4_address::from_octets(127, 0, 0, 1), port}, cfg, host,
                     option(argc, argv, "--path", "/"), &result),
            ring);
  exec::drain(ex, ring);
  return result;
}

} // namespace

int main(int argc, char** argv) {
  uring::ring ring;
  if (!ring.init())
    return 2;
  uring::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  if (argc == 2 && std::strcmp(argv[1], "--self-test") == 0)
    return run_self_test(ring, ex);
  if (argc >= 2 && std::strcmp(argv[1], "serve") == 0)
    return run_serve(ring, ex, argc, argv);
  if (argc >= 3 && std::strcmp(argv[1], "get") == 0)
    return run_get(ring, ex, argc, argv);
  std::fprintf(stderr,
               "usage: %s --self-test | serve --chain D --key-file K [--connections N] | "
               "get PORT --anchor D [--host H] [--path P]\n",
               argv[0]);
  return 2;
}
