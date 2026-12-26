// Certificates as they lie on a disk: PEM (RFC 7468), one or a whole chain in a text, and
// the list that owns them (decision 0242 item 14).
//
// Read: the blocks marked CERTIFICATE, in their order. Lines may end in LF, CRLF or CR, and
// may be indented. Text before, between and after the blocks is passed over, and so are
// blocks of other kinds: a private key in the same file is never decoded. One certificate
// that cannot be read refuses the whole text, because a chain with a hole in it would fail
// later and somewhere else.
//
// Not decided here: whether a certificate is good. Version 1 is read, as
// `parse_trust_anchor` does, because old authorities have it.
//
// It allocates, so it is there where the standard library is a hosted one. Without a heap,
// `parse` reads DER in place.
#pragma once

#include <cstddef>
#include <cstdint>
#if __STDC_HOSTED__
#include <expected>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/x509/certificate.hpp>
#include <vtr/x509/error.hpp>
#include <vtr/x509/system_trust.hpp>

namespace vtr::x509 {

// Over either, nothing is read.
inline constexpr std::size_t max_pem_text = std::size_t{4} << 20; // 4 MiB
inline constexpr std::size_t max_pem_certificates = 1024;

// Certificates and the bytes that they look into. A move takes both along, and what
// `certificates` and `encoded` returned stays good; the list moved from is empty. There is
// no copy.
class certificate_list {
public:
  certificate_list() = default;
  certificate_list(certificate_list&&) = default;
  certificate_list& operator=(certificate_list&&) = default;

  // In their order, those that were added with a date left out (`trusted` has them too). Good
  // for as long as the list lives and nothing is added.
  [[nodiscard]] std::span<const certificate> certificates() const& noexcept {
    return trusted().certificates();
  }
  void certificates() && = delete; // it would look into a list that is gone
  // The same as DER, which is what `verify_chain` takes from a server.
  [[nodiscard]] std::span<const bytes> encoded() const& noexcept {
    return std::span<const bytes>(encoded_).first(encoded_.size() - until_.size());
  }
  void encoded() && = delete;
  // The whole list for whoever judges a server: which authorities count for its certificate,
  // and what the system knows. Good for as long as `certificates`.
  [[nodiscard]] trusted_view trusted() const& noexcept { return {parsed_, until_, system()}; }
  void trusted() && = delete;
  // How many there are, those with a date too.
  [[nodiscard]] std::size_t size() const noexcept { return parsed_.size(); }

  // Adds a copy of one certificate in DER. An error adds nothing.
  [[nodiscard]] result<void> add(bytes der);
  // The same of an authority that is trusted only for servers' certificates that were issued at
  // `issued_until` (seconds since 1970) or before.
  [[nodiscard]] result<void> add(bytes der, der::seconds issued_until);

  // How many certificates `system_anchors` found and could not read. 0 after `read_pem`. One
  // that the system does not trust for servers is not counted.
  [[nodiscard]] std::size_t left_out() const noexcept { return left_out_; }
  void leave_one_out() noexcept { ++left_out_; }

  // Whether the system that this list came from refuses `cert` whoever signed it: ask about
  // each certificate that a server sends, as x509_crypto::verify_chain_for and tls::connect do
  // when they are given the list. False for a list that came from no system.
  [[nodiscard]] bool distrusts(const certificate& cert) const noexcept {
    return system() != nullptr && system()->distrusts(cert);
  }
  // What `distrusts` asks: null for a list that came from no system. It goes with the list.
  [[nodiscard]] const system_trust* system() const noexcept { return system_.get(); }
  // For `system_anchors`: takes what a std::unique_ptr owns.
  template <class Unique>
  void keep(Unique system) noexcept {
    system_ = system_trust_owner(system.release());
  }

private:
  result<void> add_at(std::size_t place, bytes der);

  std::vector<std::vector<std::byte>> owned_; // each stays where it is when this one grows
  std::vector<certificate> parsed_;           // those with a date at the end, as `until_`
  std::vector<bytes> encoded_;                // in the same order
  std::vector<der::seconds> until_;           // the dates, latest first
  std::size_t left_out_ = 0;
  system_trust_owner system_; // empty but for a list of a system that has one
};

// Why a text gives no certificates.
enum class pem_refusal : std::uint8_t {
  no_certificate, // no block of any kind
  binary,         // DER: `parse` reads it
  utf16,          // a text of two bytes a character
  private_key,    // these four: the block that is there in place of a certificate
  locked_key,
  request,
  other_block,
  cut_off,      // a beginning without its end, or an end without its beginning
  damaged,      // a character that does not belong there, or bytes that are no DER
  not_accepted, // whole, but outside of what this library reads: `cause` says what
  too_large,    // over max_pem_text
  too_many,     // over max_pem_certificates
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

// The certificates in `text`, at least one. The list has its own copy: `text` may go.
[[nodiscard]] std::expected<certificate_list, pem_error> read_pem(std::string_view text);

// The same for a list that a system keeps: what cannot be read is left out and counted, so
// one strange authority does not cost all the others. The list may be empty.
[[nodiscard]] std::expected<certificate_list, pem_error> read_pem_bundle(std::string_view text);

} // namespace vtr::x509
#endif
