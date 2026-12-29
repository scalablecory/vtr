// The certificates of test_authority, written with x509's DER writer (RFC 5280).
#include <vtr/net/testing/test_authority.hpp>

#include <array>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/io/address.hpp>
#include <vtr/x509/der_writer.hpp>
#include <vtr/x509/issue.hpp>

namespace vtr::net::testing {

namespace {

namespace der = x509::der;
using der::oid_bytes_v;

constexpr auto& ecdsa_sha256 = oid_bytes_v<0x2a, 0x86, 0x48, 0xce, 0x3d, 4, 3, 2>;
constexpr auto& common_name = oid_bytes_v<0x55, 0x04, 0x03>;
constexpr auto& subject_key_id = oid_bytes_v<0x55, 0x1d, 0x0e>;
constexpr auto& key_usage = oid_bytes_v<0x55, 0x1d, 0x0f>;
constexpr auto& subject_alt_name = oid_bytes_v<0x55, 0x1d, 0x11>;
constexpr auto& basic_constraints = oid_bytes_v<0x55, 0x1d, 0x13>;
constexpr auto& authority_key_id = oid_bytes_v<0x55, 0x1d, 0x23>;
constexpr auto& ext_key_usage = oid_bytes_v<0x55, 0x1d, 0x25>;
constexpr auto& p256 = oid_bytes_v<0x2a, 0x86, 0x48, 0xce, 0x3d, 3, 1, 7>;
constexpr auto& server_auth = oid_bytes_v<0x2b, 6, 1, 5, 5, 7, 3, 1>;

// Writes `tag { content() }`.
template <class Content>
void inside(der::writer& out, std::uint8_t tag, Content content) {
  const auto mark = out.open(tag);
  content();
  out.close(mark);
}

void algorithm(der::writer& out) {
  inside(out, der::tag::sequence, [&] { out.oid(ecdsa_sha256); });
}
void name(der::writer& out, std::string_view text) {
  inside(out, der::tag::sequence, [&] {
    if (text.empty())
      return;
    inside(out, der::tag::set, [&] {
      inside(out, der::tag::sequence, [&] {
        out.oid(common_name);
        out.element(der::tag::utf8_string, std::as_bytes(std::span(text)));
      });
    });
  });
}
template <class Value>
void extension(der::writer& out, std::span<const std::byte> id, bool critical, Value value) {
  inside(out, der::tag::sequence, [&] {
    out.oid(id);
    if (critical)
      out.boolean(true);
    inside(out, der::tag::octet_string, value);
  });
}
// RFC 7093, method 1.
std::array<std::byte, 20> id_of(const test_authority::signer& key) {
  const auto whole = crypto::sha256::hash(key.public_key());
  std::array<std::byte, 20> out;
  std::copy_n(whole.begin(), out.size(), out.begin());
  return out;
}

// What differs between the authority's own certificate and a server's.
struct contents {
  std::string_view issuer, subject;
  const test_authority::signer& issuer_key;
  const test_authority::signer& subject_key;
  std::string_view host; // empty: the authority's own
  der::seconds from, to;
};

void extensions(der::writer& out, const contents& in) {
  const bool authority = in.host.empty();
  extension(out, basic_constraints, true, [&] {
    inside(out, der::tag::sequence, [&] {
      if (authority)
        out.boolean(true);
    });
  });
  extension(out, key_usage, true, [&] {
    if (authority)
      out.bits(oid_bytes_v<0x04>, 2); // keyCertSign, the sixth bit
    else
      out.bits(oid_bytes_v<0x80>, 7); // digitalSignature, the first
  });
  extension(out, subject_key_id, false, [&] { out.octets(id_of(in.subject_key)); });
  if (authority)
    return;
  extension(out, authority_key_id, false, [&] {
    inside(out, der::tag::sequence,
           [&] { out.element(der::tag::context(0), id_of(in.issuer_key)); });
  });
  extension(out, ext_key_usage, false,
            [&] { inside(out, der::tag::sequence, [&] { out.oid(server_auth); }); });
  // Critical, as the subject is empty (4.2.1.6).
  extension(out, subject_alt_name, true, [&] {
    inside(out, der::tag::sequence, [&] {
      if (const auto four = io::parse_ipv4(in.host)) {
        const std::array<std::byte, 4> bytes{std::byte{four->octet(0)}, std::byte{four->octet(1)},
                                             std::byte{four->octet(2)}, std::byte{four->octet(3)}};
        out.element(der::tag::context(7), bytes);
      } else if (const auto six = io::parse_ipv6(in.host)) {
        out.element(der::tag::context(7), std::as_bytes(std::span(six->bytes)));
      } else {
        out.element(der::tag::context(2), std::as_bytes(std::span(in.host)));
      }
    });
  });
}

std::vector<std::byte> to_be_signed(const contents& in, std::span<const std::byte> serial) {
  std::vector<std::byte> room(1024 + in.host.size());
  der::writer out(room);
  inside(out, der::tag::sequence, [&] {
    inside(out, der::tag::context_constructed(0), [&] { out.integer(2); }); // version 3
    out.unsigned_integer(serial);
    algorithm(out);
    name(out, in.issuer);
    inside(out, der::tag::sequence, [&] {
      out.time(in.from);
      out.time(in.to);
    });
    name(out, in.subject);
    std::array<std::byte, x509::p256_spki_size> key;
    out.encoded(x509::p256_spki(in.subject_key.public_key(), key));
    inside(out, der::tag::context_constructed(3),
           [&] { inside(out, der::tag::sequence, [&] { extensions(out, in); }); });
  });
  room.resize(out.size());
  return room;
}

// A block as openssl writes it (RFC 7468).
std::string pem(std::string_view label, std::span<const std::byte> bytes) {
  constexpr std::string_view digits =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out = "-----BEGIN " + std::string(label) + "-----";
  for (std::size_t i = 0; i < bytes.size(); i += 3) {
    if (i % 48 == 0) // 64 characters
      out += '\n';
    unsigned three = 0;
    for (std::size_t j = 0; j < 3; ++j)
      three = three << 8 | (i + j < bytes.size() ? std::to_integer<unsigned>(bytes[i + j]) : 0);
    for (std::size_t j = 0; j < 4; ++j)
      out += i + j > bytes.size() ? '=' : digits[three >> (18 - 6 * j) & 63];
  }
  return out + "\n-----END " + std::string(label) + "-----\n";
}

// 1950 to 9999: what RFC 5280 can write.
constexpr der::seconds always_from = der::days_from_civil(1950, 1, 1) * 86400;
constexpr der::seconds always_to = der::days_from_civil(9999, 12, 31) * 86400;

} // namespace

test_authority::secret test_authority::new_key() {
  while (true) {
    secret key;
    (void)chance_.fill(key);
    if (signer::from_private(key))
      return key;
  }
}

certificate_files test_authority::files_for(std::string_view host, der::seconds from,
                                            der::seconds to) {
  std::array<std::byte, 128> room;
  der::writer key(room);
  inside(key, der::tag::sequence, [&] { // RFC 5915
    key.integer(1);
    key.octets(server_secret_);
    inside(key, der::tag::context_constructed(0), [&] { key.oid(p256); });
  });
  return {.chain = pem("CERTIFICATE", issue(host, from, to)) + pem("CERTIFICATE", root_),
          .key = pem("EC PRIVATE KEY", key.written())};
}

test_authority::test_authority(std::uint64_t seed, std::string_view name)
    : chance_(seed), name_(name), key_(*signer::from_private(new_key())), server_secret_(new_key()),
      server_key_(*signer::from_private(server_secret_)) {
  root_ = sign(to_be_signed({.issuer = name_,
                             .subject = name_,
                             .issuer_key = key_,
                             .subject_key = key_,
                             .host = {},
                             .from = always_from,
                             .to = always_to},
                            oid_bytes_v<0x01>));
}

std::vector<std::byte> test_authority::issue(std::string_view host, der::seconds from,
                                             der::seconds to) {
  std::array<std::byte, 16> serial;
  (void)chance_.fill(serial);
  serial[0] = (serial[0] & std::byte{0x3f}) | std::byte{0x40}; // positive, and never 0
  return sign(to_be_signed({.issuer = name_,
                            .subject = {},
                            .issuer_key = key_,
                            .subject_key = server_key_,
                            .host = host,
                            .from = from,
                            .to = to},
                           serial));
}

std::vector<std::byte> test_authority::sign(std::span<const std::byte> tbs) {
  const auto signature = key_.sign(chance_, tbs);
  std::vector<std::byte> room(tbs.size() + 128);
  der::writer out(room);
  inside(out, der::tag::sequence, [&] {
    out.encoded(tbs);
    algorithm(out);
    out.bits(signature.view());
  });
  room.resize(out.size());
  return room;
}

} // namespace vtr::net::testing
