// HTTPS credentials from files for a Linux process (decision 0103 item 5), and the host's
// TLS server over them: the chain and key named on the command line (no default: without
// them the process does not start), checked before anything is opened; the server's DRBG
// from getrandom(2) and its clock the wall clock.
//   --tls-chain FILE   the chain, DER certificates concatenated, leaf first
//   --tls-key FILE     the leaf's P-256 private key: 64 hex digits (a big-endian scalar)
//   --https-port N     the HTTPS listener's port (default 443)
// Hosted only (std::vector, stdio, read(2)).
#pragma once

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <optional>
#include <span>
#include <string_view>
#include <unistd.h>
#include <vector>
#include <vtr/crypto/bytes.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/web_host/https.hpp>
#include <vtr/web_host/linux_options.hpp>

namespace vtr::web::linux_host {

// The TLS options as given; the paths are argv's.
struct tls_options {
  const char* chain = nullptr;
  const char* key = nullptr;
  std::uint16_t port = 443;
};

// The TLS options among argv's (option, value) pairs; others are skipped. A port that is
// not one exits (parse_port).
inline tls_options parse_tls(int argc, char** argv) {
  tls_options found;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string_view k = argv[i];
    if (k == "--tls-chain")
      found.chain = argv[i + 1];
    else if (k == "--tls-key")
      found.key = argv[i + 1];
    else if (k == "--https-port")
      found.port = parse_port(k, argv[i + 1]);
  }
  return found;
}

// The wall clock, CLOCK_REALTIME in milliseconds.
struct unix_clock {
  std::uint64_t unix_ms() const noexcept {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<std::uint64_t>(ts.tv_sec) * 1000 +
           static_cast<std::uint64_t>(ts.tv_nsec / 1'000'000);
  }
};

// The chain (public): read whole; nullopt when the file cannot be read.
inline std::optional<std::vector<std::byte>> read_file(const char* path) {
  std::FILE* f = std::fopen(path, "rb");
  if (!f)
    return std::nullopt;
  std::vector<std::byte> out;
  std::byte buf[4096];
  for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;)
    out.insert(out.end(), buf, buf + n);
  std::fclose(f);
  return out;
}

// The key file (secret), read with read(2) straight into `out` (no stdio buffer, no heap
// copy left behind by a growing vector); the caller wipes `out`. The bytes read, or
// nullopt if the file cannot be read or does not fit.
inline std::optional<std::size_t> read_secret(const char* path, std::span<std::byte> out) {
  const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return std::nullopt;
  std::size_t n = 0;
  for (;;) {
    if (n == out.size()) { // full: the file must end here
      std::byte extra;
      const ssize_t r = ::read(fd, &extra, 1);
      crypto::wipe(std::span(&extra, 1));
      ::close(fd);
      return r == 0 ? std::optional(n) : std::nullopt;
    }
    const ssize_t r = ::read(fd, out.data() + n, out.size() - n);
    if (r < 0 && errno == EINTR)
      continue;
    if (r <= 0) {
      ::close(fd);
      return r == 0 ? std::optional(n) : std::nullopt;
    }
    n += static_cast<std::size_t>(r);
  }
}

// The key's text: 64 hex digits (a big-endian scalar), with whitespace anywhere. Anything
// else (a "0x" prefix, a PEM file) is refused rather than skipped, which would shift the
// digits into another key.
inline bool parse_key_hex(std::span<const std::byte> text, std::span<std::byte, 32> out) noexcept {
  std::size_t n = 0;
  int hi = -1;
  for (std::byte b : text) {
    const char c = static_cast<char>(b);
    const int v = c >= '0' && c <= '9'   ? c - '0'
                  : c >= 'a' && c <= 'f' ? c - 'a' + 10
                  : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                         : -1;
    if (v < 0) {
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
        continue;
      return false;
    }
    if (hi < 0) {
      hi = v;
    } else {
      if (n == out.size())
        return false;
      out[n++] = static_cast<std::byte>(hi << 4 | v);
      hi = -1;
    }
  }
  return n == out.size() && hi < 0;
}

