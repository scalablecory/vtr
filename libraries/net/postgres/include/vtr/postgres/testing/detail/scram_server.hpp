// SCRAM-SHA-256 (RFC 5802, RFC 7677) from the server's side, for made_up_database.hpp: with a salt
// that never changes, as for one user, and texts that the client's own code has not made.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/pbkdf2.hpp>
#include <vtr/crypto/sha2.hpp>

namespace vtr::postgres::testing::detail {

// One sign-in.
class scram_server {
public:
  [[nodiscard]] bool challenged() const { return !server_first_.empty(); }
  // The challenge, for the client's first message.
  std::string challenge(const std::string& body, std::uint32_t rounds) {
    client_first_ = body.substr(body.find("n,,") + 3);
    const std::string nonce = client_first_.substr(client_first_.find(",r=") + 3) + "theirs";
    server_first_ = "r=" + nonce + ",s=c2FsdHNhbHQ=,i=" + std::to_string(rounds);
    return server_first_;
  }
  // The server's own proof, when the client's is right.
  [[nodiscard]] std::optional<std::string> prove(const std::string& body, std::string_view password,
                                                 std::uint32_t rounds) const {
    const std::size_t proof_at = body.rfind(",p=");
    const std::string signed_part =
        client_first_ + "," + server_first_ + "," + body.substr(0, proof_at);
    digest salted{};
    constexpr std::string_view salt = "saltsalt";
    crypto::pbkdf2<crypto::sha256>(salted, password, salt, rounds);
    const digest client = keyed(salted, "Client Key");
    digest proof = keyed(crypto::sha256::hash(client), signed_part);
    for (std::size_t i = 0; i < proof.size(); ++i)
      proof[i] ^= client[i];
    if (body.substr(proof_at + 3) != base64(proof))
      return std::nullopt;
    return "v=" + base64(keyed(keyed(salted, "Server Key"), signed_part));
  }

private:
  using digest = std::array<std::byte, 32>;

  static digest keyed(const digest& key, std::string_view text) {
    crypto::hmac<crypto::sha256> with(key);
    with.update(std::as_bytes(std::span(text.data(), text.size())));
    return with.finish();
  }
  static std::string base64(const digest& bytes) {
    constexpr std::string_view digits =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t at = 0; at < bytes.size(); at += 3) {
      std::uint32_t three = 0;
      for (std::size_t i = 0; i < 3; ++i)
        three = three << 8 |
                (at + i < bytes.size() ? std::to_integer<std::uint32_t>(bytes[at + i]) : 0);
      for (std::size_t i = 0; i < 4; ++i)
        out += at + i > bytes.size() ? '=' : digits[three >> (18 - 6 * i) & 63];
    }
    return out;
  }

  std::string client_first_, server_first_;
};

} // namespace vtr::postgres::testing::detail
