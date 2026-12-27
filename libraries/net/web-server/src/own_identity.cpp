// The key and the certificate of a server with web::https, and the file that keeps them. In a
// file of its own, so that a server without https links nothing of x509 and TLS.
#include <vtr/web/detail/own_identity.hpp>

#include <algorithm>
#include <cstring>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/io/address.hpp>
#include <vtr/web/detail/called.hpp>
#include <vtr/web/https_error.hpp>
#include <vtr/x509-crypto/own_certificate.hpp>
#include <vtr/x509/certificate.hpp>
#include <vtr/x509/hostname.hpp>
#include <vtr/x509/issue.hpp>

namespace vtr::web::detail {

namespace {

using key_type = crypto::ecdsa_p256_sha256::key;

constexpr std::string_view for_any_version = "vtr https key ";
static_assert(identity_mark.starts_with(for_any_version));

std::array<std::byte, 32> digest_of(const certified_names& names) noexcept {
  crypto::sha256 all;
  const auto add = [&](std::string_view name) {
    // The size first, or {"ab", "c"} would be {"a", "bc"}.
    std::byte size[4];
    for (int i = 0; i < 4; ++i)
      size[i] = static_cast<std::byte>(name.size() >> (8 * i));
    all.update(size);
    all.update(std::as_bytes(std::span(name)));
  };
  for (const std::string_view name : names.called)
    add(name);
  if (!names.local.empty()) {
    add(names.local);
    add("-2 to -9"); // or a kept certificate without the numbers would do
  }
  return all.finish();
}

// lamp-2.local to lamp-9.local, of "lamp.local".
constexpr std::size_t numbers = last_certified_number - 1;
struct numbered_names {
  char texts[numbers][64];
  std::size_t size; // of each
  explicit numbered_names(std::string_view whole) : size(whole.size() + 2) {
    if (size > sizeof texts[0] || !whole.ends_with(".local"))
      raise<invalid_argument>(https_error::bad_name);
    const std::size_t own = whole.size() - std::string_view(".local").size();
    for (std::size_t i = 0; i < numbers; ++i) {
      char* const text = texts[i];
      std::ranges::copy(whole.substr(0, own), text);
      text[own] = '-';
      text[own + 1] = static_cast<char>('2' + i);
      std::ranges::copy(whole.substr(own), text + own + 2);
    }
  }
};

} // namespace

read_identity identity_of_file(std::span<const std::byte> file) noexcept {
  const std::string_view text(reinterpret_cast<const char*>(file.data()), file.size());
  if (!text.starts_with(identity_mark)) {
    // One that was cut before its mark was whole began as ours. Another version did not.
    const bool cut = text.size() < identity_mark.size() && identity_mark.starts_with(text);
    return {.state = cut ? file_state::damaged : file_state::foreign};
  }
  read_identity out{.state = file_state::damaged};
  if (file.size() < least_identity_file || file.size() > most_identity_file)
    return out;
  const std::span<const std::byte> body = file.first(file.size() - 32);
  const auto sum = crypto::sha256::hash(body);
  if (!std::ranges::equal(sum, file.last(32)))
    return out;
  std::size_t at = identity_mark.size();
  std::uint32_t size = 0;
  for (int i = 0; i < 4; ++i)
    size |= std::to_integer<std::uint32_t>(file[at + static_cast<std::size_t>(i)]) << (8 * i);
  at += 4;
  if (size != file.size() - least_identity_file)
    return out;
  out.value.certificate_size = size;
  std::ranges::copy(file.subspan(at, 32), out.value.key.begin());
  std::ranges::copy(file.subspan(at + 32, 32), out.value.names.begin());
  std::ranges::copy(file.subspan(at + 64, size), out.value.certificate.begin());
  out.state = file_state::good;
  return out;
}

std::span<const std::byte> file_of_identity(const kept_identity& value,
                                            std::span<std::byte, most_identity_file> out) noexcept {
  const std::size_t certificate =
      std::min<std::size_t>(value.certificate_size, kept_identity::most_certificate);
  std::size_t at = 0;
  const auto add = [&](std::span<const std::byte> bytes) {
    std::ranges::copy(bytes, out.subspan(at).begin());
    at += bytes.size();
  };
  add(std::as_bytes(std::span(identity_mark)));
  for (int i = 0; i < 4; ++i)
    out[at++] = static_cast<std::byte>(certificate >> (8 * i));
  add(value.key);
  add(value.names);
  add(std::span(value.certificate).first(certificate));
  add(crypto::sha256::hash(std::span<const std::byte>(out).first(at)));
  return std::span<const std::byte>(out).first(at);
}

void own_identity::set_size(std::size_t size) noexcept {
  size_ = size;
  whole_ = certificate();
}

bool own_identity::take(const kept_identity& kept, const certified_names& names,
                        std::optional<std::int64_t> now) {
  if (kept.certificate_size > kept.certificate.size() ||
      !crypto::ecdsa_p256_sha256::is_key(kept.key))
    raise<malformed_data>(https_error::key_damaged);
  const auto der = std::span<const std::byte>(kept.certificate).first(kept.certificate_size);
  key_.emplace(key_type::from_bytes(kept.key));
  signer_.emplace(*key_);
  const auto certificate = x509::parse(der);
  if (!certificate || !std::ranges::equal(certificate->key.key, signer_->public_key()))
    raise<malformed_data>(https_error::key_damaged);
  const bool ran_out = now && *now > certificate->not_after;
  if (ran_out || kept.names != digest_of(names))
    return false;
  names_ = kept.names;
  certificate_ = kept.certificate;
  set_size(der.size());
  return true;
}

bool own_identity::take_file(std::span<const std::byte> file, const certified_names& names,
                             std::optional<std::int64_t> now) {
  wiped<read_identity> found;
  crypto::assign_secret(found.value, identity_of_file(file));
  switch (found.value.state) {
  case file_state::foreign:
    raise<state_conflict>(https_error::key_foreign);
  case file_state::damaged:
    raise<malformed_data>(https_error::key_damaged);
  case file_state::good:
    break;
  }
  return take(found.value.value, names, now);
}

void own_identity::make(const certified_names& names, random::entropy_ref chance) {
  // As many as could fit: a name takes at least three bytes in the certificate.
  constexpr std::size_t most_names = 64;
  if (names.called.size() > most_names)
    raise<invalid_argument>(https_error::too_many_names);
  std::string_view hosts[most_names + 1 + numbers];
  std::array<std::byte, 16> addresses[most_names + 2];
  std::span<const std::byte> as_spans[most_names + 2];
  std::size_t host_count = 0, address_count = 0;
  const auto add_address = [&](const io::ipv6_address& address) {
    std::ranges::copy(std::as_bytes(std::span(address.bytes)), addresses[address_count].begin());
    const std::span<const std::byte> all = addresses[address_count];
    as_spans[address_count] = address.is_v4_mapped() ? all.last(4) : all;
    ++address_count;
  };
  add_address(io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1)));
  add_address(io::ipv6_address::loopback());
  const auto add_host = [&](std::string_view name) {
    if (!x509::valid_dns_name(name, false))
      raise<invalid_argument>(https_error::bad_name);
    hosts[host_count++] = name;
  };
  for (const std::string_view name : names.called) {
    if (const auto address = address_in(name))
      add_address(*address);
    else
      add_host(name);
  }
  std::optional<numbered_names> renamed;
  if (!names.local.empty()) {
    add_host(names.local);
    renamed.emplace(names.local);
    for (const auto& text : renamed->texts)
      hosts[host_count++] = {text, renamed->size};
  }
  std::array<std::byte, 16> serial;
  if (!chance.fill(serial))
    raise<io_failure>(https_error::no_random_numbers);
  serial[0] |= std::byte{0x40}; // never zero

  if (!key_) {
    key_.emplace(key_type::generate(chance));
    signer_.emplace(*key_);
  }
  std::array<std::byte, x509::p256_spki_size> public_key;
  x509::p256_spki(signer_->public_key(), public_key);
  const auto id = crypto::sha256::hash(signer_->public_key());
  // The name that a browser shows for it.
  constexpr std::size_t most_common_name = 64;
  const std::string_view shown =
      host_count != 0 && hosts[0].size() <= most_common_name ? hosts[0] : "localhost";
  bool too_long = false;
  try {
    set_size(x509::issue_for_names(
                 {.serial = serial,
                  .common_name = shown,
                  .dns_name = "localhost",
                  .ip_addresses = std::span(as_spans).first(address_count),
                  .subject_key_id = std::span(id).first<20>()},
                 std::span(hosts).first(host_count), public_key,
                 [&](std::span<const std::byte> text) { return signer_->sign(chance, text); },
                 certificate_)
                 .size());
  } catch (const vtr::out_of_space&) {
    too_long = true;
  }
  if (too_long)
    raise<invalid_argument>(https_error::too_many_names);
  names_ = digest_of(names);
}

