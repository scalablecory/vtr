// QUIC with TLS 1.3 on io_uring UDP sockets: HTTP/0.9 over QUIC ("hq-interop", the QUIC
// interop runner's application), a server and a client, both authenticated by the TLS
// library (vtr/quic/tls_adapter.hpp).
//
//   quic_hq --self-test        serve on loopback in this process with the TLS examples'
//                              credentials (tls/examples/credentials.hpp, at their fixed
//                              clock) and fetch from it twice
//   quic_hq serve --chain LEAF.der --key-file KEY [--connections N]
//                              serve on a loopback UDP port (printed first) with this P-256
//                              credential (KEY: the private key's 32 bytes, big-endian) at
//                              the wall clock; exit once N connections (default 1) were
//                              accepted and have closed
//   quic_hq get PORT --anchor CA.der [--host NAME] [--path P]
//                              GET P (default /) from 127.0.0.1:PORT, verifying the chain
//                              against the anchor for NAME (default server.test) at the
//                              wall clock; the body to stdout
//
// The server answers `GET /N` (N digits) with N bytes of a pattern (byte i is i * 7 + 1
// mod 256) and any other path with a greeting naming it. Secrets come from getrandom(2).
// interop_test.py runs aioquic against both sides.
#include "credentials.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/secret.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/quic/adapter.hpp>
#include <vtr/quic/tls_adapter.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/net.hpp>

using namespace vtr;
using namespace vtr::quic;
using bytes = std::vector<std::byte>;

