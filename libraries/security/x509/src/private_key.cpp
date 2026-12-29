#include <algorithm>
#include <array>
#include <optional>
#include <vtr/x509/certificate.hpp>
#include <vtr/x509/detail/oids.hpp>
#include <vtr/x509/detail/pem_text.hpp>
#include <vtr/x509/private_key.hpp>

namespace vtr::x509 {

namespace {

namespace oid = detail::oid;
namespace tag = der::tag;

constexpr std::string_view end_mark = "-----END ";

// The bytes of a decoded key, erased when it goes. A key that is longer than any of P-256 is cut:
// what is there names its kind.
class key_bytes {
public:
  key_bytes() = default;
  key_bytes(const key_bytes&) = delete;
  key_bytes& operator=(const key_bytes&) = delete;
  ~key_bytes() {
    for (std::byte& b : room_)
      *static_cast<volatile std::byte*>(&b) = std::byte{};
  }
  void put(std::byte b) {
    if (size_ < room_.size())
      room_[size_] = b;
    ++size_;
  }
  [[nodiscard]] bool whole() const { return size_ <= room_.size(); }
  [[nodiscard]] bytes view() const { return bytes(room_).first(std::min(size_, room_.size())); }

private:
  std::array<std::byte, 512> room_{}; // openssl's of P-256 has 138
  std::size_t size_ = 0;
};

// A key in RFC 5915's form. The curve is `named` outside of it, or in it.
std::expected<bytes, key_refusal> scalar_of(bytes ec_key, bool named) {
  constexpr auto damaged = std::unexpected(key_refusal::damaged);
  der::reader all(ec_key);
  auto key = all.enter(tag::sequence);
  if (!key || !all.finish())
    return damaged;
  const auto version = key->integer();
  const auto scalar = key->octets();
  if (!version || version->size() != 1 || (*version)[0] != std::byte{1} || !scalar)
    return damaged;
  if (key->peek() == tag::context_constructed(0)) {
    auto parameters = key->enter(tag::context_constructed(0));
    if (!parameters)
      return damaged;
    const auto curve = parameters->oid(); // one that is not named has a SEQUENCE here
    if (!curve || !oid::is(*curve, oid::p256))
      return std::unexpected(key_refusal::other_kind);
    if (!parameters->finish())
      return damaged;
    named = true;
  }
  if (key->peek() == tag::context_constructed(1) && !key->next())
    return damaged;
  if (!key->finish())
    return damaged;
  if (!named)
    return std::unexpected(key_refusal::other_kind);
  if (scalar->size() != 32)
    return damaged;
  return *scalar;
}

// One in RFC 5958's form, with a version and an algorithm around it.
std::expected<bytes, key_refusal> scalar_in_pkcs8(bytes whole) {
  constexpr auto damaged = std::unexpected(key_refusal::damaged);
  der::reader all(whole);
  auto info = all.enter(tag::sequence);
  if (!info || !all.finish())
    return damaged;
  const auto version = info->integer();
  auto algorithm = info->enter(tag::sequence);
  if (!version || !algorithm)
    return damaged;
  const auto kind = algorithm->oid();
  if (!kind)
    return damaged;
  if (!oid::is(*kind, oid::ec_public_key))
    return std::unexpected(oid::is(*kind, oid::rsa_encryption) ? key_refusal::rsa
                                                               : key_refusal::other_kind);
  const auto curve = algorithm->oid();
  if (!curve || !oid::is(*curve, oid::p256))
    return std::unexpected(key_refusal::other_kind);
  const auto key = info->octets();
  if (!algorithm->finish() || !key)
    return damaged;
  while (!info->empty()) // attributes, and a copy of the public key
    if (const auto more = info->next(); !more || (more->tag & 0xc0) != 0x80)
      return damaged;
  return scalar_of(*key, true);
}

// The kind of a key that did not fit: its algorithm is in the first bytes.
key_refusal kind_of_long(bytes start) {
  const auto found = std::ranges::search(start.first(64), oid::rsa_encryption);
  return found.empty() ? key_refusal::other_kind : key_refusal::rsa;
}

// What a block is that begins with `line` and is no key that is read here.
std::optional<key_refusal> refusal_of(std::string_view line, const detail::line_reader& after) {
  if (detail::kind_of(line, after) == pem_refusal::locked_key)
    return key_refusal::locked;
  if (line.starts_with("-----BEGIN RSA "))
    return key_refusal::rsa;
  if (line.contains("PRIVATE KEY") && line != "-----BEGIN PRIVATE KEY-----" &&
      line != "-----BEGIN EC PRIVATE KEY-----") {
    // The first dashes behind the label end the line, or the whole key stands in it.
    const std::size_t dashes = line.find("-----", detail::begin_mark.size());
    return line.ends_with("PRIVATE KEY-----") && dashes == line.size() - 5 ? key_refusal::other_kind
                                                                           : key_refusal::damaged;
  }
  return std::nullopt;
}

} // namespace

std::expected<void, key_error> read_p256_key(std::string_view text,
                                             std::span<std::byte, 32> out) noexcept {
  const auto refuse = [](key_refusal why, std::size_t line) {
    return std::unexpected(key_error{why, line});
  };
  if (const auto form = detail::other_form(text))
    return refuse(*form == pem_refusal::utf16 ? key_refusal::utf16 : key_refusal::binary, 1);
  if (text.starts_with("0w")) // a SEQUENCE of 119 bytes, as SEC 1's of P-256 in DER is
    return refuse(key_refusal::binary, 1);
  detail::line_reader lines(detail::without_mark(text));

  key_error instead{key_refusal::no_key};
  std::optional<std::string_view> begins;
  while ((begins = lines.next()) &&
         !(begins->starts_with("-----") && begins->contains("PRIVATE KEY"))) {
    if (!begins->starts_with(detail::begin_mark) || instead.why != key_refusal::no_key)
      continue;
    if (begins->contains("CERTIFICATE REQUEST"))
      instead = {key_refusal::request, lines.number()};
    else if (begins->contains("CERTIFICATE"))
      instead = {key_refusal::certificate, lines.number()};
    else if (begins->contains("PUBLIC KEY"))
      instead = {key_refusal::public_key, lines.number()};
  }
  if (!begins)
    return std::unexpected(instead);
  const std::size_t first = lines.number();
  if (!begins->starts_with(detail::begin_mark))
    return refuse(begins->starts_with(end_mark) ? key_refusal::cut_off : key_refusal::damaged,
                  first);
  if (const auto why = refusal_of(*begins, lines))
    return refuse(*why, first);

  const bool sec1 = begins->contains(" EC ");
  key_bytes whole;
  detail::base64_reader body;
  std::optional<std::string_view> line;
  while ((line = lines.next()) && !line->starts_with("-----"))
    if (body.line(*line, [&](std::byte b) {
          whole.put(b);
          return true;
        }) != detail::base64_reader::taken::all)
      return refuse(key_refusal::damaged, lines.number());
  if (!line || line->starts_with(detail::begin_mark))
    return refuse(key_refusal::cut_off, first);
  if (!line->starts_with(end_mark) ||
      line->substr(end_mark.size()) != begins->substr(detail::begin_mark.size()))
    return refuse(key_refusal::damaged, lines.number());
  if (!body.complete())
    return refuse(key_refusal::damaged, first);
  if (!whole.whole())
    return refuse(kind_of_long(whole.view()), first);
  const auto scalar = sec1 ? scalar_of(whole.view(), false) : scalar_in_pkcs8(whole.view());
  if (!scalar)
    return refuse(scalar.error(), first);
  std::ranges::copy(*scalar, out.begin());
  return {};
}

std::string_view describe(const key_error& e) noexcept {
  switch (e.why) {
  case key_refusal::no_key:
    return "there is no private key here: one begins with a line -----BEGIN PRIVATE KEY-----";
  case key_refusal::binary:
    return "this is not text: a private key in its binary form (DER) looks like this";
  case key_refusal::utf16:
    return "this text is stored as UTF-16: save it again as UTF-8";
  case key_refusal::certificate:
    return "this is a certificate, and the private key that belongs to it was wanted";
  case key_refusal::request:
    return "this is the request for a certificate, and the private key that it was made with was "
           "wanted";
  case key_refusal::public_key:
    return "this is the public key, and the private one was wanted";
  case key_refusal::locked:
    return "this key is locked with a password: the server needs one that is not";
  case key_refusal::rsa:
    return "this is an RSA key, and the server signs with one on the curve P-256: ask for the "
           "certificate again with such a key, which certbot makes with --key-type ecdsa";
  case key_refusal::other_kind:
    return "this key is of another kind than the server signs with, which is one on the curve "
           "P-256 (prime256v1)";
  case key_refusal::cut_off:
    return "a part of this key is missing: copy it from the line with BEGIN to the one with END";
  case key_refusal::damaged:
    return "this key is damaged, or its lines have become one: copy the file again as it is";
  }
  return "unknown";
}

} // namespace vtr::x509
