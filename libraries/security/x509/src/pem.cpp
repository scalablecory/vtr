#include <vtr/x509/pem.hpp>

#if __STDC_HOSTED__
#include <cstddef>
#include <utility>
#include <vtr/x509/detail/pem_text.hpp>

namespace vtr::x509 {

result<void> certificate_list::add(bytes der) {
  return add_at(parsed_.size() - until_.size(), der);
}

result<void> certificate_list::add(bytes der, der::seconds issued_until) {
  std::size_t before = 0; // how many dates come before this one
  while (before < until_.size() && until_[before] >= issued_until)
    ++before;
  if (until_.size() == until_.capacity())
    until_.reserve(2 * until_.size() + 4);
  if (auto added = add_at(parsed_.size() - until_.size() + before, der); !added)
    return added;
  until_.insert(until_.begin() + static_cast<std::ptrdiff_t>(before), issued_until);
  return {};
}

result<void> certificate_list::add_at(std::size_t place, bytes der) {
  std::vector<std::byte> own(der.begin(), der.end());
  auto cert = parse_trust_anchor(own);
  if (!cert)
    return std::unexpected(cert.error());
  // All the room first, so that a throw leaves the three equally long.
  if (owned_.size() == encoded_.capacity()) { // the last one that gets room
    const std::size_t room = 2 * owned_.size() + 4;
    owned_.reserve(room);
    parsed_.reserve(room);
    encoded_.reserve(room);
  }
  const auto at = static_cast<std::ptrdiff_t>(place);
  encoded_.insert(encoded_.begin() + at, bytes(own));
  parsed_.insert(parsed_.begin() + at, *cert);
  owned_.insert(owned_.begin() + at, std::move(own)); // the bytes stay where the views look
  return {};
}

namespace {

// What pem_reader fills: a list.
class in_list {
public:
  static constexpr pem_refusal no_room = pem_refusal::too_many;
  void begin() { der_.clear(); }
  bool put(std::byte b) {
    der_.push_back(b);
    return true;
  }
  result<void> add() { return list.add(der_); }
  bool empty() const { return list.certificates().empty(); }
  bool full() const { return list.certificates().size() == max_pem_certificates; }
  void leave_one_out() { list.leave_one_out(); }

  certificate_list list;

private:
  std::vector<std::byte> der_; // of the certificate at hand
};

std::expected<certificate_list, pem_error> read(std::string_view text, bool leave_out) {
  if (text.size() > max_pem_text)
    return std::unexpected(pem_error{pem_refusal::too_large});
  if (const auto form = detail::other_form(text))
    return std::unexpected(pem_error{*form});
  in_list found;
  detail::pem_reader reader(detail::without_mark(text), found, leave_out);
  if (const auto done = reader.run(); !done)
    return std::unexpected(done.error());
  return std::move(found.list);
}

} // namespace

std::expected<certificate_list, pem_error> read_pem(std::string_view text) {
  return read(text, false);
}

std::expected<certificate_list, pem_error> read_pem_bundle(std::string_view text) {
  return read(text, true);
}

} // namespace vtr::x509
#endif
