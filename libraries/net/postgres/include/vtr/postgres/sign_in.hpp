// SCRAM-SHA-256, the sign-in of PostgreSQL's servers, from the client's side and without I/O
// (RFC 5802 and RFC 7677). Each side shows the other that it knows the password, and neither
// sends it.
//
//   postgres::sign_in in(user, password, kept, nonce);
//   send(in.first());
//   if (!in.take_challenge(received)) ...;    // broken, or too much work
//   while (!in.derive(1000)) ...;             // something else in between
//   send(in.proof());
//   if (!in.is_the_server(received)) ...;     // somebody who does not know the password
//
// Not done: channel binding (SCRAM-SHA-256-PLUS), which needs TLS, and SASLprep: a password
// goes in as its bytes are. The server prepares the one that it was given, so a password with
// letters outside ASCII signs in if it is written in composed form (NFKC) here.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/pbkdf2.hpp>
#include <vtr/crypto/sha2.hpp>

namespace vtr::postgres {

inline constexpr std::string_view scram_mechanism = "SCRAM-SHA-256";

// What a password gives with one salt and number of rounds (RFC 5802 3). A program keeps it, so
// that only its first connection does the rounds: the server names the same salt each time. It
// is as secret as the password, and wiped when it dies.
class scram_keys {
public:
  scram_keys() noexcept = default;
  scram_keys(const scram_keys&) = delete;
  scram_keys& operator=(const scram_keys&) = delete;
  ~scram_keys() {
    crypto::wipe(client_);
    crypto::wipe(server_);
  }

private:
  friend class sign_in;
  static constexpr std::size_t most_salt = 64; // PostgreSQL's has 16

  std::array<std::byte, 32> client_{}; // ClientKey
  std::array<std::byte, 32> server_{}; // ServerKey
  std::array<std::byte, most_salt> salt_{};
  std::size_t salt_size_ = 0;
  std::uint32_t rounds_ = 0; // 0 while there are no keys
};

// One sign-in. It does not move: what it returns looks into it, until the next call.
class sign_in {
public:
  // The most rounds that a server may ask for. PostgreSQL asks for 4,096 unless it is told
  // otherwise; these take some seconds.
  static constexpr std::uint32_t most_rounds = 10'000'000;
  static constexpr std::size_t most_user = 256;
  static constexpr std::size_t most_challenge = 1024;
  using nonce = std::array<std::byte, 15>;

  // `user` has at most `most_user` bytes (asserted). `password` and `kept` outlive this, and
  // `random` comes from entropy, anew for each sign-in.
  sign_in(std::string_view user, std::string_view password, scram_keys& kept,
          const nonce& random) noexcept;
  sign_in(const sign_in&) = delete;
  sign_in& operator=(const sign_in&) = delete;
  ~sign_in();

  // The client's first message.
  [[nodiscard]] std::string_view first() const noexcept { return {text_.data(), first_size_}; }

  // The server's first message. False when it is no answer to ours, or asks for something that
  // is not known here or for more than `most_rounds`.
  [[nodiscard]] bool take_challenge(std::string_view challenge) noexcept;

  // After a good one: does up to `rounds` rounds of work, and says whether that was all.
  bool derive(std::uint32_t rounds) noexcept;

  // After the work (asserted): the client's last message.
  [[nodiscard]] std::string_view proof() noexcept;

  // The server's last message: whether it shows that the server knows the password.
  [[nodiscard]] bool is_the_server(std::string_view last) const noexcept;

private:
  static constexpr std::size_t header_size = 3; // "n,,"
  static constexpr std::size_t nonce_text = 20; // of base64
  static constexpr std::size_t digest_text = 44;
  // The first message, and behind it for the signature: the challenge and the last message as far
  // as it is signed. A name's ',' and '=' take three characters.
  static constexpr std::size_t most_text = header_size + 2 + 3 * most_user + 3 + nonce_text + 1 +
                                           most_challenge + 1 + 9 + most_challenge;

  void add(std::string_view text) noexcept;

  scram_keys* kept_;
  std::string_view password_;
  std::array<char, most_text> text_;
  std::size_t size_ = 0;
  std::size_t first_size_ = 0;
  std::size_t nonce_at_ = 0; // of the server's nonce, which ours begins
  std::size_t nonce_size_ = 0;
  std::array<std::byte, scram_keys::most_salt> salt_{};
  std::size_t salt_size_ = 0;
  std::uint32_t rounds_ = 0; // that the server asked for; 0 before
  std::optional<crypto::pbkdf2_block<crypto::sha256>> work_;
  bool derived_ = false; // the two keys are for this password, salt and number
  std::array<std::byte, 32> client_{}, server_{};
  std::array<char, 9 + most_challenge + 3 + digest_text> last_; // the last message
  std::array<std::byte, 32> expected_{};                        // ServerSignature
};

} // namespace vtr::postgres
