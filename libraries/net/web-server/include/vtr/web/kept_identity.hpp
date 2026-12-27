// What makes a web server the same one after a restart: its private key and the certificate that
// it made with it (vtr/web/https.hpp). As one value of fixed size, for a place in flash or on a
// disk that keeps such (vtr/kept/value.hpp), and as the bytes of a file.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace vtr::web {

// Whoever reads one is the server. It is copied as its bytes, and nobody wipes the copies but
// the server its own.
struct kept_identity {
  // As much as fits in one erase unit of 4 KiB beside what kept::value writes there; with it
  // the names of web::called may have about a thousand characters, and with web::found_as, whose
  // name is there nine times, about half as many.
  static constexpr std::size_t most_certificate = 1536;

  std::uint32_t certificate_size = 0;
  std::array<std::byte, 32> key{};   // P-256, big-endian
  std::array<std::byte, 32> names{}; // the SHA-256 of the names that the certificate is for
  std::array<std::byte, most_certificate> certificate{}; // DER, then zeros
};

namespace detail {

// The file: this mark, the size of the certificate (4 bytes, little-endian), the key, the names,
// the certificate without the zeros, and the SHA-256 of all that is before it.
inline constexpr std::string_view identity_mark = "vtr https key 1\n";
inline constexpr std::size_t least_identity_file = identity_mark.size() + 4 + 32 + 32 + 32;
inline constexpr std::size_t most_identity_file =
    least_identity_file + kept_identity::most_certificate;

enum class file_state : std::uint8_t {
  good,
  foreign, // not a file of this kind, or one of another version
  damaged  // begins as one, and its bytes are not what was written
};
struct read_identity {
  file_state state;
  kept_identity value{}; // when it is good; the caller wipes it
};
// Whether the bytes are what was written. What they say is not looked at.
read_identity identity_of_file(std::span<const std::byte> file) noexcept;
// The bytes of the file for `value`, at the start of `out`.
std::span<const std::byte> file_of_identity(const kept_identity& value,
                                            std::span<std::byte, most_identity_file> out) noexcept;

} // namespace detail
} // namespace vtr::web
