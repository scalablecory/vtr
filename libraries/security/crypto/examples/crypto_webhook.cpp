// GitHub calls your server when somebody pushes. So can anybody else: is this call from GitHub?
#include <array>
#include <charconv>
#include <cstdlib>
#include <optional>
#include <print>
#include <span>
#include <string_view>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/sha2.hpp>

namespace crypto = vtr::crypto;

// guide: signed
// The 32 bytes in "sha256=" and 64 hexadecimal digits.
std::optional<std::array<std::byte, 32>> bytes_in(std::string_view signature) {
  constexpr std::string_view start = "sha256=";
  if (!signature.starts_with(start) || signature.size() != start.size() + 64)
    return std::nullopt;
  const char* at = signature.data() + start.size();
  std::array<std::byte, 32> out;
  for (std::byte& b : out) {
    unsigned value = 0;
    const char* const next = at + 2;
    if (std::from_chars(at, next, value, 16).ptr != next)
      return std::nullopt;
    b = static_cast<std::byte>(value);
    at = next;
  }
  return out;
}

std::span<const std::byte> bytes(std::string_view text) { return std::as_bytes(std::span(text)); }

// Whether `signature`, the header X-Hub-Signature-256, was made from exactly this body by
// somebody who knows the secret. With no secret nothing is.
[[nodiscard]] bool signed_with(std::string_view secret, std::string_view body,
                               std::string_view signature) {
  const auto sent = bytes_in(signature);
  if (secret.empty() || !sent)
    return false;
  const auto right = crypto::hmac<crypto::sha256>::mac(bytes(secret), bytes(body));
  return crypto::equal(right, *sent); // not ==, see below
}
// guide: end

// guide: check
int main() {
  const char* secret = std::getenv("WEBHOOK_SECRET"); // the one that you typed in at GitHub
  if (!secret) {
    std::println(stderr, "set WEBHOOK_SECRET");
    return 1;
  }
  constexpr std::string_view signature =
      "sha256=757107ea0eb2509fc211221cce984b8a37570b6d7586c22c46f4379c8b043e17";
  for (const std::string_view body : {"Hello, World!", "Hello, World?"})
    std::println("{}: {}", body, signed_with(secret, body, signature) ? "from GitHub" : "403");
  std::println("no signature: {}", signed_with(secret, "Hello, World!", "") ? "taken" : "403");
}
// guide: end
