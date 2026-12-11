// Fuzzes the AEADs with attacker-chosen input, as a TLS record layer feeds them: the
// input, split into aad and a sealed record, must be refused (no forgery under a fixed
// key) without writing plaintext, and the same bytes sealed as plaintext must open back.
#include <cstdint>
#include <cstring>
#include <vtr/crypto/chacha20_poly1305.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  using namespace vtr::crypto;
  static constexpr std::byte key[32] = {std::byte{7}, std::byte{1}, std::byte{4}};
  static constexpr std::byte nonce[12] = {std::byte{9}};
  static std::byte sealed[4096 + 16], out[4096 + 16];
  if (size > 4096)
    return 0;
  const chacha20_poly1305 a{std::span<const std::byte, 32>(key)};
  const auto in = std::as_bytes(std::span(data, size));
  const std::size_t aad_len = size == 0 ? 0 : data[0] % (size + 1);
  const auto aad = in.first(aad_len);
  const auto record = in.subspan(aad_len);

  // A forgery: a random record must not open (a 2^-128 chance per input).
  if (record.size() >= chacha20_poly1305::tag_size) {
    std::memset(out, 0xa5, sizeof out);
    if (a.open(std::span<const std::byte, 12>(nonce), aad, record,
               std::span(out).first(record.size() - chacha20_poly1305::tag_size)))
      __builtin_trap();
    for (std::size_t i = 0; i < record.size(); ++i)
      if (out[i] != std::byte{0xa5}) // nothing written on a refused tag
        __builtin_trap();
  } else if (a.open(std::span<const std::byte, 12>(nonce), aad, record, std::span(out).first(0))) {
    __builtin_trap(); // shorter than a tag
  }

  // A round trip of the record as plaintext.
  const auto sealed_span = std::span(sealed).first(record.size() + chacha20_poly1305::tag_size);
  if (!a.seal(std::span<const std::byte, 12>(nonce), aad, record, sealed_span))
    __builtin_trap();
  if (!a.open(std::span<const std::byte, 12>(nonce), aad, sealed_span,
              std::span(out).first(record.size())))
    __builtin_trap();
  if (record.size() != 0 && std::memcmp(out, record.data(), record.size()) != 0)
    __builtin_trap();
  return 0;
}
