// Are these certificates good, for this name, now: in one call (decision 0242 item 9).
//
//   const auto trusted = x509::system_anchors(); // or your own; once, at the start
//   const auto now = floor<seconds>(std::chrono::system_clock::now());
//   const auto answer = x509_crypto::verify_chain_for(host, sent, trusted, now);
//
// It judges certificates, which anybody can copy, and not the server that shows them. Two
// things it does not say:
// - that whoever sent the chain has its key. TLS checks that with the CertificateVerify
//   message; without TLS it is the caller's to check;
// - whether a certificate was withdrawn. That is not asked.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/x509-crypto/verifier.hpp>
#include <vtr/x509/path.hpp>
#include <vtr/x509/system_trust.hpp>

namespace vtr::x509_crypto {

// A std::chrono time of the system's clock in whole seconds, or in minutes, hours or days: a
// `sys_seconds`. Not one in milliseconds, and not one of a clock that counts from when the
// machine started. Told by its form, so that no header here includes <chrono>.
template <class T>
concept whole_seconds_since_1970 = requires(const T& time) {
  { time.time_since_epoch().count() } -> std::convertible_to<std::int64_t>;
  T::clock::to_time_t; // only the system's clock has it
  requires T::period::den == 1;
};

// The time at which certificates are judged.
class judged_at {
public:
  template <whole_seconds_since_1970 T>
  constexpr judged_at(const T& time) noexcept
      : seconds_(static_cast<x509::der::seconds>(time.time_since_epoch().count()) *
                 T::period::num) {}
  // For a program without an operating system, whose library has no such clock: `count` whole
  // seconds since 1970-01-01T00:00:00Z, as SNTP or a clock chip gives them.
  [[nodiscard]] static constexpr judged_at seconds_since_1970(x509::der::seconds count) noexcept {
    return judged_at(count);
  }
  [[nodiscard]] constexpr x509::der::seconds seconds() const noexcept { return seconds_; }

private:
  constexpr explicit judged_at(x509::der::seconds count) noexcept : seconds_(count) {}

  x509::der::seconds seconds_;
};

// Why a chain is refused.
struct chain_error {
  x509::error why;
  // The certificate that it is about, counted from 0 in the order in which they were sent;
  // their number when it is about the caller's own trusted one above them. 0 also when the
  // chain is empty or too long, and when `host` is neither a name nor an address
  // (`bad_reference_identity`).
  std::size_t at;

  bool operator==(const chain_error&) const = default;
};

namespace detail {

template <x509::signature_verifier V>
std::expected<void, chain_error> judge(std::string_view host, std::span<const x509::bytes> sent,
                                       std::span<const x509::certificate> trusted, judged_at now,
                                       const V& signatures) {
  const auto wanted = x509::reference_identity::from_host(host);
  if (!wanted)
    return std::unexpected(chain_error{wanted.error(), 0});
  std::size_t at = 0;
  const auto path = x509::verify_chain(sent, trusted, now.seconds(), *wanted, signatures, {}, &at);
  if (!path)
    return std::unexpected(chain_error{path.error(), at});
  return {};
}

} // namespace detail

// Whether the certificates `sent`, in DER and the server's own first, lead to one of
// `trusted`, are for the server `host`, and are good at `now`. `host` is a DNS name or an
// address, without a port, as the user asked for it: never one that the server sent. Reads
// only its arguments, during the call, and allocates nothing.
//
// `Algorithms` leaves out what a program does not need: a chain that uses it is then
// refused as `bad_signature`. More than eight certificates are too many.
template <std::uint32_t Algorithms = algorithms::all>
[[nodiscard]] std::expected<void, chain_error>
verify_chain_for(std::string_view host, std::span<const x509::bytes> sent,
                 std::span<const x509::certificate> trusted, judged_at now) {
  return detail::judge(host, sent, trusted, now, basic_verifier<Algorithms>());
}

// The same with a whole list, as `x509::system_anchors` returns it. Then a chain is also
// refused, as `distrusted`, for a certificate that the system distrusts whoever signed it: on
// Windows, of the server's own and of those between it and the authority. And an authority that
// the system trusts only for certificates from before a date counts for those; the spans of the
// call above cannot tell either.
template <std::uint32_t Algorithms = algorithms::all, class List>
  requires requires(const List& list, const x509::certificate& cert) {
    std::span<const x509::certificate>(list.certificates());
    { list.distrusts(cert) } -> std::same_as<bool>;
  }
[[nodiscard]] std::expected<void, chain_error>
verify_chain_for(std::string_view host, std::span<const x509::bytes> sent, const List& trusted,
                 judged_at now) {
  const basic_verifier<Algorithms> signatures;
  const x509::trusted_view all(trusted);
  auto count = all.certificates();
  if (!sent.empty())
    if (const auto own = x509::parse(sent[0])) // else verify_chain says what is wrong with it
      count = all.certificates_for(*own);
  return detail::judge(host, sent, count, now, x509::heeding_verifier(signatures, trusted));
}

} // namespace vtr::x509_crypto