void own_identity::to_keep(kept_identity& out) const noexcept {
  out.certificate_size = static_cast<std::uint32_t>(size_);
  std::ranges::copy(key_->view(), out.key.begin());
  out.names = names_;
  out.certificate = {};
  std::ranges::copy(certificate(), out.certificate.begin());
}

line certificate_line(std::span<const std::byte> der) noexcept {
  line out;
  out << "its certificate is its own, so browsers ask before they trust it: SHA-256 "
      << x509_crypto::fingerprint(der).view();
  return out;
}
vtr::lease https_reply(buffer_pool& from) noexcept {
  static constexpr std::string_view text =
      "HTTP/1.1 400 Bad Request\r\nContent-Type: text/plain\r\nContent-Length: 61\r\n"
      "Connection: close\r\n\r\n"
      "This server speaks https: write https:// before the address.\n";
  static_assert(text.size() - text.find("\r\n\r\n") - 4 == 61);
  vtr::lease reply = from.try_acquire(0);
  if (reply.capacity() < text.size())
    return {};
  std::ranges::copy(std::as_bytes(std::span(text)),
                    reply.append(static_cast<std::uint32_t>(text.size())).begin());
  return reply;
}
line open_file_line(std::string_view path, bool can_read, bool can_write) noexcept {
  line out;
  const std::string_view what = !can_write ? "read" : can_read ? "read and change" : "change";
  out << path.substr(0, most_of_a_path)
      << " holds the server's key, and others on this machine can " << what
      << " it: chmod 600 helps, or another owner or disk if that changes nothing";
  return out;
}

} // namespace vtr::web::detail
