// Lines of text out of bytes that arrive in pieces, from somebody who may not be a friend.
//
// The answers do not depend on where the bytes were cut: one letter to a piece, empty pieces
// and all of it at once give the same lines, and refuse the same ones. A line ends with a line
// feed; one carriage return before it belongs to the end. The longest line is as long as the
// room that the reader is given, counted without the line feed and with the carriage return.
//
// A line that lies whole in a piece is a view of that piece and is not copied. Only one that
// is cut is put together in the room. So the reader holds its room and never a piece, however
// slowly the bytes come. It allocates nothing.
//
//   auto rest = packet.bytes();
//   while (const auto line = lines.next(rest))
//     answer(*line);
//   if (lines.too_long())
//     hang_up();
#pragma once

#include <cstddef>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/buffer/lease.hpp>

namespace vtr {

// The lines of one sender. Moves; the lease it was given goes with it.
class line_reader {
public:
  // Reads lines of up to `room.capacity()` bytes; what the room holds is dropped. With an
  // empty lease (a pool that had none left) no line that has a byte fits.
  explicit line_reader(lease room) noexcept : room_(std::move(room)) { room_.clear(); }

  // Whether it was given room.
  explicit operator bool() const noexcept { return static_cast<bool>(room_); }

  // The next line, without its end, and `rest` is what follows it. Nothing when `rest` holds
  // no further line end: it has then been taken in whole, and its memory may go. Nothing also
  // when the line is longer than the room, from then on, and `rest` stays as it was: ask
  // too_long().
  //
  // The view is valid until the next call, and as long as both the memory that `rest` points
  // to and the reader.
  [[nodiscard]] std::optional<std::string_view> next(std::span<const std::byte>& rest) noexcept {
    if (too_long_)
      return std::nullopt;
    if (given_) {
      room_.clear();
      given_ = false;
    }
    const auto* const end =
        rest.empty() ? nullptr
                     : static_cast<const std::byte*>(std::memchr(rest.data(), '\n', rest.size()));
    const std::size_t length =
        end != nullptr ? static_cast<std::size_t>(end - rest.data()) : rest.size();
    if (length > room_.tailroom()) {
      too_long_ = true;
      return std::nullopt;
    }
    const auto piece = rest.first(length);
    rest = rest.subspan(end != nullptr ? length + 1 : length);
    if (end != nullptr && room_.size() == 0)
      return line(piece);
    room_.append(piece);
    if (end == nullptr)
      return std::nullopt;
    given_ = true;
    return line(room_.bytes());
  }
  // The same over bytes that can be written, as a lease's are; they are not.
  [[nodiscard]] std::optional<std::string_view> next(std::span<std::byte>& rest) noexcept {
    std::span<const std::byte> left = rest;
    const auto found = next(left);
    rest = rest.last(left.size());
    return found;
  }

  // Whether the line that next() returned last ended with a line feed alone. For a protocol in
  // which that is no line end: taken for one here and passed on as text there, it lets a
  // sender hide a line from one of the two.
  [[nodiscard]] bool bare_line_feed() const noexcept { return bare_; }

  // Whether a line was longer than the room. Nothing more is read then: who sent it has
  // broken the limit, and where the next line would start is not known.
  [[nodiscard]] bool too_long() const noexcept { return too_long_; }

  // What came after the last line end. At the end of the input it is a line that was cut off,
  // or a last one that nobody ended, with its carriage return if it has one. Nothing after a
  // line that was too long. Valid until the next call of next().
  [[nodiscard]] std::string_view unfinished() const noexcept {
    return given_ || too_long_ ? std::string_view() : text(room_.bytes());
  }

private:
  static std::string_view text(std::span<const std::byte> bytes) noexcept {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
  }
  std::string_view line(std::span<const std::byte> bytes) noexcept {
    std::string_view found = text(bytes);
    bare_ = !found.ends_with('\r');
    if (!bare_)
      found.remove_suffix(1);
    return found;
  }

  lease room_;            // the line so far, when it was cut
  bool given_ = false;    // room_ holds a line that next() has returned: drop it first
  bool too_long_ = false; // for good
  bool bare_ = false;     // how the last line that next() returned ended
};

} // namespace vtr
