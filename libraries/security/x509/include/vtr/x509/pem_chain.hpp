// The certificates that a server shows, from a PEM text (RFC 7468), into room of the caller's:
// as pem.hpp reads them, for a machine without a heap and for a chain of a few.
#pragma once

#include <cstddef>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/x509/certificate.hpp>
#include <vtr/x509/pem_error.hpp>

namespace vtr::x509 {

// Puts the certificates of `text`, at least one, one behind the other into `room` as DER, and
// each one's place into `chain`, in their order. How many there are. A private key in the same
// text is passed over, and never decoded. Refused when one of them is no certificate that this
// library reads, and with `no_chain_room` when `room` or `chain` is too small.
[[nodiscard]] std::expected<std::size_t, pem_error>
read_pem_chain(std::string_view text, std::span<std::byte> room, std::span<bytes> chain) noexcept;

} // namespace vtr::x509
