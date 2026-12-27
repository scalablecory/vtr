// The password that a server of vtr/web/password.hpp makes: its characters, its file, and whether
// what somebody typed is it. It depends on no network and on no place.
#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <string_view>
#include <vtr/random/entropy.hpp>
#include <vtr/web/kept_password.hpp>
#include <vtr/web/password_error.hpp>

namespace vtr::web::detail {

// It is wiped when it goes.
class own_password {
public:
  // Digits and small letters without i, l, o and u: five random bits for each character.
  static constexpr std::string_view characters = "0123456789abcdefghjkmnpqrstvwxyz";
  // For a file: "k7qm-x3fd-9tzp" and the end of the line, and room for more hyphens or spaces.
  static constexpr std::size_t most_file = 64;
  static constexpr std::string_view what = "the server's password";
  using as_shown = std::array<char, 14>; // "k7qm-x3fd-9tzp"

  own_password() = default;
  own_password(const own_password&) = delete;
  own_password& operator=(const own_password&) = delete;
  ~own_password();

  // Throws: io_failure (password_error::no_random_numbers).
  void make(random::entropy_ref chance);
  // Takes what was kept. Throws: malformed_data (not_a_password).
  void take(const kept_password& kept);
  // The same from the bytes of a file.
  void take_file(std::span<const std::byte> file);
  // The bytes of its file, at the start of `room`.
  std::span<const std::byte> to_file(std::span<std::byte, most_file> room) const noexcept;

  // Whether `typed` is the password: in capitals or small letters, with hyphens and spaces or
  // without, o for 0, and i or l for 1. The time that it takes says nothing about the password.
  [[nodiscard]] bool is(std::string_view typed) const noexcept;
  [[nodiscard]] const kept_password& to_keep() const noexcept { return value_; }
  // For the line that shows it. Its caller wipes it.
  [[nodiscard]] as_shown shown() const noexcept;

private:
  kept_password value_;
};

} // namespace vtr::web::detail
