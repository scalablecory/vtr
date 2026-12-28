#include <cstddef>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/crypto/aes_gcm.hpp>
#include <vtr/crypto/argon2.hpp>
#include <vtr/crypto/blake2b.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/ed25519.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/rsa.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/crypto/x25519.hpp>
#include <vtr/random/entropy.hpp>
#if defined(__aarch64__) && defined(__linux__)
#include <sys/auxv.h>
#elif defined(__x86_64__)
#include <cpuid.h>
#endif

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

BENCHMARK("crypto: blake2b-512 of 16 KiB", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    data[0] = static_cast<std::byte>(i);
    bench::do_not_optimize(crypto::blake2b<>::hash(data));
  }
}

// The arithmetic alone, in memory that the cache holds. A real cost waits for the memory too: the
// README has the time of the named ones.
BENCHMARK("crypto: argon2id, 64 KiB once through", n) {
  constexpr crypto::argon2_cost cost{.memory_kib = 64, .passes = 1};
  std::vector<crypto::argon2_block> memory(cost.blocks());
  std::byte key[32];
  for (std::uint64_t i = 0; i < n; ++i) {
    data[0] = static_cast<std::byte>(i);
    crypto::argon2id(key, std::span<const std::byte>(data).first(16), "saltsalt", cost, memory);
    bench::do_not_optimize(key[0]);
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

// AES-GCM with the CPU's instructions, at a TLS record's size, a QUIC packet's and a
// small message's. Additional data with no text times GHASH alone. A host without the
// instructions runs nothing (its line reads 0): the portable path is not what these name.
namespace {

crypto::cpu_features host_aes() {
#if defined(__x86_64__)
  // CPUID itself: __builtin_cpu_supports needs the compiler's runtime library, which a
  // Windows program does not link.
  unsigned a = 0, b = 0, c = 0, d = 0;
  const bool leaf = __get_cpuid(1, &a, &b, &c, &d) != 0, aes = leaf && (c & bit_AES) != 0,
             clmul = leaf && (c & bit_PCLMUL) != 0 && (c & bit_SSSE3) != 0;
#elif defined(__aarch64__) && defined(__linux__)
  const unsigned long hw = getauxval(AT_HWCAP);
  const bool aes = (hw & (1ul << 3)) != 0, clmul = (hw & (1ul << 4)) != 0; // AES, PMULL
#else
  const bool aes = false, clmul = false;
#endif
  return {.aes = aes, .clmul = clmul};
}

std::byte sealed[sizeof data + 16];

// `text` bytes sealed (and, with Open, opened) under `aad` bytes of additional data.
template <class Aead, bool Open>
void aead_loop(std::uint64_t n, std::size_t text, std::size_t aad) {
  const crypto::cpu_features cpu = host_aes();
  if (!cpu.aes || !cpu.clmul)
    return;
  const std::span<const std::byte> bytes(data);
  const Aead key(bytes.first<Aead::key_size>(), cpu);
  std::byte nonce[12] = {};
  const auto in = std::span(data).first(text), extra = std::span(data).first(aad);
  const auto out = std::span(sealed).first(text + 16);
  (void)key.seal(nonce, extra, in, out);
  for (std::uint64_t i = 0; i < n; ++i) {
    if constexpr (Open) {
      bench::do_not_optimize(key.open(nonce, extra, out, in));
    } else {
      nonce[0] = static_cast<std::byte>(i);
      bench::do_not_optimize(key.seal(nonce, extra, in, out));
    }
    bench::clobber();
  }
}

} // namespace

BENCHMARK("crypto: aes-128-gcm (cpu) seal of 16 KiB", n) {
  aead_loop<crypto::aes128_gcm, false>(n, 16384, 13);
}
BENCHMARK("crypto: aes-128-gcm (cpu) open of 16 KiB", n) {
  aead_loop<crypto::aes128_gcm, true>(n, 16384, 13);
}
BENCHMARK("crypto: aes-128-gcm (cpu) seal of 1200 bytes", n) {
  aead_loop<crypto::aes128_gcm, false>(n, 1200, 13);
}
BENCHMARK("crypto: aes-128-gcm (cpu) seal of 64 bytes", n) {
  aead_loop<crypto::aes128_gcm, false>(n, 64, 13);
}
BENCHMARK("crypto: aes-128-gcm (cpu) ghash of 16 KiB", n) {
  aead_loop<crypto::aes128_gcm, false>(n, 0, 16384);
}
BENCHMARK("crypto: aes-256-gcm (cpu) seal of 16 KiB", n) {
  aead_loop<crypto::aes256_gcm, false>(n, 16384, 13);
}

namespace {
crypto::hmac_drbg& bench_drbg() {
  static random::seeded_source src(1);
  static crypto::hmac_drbg d =
      std::move(*crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src)}));
  return d;
}
// Public-key operations take milliseconds in a debug build: the smoke run (which only
// checks that the benchmarks run; its per-op numbers are not used) does ten of each.
std::uint64_t pk_iterations(std::uint64_t n) {
  return bench::size<std::uint64_t>(n < 10 ? n : 10, n);
}
} // namespace

