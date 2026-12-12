// The Linux TLS builds' configuration (web_app_linux_tls, web_app_tap_tls): the certificate
// chain and key from files named on the command line (no default: without them the
// process does not start), the HMAC-DRBG from getrandom(2), and the wall clock.
//   --tls-chain FILE   the chain, DER certificates concatenated, leaf first
//   --tls-key FILE     the leaf's P-256 private key: 64 hex digits (a big-endian scalar)
//   --https-port N     the HTTPS listener's port (default 443)
#pragma once

#include "https.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <optional>
#include <string_view>
#include <vector>
#include <vtr/random/getrandom.hpp>

namespace web_app::linux_host {

struct tls_options {
  const char* chain = nullptr;
  const char* key = nullptr;
  std::uint16_t port = 443;
};

inline tls_options parse_tls(int argc, char** argv) {
  tls_options o;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string_view k = argv[i];
    if (k == "--tls-chain")
      o.chain = argv[i + 1];
    else if (k == "--tls-key")
      o.key = argv[i + 1];
    else if (k == "--https-port")
      o.port = static_cast<std::uint16_t>(std::atoi(argv[i + 1]));
  }
  return o;
}

struct unix_clock {
  std::uint64_t unix_ms() const noexcept {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<std::uint64_t>(ts.tv_sec) * 1000 +
           static_cast<std::uint64_t>(ts.tv_nsec / 1'000'000);
  }
};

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

// What the TLS configuration refers to; it outlives the server.
struct tls_material {
  std::vector<std::byte> chain_bytes;
  std::vector<std::span<const std::byte>> chain;
  std::optional<tls_signer> key;
  random::getrandom_source entropy;
  std::optional<crypto::hmac_drbg> drbg;
  unix_clock clock;
};

// Splits concatenated DER certificates (each a SEQUENCE with a definite length).
inline bool split_der(std::span<const std::byte> b, std::vector<std::span<const std::byte>>& out) {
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

// Loads the chain and key and instantiates the DRBG; exits with a message on failure.
inline void load_tls(const tls_options& o, tls_material& m) {
  if (!o.chain || !o.key) {
    std::fprintf(stderr, "the TLS build needs --tls-chain FILE and --tls-key FILE\n");
    std::exit(2);
  }
  auto chain = read_file(o.chain);
  auto key = read_file(o.key);
  if (!chain || !key) {
    std::fprintf(stderr, "cannot read %s or %s\n", o.chain, o.key);
    std::exit(2);
  }
  m.chain_bytes = std::move(*chain);
  if (!split_der(m.chain_bytes, m.chain)) {
    std::fprintf(stderr, "%s: not DER certificates\n", o.chain);
    std::exit(2);
  }
  std::array<std::byte, 32> d{};
  std::size_t n = 0;
  auto nib = [](char c) {
    return c >= '0' && c <= '9'   ? c - '0'
           : c >= 'a' && c <= 'f' ? c - 'a' + 10
           : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                  : -1;
  };
  int hi = -1;
  for (std::byte c : *key) {
    const int v = nib(static_cast<char>(c));
    if (v < 0)
      continue; // whitespace, a newline
    if (hi < 0) {
      hi = v;
    } else if (n < d.size()) {
      d[n++] = static_cast<std::byte>(hi << 4 | v);
      hi = -1;
    } else {
      n = d.size() + 1;
      break;
    }
  }
  if (n == d.size())
    if (auto s = tls_signer::from_private(d))
      m.key.emplace(std::move(*s));
  std::memset(d.data(), 0, d.size());
  if (!m.key) {
    std::fprintf(stderr, "%s: not a P-256 private key (64 hex digits)\n", o.key);
    std::exit(2);
  }
  auto drbg = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(m.entropy)});
  if (!drbg) {
    std::fprintf(stderr, "getrandom failed\n");
    std::exit(1);
  }
  m.drbg.emplace(std::move(*drbg));
}

inline https_config tls_config(tls_material& m) {
  return {.random = *m.drbg,
          .clock = tls::clock_ref(m.clock),
          .credentials = tls_credentials(m.chain, *m.key)};
}

} // namespace web_app::linux_host
