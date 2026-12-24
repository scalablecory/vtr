// Fuzzes the DER writer and issue() by round trip: the input becomes a leaf profile (a
// common name, a dNSName, addresses, a serial, a key identifier, a validity and a
// signature's bytes), issue() writes it into a buffer of exactly leaf_bound's size (or, when
// the input asks, a shorter one), and x509::parse must read back every field equal. The
// documented refusals are the only exceptions caught: invalid_argument for a profile the
// input made invalid, out_of_space for the shorter buffer. Anything else traps.
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/x509/certificate.hpp>
#include <vtr/x509/hostname.hpp>
#include <vtr/x509/issue.hpp>

namespace {

using namespace vtr::x509;

struct input {
  const std::uint8_t* at;
  std::size_t left;
  std::uint8_t byte() {
    if (left == 0)
      return 0;
    --left;
    return *at++;
  }
  std::uint64_t u64() {
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i)
      v = (v << 8) | byte();
    return v;
  }
};

void require(bool ok) {
  if (!ok)
    __builtin_trap();
}

// A host name of LDH labels (valid by valid_dns_name unless `raw`, which takes the bytes
// as they come, so issue's refusal is reached too).
std::string host_name(input& in, bool raw) {
  static constexpr char ldh[] = "abcdefghijklmnopqrstuvwxyz0123456789-";
  std::string name;
  const int labels = 1 + in.byte() % 4;
  for (int l = 0; l < labels; ++l) {
    if (l != 0)
      name += '.';
    const int size = 1 + in.byte() % 63;
    std::string label;
    for (int i = 0; i < size; ++i) {
      const std::uint8_t b = in.byte();
      label += raw ? static_cast<char>(b) : ldh[b % (sizeof(ldh) - 1)];
    }
    if (!raw) {
      if (label.front() == '-')
        label.front() = 'x';
      if (label.back() == '-')
        label.back() = 'x';
      if (l == labels - 1)
        label.front() = 'x'; // the last label is not all digits
    }
    name += label;
  }
  if (name.size() > 253)
    name.resize(253);
  if (!raw && name.back() == '.')
    name.back() = 'x';
  return name;
}

// A time from 0000-01-01T00:00:00Z to 9999-12-31T23:59:59Z, what the writer encodes.
der::seconds time_of(input& in) {
  constexpr der::seconds lowest = der::days_from_civil(0, 1, 1) * 86400;
  constexpr der::seconds range = der::days_from_civil(10000, 1, 1) * 86400 - lowest;
  return static_cast<der::seconds>(in.u64() % static_cast<std::uint64_t>(range)) + lowest;
}

