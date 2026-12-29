#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/core/panic.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/postgres/sign_in.hpp>

namespace vtr::postgres {
namespace {

using hmac = crypto::hmac<crypto::sha256>;

constexpr std::string_view base64_digits =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// Base64 with padding (RFC 4648 4). What it writes here is public.
std::size_t write_base64(std::span<const std::byte> from, char* out) noexcept {
  char* at = out;
  for (std::size_t i = 0; i < from.size(); i += 3) {
    const std::size_t here = std::min<std::size_t>(from.size() - i, 3);
    std::uint32_t three = std::to_integer<std::uint32_t>(from[i]) << 16;
    if (here > 1)
      three |= std::to_integer<std::uint32_t>(from[i + 1]) << 8;
    if (here > 2)
      three |= std::to_integer<std::uint32_t>(from[i + 2]);
    *at++ = base64_digits[three >> 18];
    *at++ = base64_digits[three >> 12 & 63];
    *at++ = here > 1 ? base64_digits[three >> 6 & 63] : '=';
    *at++ = here > 2 ? base64_digits[three & 63] : '=';
  }
  return static_cast<std::size_t>(at - out);
}

// How many bytes the text gives; nothing when it is no base64, or gives more than fit. What is
// over in its last character is zeros.
std::optional<std::size_t> read_base64(std::string_view text, std::span<std::byte> out) noexcept {
  if (text.size() % 4 != 0)
    return std::nullopt;
  for (int i = 0; i < 2 && text.ends_with('='); ++i)
    text.remove_suffix(1);
  const std::size_t size = text.size() * 6 / 8;
  if (size > out.size() || text.size() % 4 == 1)
    return std::nullopt;
  std::uint32_t bits = 0;
  unsigned have = 0;
  std::size_t at = 0;
  for (const char c : text) {
    const std::size_t digit = base64_digits.find(c);
    if (digit == base64_digits.npos)
      return std::nullopt;
    bits = bits << 6 | static_cast<std::uint32_t>(digit);
    have += 6;
    if (have >= 8) {
      have -= 8;
      out[at++] = static_cast<std::byte>(bits >> have);
      bits &= (1u << have) - 1;
    }
  }
  if (bits != 0)
    return std::nullopt;
  return size;
}

// Takes `name=value` from the front of a list with commas. The value is empty when another one
// stands there.
std::string_view take_attribute(std::string_view& list, char name) noexcept {
  if (list.size() < 2 || list[0] != name || list[1] != '=')
    return {};
  const std::size_t end = std::min(list.find(','), list.size());
  const std::string_view value = list.substr(2, end - 2);
  list.remove_prefix(std::min(end + 1, list.size()));
  return value;
}

// posit-number, up to the most that there may be; 0 when it is none.
std::uint32_t read_rounds(std::string_view text) noexcept {
  if (text.empty() || text[0] == '0')
    return 0;
  std::uint32_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9')
      return 0;
    value = value * 10 + static_cast<std::uint32_t>(c - '0');
    if (value > sign_in::most_rounds)
      return 0;
  }
  return value;
}

} // namespace

sign_in::sign_in(std::string_view user, std::string_view password, scram_keys& kept,
                 const nonce& random) noexcept
    : kept_(&kept), password_(password) {
  VTR_ASSERT(user.size() <= most_user);
  add("n,,n=");
  for (const char c : user)
    add(c == ',' ? std::string_view("=2C") : c == '=' ? "=3D" : std::string_view(&c, 1));
  add(",r=");
  static_assert(nonce_text == std::tuple_size_v<nonce> / 3 * 4);
  size_ += write_base64(random, text_.data() + size_);
  first_size_ = size_;
}

sign_in::~sign_in() {
  crypto::wipe(client_);
  crypto::wipe(server_);
  crypto::wipe(expected_);
}

void sign_in::add(std::string_view text) noexcept {
  VTR_ASSERT(text.size() <= text_.size() - size_);
  std::copy(text.begin(), text.end(), text_.begin() + static_cast<std::ptrdiff_t>(size_));
  size_ += text.size();
}