// Splits concatenated DER certificates (each a SEQUENCE with a definite length) into
// `out`; false when the bytes are not such certificates.
inline bool split_der(std::span<const std::byte> der,
                      std::vector<std::span<const std::byte>>& out) {
  std::span<const std::byte> b = der; // what is left to split
  while (!b.empty()) {
    if (b.size() < 2 || b[0] != std::byte{0x30})
      return false;
    std::size_t len = std::to_integer<std::size_t>(b[1]), head = 2;
    if (len & 0x80) {
      const std::size_t n = len & 0x7f;
      if (n == 0 || n > 3 || b.size() < 2 + n)
        return false;
      len = 0;
      for (std::size_t i = 0; i < n; ++i)
        len = len << 8 | std::to_integer<std::size_t>(b[2 + i]);
      head += n;
    }
    if (b.size() - head < len)
      return false;
    out.push_back(b.first(head + len));
    b = b.subspan(head + len);
  }
  return !out.empty();
}

// What load_tls read, and what the server's credentials refer to: it outlives the server.
// The key's scalar is wiped once the server is built (https_server_for).
struct tls_material {
  std::vector<std::byte> chain_bytes;
  std::vector<std::span<const std::byte>> chain;
  std::array<std::byte, 32> key{};
  random::getrandom_source entropy;
  unix_clock clock;

  ~tls_material() { crypto::wipe(key); }
  [[nodiscard]] tls_credentials credentials() const noexcept { return tls_credentials(chain, key); }
};

// Loads the chain and key named by `options` into `material`, and checks that the key is
// the leaf's; exits (status 2) with a message when an option is missing or a file is
// unreadable or wrong.
inline void load_tls(const tls_options& options, tls_material& material) {
  if (!options.chain || !options.key) {
    std::fprintf(stderr, "the TLS build needs --tls-chain FILE and --tls-key FILE\n");
    std::exit(2);
  }
  auto chain = read_file(options.chain);
  if (!chain) {
    std::fprintf(stderr, "cannot read %s\n", options.chain);
    std::exit(2);
  }
  material.chain_bytes = std::move(*chain);
  if (!split_der(material.chain_bytes, material.chain)) {
    std::fprintf(stderr, "%s: not DER certificates\n", options.chain);
    std::exit(2);
  }
  // The key's text stays on this stack and is wiped with crypto::wipe (a memset of a dying
  // local is a dead store the optimizer removes).
  std::array<std::byte, 512> text{};
  const auto len = read_secret(options.key, text);
  const bool parsed = len && parse_key_hex(std::span(text).first(*len), material.key);
  crypto::wipe(text);
  if (!len) {
    std::fprintf(stderr, "cannot read %s (or it is over %zu bytes)\n", options.key, text.size());
    std::exit(2);
  }
  // Built only to check the key; the server builds its own from the scalar.
  const auto key = web_host::tls_signer::from_private(material.key);
  if (!parsed || !key) {
    std::fprintf(stderr, "%s: not a P-256 private key (64 hex digits)\n", options.key);
    std::exit(2);
  }
  if (!web_host::key_matches_leaf(material.chain, *key)) {
    std::fprintf(stderr, "%s is not the key of the first certificate in %s (a P-256 leaf)\n",
                 options.key, options.chain);
    std::exit(2);
  }
}

// The process's TLS server over `material` (loaded), its connections' frames from
// `Frames`; built at the first call, after which the material's scalar is wiped (the
// server holds the key). Panics when getrandom fails (web_host::https_server). `material`
// must outlive the process's serving.
template <class Listener, class Frames = alloc::default_pool>
web_host::https_server<Listener, Frames>& https_server_for(tls_material& material) noexcept {
  static web_host::https_server<Listener, Frames> server(material.credentials(),
                                                         random::entropy_ref(material.entropy),
                                                         tls::clock_ref(material.clock));
  crypto::wipe(material.key);
  return server;
}

} // namespace vtr::web::linux_host
