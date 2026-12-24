// GitHub calls your server when somebody pushes. So can anybody else: is this call from GitHub?
#include <cstdlib>
#include <print>
#include <string_view>
#include <vtr/crypto/hex.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/sha2.hpp>

namespace crypto = vtr::crypto;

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

// guide: check
int main() {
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
}
// guide: end
