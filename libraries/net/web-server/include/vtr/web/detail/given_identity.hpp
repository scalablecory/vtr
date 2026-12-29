// The certificate and the key that a server of vtr/web/https.hpp was given
// (vtr/web/from_files.hpp), and what it says of them at its start. It depends on no network.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/tls/connection.hpp>
#include <vtr/web/detail/serving.hpp>
#include <vtr/x509-crypto/server_credentials.hpp>

namespace vtr::web::detail {

// Who takes a line for the program's user; it outlives the call it is given to.
struct line_taker {
  void* self;
  void (*hears)(void* self, std::string_view text) noexcept;
  void operator()(std::string_view text) const noexcept { hears(self, text); }
};

// A text and the name of it in a line: a file's, or "the certificate's text".
struct named_text {
  std::string_view name;
  std::string_view text;
};

// It does not move: the certificates that TLS sends lie in it.
class given_identity {
public:
  using signer = crypto::ecdsa_p256_sha256::signer;

  // Takes both, for a server with these `names` (vtr/web/called.hpp), at `now` in seconds since
  // 1970, empty where nobody knows it. Tells what is wrong with them, and for whom they are.
  // Throws, after a line that says why: malformed_data (https_error::bad_credentials);
  // state_conflict (certificate_ended).
  void take(const named_text& chain, const named_text& key, std::span<const std::string_view> names,
            std::optional<std::int64_t> now, line_taker tell);

  [[nodiscard]] const signer& key() const noexcept { return *signer_; }
  // As TLS takes it; it refers to this object.
  [[nodiscard]] tls::certificate_chain chain() const noexcept { return given_.chain(); }

private:
  x509_crypto::server_credentials given_;
  std::optional<signer> signer_;
};

// Room for the texts of both files, in pages, which are wiped when it goes. Throws: out_of_space.
class file_texts {
public:
  static constexpr std::size_t most = 32768; // of each

  file_texts();
  file_texts(const file_texts&) = delete;
  file_texts& operator=(const file_texts&) = delete;
  ~file_texts();

  [[nodiscard]] std::span<std::byte> chain() const noexcept { return {room_, most}; }
  [[nodiscard]] std::span<std::byte> key() const noexcept { return {room_ + most, most}; }

private:
  std::byte* room_;
};

// Why there is no text of a file.
enum class file_fault : std::uint8_t {
  missing,
  shut,        // it is there, for others
  no_file,     // something else is there
  folder_shut, // nobody can say whether it is there
  too_large,
};
file_fault fault_of(const io_failure& reading) noexcept;
// Tells it, with the file's path and `what` should be in it. Throws: state_conflict
// (https_error::no_credentials), io_failure (credentials_shut) or malformed_data (bad_credentials).
[[noreturn]] void raise_unusable(file_fault fault, std::string_view path, std::string_view what,
                                 line_taker tell);
// Tells that others can open the key's file, and what helps: `mend`, whole lines, or what
// open_file_line says. Throws: state_conflict (https_error::key_open_to_others).
[[noreturn]] void raise_open_key(std::string_view path, bool can_read, bool can_write,
                                 std::string_view mend, line_taker tell);

} // namespace vtr::web::detail
