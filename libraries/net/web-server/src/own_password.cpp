// The password that a server makes for itself.
#include <vtr/web/detail/own_password.hpp>

#include <algorithm>
#include <cstdint>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/web/detail/wiped.hpp>

namespace vtr::web::detail {

namespace {

// The characters of what was typed, into `out`. False when it is not as long as a password, or
// has a character that none has.
bool read_typed(std::string_view typed, kept_password& out) noexcept {
  std::size_t count = 0;
  for (char c : typed) {
    if (c == '-' || c == ' ')
      continue;
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
    if (c == 'o')
      c = '0';
    else if (c == 'i' || c == 'l')
      c = '1';
    if (count == out.characters.size() || !own_password::characters.contains(c))
      return false;
    out.characters[count++] = c;
  }
  return count == out.characters.size();
}

} // namespace

own_password::~own_password() { crypto::wipe_object(value_); }

void own_password::make(random::entropy_ref chance) {
  static_assert(characters.size() == 32);
  wiped<std::array<std::byte, 12>> bits;
  if (!chance.fill(bits.value))
    raise<io_failure>(password_error::no_random_numbers);
  std::ranges::transform(bits.value, value_.characters.begin(),
                         [](std::byte b) { return characters[std::to_integer<unsigned>(b) & 31]; });
}

void own_password::take(const kept_password& kept) {
  if (!std::ranges::all_of(kept.characters, [](char c) { return characters.contains(c); }))
    raise<malformed_data>(password_error::not_a_password);
  value_ = kept;
}

void own_password::take_file(std::span<const std::byte> file) {
  std::string_view text(reinterpret_cast<const char*>(file.data()), file.size());
  while (text.ends_with('\n') || text.ends_with('\r'))
    text.remove_suffix(1);
  wiped<kept_password> found;
  if (file.size() > most_file || !read_typed(text, found.value))
    raise<malformed_data>(password_error::not_a_password);
  value_ = found.value;
}

std::span<const std::byte>
own_password::to_file(std::span<std::byte, most_file> room) const noexcept {
  wiped<as_shown> text;
  text.value = shown();
  std::ranges::copy(std::as_bytes(std::span(text.value)), room.begin());
  room[text.value.size()] = std::byte{'\n'};
  return room.first(text.value.size() + 1);
}

bool own_password::is(std::string_view typed) const noexcept {
  wiped<kept_password> given;
  return read_typed(typed, given.value) &&
         crypto::equal(std::as_bytes(std::span(given.value.characters)),
                       std::as_bytes(std::span(value_.characters)));
}

own_password::as_shown own_password::shown() const noexcept {
  as_shown out;
  std::size_t at = 0;
  for (std::size_t i = 0; i < value_.characters.size(); ++i) {
    if (i != 0 && i % 4 == 0)
      out[at++] = '-';
    out[at++] = value_.characters[i];
  }
  return out;
}

} // namespace vtr::web::detail
