// The parser of vtr/x509/distrust_list.hpp. The structure is that of CTL_INFO in Windows'
// wincrypt.h, inside of the SignedData of RFC 2315 section 9.1.
#include <vtr/x509/distrust_list.hpp>

namespace vtr::x509 {

namespace {

using der::bytes;
using der::oid_bytes_v;
namespace tag = der::tag;

// 1.2.840.113549.1.7.2, and under Microsoft's 1.3.6.1.4.1.311.10: 1, 3.30, 11.15 and 3.50.
constexpr auto& signed_data = oid_bytes_v<0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 7, 2>;
constexpr auto& trust_list = oid_bytes_v<0x2b, 6, 1, 4, 1, 0x82, 0x37, 10, 1>;
constexpr auto& distrusted_usage = oid_bytes_v<0x2b, 6, 1, 4, 1, 0x82, 0x37, 10, 3, 30>;
constexpr auto& signature_or_key_hash = oid_bytes_v<0x2b, 6, 1, 4, 1, 0x82, 0x37, 10, 11, 15>;
// Tells Windows to fetch its list of authorities sooner.
constexpr auto& sync_roots = oid_bytes_v<0x2b, 6, 1, 4, 1, 0x82, 0x37, 10, 3, 50>;

constexpr bool known_length(std::size_t n) noexcept {
  return n == 16 || n == 20 || n == 32 || n == 48 || n == 64;
}

// Passes over the elements that are left.
result<void> skip_rest(der::reader& in) {
  while (!in.empty())
    if (auto r = in.next(); !r)
      return std::unexpected(r.error());
  return {};
}

// SEQUENCE { OID `type`, [0] { SEQUENCE } }: a reader over that inner SEQUENCE.
result<der::reader> content(der::reader& in, bytes type) {
  auto info = in.enter(tag::sequence);
  if (!info)
    return info;
  const auto is = info->oid();
  if (!is)
    return std::unexpected(is.error());
  if (!der::equal(*is, type))
    return std::unexpected(error::unsupported_list);
  auto wrap = info->enter(tag::context_constructed(0));
  if (!wrap)
    return wrap;
  if (auto r = info->finish(); !r)
    return std::unexpected(r.error());
  auto inner = wrap->enter(tag::sequence);
  if (!inner)
    return inner;
  if (auto r = wrap->finish(); !r)
    return std::unexpected(r.error());
  return inner;
}

// The one purpose of the list is to say what is distrusted.
result<void> check_usage(der::reader& list) {
  auto uses = list.enter(tag::sequence);
  if (!uses)
    return std::unexpected(uses.error());
  const auto use = uses->oid();
  if (!use)
    return std::unexpected(use.error());
  if (!der::equal(*use, distrusted_usage) || !uses->empty())
    return std::unexpected(error::unsupported_list);
  return {};
}

// What its entries are.
result<void> check_subject_algorithm(der::reader& list) {
  auto algorithm = list.enter(tag::sequence);
  if (!algorithm)
    return std::unexpected(algorithm.error());
  const auto is = algorithm->oid();
  if (!is)
    return std::unexpected(is.error());
  if (!der::equal(*is, signature_or_key_hash))
    return std::unexpected(error::unsupported_list);
  if (!algorithm->empty())
    if (auto r = algorithm->null(); !r)
      return r;
  return algorithm->finish();
}

result<void> check_extensions(der::reader& list) {
  auto wrap = list.enter(tag::context_constructed(0));
  if (!wrap)
    return std::unexpected(wrap.error());
  auto all = wrap->enter(tag::sequence);
  if (!all)
    return std::unexpected(all.error());
  if (auto r = wrap->finish(); !r)
    return r;
  while (!all->empty()) {
    auto one = all->enter(tag::sequence);
    if (!one)
      return std::unexpected(one.error());
    const auto id = one->oid();
    if (!id)
      return std::unexpected(id.error());
    if (one->peek() == tag::boolean) {
      const auto critical = one->boolean();
      if (!critical)
        return std::unexpected(critical.error());
      if (*critical && !der::equal(*id, sync_roots))
        return std::unexpected(error::unsupported_list);
    }
    if (auto r = one->octets(); !r)
      return std::unexpected(r.error());
    if (auto r = one->finish(); !r)
      return r;
  }
  return {};
}

// One of trustedSubjects: its hash. What may stand beside it is not looked at, which can only
// distrust more than was meant.
result<bytes> read_entry(der::reader& entries) {
  auto entry = entries.enter(tag::sequence);
  if (!entry)
    return std::unexpected(entry.error());
  const auto hash = entry->octets();
  if (!hash)
    return hash;
  if (!entry->empty())
    if (auto r = entry->read(tag::set); !r)
      return std::unexpected(r.error());
  if (auto r = entry->finish(); !r)
    return std::unexpected(r.error());
  return hash;
}

} // namespace

result<distrust_list> distrust_list::parse(bytes list) {
  der::reader in(list);
  auto envelope = content(in, signed_data);
  if (!envelope)
    return std::unexpected(envelope.error());
  if (auto r = in.finish(); !r)
    return std::unexpected(r.error());
  if (auto version = envelope->integer(); !version)
    return std::unexpected(version.error());
  if (auto digests = envelope->read(tag::set); !digests)
    return std::unexpected(digests.error());
  auto ctl = content(*envelope, trust_list);
  if (!ctl)
    return std::unexpected(ctl.error());
  if (auto r = skip_rest(*envelope); !r) // who signed it
    return std::unexpected(r.error());

  // Version 1 is not written; there is no other.
  if (ctl->peek() == tag::integer)
    return std::unexpected(error::unsupported_list);
  if (auto r = check_usage(*ctl); !r)
    return std::unexpected(r.error());
  if (ctl->peek() == tag::octet_string) // its name
    if (auto r = ctl->octets(); !r)
      return std::unexpected(r.error());
  if (ctl->peek() == tag::integer) // its number
    if (auto r = ctl->integer(); !r)
      return std::unexpected(r.error());
  if (auto r = ctl->time(); !r) // from when it is
    return std::unexpected(r.error());
  if (ctl->peek() == tag::utc_time || ctl->peek() == tag::generalized_time)
    if (auto r = ctl->time(); !r)
      return std::unexpected(r.error());
  if (auto r = check_subject_algorithm(*ctl); !r)
    return std::unexpected(r.error());

  distrust_list out;
  if (ctl->peek() == tag::sequence) {
    auto entries = ctl->enter(tag::sequence);
    if (!entries)
      return std::unexpected(entries.error());
    out.entries_ = entries->remaining();
    while (!entries->empty()) {
      const auto hash = read_entry(*entries);
      if (!hash)
        return std::unexpected(hash.error());
      if (!known_length(hash->size()))
        return std::unexpected(error::unsupported_list);
      ++out.size_;
    }
  }
  if (ctl->peek() == tag::context_constructed(0))
    if (auto r = check_extensions(*ctl); !r)
      return std::unexpected(r.error());
  if (auto r = ctl->finish(); !r)
    return std::unexpected(r.error());
  return out;
}

bool distrust_list::names(bytes hash) const noexcept {
  der::reader entries(entries_);
  while (!entries.empty()) {
    const auto entry = read_entry(entries);
    if (!entry) // `parse` has read them all
      return true;
    if (der::equal(*entry, hash))
      return true;
  }
  return false;
}

} // namespace vtr::x509