bool sign_in::take_challenge(std::string_view challenge) noexcept {
  VTR_ASSERT(rounds_ == 0); // once
  if (challenge.size() > most_challenge)
    return false;
  add(",");
  const std::size_t at = size_;
  add(challenge);
  // A mandatory extension, `m=`, in front of the nonce is one that this client does not know,
  // so the sign-in ends (RFC 5802 5.1). Others stand behind the rounds and are passed over.
  std::string_view left(text_.data() + at, challenge.size());
  const std::string_view theirs = take_attribute(left, 'r');
  const std::string_view salt = take_attribute(left, 's');
  const std::uint32_t rounds = read_rounds(take_attribute(left, 'i'));
  const std::string_view ours = first().substr(first_size_ - nonce_text);
  if (!theirs.starts_with(ours) ||
      !std::ranges::all_of(theirs, [](char c) { return c > ' ' && c < 0x7f; }))
    return false;
  const auto salt_size = read_base64(salt, salt_);
  if (!salt_size || *salt_size == 0 || rounds == 0)
    return false;
  nonce_at_ = static_cast<std::size_t>(theirs.data() - text_.data());
  nonce_size_ = theirs.size();
  salt_size_ = *salt_size;
  rounds_ = rounds;
  const auto had = std::span(kept_->salt_).first(kept_->salt_size_);
  derived_ =
      kept_->rounds_ == rounds && std::ranges::equal(had, std::span(salt_).first(salt_size_));
  // As they are now: a start beside this one may keep others before our proof is made.
  if (derived_) {
    client_ = kept_->client_;
    server_ = kept_->server_;
  } else {
    work_.emplace(password_, std::span<const std::byte>(salt_).first(salt_size_), rounds);
  }
  return true;
}

bool sign_in::derive(std::uint32_t rounds) noexcept {
  VTR_ASSERT(rounds_ != 0);
  if (derived_)
    return true;
  if (!work_->step(rounds))
    return false;
  const auto of = [&](std::string_view name) {
    hmac keyed(work_->result());
    keyed.update(std::as_bytes(std::span<const char>(name.data(), name.size())));
    return keyed.finish();
  };
  crypto::assign_secret(client_, of("Client Key"));
  crypto::assign_secret(server_, of("Server Key"));
  kept_->client_ = client_;
  kept_->server_ = server_;
  kept_->salt_ = salt_;
  kept_->salt_size_ = salt_size_;
  kept_->rounds_ = rounds_;
  work_.reset();
  derived_ = true;
  return true;
}

std::string_view sign_in::proof() noexcept {
  VTR_ASSERT(derived_);
  add(",");
  const std::size_t last_at = size_;
  add("c=biws,r="); // "n,,"
  // Not add(): it would read what it writes behind.
  std::memcpy(text_.data() + size_, text_.data() + nonce_at_, nonce_size_);
  size_ += nonce_size_;
  const std::string_view signed_part(text_.data() + header_size, size_ - header_size);
  const auto message = std::as_bytes(std::span<const char>(signed_part.data(), signed_part.size()));

  auto stored = crypto::sha256::hash(client_);
  hmac signature(stored);
  signature.update(message);
  auto shown = signature.finish();
  for (std::size_t i = 0; i < shown.size(); ++i)
    shown[i] ^= client_[i];
  hmac theirs(server_);
  theirs.update(message);
  crypto::assign_secret(expected_, theirs.finish());

  char* at = std::copy(text_.data() + last_at, text_.data() + size_, last_.data());
  at = std::ranges::copy(std::string_view(",p="), at).out;
  at += write_base64(shown, at);
  crypto::wipe(stored);
  return {last_.data(), static_cast<std::size_t>(at - last_.data())};
}

bool sign_in::is_the_server(std::string_view last) const noexcept {
  VTR_ASSERT(derived_);
  std::array<std::byte, 32> said{};
  const auto size = read_base64(take_attribute(last, 'v'), said);
  return size == said.size() && crypto::equal(said, expected_);
}

} // namespace vtr::postgres