// What issue() accepts (its header comment), decided here independently.
bool valid_profile(const std::string& cn, const std::string& dns,
                   const std::vector<std::vector<std::byte>>& ips,
                   const std::array<std::byte, 16>& serial) {
  bool ok = !cn.empty() && cn.size() <= 64;
  for (const char ch : cn)
    ok = ok && ch >= 0x20 && ch <= 0x7e;
  ok = ok && (dns.empty() || valid_dns_name(dns, false));
  for (const auto& ip : ips)
    ok = ok && (ip.size() == 4 || ip.size() == 16);
  bool nonzero = (static_cast<std::uint8_t>(serial[0]) & 0x7f) != 0;
  for (std::size_t i = 1; i < serial.size(); ++i)
    nonzero = nonzero || serial[i] != std::byte{0};
  return ok && nonzero;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  input in{data, size};
  const std::uint8_t flags = in.byte();
  const bool raw = (flags & 1) != 0; // names from raw bytes: may be refused
  const bool short_buffer = (flags & 2) != 0;
  const bool with_dns = (flags & 4) != 0;

  std::string cn;
  const int cn_size = in.byte() % 66; // 0 and 65 are refused
  for (int i = 0; i < cn_size; ++i) {
    const std::uint8_t b = in.byte();
    cn += raw ? static_cast<char>(b) : static_cast<char>(0x20 + b % 95);
  }
  const std::string dns = with_dns ? host_name(in, raw) : std::string{};

  const int ip_count = in.byte() % 9;
  std::vector<std::vector<std::byte>> ips(static_cast<std::size_t>(ip_count));
  std::vector<std::span<const std::byte>> ip_views;
  for (auto& ip : ips) {
    const std::uint8_t kind = in.byte();
    ip.resize(raw && (kind & 0x80) ? kind % 20 : (kind & 1) ? 16 : 4);
    for (auto& b : ip)
      b = std::byte{in.byte()};
    ip_views.emplace_back(ip);
  }
  std::array<std::byte, 16> serial{};
  for (auto& b : serial)
    b = std::byte{in.byte()};
  std::array<std::byte, 20> key_id{};
  for (auto& b : key_id)
    b = std::byte{in.byte()};
  std::array<std::byte, 65> point{};
  point[0] = std::byte{4};
  for (std::size_t i = 1; i < point.size(); ++i)
    point[i] = std::byte{in.byte()};
  std::vector<std::byte> signature(in.byte() % (max_p256_signature + 1));
  for (auto& b : signature)
    b = std::byte{in.byte()};

  leaf_profile profile{.serial = serial,
                       .common_name = cn,
                       .dns_name = dns,
                       .ip_addresses = ip_views,
                       .subject_key_id = key_id};
  profile.not_before = time_of(in);
  profile.not_after = time_of(in);

  std::array<std::byte, p256_spki_size> spki_buf{};
  const auto spki = p256_spki(point, spki_buf);
  const std::size_t bound = leaf_bound(dns.size(), ips.size(), cn.size());
  const std::size_t room = short_buffer ? in.byte() * bound / 256 : bound;
  std::vector<std::byte> out(room); // exactly this size: ASan sees an overrun
  const bool valid = valid_profile(cn, dns, ips, serial) && !signature.empty();
  std::span<const std::byte> der;
  try {
    der = issue(profile, spki, [&](bytes) { return std::span<const std::byte>(signature); }, out);
  } catch (const vtr::invalid_argument&) {
    require(!valid); // refused only what the profile excludes, and no signature
    return 0;
  } catch (const vtr::out_of_space&) {
    require(short_buffer); // leaf_bound is an upper bound
    return 0;
  }
  require(valid);
  auto cert = parse(der);
  require(cert.has_value());
  require(cert->version == 3 && cert->der.size() == der.size());
  std::array<std::byte, 16> positive = serial;
  positive[0] &= std::byte{0x7f};
  std::size_t lead = 0;
  while (positive[lead] == std::byte{0})
    ++lead; // issue refuses an all-zero serial, so one is non-zero
  bytes got = cert->serial;
  if (got[0] == std::byte{0})
    got = got.subspan(1);
  require(der::equal(got, std::span(positive).subspan(lead)));
  require(der::equal(cert->issuer, cert->subject));
  require(cert->not_before == profile.not_before && cert->not_after == profile.not_after);
  require(der::equal(cert->key.spki, spki) && cert->key.algorithm == key_algorithm::ec_p256);
  require(cert->has_basic_constraints && cert->basic_constraints_critical && !cert->is_ca);
  require(cert->has_key_usage && cert->key_usage == key_usage::digital_signature);
  require(cert->has_eku && cert->eku == eku::server_auth);
  require(cert->has_subject_key_id && der::equal(cert->subject_key_id, key_id));
  require(der::equal(cert->signature, signature));
  require(cert->sig_alg == signature_algorithm::ecdsa_sha256);
  require(cert->has_san == (!dns.empty() || !ips.empty()));
  std::size_t index = 0;
  for_each_name(cert->san, [&](const general_name& n) {
    if (index == 0 && !dns.empty())
      require(n.type == name_type::dns_name && der::as_chars(n.value) == dns);
    else {
      const std::size_t ip = index - (dns.empty() ? 0 : 1);
      require(n.type == name_type::ip_address && ip < ips.size() && der::equal(n.value, ips[ip]));
    }
    ++index;
    return true;
  });
  require(index == (dns.empty() ? 0 : 1) + ips.size());
  // The common name is in the subject, as written.
  const std::string_view subject = der::as_chars(cert->subject);
  require(subject.substr(subject.size() - cn.size()) == cn);
  return 0;
}