namespace {

using provider = tls::default_provider;
using signer = crypto::ecdsa_p256_sha256::signer;
using auth_t = tls::x509_authenticator<provider::schemes>;
using client_tls = tls_client_session<provider>;
using server_tls = tls_server_session<provider, signer>;
// 16 streams: the default config's 8 bidirectional and 4 unidirectional must fit.
using storage = connection_storage<16, 65536, 8192, 128>;
using driver_t = driver<uring::udp_socket, exec::executor>;

constexpr std::string_view alpn_list[] = {"hq-interop"};
constexpr std::size_t slot_count = 4;

fixed_buffer_pool<2048, 64> pool;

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

// The P-256 private key from a file of its 32 bytes, read unbuffered into a secret.
std::optional<signer> load_key(const char* path) {
  std::FILE* f = std::fopen(path, "rb");
  if (f == nullptr)
    return std::nullopt;
  (void)std::setvbuf(f, nullptr, _IONBF, 0);
  crypto::secret<33> raw;
  const std::size_t n = std::fread(raw.data(), 1, raw.size(), f);
  (void)std::fclose(f);
  if (n != 32)
    return std::nullopt;
  auto key = signer::from_private(raw.view().first<32>());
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

// --- Server --------------------------------------------------------------------------------

// One request stream: the request line as it arrives, then the response as it leaves.
struct request_state {
  stream_id id = 0;
  bool live = false, answered = false;
  std::string line;
  std::string body;
  std::size_t sent = 0;
};

// The application on each server connection: HTTP/0.9 on the client's bidirectional
// streams.
struct server_app {
  struct per_connection {
    const connection* c = nullptr;
    bool established = false;
    std::array<request_state, 8> streams{};
  };
  std::array<per_connection, slot_count> conns{};
  std::uint64_t served = 0, requests = 0;

  per_connection& of(const connection& c) {
    for (auto& p : conns)
      if (p.c == &c)
        return p;
    for (auto& p : conns)
      if (p.c == nullptr || p.c->state() == conn_state::idle ||
          p.c->state() == conn_state::closed) {
        p = per_connection{};
        p.c = &c;
        return p;
      }
    return conns[0];
  }

  static std::string answer(std::string_view line) {
    std::string_view path = line;
    if (path.starts_with("GET "))
      path.remove_prefix(4);
    while (!path.empty() && (path.back() == '\n' || path.back() == '\r' || path.back() == ' '))
      path.remove_suffix(1);
    if (path.size() > 1 && path[0] == '/' &&
        path.find_first_not_of("0123456789", 1) == std::string_view::npos) {
      const std::size_t n = std::strtoul(std::string(path.substr(1)).c_str(), nullptr, 10);
      std::string body(std::min<std::size_t>(n, 1u << 24), '\0');
      for (std::size_t i = 0; i < body.size(); ++i)
        body[i] = static_cast<char>(i * 7 + 1);
      return body;
    }
    return "hello from vtr quic: " + std::string(path) + "\n";
  }

  void operator()(connection& c) {
    auto& p = of(c);
    event e;
    while (c.poll_event(e)) {
      if (e.kind == event_kind::connected) {
        // A connection object is reused by the endpoint's slot: each handshake starts its
        // state afresh.
        p = per_connection{};
        p.c = &c;
        p.established = true;
        ++served;
      }
      if (e.kind == event_kind::stream_opened)
        for (auto& s : p.streams)
          if (!s.live) {
            s = request_state{};
            s.id = e.stream;
            s.live = true;
            break;
          }
    }
    for (auto& s : p.streams) {
      if (!s.live)
        continue;
      std::array<std::byte, 2048> b{};
      while (!s.answered) {
        bool fin = false;
        auto r = c.read(s.id, b, fin);
        if (!r)
          break;
        s.line.append(reinterpret_cast<const char*>(b.data()), *r);
        if (fin || s.line.size() > 4096) {
          s.body = answer(s.line);
          s.answered = true;
          ++requests;
        }
        if (*r == 0)
          break;
      }
      while (s.answered && s.sent < s.body.size()) {
        const auto rest = std::span(reinterpret_cast<const std::byte*>(s.body.data()) + s.sent,
                                    s.body.size() - s.sent);
        auto r = c.write(s.id, rest.first(std::min<std::size_t>(rest.size(), 16384)),
                         rest.size() <= 16384 ? io::write_option::flush_and_shutdown_write
                                              : io::write_option::none);
        if (!r || *r == 0)
          break;
        s.sent += *r;
      }
      if (s.answered && s.sent == s.body.size())
        s.live = false;
    }
  }
};

struct server_slots {
  std::array<storage, slot_count> mem;
  std::array<std::optional<connection>, slot_count> conns;
  std::array<std::optional<server_tls>, slot_count> tls;
  std::array<connection*, slot_count> ptrs{};
  const server_tls::config* cfg = nullptr;

  explicit server_slots(const server_tls::config& c) : cfg(&c) {
    for (std::size_t i = 0; i < slot_count; ++i) {
      conns[i].emplace(mem[i].memory());
      ptrs[i] = &*conns[i];
    }
  }
  static tls_session* make(void* p, std::size_t i) noexcept {
    auto* self = static_cast<server_slots*>(p);
    self->tls[i].emplace(*self->cfg); // a fresh handshake for each connection
    return &*self->tls[i];
  }
};

task<void> serve_until(driver_t& d, endpoint& ep, server_app& app, exec::executor& ex,
                       io::cancel_source& stop, std::uint64_t connections) {
  ex.spawn(d.serve(ep, app, stop.token()));
  for (;;) {
    bool busy = false;
    for (connection* c : ep.slots())
      busy |= c->state() != conn_state::idle && c->state() != conn_state::closed;
    if (ep.statistics().accepted >= connections && !busy)
      break;
    (void)co_await io::pause_until(ex, ex.now() + time::milliseconds(20), {});
  }
  stop.request_cancel();
}

// --- Client --------------------------------------------------------------------------------

struct client_app {
  std::string request;
  bool opened = false, sent = false, fin = false;
  stream_id id = 0;
  std::string body;
  void operator()(connection& c) {
    event e;
    while (c.poll_event(e)) {
    }
    if (!c.handshake_confirmed() || fin)
      return;
    if (!opened) {
      auto r = c.open_stream(stream_kind::bidi);
      if (!r)
        return;
      id = *r;
      opened = true;
    }
    if (!sent) {
      auto r = c.write(id, std::as_bytes(std::span(request.data(), request.size())),
                       io::write_option::flush_and_shutdown_write);
      sent = r.has_value() && *r == request.size();
    }
    std::array<std::byte, 4096> b{};
    for (;;) {
      bool f = false;
      auto r = c.read(id, b, f);
      if (!r || (*r == 0 && !f))
        break;
      body.append(reinterpret_cast<const char*>(b.data()), *r);
      if (f) {
        fin = true;
        c.close(0);
        break;
      }
    }
  }
};

struct client_run {
  bool connected = false, ok = false;
  std::uint64_t close_code = 0;
  std::string alpn;
};

task<void> fetch(uring::ring& ring, exec::executor& ex, io::ipv4_endpoint to,
                 const client_tls::config& tcfg, const quic::config& qcfg, std::string path,
                 std::string* body, client_run* out) {
  auto sock = uring::udp_socket::bind(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  if (!sock)
    co_return;
  auto mem = std::make_unique<storage>();
  connection c(mem->memory());
  client_tls tls(tcfg);
  client_app app;
  app.request = "GET " + path + "\r\n";
  driver_stats st;
  driver_t d(*sock, ex, pool, st);
  if (!c.connect(qcfg, tls, to_path(to), ex.now())) {
    std::fprintf(stderr, "connect: refused (config or TLS start)\n");
    co_return;
  }
  io::cancel_source stop;
  co_await d.run(c, app, stop.token());
  out->connected = tls.complete();
  out->alpn = std::string(tls.machine().alpn());
  out->close_code = c.close_reason().code;
  // Done: the whole answer, then our own CONNECTION_CLOSE with NO_ERROR (application 0).
  out->ok = app.fin && c.close_reason().local && c.close_reason().code == 0;
  *body = std::move(app.body);
}

// --- Modes ---------------------------------------------------------------------------------

struct quic_secrets {
  random::getrandom_source entropy;
  std::array<std::byte, 32> key{};
  bool init() { return entropy.fill(key); }
  quic::config config() {
    return quic::config{.entropy = random::entropy_ref(entropy), .static_key = key};
  }
};

int run_self_test(uring::ring& ring, exec::executor& ex) {
  quic_secrets qs;
  random::getrandom_source entropy;
  auto sdrbg = drbg(entropy), cdrbg = drbg(entropy);
  if (!qs.init() || !sdrbg || !cdrbg)
    return 2;
  example::fixed_clock clock;
  const bytes leaf = example::unhex(example::leaf_hex), root = example::unhex(example::root_hex);
  const std::span<const std::byte> chain[] = {leaf};
  auto key = signer::from_private(example::leaf_key());
  auto anchor = x509::parse_trust_anchor(root);
  if (!key || !anchor)
    return 2;
  const x509::certificate anchors[] = {*anchor};
  auth_t auth(anchors);
  server_tls::config scfg{
      .random = *sdrbg, .clock = tls::clock_ref(clock), .certificates = chain, .key = *key};
  scfg.alpn = alpn_list;
  client_tls::config ccfg{.random = *cdrbg,
                          .clock = tls::clock_ref(clock),
                          .authenticator = auth,
                          .server_name = "server.test"};
  ccfg.alpn = alpn_list;
  const quic::config qcfg = qs.config();
  auto slots = std::make_unique<server_slots>(scfg);
  endpoint ep(endpoint_config{.connection = qcfg, .tls = {slots.get(), &server_slots::make}},
              slots->ptrs);
  auto sock = uring::udp_socket::bind(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  if (!sock)
    return 2;
  server_app app;
  driver_stats sst;
  driver_t sd(*sock, ex, pool, sst);
  io::cancel_source stop;
  ex.spawn(sd.serve(ep, app, stop.token()));
  std::string a, b;
  client_run ra, rb;
  exec::run(ex, fetch(ring, ex, sock->local_endpoint(), ccfg, qcfg, "/hello", &a, &ra), ring);
  exec::run(ex, fetch(ring, ex, sock->local_endpoint(), ccfg, qcfg, "/100000", &b, &rb), ring);
  stop.request_cancel();
  exec::drain(ex, ring);
  bool pattern = b.size() == 100000;
  for (std::size_t i = 0; pattern && i < b.size(); ++i)
    pattern = b[i] == static_cast<char>(i * 7 + 1);
  std::printf("first: connected %d alpn %s ok %d \"%s\"; second: ok %d, %zu bytes, pattern %d; "
              "served %llu\n",
              ra.connected, ra.alpn.c_str(), ra.ok, a.c_str(), rb.ok, b.size(), pattern,
              static_cast<unsigned long long>(app.served));
  return ra.connected && ra.ok && rb.ok && ra.alpn == "hq-interop" &&
                 a == "hello from vtr quic: /hello\n" && pattern && app.served == 2
             ? 0
             : 1;
}

int run_serve(uring::ring& ring, exec::executor& ex, int argc, char** argv) {
  const char* chain_path = option(argc, argv, "--chain");
  const char* key_path = option(argc, argv, "--key-file");
  if (!chain_path || !key_path)
    return 2;
  auto leaf = read_file(chain_path);
  auto key = leaf ? load_key(key_path) : std::nullopt;
  quic_secrets qs;
  random::getrandom_source entropy;
  auto sdrbg = drbg(entropy);
  if (!leaf || !key || !sdrbg || !qs.init())
    return 2;
  wall_clock clock;
  const std::span<const std::byte> chain[] = {*leaf};
  server_tls::config scfg{
      .random = *sdrbg, .clock = tls::clock_ref(clock), .certificates = chain, .key = *key};
  scfg.alpn = alpn_list;
  const quic::config qcfg = qs.config();
  auto slots = std::make_unique<server_slots>(scfg);
  endpoint ep(endpoint_config{.connection = qcfg, .tls = {slots.get(), &server_slots::make}},
              slots->ptrs);
  auto sock = uring::udp_socket::bind(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  if (!sock)
    return 2;
  std::printf("%u\n", static_cast<unsigned>(sock->local_endpoint().port()));
  std::fflush(stdout);
  server_app app;
  driver_stats sst;
  driver_t sd(*sock, ex, pool, sst);
  io::cancel_source stop;
  const auto n = static_cast<std::uint64_t>(std::atoi(option(argc, argv, "--connections", "1")));
  exec::run(ex, serve_until(sd, ep, app, ex, stop, n), ring);
  exec::drain(ex, ring);
  std::printf("served=%llu requests=%llu accepted=%llu\n",
              static_cast<unsigned long long>(app.served),
              static_cast<unsigned long long>(app.requests),
              static_cast<unsigned long long>(ep.statistics().accepted));
  return ep.statistics().accepted >= n ? 0 : 1;
}

int run_get(uring::ring& ring, exec::executor& ex, int argc, char** argv) {
  const char* anchor_path = option(argc, argv, "--anchor");
  if (argc < 3 || !anchor_path)
    return 2;
  auto root = read_file(anchor_path);
  if (!root)
    return 2;
  auto anchor = x509::parse_trust_anchor(*root);
  quic_secrets qs;
  random::getrandom_source entropy;
  auto cdrbg = drbg(entropy);
  if (!anchor || !cdrbg || !qs.init())
    return 2;
  const x509::certificate anchors[] = {*anchor};
  auth_t auth(anchors);
  wall_clock clock;
  client_tls::config ccfg{.random = *cdrbg,
                          .clock = tls::clock_ref(clock),
                          .authenticator = auth,
                          .server_name = option(argc, argv, "--host", "server.test")};
  ccfg.alpn = alpn_list;
  const auto port = static_cast<std::uint16_t>(std::atoi(argv[2]));
  std::string body;
  client_run r;
  exec::run(ex,
            fetch(ring, ex, {io::ipv4_address::from_octets(127, 0, 0, 1), port}, ccfg, qs.config(),
                  option(argc, argv, "--path", "/"), &body, &r),
            ring);
  exec::drain(ex, ring);
  std::fprintf(stderr, "connected %d alpn %s close 0x%llx\n", r.connected, r.alpn.c_str(),
               static_cast<unsigned long long>(r.close_code));
  std::fwrite(body.data(), 1, body.size(), stdout);
  return r.ok ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
  uring::sized_ring<> ring;
  if (!ring.init())
    return 2;
  uring::monotonic_clock clock;
  exec::fixed_executor<64> ex{time::clock_ref(clock)};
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
