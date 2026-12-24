// A device takes a new program only from its maker, and never an older one than it has.
#include "system_entropy.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <print>
#include <span>
#include <string_view>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/ed25519.hpp>
#include <vtr/crypto/secret.hpp>
#include <vtr/crypto/sha2.hpp>

namespace crypto = vtr::crypto;
using byte_view = std::span<const std::byte>;

// guide: update
constexpr std::string_view product = "door lock"; // one of its own for each product

struct update {
  std::uint32_t version;
  byte_view program;
  std::array<std::byte, crypto::ed25519::signature_size> signature;
};

// What is signed: the SHA-256 of the product's name, the version, the program's SHA-256.
std::array<std::byte, 68> to_sign(std::uint32_t version, byte_view program) {
  std::array<std::byte, 68> text{};
  std::ranges::copy(crypto::sha256::hash(std::as_bytes(std::span(product))), &text[0]);
  crypto::store_be32(&text[32], version);
  std::ranges::copy(crypto::sha256::hash(program), &text[36]);
  return text;
}

// On the maker's computer, the only place where the private key is.
update sign(const crypto::ed25519::signer& maker, std::uint32_t version, byte_view program) {
  return {version, program, maker.sign(to_sign(version, program))};
}

// On the device, which has the maker's public key in its own program. Before anything of the
// new program is started.
[[nodiscard]] bool may_install(byte_view maker_public_key, std::uint32_t installed,
                               const update& next) {
  return next.version > installed &&
         crypto::ed25519::verify(maker_public_key, to_sign(next.version, next.program),
                                 next.signature);
}
// guide: end

// guide: maker
int main() {
  crypto::secret<crypto::ed25519::seed_size> seed; // the private key: keep this, and tell nobody
  system_entropy chance;
  if (!chance.fill(seed.view()))
    return 1;
  const auto maker = crypto::ed25519::signer::from_seed(seed.view());
  const byte_view trusted = maker.public_key(); // 32 bytes, which everybody may know

  constexpr std::string_view program = "open the door for the right card";
  constexpr std::string_view evil = "open the door for every card....";
  update next = sign(maker, 7, std::as_bytes(std::span(program)));
  const auto say = [&](const char* what, std::uint32_t installed) {
    std::println("{}: {}", what, may_install(trusted, installed, next) ? "installed" : "refused");
  };
  say("version 7 over 6", 6);
  say("version 7 over 8", 8);
  next.version = 9;
  say("7 that says it is 9", 8);
  next.version = 7;
  next.program = std::as_bytes(std::span(evil));
  say("another program", 6);
}
// guide: end