BENCHMARK("crypto: x25519 agree (one TLS key exchange, one side)", n) {
  const auto a = *crypto::x25519::generate(bench_drbg());
  const auto b = *crypto::x25519::generate(bench_drbg());
  for (std::uint64_t i = 0; i < pk_iterations(n); ++i)
    bench::do_not_optimize(a.agree(b.public_key()));
}

BENCHMARK("crypto: ecdsa p-256 sha-256 sign of 64 bytes", n) {
  const auto s = *crypto::ecdsa_p256_sha256::signer::generate(bench_drbg());
  for (std::uint64_t i = 0; i < pk_iterations(n); ++i) {
    data[0] = static_cast<std::byte>(i);
    bench::do_not_optimize(s.sign(bench_drbg(), std::span(data).first(64)));
  }
}

BENCHMARK("crypto: ecdsa p-256 sha-256 verify of 64 bytes", n) {
  const auto s = *crypto::ecdsa_p256_sha256::signer::generate(bench_drbg());
  const auto sig = *s.sign(bench_drbg(), std::span(data).first(64));
  for (std::uint64_t i = 0; i < pk_iterations(n); ++i)
    bench::do_not_optimize(
        crypto::ecdsa_p256_sha256::verify(s.public_key(), std::span(data).first(64), sig.view()));
}

BENCHMARK("crypto: ed25519 sign of 64 bytes", n) {
  const auto s = *crypto::ed25519::signer::generate(bench_drbg());
  for (std::uint64_t i = 0; i < pk_iterations(n); ++i) {
    data[0] = static_cast<std::byte>(i);
    bench::do_not_optimize(s.sign(std::span(data).first(64)));
  }
}

BENCHMARK("crypto: ed25519 verify of 64 bytes", n) {
  const auto s = *crypto::ed25519::signer::generate(bench_drbg());
  const auto sig = s.sign(std::span(data).first(64));
  for (std::uint64_t i = 0; i < pk_iterations(n); ++i)
    bench::do_not_optimize(crypto::ed25519::verify(s.public_key(), std::span(data).first(64), sig));
}

BENCHMARK("crypto: rsa-2048 pkcs#1 v1.5 sha-256 verify (a forged signature, full work)", n) {
  // The cost is the public operation and the encoding comparison, the same for a valid
  // and an invalid signature: a modulus of all ones in its top bytes and an arbitrary
  // signature below it.
  std::byte modulus[256], sig[256];
  for (int i = 0; i < 256; ++i) {
    modulus[i] = std::byte{0xc5};
    sig[i] = static_cast<std::byte>(i);
  }
  modulus[255] = std::byte{0xc7};
  const std::byte e[3] = {std::byte{1}, std::byte{0}, std::byte{1}};
  for (std::uint64_t i = 0; i < pk_iterations(n); ++i) {
    sig[255] = static_cast<std::byte>(i);
    bench::do_not_optimize(
        crypto::rsa_pkcs1_sha256::verify({modulus, e}, std::span(data).first(64), sig));
  }
}

VTR_BENCH_MAIN
