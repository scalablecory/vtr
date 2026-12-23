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
#include <vtr/tls/ticket.hpp>
#include <vtr/uring/legacy.hpp>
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
using driver_t = driver<uring::legacy::udp_socket, exec::executor>;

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

bool has_flag(int argc, char** argv, const char* name) {
  for (int i = 1; i < argc; ++i)
    if (std::strcmp(argv[i], name) == 0)
      return true;
  return false;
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

// One request stream: the request line as it arrives (at most max_line bytes), then the
// response as it leaves. A `GET /N` response is generated as it is written, so a request
// holds no more memory than its line and its greeting, whatever N (review P11T-12).
constexpr std::size_t max_line = 4096;
constexpr std::size_t max_pattern = std::size_t{1} << 24;
// The application error code for a stream refused because every request slot of its
// connection is busy (hq-interop defines none; the peer may retry).
constexpr std::uint64_t refused_code = 0x1;

struct request_state {
  stream_id id = 0;
  bool live = false, answered = false;
  std::string line;
  bool pattern = false; // the body is `size` bytes of the pattern
  std::string greeting; // otherwise this
  std::size_t size = 0, sent = 0;
};

// The application on each server connection: HTTP/0.9 on the client's bidirectional
// streams, up to `streams_per_connection` at once; a stream past them is refused with
// STOP_SENDING and RESET_STREAM (refused_code), not left unread.
constexpr std::size_t streams_per_connection = 8;

struct server_app {
  struct per_connection {
    const connection* c = nullptr;
    bool established = false;
    std::array<request_state, streams_per_connection> streams{};
  };
  std::array<per_connection, slot_count> conns{};
  std::uint64_t served = 0, requests = 0, refused = 0;
  // Each slot's connection and TLS session, for the handshakes' counters.
  std::span<connection* const> slot_conns;
  std::span<const std::optional<server_tls>> slot_tls;
  std::uint64_t resumed = 0, hello_retries = 0;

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

  static void answer(request_state& s) {
    std::string_view path = s.line;
    if (path.starts_with("GET "))
      path.remove_prefix(4);
    while (!path.empty() && (path.back() == '\n' || path.back() == '\r' || path.back() == ' '))
      path.remove_suffix(1);
    if (path.size() > 1 && path[0] == '/' &&
        path.find_first_not_of("0123456789", 1) == std::string_view::npos) {
      const std::size_t n = std::strtoul(std::string(path.substr(1)).c_str(), nullptr, 10);
      s.pattern = true;
      s.size = std::min(n, max_pattern);
    } else {
      s.greeting = "hello from vtr quic: " + std::string(path) + "\n";
      s.size = s.greeting.size();
    }
    s.line = {};
  }

  // Up to out.size() bytes of the response from s.sent on.
  static std::span<const std::byte> next(const request_state& s, std::span<std::byte> out) {
    const std::size_t n = std::min(out.size(), s.size - s.sent);
    if (!s.pattern)
      return std::as_bytes(std::span(s.greeting)).subspan(s.sent, n);
    for (std::size_t i = 0; i < n; ++i)
      out[i] = static_cast<std::byte>((s.sent + i) * 7 + 1);
    return out.first(n);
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
        for (std::size_t i = 0; i < slot_conns.size() && i < slot_tls.size(); ++i)
          if (slot_conns[i] == &c && slot_tls[i]) {
            resumed += slot_tls[i]->machine().resumed() ? 1 : 0;
            hello_retries += slot_tls[i]->machine().hello_retried() ? 1 : 0;
          }
      }
      if (e.kind == event_kind::stream_opened) {
        auto* free = std::find_if(p.streams.begin(), p.streams.end(),
                                  [](const request_state& s) { return !s.live; });
        if (free == p.streams.end()) {
          // Every request slot is busy: refuse the stream explicitly (review P11T-12).
          (void)c.stop_sending(e.stream, refused_code);
          (void)c.reset_stream(e.stream, refused_code);
          ++refused;
          continue;
        }
        *free = request_state{};
        free->id = e.stream;
        free->live = true;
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
        s.line.append(reinterpret_cast<const char*>(b.data()),
                      std::min(*r, max_line + 1 - std::min(s.line.size(), max_line + 1)));
        if (fin || s.line.size() > max_line) {
          answer(s);
          s.answered = true;
          ++requests;
        }
        if (*r == 0)
          break;
      }
      std::array<std::byte, 16384> chunk{};
      while (s.answered && s.live) {
        const auto piece = next(s, chunk);
        const bool last = s.sent + piece.size() == s.size;
        auto r =
            c.write(s.id, piece,
                    last ? io::write_option::flush_and_shutdown_write : io::write_option::none);
        if (!r)
          break;
        s.sent += *r;
        if (s.sent == s.size && last && *r == piece.size())
          s.live = false; // all of it taken, with the FIN (an empty body too)
        else if (*r == 0)
          break;
      }
    }
  }
};

struct server_slots {
  std::array<storage, slot_count> mem;
  std::array<std::optional<connection>, slot_count> conns;
  std::array<std::optional<server_tls>, slot_count> tls;
  std::array<connection*, slot_count> ptrs{};
  // Records of closed connections, so a slot whose connection is closing can serve a new
  // client: h3spec opens a dozen connections that fail their handshake within its
  // two-second wait, each closing for three PTOs.
  std::array<closed_connection, 32> closed{};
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
  bool opened = false, sent = false, fin = false, closed = false;
  stream_id id = 0;
  std::string body;
  // When set, the connection stays open after the answer until the server's ticket came.
  const client_tls* wait_ticket = nullptr;
  void operator()(connection& c) {
    event e;
    while (c.poll_event(e)) {
    }
    if (fin && !closed && (wait_ticket == nullptr || wait_ticket->ticket() != nullptr)) {
      closed = true;
      c.close(0);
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
        if (wait_ticket == nullptr || wait_ticket->ticket() != nullptr) {
          closed = true;
          c.close(0);
        }
        break;
      }
    }
  }
};

