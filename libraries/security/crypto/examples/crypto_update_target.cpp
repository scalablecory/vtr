// A device takes a new program only from its maker, and never an older one than it has.
#include <algorithm>
#include <array>
#include <cstdint>
#include <print>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/ed25519.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/random/system.hpp>

namespace crypto = vtr::crypto;

// guide: update
struct update {
  std::uint32_t version;
  std::string_view program;
  crypto::ed25519::signature signature;
};

// What is signed: the SHA-256 of the product's name, the version, the program's SHA-256.
std::array<std::byte, 68> to_sign(std::uint32_t version, std::string_view program) {
  std::array<std::byte, 68> text{};
  std::ranges::copy(crypto::sha256::hash("door lock"), &text[0]); // its own for each product
  crypto::store_be32(&text[32], version);
  std::ranges::copy(crypto::sha256::hash(program), &text[36]);
  return text;
}

// On the maker's computer, the only place where the private key is.
update sign(const crypto::ed25519::signer& maker, std::uint32_t version, std::string_view program) {
  return {version, program, maker.sign(to_sign(version, program))};
}

// On the device, which has the maker's public key in its own program. Before anything of the
// new program is started.
[[nodiscard]] bool may_install(crypto::ed25519::public_key maker, std::uint32_t installed,
                               const update& next) {
  return next.version > installed &&
         crypto::ed25519::verify(maker, to_sign(next.version, next.program), next.signature);
}
// guide: end

// guide: maker
int main() try {
  vtr::random::system_source chance;
  const auto key = crypto::ed25519::key::generate(chance); // keep key.view(), and tell nobody
  const crypto::ed25519::signer maker(key);
  const auto& trusted = maker.public_key(); // 32 bytes, which everybody may know

  update next = sign(maker, 7, "open the door for the right card");
  const auto say = [&](std::string_view what, std::uint32_t installed) {
    std::println("{}: {}", what, may_install(trusted, installed, next) ? "installed" : "refused");
  };
  say("version 7 over 6", 6);
  say("version 7 over 8", 8);
  next.version = 9;
  say("7 that says it is 9", 8);
  next.version = 7;
  next.program = "open the door for every card....";
  say("another program", 6);
} catch (const vtr::failure& e) { // the system gave no random bytes: there is no key
  std::println(stderr, "{}", e.what());
  return 1;
}
// guide: end
