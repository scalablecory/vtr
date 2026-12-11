// Standalone example: a SHA-256 digest, an HMAC tag and an HKDF-derived key, the three
// building blocks of TLS 1.3's key schedule.
#include <cstdio>
#include <string_view>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/sha2.hpp>

namespace {
void print(const char* what, std::span<const std::byte> b) {
  std::printf("%s ", what);
  for (auto x : b)
    std::printf("%02x", static_cast<unsigned>(x));
  std::printf("\n");
}
} // namespace

int main() {
  using namespace vtr::crypto;
  constexpr std::string_view msg = "hello, world";
  const auto bytes = std::as_bytes(std::span(msg));
  print("sha-256", sha256::hash(bytes));
  constexpr std::string_view key = "not a real key";
  print("hmac-sha-256", hmac<sha256>::mac(std::as_bytes(std::span(key)), bytes));
  const auto prk = hkdf_extract<sha256>({}, std::as_bytes(std::span(key)));
  std::byte okm[16];
  if (!hkdf_expand<sha256>(prk, bytes, okm))
    return 1;
  print("hkdf-sha-256", okm);
  return 0;
}
