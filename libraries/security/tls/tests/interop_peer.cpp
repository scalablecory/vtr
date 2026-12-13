// The vtr side of the OpenSSL interoperability test (interop_test.py): the client or the
// server state machine over a blocking TCP socket. Hosted test code: POSIX sockets, the
// wall clock, getrandom(2) for the DRBGs' entropy.
//
//   interop_peer server --chain A.der[,B.der] --key-type p256|p384|ed25519 --key HEX
//                [--alpn a,b] [--names a,b] [--connections N] [--tickets N] [--echo]
//     prints its port, then serves N connections one after another: each line it reads it
//     answers with "vtr:" and the line; a line "update-keys" first sends a KeyUpdate asking
//     for the peer's; a line "close" is answered, then the server sends its close_notify
//     first and waits for the peer's. After the peer's close_notify it sends its own.
//     With --echo it sends back what it reads, as it reads it (tlsfuzzer's echo tests).
//   interop_peer client --port P --anchor CA.der [--host H] [--alpn a,b] [--resume]
//                [--key-update] [--no-data] [--wait-for TEXT]
//     connects, sends "hello from vtr\n", expects the echo server's answer (s_server -rev:
//     the line reversed); with --key-update it asks for a KeyUpdate and sends a second
//     line; with --resume it reconnects with the ticket it was given and checks it resumed;
//     with --no-data it sends no line, waits for a ticket and closes (s_server's default
//     mode, the one that prints the exporter's output); with --wait-for it sends no line
//     and waits until the server has sent TEXT (s_server's stdin, after its commands).
//
// Each connection's outcome is printed as one line of key=value pairs for the script.
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <netinet/in.h>
#include <optional>
#include <string>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>
#include <vtr/tls/client.hpp>
#include <vtr/tls/server.hpp>

namespace {

using namespace vtr;
using bytes = std::vector<std::byte>;

struct wall_clock {
  std::uint64_t unix_ms() const noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
  }
};

struct os_entropy {
  bool fill(std::span<std::byte> out) noexcept {
    std::size_t done = 0;
    while (done < out.size()) {
      const ssize_t r = ::getrandom(out.data() + done, out.size() - done, 0);
      if (r < 0) {
        if (errno == EINTR)
          continue;
        return false;
      }
      done += static_cast<std::size_t>(r);
    }
    return true;
  }
};

[[noreturn]] void die(const char* what) {
  std::fprintf(stderr, "interop_peer: %s\n", what);
  std::exit(2);
}

bytes read_file(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f)
    die(("cannot read " + path).c_str());
  const std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  bytes b(s.size());
  std::memcpy(b.data(), s.data(), s.size());
  return b;
}

