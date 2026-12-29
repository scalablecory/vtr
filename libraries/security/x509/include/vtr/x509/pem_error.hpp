// Why a text gives no certificates (pem.hpp, pem_chain.hpp), and in which line.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/x509/error.hpp>

namespace vtr::x509 {

// What a text is, or lacks, that gives no certificates.
enum class pem_refusal : std::uint8_t {
  no_certificate, // no block of any kind
  binary,         // DER: `parse` reads it
  utf16,          // a text of two bytes a character
  private_key,    // these four: the block that is there in place of a certificate
  locked_key,
  request,
  other_block,
  cut_off,       // a beginning without its end, or an end without its beginning
  damaged,       // a character that does not belong there, or bytes that are no DER
  not_accepted,  // whole, but outside of what this library reads: `cause` says what
  too_large,     // over max_pem_text
  too_many,      // over max_pem_certificates
  no_chain_room, // read_pem_chain: more than the caller's room takes
};

// A refused text: the reason, and where to look.
struct pem_error {
  pem_refusal why;
  std::size_t line = 1; // counted from 1; the block's first when no single line is wrong
  error cause{};        // the parser's reason, for `damaged` and `not_accepted` only

  bool operator==(const pem_error&) const = default;
};

// A sentence for whoever gave the file.
[[nodiscard]] std::string_view describe(const pem_error& refusal) noexcept;

} // namespace vtr::x509