struct client_run {
  bool connected = false, ok = false, resumed = false, hello_retried = false;
  std::uint64_t close_code = 0;
  std::string alpn;
  // With keep_ticket: the server's last ticket (its session and bytes), for resumption.
  bool keep_ticket = false;
  std::optional<tls::session> ticket;
  bytes ticket_bytes;
};

task<void> fetch(uring::ring& ring, exec::executor& ex, io::ipv4_endpoint to,
                 const client_tls::config& tcfg, const quic::config& qcfg, std::string path,
                 std::string* body, client_run* out) {
  auto sock = uring::legacy::bind(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  if (!sock)
    co_return;
  auto mem = std::make_unique<storage>();
  connection c(mem->memory());
  client_tls tls(tcfg);
  client_app app;
  app.request = "GET " + path + "\r\n";
  if (out->keep_ticket)
    app.wait_ticket = &tls;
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
  out->resumed = tls.machine().resumed();
  out->hello_retried = tls.machine().hello_retried();
  out->close_code = c.close_reason().code;
  if (out->keep_ticket && tls.ticket() != nullptr) {
    out->ticket_bytes.assign(tls.ticket()->ticket.begin(), tls.ticket()->ticket.end());
    out->ticket.emplace(tls.ticket()->clone());
    out->ticket->ticket = out->ticket_bytes;
  }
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
    quic::config c{.entropy = random::entropy_ref(entropy), .static_key = key};
    // A peer opens no more request streams at once than the server has slots for, so the
    // refusal in server_app is a guard, not the normal path.
    c.max_streams_bidi = streams_per_connection;
    return c;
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
              slots->ptrs, slots->closed);
  auto sock = uring::legacy::bind(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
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
  // Session tickets, so a client can resume (RFC 8446 4.6.1; RFC 9001 4.5).
  tls::ticket_keys<> tickets;
  if (!tickets.rotate(*sdrbg))
    return 2;
  scfg.tickets = tls::ticket_ref(tickets);
  const quic::config qcfg = qs.config();
  auto slots = std::make_unique<server_slots>(scfg);
  // --retry: every client address is validated with a Retry first (RFC 9000 8.1.2).
  endpoint ep(endpoint_config{.connection = qcfg,
                              .tls = {slots.get(), &server_slots::make},
                              .require_retry = has_flag(argc, argv, "--retry")},
              slots->ptrs, slots->closed);
  auto sock = uring::legacy::bind(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  if (!sock)
    return 2;
  std::printf("%u\n", static_cast<unsigned>(sock->local_endpoint().port()));
  std::fflush(stdout);
  server_app app;
  app.slot_conns = slots->ptrs;
  app.slot_tls = slots->tls;
  driver_stats sst;
  driver_t sd(*sock, ex, pool, sst);
  io::cancel_source stop;
  const auto n = static_cast<std::uint64_t>(std::atoi(option(argc, argv, "--connections", "1")));
  exec::run(ex, serve_until(sd, ep, app, ex, stop, n), ring);
  exec::drain(ex, ring);
  std::printf("served=%llu requests=%llu accepted=%llu resumed=%llu hello_retries=%llu "
              "retries=%llu refused_streams=%llu\n",
              static_cast<unsigned long long>(app.served),
              static_cast<unsigned long long>(app.requests),
              static_cast<unsigned long long>(ep.statistics().accepted),
              static_cast<unsigned long long>(app.resumed),
              static_cast<unsigned long long>(app.hello_retries),
              static_cast<unsigned long long>(ep.statistics().retries),
              static_cast<unsigned long long>(app.refused));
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
  const io::ipv4_endpoint to{io::ipv4_address::from_octets(127, 0, 0, 1), port};
  const char* path = option(argc, argv, "--path", "/");
  // --resume: a first connection keeps the server's ticket, a second resumes with it
  // (both answers are written, one after the other).
  const bool resume = has_flag(argc, argv, "--resume");
  std::string body;
  client_run first;
  first.keep_ticket = resume;
  exec::run(ex, fetch(ring, ex, to, ccfg, qs.config(), path, &body, &first), ring);
  exec::drain(ex, ring);
  std::fprintf(stderr, "connected %d alpn %s resumed %d hello_retried %d close 0x%llx\n",
               first.connected, first.alpn.c_str(), first.resumed, first.hello_retried,
               static_cast<unsigned long long>(first.close_code));
  std::fwrite(body.data(), 1, body.size(), stdout);
  if (!resume || !first.ok)
    return first.ok ? 0 : 1;
  if (!first.ticket) {
    std::fprintf(stderr, "no ticket\n");
    return 1;
  }
  client_tls::config again = ccfg;
  again.resume = &*first.ticket;
  std::string body2;
  client_run second;
  exec::run(ex, fetch(ring, ex, to, again, qs.config(), path, &body2, &second), ring);
  exec::drain(ex, ring);
  std::fprintf(stderr, "connected %d alpn %s resumed %d hello_retried %d close 0x%llx\n",
               second.connected, second.alpn.c_str(), second.resumed, second.hello_retried,
               static_cast<unsigned long long>(second.close_code));
  std::fwrite(body2.data(), 1, body2.size(), stdout);
  return second.ok ? 0 : 1;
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