bytes unhex(const std::string& h) {
  bytes out(h.size() / 2);
  auto nib = [](char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = static_cast<std::byte>(nib(h[2 * i]) * 16 + nib(h[2 * i + 1]));
  return out;
}

std::vector<std::string> split(const std::string& s) {
  std::vector<std::string> out;
  std::size_t at = 0;
  while (at <= s.size() && !s.empty()) {
    const std::size_t comma = s.find(',', at);
    out.push_back(s.substr(at, comma == std::string::npos ? std::string::npos : comma - at));
    if (comma == std::string::npos)
      break;
    at = comma + 1;
  }
  return out;
}

struct args {
  std::vector<std::string> v;
  std::optional<std::string> get(const char* name) const {
    for (std::size_t i = 0; i + 1 < v.size(); ++i)
      if (v[i] == name)
        return v[i + 1];
    return std::nullopt;
  }
  bool has(const char* name) const {
    for (const auto& s : v)
      if (s == name)
        return true;
    return false;
  }
};

bool send_all(int fd, std::span<const std::byte> b) {
  while (!b.empty()) {
    const ssize_t n = ::send(fd, b.data(), b.size(), MSG_NOSIGNAL);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return false;
    b = b.subspan(static_cast<std::size_t>(n));
  }
  return true;
}

struct summary {
  bool connected = false;
  bool failed = false;
  int alert_code = -1;
  bool from_peer = false;
  bool peer_closed = false;
  std::size_t tickets = 0;
  bytes last_ticket;
  std::string data;
};

// Reads from the socket into `in` and steps `e` until `until` holds, the peer closes or
// the endpoint fails. False when the socket closed or failed first.
template <class E, class F>
bool run_until(E& e, int fd, bytes& in, summary& s, F&& until) {
  bytes out(2 * tls::max_record + 4096);
  std::byte buf[16384];
  for (;;) {
    for (;;) {
      const tls::step st = e.receive(in, out);
      if (st.written && !send_all(fd, std::span(out).first(st.written)))
        return false;
      // st.data views `in`: read it before the consumed bytes are dropped.
      const std::size_t consumed = st.consumed;
      switch (st.what) {
      case tls::event::failed:
        s.failed = true;
        s.alert_code = static_cast<int>(st.error);
        s.from_peer = st.from_peer;
        return false;
      case tls::event::handshake_done:
        s.connected = true;
        break;
      case tls::event::data:
        s.data.append(reinterpret_cast<const char*>(st.data.data()), st.data.size());
        break;
      case tls::event::ticket:
        ++s.tickets;
        s.last_ticket.assign(st.data.begin(), st.data.end());
        break;
      case tls::event::peer_closed:
        s.peer_closed = true;
        break;
      default:
        break;
      }
      in.erase(in.begin(), in.begin() + static_cast<std::ptrdiff_t>(consumed));
      if (until())
        return true;
      if (st.consumed == 0 && st.written == 0 && st.what == tls::event::none)
        break;
    }
    const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return until();
    in.insert(in.end(), buf, buf + n);
  }
}

template <class E>
bool write_all(E& e, int fd, std::string_view text) {
  bytes out(2 * tls::max_record + 4096);
  auto data = std::as_bytes(std::span(text.data(), text.size()));
  while (!data.empty()) {
    auto w = e.write(data, out);
    if (!w || !send_all(fd, std::span(out).first(w->written)))
      return false;
    data = data.subspan(w->consumed);
  }
  return true;
}

std::string scheme_name(std::uint16_t c) {
  char b[8];
  std::snprintf(b, sizeof b, "%04x", c);
  return b;
}

// The exporter (RFC 8446 7.5) the test compares with OpenSSL's -keymatexport: this label,
// no context (OpenSSL's "no context" is the empty one in TLS 1.3), 32 bytes.
constexpr std::string_view interop_label = "EXPORTER-vtr-interop";

template <class E>
std::string exported(const E& e) {
  std::byte k[32];
  if (!e.export_keying_material(interop_label, {}, k))
    return "-";
  std::string h;
  for (const std::byte b : k) {
    char x[3];
    std::snprintf(x, sizeof x, "%02X", static_cast<unsigned>(b));
    h += x;
  }
  return h;
}

template <class E>
void print_summary(const char* who, E& e, const summary& s, bool resumed, std::string_view alpn,
                   std::uint16_t group, bool retried, std::uint16_t scheme,
                   const std::string& exporter) {
  std::printf("%s connected=%d failed=%d alert=%d from_peer=%d resumed=%d suite=%s group=%s "
              "retry=%d scheme=%s alpn=%.*s tickets=%zu key_updates_received=%llu "
              "key_updates_sent=%llu peer_closed=%d exporter=%s\n",
              who, s.connected, s.failed, s.alert_code, s.from_peer, resumed,
              scheme_name(e.cipher_suite()).c_str(), scheme_name(group).c_str(), retried,
              scheme_name(scheme).c_str(), static_cast<int>(alpn.size()), alpn.data(), s.tickets,
              static_cast<unsigned long long>(e.stats().key_updates_received),
              static_cast<unsigned long long>(e.stats().key_updates_sent), s.peer_closed,
              exporter.c_str());
  std::fflush(stdout);
}

// --- Server ---------------------------------------------------------------------------------

template <class Signer>
int serve(const args& a, const Signer& key) {
  using provider = tls::with_exporter<tls::default_provider>;
  os_entropy entropy;
  auto drbg = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy)});
  if (!drbg)
    die("drbg");
  wall_clock clock;
  std::vector<bytes> ders;
  for (const auto& p : split(*a.get("--chain")))
    ders.push_back(read_file(p));
  std::vector<std::span<const std::byte>> chain(ders.begin(), ders.end());
  const auto alpn_s = split(a.get("--alpn").value_or(""));
  const auto names_s = split(a.get("--names").value_or(""));
  std::vector<std::string_view> alpn(alpn_s.begin(), alpn_s.end());
  std::vector<std::string_view> names(names_s.begin(), names_s.end());
  tls::ticket_keys<> tickets;
  if (!tickets.rotate(*drbg))
    die("ticket key");
  const int connections = std::atoi(a.get("--connections").value_or("1").c_str());

  const int ls = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t len = sizeof addr;
  if (::bind(ls, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || ::listen(ls, 4) != 0 ||
      ::getsockname(ls, reinterpret_cast<sockaddr*>(&addr), &len) != 0)
    die("listen");
  std::printf("%d\n", ntohs(addr.sin_port));
  std::fflush(stdout);

  for (int i = 0; i < connections; ++i) {
    const int fd = ::accept(ls, nullptr, nullptr);
    if (fd < 0)
      die("accept");
    const tls::server_config<provider, Signer> cfg{
        .random = *drbg,
        .clock = tls::clock_ref(clock),
        .certificates = chain,
        .key = key,
        .alpn = alpn,
        .server_names = names,
        .tickets = tls::ticket_ref(tickets),
        .tickets_per_handshake =
            static_cast<std::uint8_t>(std::atoi(a.get("--tickets").value_or("1").c_str()))};
    bytes storage(16384), in;
    tls::server<provider, Signer> s(cfg, storage);
    summary sum;
    std::size_t answered = 0;
    bool closed_first = false;
    const bool echo = a.has("--echo");
    // Answer each whole line (with --echo: whatever arrived) until the peer closes.
    auto line_ready = [&] {
      return sum.peer_closed || (echo && sum.data.size() > answered) ||
             sum.data.find('\n', answered) != std::string::npos;
    };
    while (!closed_first && run_until(s, fd, in, sum, line_ready) && !sum.peer_closed) {
      if (echo) { // a peer gone or failed ends this connection, not the server
        if (!write_all(s, fd, std::string_view(sum.data).substr(answered)))
          break;
        answered = sum.data.size();
        continue;
      }
      std::size_t nl;
      while (!closed_first && (nl = sum.data.find('\n', answered)) != std::string::npos) {
        const std::string line = sum.data.substr(answered, nl - answered);
        answered = nl + 1;
        if (line == "update-keys") {
          bytes out(1024);
          auto n = s.update_key(true, out);
          if (!n || !send_all(fd, std::span(out).first(*n)))
            die("key update");
        }
        if (!write_all(s, fd, "vtr:" + line + "\n"))
          die("write");
        if (line == "close") { // the server closes first; the peer's close_notify follows
          bytes out(64);
          auto n = s.close(out);
          if (!n || !send_all(fd, std::span(out).first(*n)))
            die("close");
          closed_first = true;
        }
      }
    }
    if (closed_first)
      (void)run_until(s, fd, in, sum, [&] { return sum.peer_closed; });
    else if (sum.peer_closed) {
      bytes out(64);
      if (auto n = s.close(out))
        (void)send_all(fd, std::span(out).first(*n));
    }
    print_summary("server", s, sum, s.resumed(), s.alpn(), s.key_share_group(), s.hello_retried(),
                  0, exported(s));
    ::close(fd);
  }
  ::close(ls);
  return 0;
}

