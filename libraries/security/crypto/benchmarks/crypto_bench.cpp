#include <cstddef>
#include <vtr/bench/bench.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/sha2.hpp>

using namespace vtr;

namespace {
std::byte data[16384];
} // namespace

BENCHMARK("crypto: sha-256 of 16 KiB", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    data[0] = static_cast<std::byte>(i);
    bench::do_not_optimize(crypto::sha256::hash(data));
  }
}

BENCHMARK("crypto: sha-512 of 16 KiB", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    data[0] = static_cast<std::byte>(i);
    bench::do_not_optimize(crypto::sha512::hash(data));
  }
}

BENCHMARK("crypto: hmac-sha-256 of 64 bytes, key set up once", n) {
  const crypto::hmac<crypto::sha256> keyed{std::span(data).first(32)};
  for (std::uint64_t i = 0; i < n; ++i) {
    data[100] = static_cast<std::byte>(i);
    auto m = keyed;
    m.update(std::span(data).subspan(64, 64));
    bench::do_not_optimize(m.finish());
  }
}

BENCHMARK("crypto: hkdf-sha-256 expand of 32 bytes (one TLS traffic key)", n) {
  std::byte out[32];
  for (std::uint64_t i = 0; i < n; ++i) {
    data[0] = static_cast<std::byte>(i);
    bench::do_not_optimize(crypto::hkdf_expand<crypto::sha256>(
        std::span(data).first(32), std::span(data).subspan(32, 20), out));
    bench::do_not_optimize(out[0]);
  }
}

VTR_BENCH_MAIN
