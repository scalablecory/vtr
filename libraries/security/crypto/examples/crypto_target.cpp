// A letter locked before it goes to somebody else's disk, and a call that says it is from
// GitHub. No nonce, no comparison and no source of chance is chosen here.
#include <cstdlib>
#include <print>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/box.hpp>
#include <vtr/crypto/hex.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/random/system.hpp>

namespace crypto = vtr::crypto;

// guide: box
void backup() {
  vtr::random::system_source chance;
  const auto key = crypto::box::key::generate(chance); // once: then keep key.view() safe
  const crypto::box mine(key, chance);

  auto locked = mine.lock("letter.txt", "We meet at 8.");
  std::println("13 bytes became {}", locked.size());

  const auto say = [&](std::string_view what, const crypto::box& box, std::string_view name) {
    const auto letter = box.open(name, locked);
    std::println("{}: {}", what, letter ? crypto::as_text(*letter) : "refused");
  };
  say("my key", mine, "letter.txt");
  say("as another file", mine, "will.txt");
  say("another key", crypto::box(crypto::box::key::generate(chance), chance), "letter.txt");
  locked[20] ^= std::byte{1};
  say("one bit changed", mine, "letter.txt");
}
// guide: end

// guide: signed
// Whether `header`, X-Hub-Signature-256, was made from exactly this body by somebody who
// knows the secret.
[[nodiscard]] bool from_github(std::string_view secret, std::string_view body,
                               std::string_view header) {
  constexpr std::string_view start = "sha256=";
  if (!header.starts_with(start))
    return false;
  const auto sent = crypto::from_hex<32>(header.substr(start.size()));
  return sent && crypto::hmac<crypto::sha256>::verify(secret, body, *sent);
}
// guide: end

int main() try {
  backup();

  const char* secret = std::getenv("WEBHOOK_SECRET"); // the one that you typed in at GitHub
  if (!secret) {
    std::println(stderr, "set WEBHOOK_SECRET");
    return 1;
  }
  constexpr std::string_view header =
      "sha256=757107ea0eb2509fc211221cce984b8a37570b6d7586c22c46f4379c8b043e17";
  for (const std::string_view body : {"Hello, World!", "Hello, World?"})
    std::println("{}: {}", body, from_github(secret, body, header) ? "from GitHub" : "403");
  std::println("no signature: {}", from_github(secret, "Hello, World!", "") ? "taken" : "403");
} catch (const vtr::failure& e) { // the system gave no random bytes: nothing was locked
  std::println(stderr, "{}", e.what());
  return 1;
}