int server_main(const args& a) {
  const std::string type = a.get("--key-type").value_or("");
  const bytes k = unhex(a.get("--key").value_or(""));
  if (type == "p256" && k.size() == 32) {
    auto key = crypto::ecdsa_p256_sha256::signer::from_private(
        std::span<const std::byte, 32>(k.data(), 32));
    return key ? serve(a, *key) : 2;
  }
  if (type == "p384" && k.size() == 48) {
    auto key = crypto::ecdsa_p384_sha384::signer::from_private(
        std::span<const std::byte, 48>(k.data(), 48));
    return key ? serve(a, *key) : 2;
  }
  if (type == "ed25519" && k.size() == 32)
    return serve(a,
                 crypto::ed25519::signer::from_seed(std::span<const std::byte, 32>(k.data(), 32)));
  die("--key-type p256|p384|ed25519 with --key HEX of its size");
}

// --- Client ---------------------------------------------------------------------------------

int connect_to(int port) {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<std::uint16_t>(port));
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  for (int attempt = 0; attempt < 100; ++attempt) {
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0)
      return fd;
    ::usleep(50000);
  }
  die("connect");
}

int client_main(const args& a) {
  using provider = tls::with_exporter<tls::default_provider>;
  using auth_t = tls::x509_authenticator<provider::schemes>;
  os_entropy entropy;
  auto drbg = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy)});
  if (!drbg)
    die("drbg");
  wall_clock clock;
  const bytes anchor_der = read_file(*a.get("--anchor"));
  auto anchor = x509::parse_trust_anchor(anchor_der);
  if (!anchor)
    die("anchor");
  const x509::certificate anchors[] = {*anchor};
  auth_t auth(anchors);
  const std::string host = a.get("--host").value_or("server.test");
  const auto alpn_s = split(a.get("--alpn").value_or(""));
  std::vector<std::string_view> alpn(alpn_s.begin(), alpn_s.end());
  const int port = std::atoi(a.get("--port").value_or("0").c_str());
  const bool resume = a.has("--resume");

  tls::session kept;
  bytes kept_ticket;
  int status = 0;
  for (int round = 0; round < (resume ? 2 : 1); ++round) {
    const tls::client_config<provider, auth_t> cfg{.random = *drbg,
                                                   .clock = tls::clock_ref(clock),
                                                   .authenticator = auth,
                                                   .server_name = host,
                                                   .alpn = alpn,
                                                   .resume = round == 1 ? &kept : nullptr};
    bytes storage(32768), in, out(2 * tls::max_record + 4096);
    tls::client<provider, auth_t> c(cfg, storage);
    const int fd = connect_to(port);
    auto n = c.start(out);
    if (!n || !send_all(fd, std::span(out).first(*n)))
      die("start");
    summary sum;
    const std::string line = "hello from vtr";
    const std::string reversed(line.rbegin(), line.rend());
    bool ok = run_until(c, fd, in, sum, [&] { return sum.connected; });
    if (a.has("--no-data")) // s_server's echo mode (it prints the exporter only there)
      ok = ok && run_until(c, fd, in, sum, [&] { return sum.tickets > 0; });
    else if (const auto text = a.get("--wait-for")) // s_server's stdin: commands, then text
      ok = ok &&
           run_until(c, fd, in, sum, [&] { return sum.data.find(*text) != std::string::npos; });
    else
      ok = ok && write_all(c, fd, line + "\n") &&
           run_until(c, fd, in, sum, [&] { return sum.data.find(reversed) != std::string::npos; });
    if (ok && a.has("--key-update")) {
      auto k = c.update_key(true, out);
      ok = k && send_all(fd, std::span(out).first(*k)) && write_all(c, fd, "second\n") &&
           run_until(c, fd, in, sum, [&] { return sum.data.find("dnoces") != std::string::npos; });
    }
    // Tickets arrive after the handshake; s_server sends two.
    if (ok && resume && round == 0)
      ok = run_until(c, fd, in, sum, [&] { return sum.tickets > 0; });
    if (ok) {
      auto k = c.close(out);
      ok = k && send_all(fd, std::span(out).first(*k));
      (void)run_until(c, fd, in, sum, [&] { return sum.peer_closed; });
    }
    if (sum.tickets > 0) {
      kept = c.ticket().clone();
      kept_ticket = sum.last_ticket;
      kept.ticket = kept_ticket;
    }
    print_summary("client", c, sum, c.resumed(), c.alpn(), c.key_share_group(), c.hello_retried(),
                  c.signature_scheme(), exported(c));
    ::close(fd);
    if (!ok || sum.failed)
      status = 1;
  }
  return status;
}

} // namespace

int main(int argc, char** argv) {
  if (argc < 2)
    die("usage: interop_peer server|client ...");
  args a{std::vector<std::string>(argv + 2, argv + argc)};
  const std::string mode = argv[1];
  if (mode == "server")
    return server_main(a);
  if (mode == "client")
    return client_main(a);
  die("usage: interop_peer server|client ...");
}
