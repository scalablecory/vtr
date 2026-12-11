// Fuzzes the AEADs with attacker-chosen input, as a TLS record layer feeds them: the
// input, split into aad and a sealed record, must be refused (no forgery under a fixed
// key) without writing plaintext, and the same bytes sealed as plaintext must open back.
// The first byte also picks the AEAD: ChaCha20-Poly1305, or AES-128/256-GCM on the
// portable path (the accelerated paths depend on the CPU, and their agreement with the
// portable one is crypto_aes_gcm_test's).
#include <cstdint>
#include <cstring>
#include <vtr/crypto/aes_gcm.hpp>
#include <vtr/crypto/chacha20_poly1305.hpp>

namespace {

using namespace vtr::crypto;

constexpr std::byte key[32] = {std::byte{7}, std::byte{1}, std::byte{4}};
constexpr std::byte nonce_bytes[12] = {std::byte{9}};
std::byte sealed[4096 + 16], out[4096 + 16];

template <class A>
void check(const A& a, std::span<const std::byte> aad, std::span<const std::byte> record) {
  const std::span<const std::byte, 12> nonce(nonce_bytes);
  // A forgery: a random record must not open (a 2^-128 chance per input).
  std::memset(out, 0xa5, sizeof out);
  if (record.size() >= A::tag_size) {
    if (a.open(nonce, aad, record, std::span(out).first(record.size() - A::tag_size)))
      __builtin_trap();
    for (std::size_t i = 0; i < record.size(); ++i)
      if (out[i] != std::byte{0xa5}) // nothing written on a refused tag
        __builtin_trap();
  } else if (a.open(nonce, aad, record, std::span(out).first(0))) {
    __builtin_trap(); // shorter than a tag
  }
  // A round trip of the record as plaintext.
  const auto s = std::span(sealed).first(record.size() + A::tag_size);
  if (!a.seal(nonce, aad, record, s))
    __builtin_trap();
  if (!a.open(nonce, aad, s, std::span(out).first(record.size())))
    __builtin_trap();
  if (record.size() != 0 && std::memcmp(out, record.data(), record.size()) != 0)
    __builtin_trap();
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size > 4096)
    return 0;
  const auto in = std::as_bytes(std::span(data, size));
  const std::size_t aad_len = size == 0 ? 0 : data[0] % (size + 1);
  const auto aad = in.first(aad_len);
  const auto record = in.subspan(aad_len);
  switch (size == 0 ? 0 : data[size - 1] % 3) {
  case 0:
    check(chacha20_poly1305{std::span<const std::byte, 32>(key)}, aad, record);
    break;
  case 1:
    check(aes128_gcm{std::span<const std::byte, 16>(key, 16)}, aad, record);
    break;
  default:
    check(aes256_gcm{std::span<const std::byte, 32>(key)}, aad, record);
    break;
  }
  return 0;
}
