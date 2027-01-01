// Fuzzes the AEADs with attacker-chosen input, as a TLS record layer feeds them: the
// input, split into aad and a sealed record, must be refused (no forgery under a fixed
// key) without writing plaintext, and the same bytes sealed as plaintext must open back.
// The last byte picks the AEAD: ChaCha20-Poly1305, or AES-128/256-GCM on the portable path
// or on the CPU's instructions where the machine has them. What one AES path sealed the
// other opens: the tag and every octet agree. With ChaCha20-Poly1305 the input is also a
// `box` and the digits of `from_hex`.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vtr/crypto/aes_gcm.hpp>
#include <vtr/crypto/box.hpp>
#include <vtr/crypto/chacha20_poly1305.hpp>
#include <vtr/crypto/hex.hpp>
#include <vtr/testing/cpu_aes.hpp>

namespace {

using namespace vtr::crypto;

constexpr std::byte key[32] = {std::byte{7}, std::byte{1}, std::byte{4}};
constexpr std::byte nonce_bytes[12] = {std::byte{9}};
std::byte sealed[4096 + 16], out[4096 + 16];

// `opener` holds a's key; it opens what a seals.
template <class A>
void check(const A& a, const A& opener, std::span<const std::byte> aad,
           std::span<const std::byte> record) {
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
  for (const A* by : {&a, &opener}) {
    if (!by->open(nonce, aad, s, std::span(out).first(record.size())))
      __builtin_trap();
    if (record.size() != 0 && std::memcmp(out, record.data(), record.size()) != 0)
      __builtin_trap();
  }
}

template <class A>
void check_aes(bool accelerated, std::span<const std::byte> aad,
               std::span<const std::byte> record) {
  const std::span<const std::byte, A::key_size> k(key, A::key_size);
  const A portable{k}, host{k, vtr::testing::cpu_aes<cpu_features>()};
  check(accelerated ? host : portable, accelerated ? portable : host, aad, record);
}

// Counts, and does not say so: `box` refuses a source that is known to repeat itself.
struct counter {
  std::uint8_t next = 0;
  bool fill(std::span<std::byte> to) noexcept {
    for (std::byte& b : to)
      b = std::byte{next++};
    return true;
  }
};

// The same for a box: the input opens as none, and locked as content it opens again.
void check_box(std::span<const std::byte> name, std::span<const std::byte> bytes) {
  counter chance;
  const box b(box::key::from_bytes(key), chance);
  if (b.open(name, bytes))
    __builtin_trap();
  const auto locked = b.lock({.name = name, .content = bytes});
  const auto back = b.open(name, locked);
  if (!back || !std::ranges::equal(*back, bytes))
    __builtin_trap();
}

// Digits from a stranger: what is read is written the same, but for capital letters.
void check_hex(std::string_view digits) {
  const auto value = from_hex<4>(digits.substr(0, 8));
  if (!value)
    return;
  const auto text = hex(*value);
  for (std::size_t i = 0; i < 8; ++i)
    if (text.view()[i] != digits[i] && text.view()[i] != digits[i] + ('a' - 'A'))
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
  const unsigned pick = size == 0 ? 0 : data[size - 1] % 5u;
  if (pick == 0) {
    const chacha20_poly1305 a{std::span<const std::byte, 32>(key)};
    check(a, a, aad, record);
    check_box(aad, record);
    check_hex(as_text(record));
  } else if (pick % 2 == 1) {
    check_aes<aes128_gcm>(pick > 2, aad, record);
  } else {
    check_aes<aes256_gcm>(pick > 2, aad, record);
  }
  return 0;
}
