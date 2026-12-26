#include <cstring>
#include <vtr/core/failure.hpp>
#include <vtr/x509/detail/oids.hpp>
#include <vtr/x509/hostname.hpp>
#include <vtr/x509/issue.hpp>

namespace vtr::x509 {

namespace {

using der::writer;

constexpr std::size_t max_common_name = 64; // RFC 5280 appendix A.1, ub-common-name
constexpr auto& common_name_oid = der::oid_bytes_v<0x55, 0x04, 0x03>; // id-at-commonName

bool printable_ascii(std::string_view s) noexcept {
  for (const char c : s)
    if (c < 0x20 || c > 0x7e)
      return false;
  return true;
}

// The names of issue_for_names. A certificate without them takes a span of no extent, so that
// its writer has no code for them.
using no_more = std::span<const std::string_view, 0>;

template <class More>
void check(const leaf_profile& p, More more_names) {
  bool good = !p.common_name.empty() && p.common_name.size() <= max_common_name &&
              printable_ascii(p.common_name);
  good = good && (p.dns_name.empty() || valid_dns_name(p.dns_name, false));
  if constexpr (More::extent != 0)
    for (const std::string_view more : more_names)
      good = good && valid_dns_name(more, false);
  for (const auto address : p.ip_addresses)
    good = good && (address.size() == 4 || address.size() == 16);
  // The serial with its top bit cleared must not be zero (RFC 5280 4.1.2.2: positive).
  std::uint8_t any = static_cast<std::uint8_t>(p.serial[0]) & 0x7f;
  for (std::size_t i = 1; i < p.serial.size(); ++i)
    any = static_cast<std::uint8_t>(any | static_cast<std::uint8_t>(p.serial[i]));
  good = good && any != 0;
  if (!good)
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
}

void algorithm(writer& w) {
  const auto m = w.open(der::tag::sequence);
  w.oid(detail::oid::ecdsa_sha256); // parameters absent (RFC 5758 3.2)
  w.close(m);
}

void name(writer& w, std::string_view common_name) {
  const auto seq = w.open(der::tag::sequence);
  const auto set = w.open(der::tag::set);
  const auto atv = w.open(der::tag::sequence);
  w.oid(common_name_oid);
  w.element(der::tag::utf8_string, std::as_bytes(std::span(common_name)));
  w.close(atv);
  w.close(set);
  w.close(seq);
}

// Extension ::= SEQUENCE { extnID, critical BOOLEAN DEFAULT FALSE, extnValue OCTET STRING };
// open_extension writes the first two and opens the OCTET STRING, close_extension closes
// both.
struct open_extension {
  writer::mark extension, value;
};
open_extension begin(writer& w, std::span<const std::byte> id, bool critical) {
  const auto e = w.open(der::tag::sequence);
  w.oid(id);
  if (critical)
    w.boolean(true);
  return {e, w.open(der::tag::octet_string)};
}
void end(writer& w, open_extension x) {
  w.close(x.value);
  w.close(x.extension);
}

template <class More>
void extensions(writer& w, const leaf_profile& p, More more_names) {
  const auto outer = w.open(der::tag::context_constructed(3));
  const auto list = w.open(der::tag::sequence);
  auto x = begin(w, detail::oid::basic_constraints, true);
  w.close(w.open(der::tag::sequence)); // cA FALSE is the DEFAULT, so omitted
  end(w, x);
  x = begin(w, detail::oid::key_usage, true);
  const std::byte digital_signature[] = {std::byte{0x80}}; // bit 0; DER drops the 7 zeros
  w.bits(digital_signature, 7);
  end(w, x);
  x = begin(w, detail::oid::ext_key_usage, false);
  const auto purposes = w.open(der::tag::sequence);
  w.oid(detail::oid::server_auth);
  w.close(purposes);
  end(w, x);
  x = begin(w, detail::oid::subject_key_id, false);
  w.octets(p.subject_key_id);
  end(w, x);
  if (!p.dns_name.empty() || !more_names.empty() || !p.ip_addresses.empty()) {
    x = begin(w, detail::oid::subject_alt_name, false);
    const auto names = w.open(der::tag::sequence);
    if (!p.dns_name.empty())
      w.element(der::tag::context(static_cast<std::uint8_t>(name_type::dns_name)),
                std::as_bytes(std::span(p.dns_name)));
    if constexpr (More::extent != 0)
      for (const std::string_view more : more_names)
        w.element(der::tag::context(static_cast<std::uint8_t>(name_type::dns_name)),
                  std::as_bytes(std::span(more)));
    for (const auto address : p.ip_addresses)
      w.element(der::tag::context(static_cast<std::uint8_t>(name_type::ip_address)), address);
    w.close(names);
    end(w, x);
  }
  w.close(list);
  w.close(outer);
}

template <class More>
std::span<const std::byte> write(const leaf_profile& p, More more_names,
                                 std::span<const std::byte> spki, std::span<std::byte> out) {
  check(p, more_names);
  writer w(out);
  const auto tbs = w.open(der::tag::sequence);
  const auto version = w.open(der::tag::context_constructed(0));
  w.integer(2); // v3
  w.close(version);
  std::byte serial[16];
  std::memcpy(serial, p.serial.data(), sizeof(serial));
  serial[0] &= std::byte{0x7f}; // positive (RFC 5280 4.1.2.2)
  w.unsigned_integer(serial);
  algorithm(w);           // signature, equal to the outer signatureAlgorithm (4.1.1.2)
  name(w, p.common_name); // issuer
  const auto validity = w.open(der::tag::sequence);
  w.time(p.not_before);
  w.time(p.not_after);
  w.close(validity);
  name(w, p.common_name); // subject
  w.encoded(spki);
  extensions(w, p, more_names);
  w.close(tbs);
  return w.written();
}

} // namespace

std::span<const std::byte> p256_spki(std::span<const std::byte, 65> point,
                                     std::span<std::byte, p256_spki_size> out) noexcept {
  // SEQUENCE { SEQUENCE { id-ecPublicKey, prime256v1 }, BIT STRING { 0 unused, point } }
  static constexpr std::uint8_t prefix[] = {0x30, 0x59, 0x30, 0x13, 0x06, 0x07, 0x2a, 0x86, 0x48,
                                            0xce, 0x3d, 0x02, 0x01, 0x06, 0x08, 0x2a, 0x86, 0x48,
                                            0xce, 0x3d, 0x03, 0x01, 0x07, 0x03, 0x42, 0x00};
  static_assert(sizeof(prefix) + 65 == p256_spki_size);
  std::memcpy(out.data(), prefix, sizeof(prefix));
  std::memcpy(out.data() + sizeof(prefix), point.data(), point.size());
  return out;
}

namespace detail {

std::span<const std::byte> write_tbs(const leaf_profile& p, std::span<const std::byte> spki,
                                     std::span<std::byte> out) {
  return write(p, no_more(), spki, out);
}
std::span<const std::byte> write_tbs_for_names(const leaf_profile& p,
                                               std::span<const std::string_view> more_names,
                                               std::span<const std::byte> spki,
                                               std::span<std::byte> out) {
  return write(p, more_names, spki, out);
}

std::span<const std::byte> wrap_certificate(std::size_t tbs_size,
                                            std::span<const std::byte> signature,
                                            std::span<std::byte> out) {
  // Certificate ::= SEQUENCE { tbsCertificate, signatureAlgorithm, signatureValue }
  // The TBS moves right by the two octets open() writes; close() moves the whole right
  // again by the long form's extra length octets.
  if (signature.empty())
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
  if (out.size() < tbs_size || out.size() - tbs_size < 2)
    vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  std::memmove(out.data() + 2, out.data(), tbs_size);
  writer w(out);
  const auto certificate = w.open(der::tag::sequence);
  w.advance(tbs_size);
  algorithm(w);
  w.bits(signature);
  w.close(certificate);
  return w.written();
}

} // namespace detail

} // namespace vtr::x509
