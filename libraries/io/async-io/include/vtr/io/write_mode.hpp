// What a write says to the stream that takes it: `io::more`, `io::write` or `io::flush`, and
// `io::end` beside it when these are the last bytes.
//
//   co_await peer.write(std::move(head), stop, io::more);
//   co_await peer.write(std::move(last), stop, io::flush | io::end);
//
// What each asks of a stream is in concepts.hpp, above `byte_stream`. Two levels together
// (`io::more | io::flush`) do not compile. Whoever writes a stream takes a write_mode.
#pragma once

#include <cstdint>

namespace vtr::io {

// The type of `io::more`, `io::write` and `io::flush`.
enum class write_level : std::uint8_t { write = 0, flush = 1, more = 4 };

// The type of `io::end` alone.
struct end_mark {};

// A level, and whether the output ends after these bytes. One byte.
class write_mode {
public:
  // NOLINTNEXTLINE(google-explicit-constructor): callers pass io::flush
  constexpr write_mode(write_level level) noexcept : bits_(static_cast<std::uint8_t>(level)) {}
  constexpr write_mode(write_level level, end_mark) noexcept
      : bits_(static_cast<std::uint8_t>(static_cast<unsigned>(level) | ends_bit)) {}

  [[nodiscard]] constexpr write_level level() const noexcept {
    return static_cast<write_level>(bits_ & ~ends_bit);
  }
  [[nodiscard]] constexpr bool ends() const noexcept { return (bits_ & ends_bit) != 0; }

  friend constexpr bool operator==(write_mode, write_mode) noexcept = default;

private:
  static constexpr unsigned ends_bit = 2;
  std::uint8_t bits_;
};
static_assert(sizeof(write_mode) == 1);

constexpr write_mode operator|(write_level level, end_mark last) noexcept { return {level, last}; }
constexpr write_mode operator|(end_mark last, write_level level) noexcept { return {level, last}; }

inline constexpr write_level more = write_level::more;
inline constexpr write_level write = write_level::write;
inline constexpr write_level flush = write_level::flush;
inline constexpr end_mark end{};

} // namespace vtr::io
