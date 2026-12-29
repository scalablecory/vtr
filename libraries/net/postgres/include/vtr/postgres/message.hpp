// The messages of PostgreSQL's protocol 3.0 as bytes, and back (its documentation, "Message
// Formats"). For a program between a client and a server, or a tool that looks at what they say:
// it knows what one message is, and not which one may come when, which session.hpp does.
//
//   const auto head = postgres::read_head(bytes);
//   if (head && head->size == 0) hang_up();       // a length that cannot be
//   if (head && head->size <= bytes.size())
//     take(head->kind, bytes.subspan(5, head->size - 5));
//
// Every reader checks each length that it follows, so any bytes may be given to it. What it
// returns looks into them.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/core/endian.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::postgres {

// The first five bytes of a message: what it is, and how long.
struct message_head {
  static constexpr std::size_t bytes = 5;
  char kind;
  std::uint32_t size; // of the whole message, with these five; 0 when the length is a lie
};

// The head of the message at the start of `bytes`; nothing while there are fewer than five. A
// length below its own four bytes, or over 2 GiB, which the protocol cannot say, gives a size
// of 0.
constexpr std::optional<message_head> read_head(std::span<const std::byte> bytes) noexcept {
  if (bytes.size() < message_head::bytes)
    return std::nullopt;
  const std::uint32_t length = load_be32(bytes.data() + 1);
  const bool possible = length >= 4 && length < 0x7fff'ffff;
  return message_head{static_cast<char>(bytes[0]), possible ? length + 1 : 0};
}

// Takes a message's body apart from its front. A read past the end gives zeros and an empty
// text, and `whole()` is then false for good: ask once, behind the last read.
class body_reader {
public:
  constexpr explicit body_reader(std::span<const std::byte> body) noexcept : left_(body) {}

  constexpr std::uint8_t byte() noexcept {
    const auto at = take(1);
    return at.empty() ? std::uint8_t{0} : std::to_integer<std::uint8_t>(at[0]);
  }
  constexpr std::uint16_t two() noexcept {
    const auto at = take(2);
    return at.empty() ? std::uint16_t{0} : load_be16(at.data());
  }
  constexpr std::uint32_t four() noexcept {
    const auto at = take(4);
    return at.empty() ? std::uint32_t{0} : load_be32(at.data());
  }
  // A text that ends with a 0, without that.
  std::string_view text() noexcept {
    if (left_.empty()) {
      whole_ = false;
      return {};
    }
    const auto* const end =
        static_cast<const std::byte*>(std::memchr(left_.data(), 0, left_.size()));
    if (end == nullptr) {
      whole_ = false;
      left_ = {};
      return {};
    }
    const auto found = take(static_cast<std::size_t>(end - left_.data()));
    left_ = left_.subspan(1);
    return {reinterpret_cast<const char*>(found.data()), found.size()};
  }
  constexpr std::span<const std::byte> take(std::size_t count) noexcept {
    if (count > left_.size()) {
      whole_ = false;
      left_ = {};
      return {};
    }
    const auto front = left_.first(count);
    left_ = left_.subspan(count);
    return front;
  }

  [[nodiscard]] constexpr std::span<const std::byte> left() const noexcept { return left_; }
  // Whether everything that was read was there.
  [[nodiscard]] constexpr bool whole() const noexcept { return whole_; }
  // The same, and that nothing is left over.
  [[nodiscard]] constexpr bool ended() const noexcept { return whole_ && left_.empty(); }

private:
  std::span<const std::byte> left_;
  bool whole_ = true;
};

// What the server says of an error or a notice, as it says it: empty where it says nothing.
struct server_words {
  std::string_view severity; // "ERROR", "FATAL", "PANIC"; in the server's language before 9.6
  std::string_view code;     // SQLSTATE
  std::string_view message;
  std::string_view detail; // may hold values of the statement
  std::string_view hint;
  std::string_view position; // the character of the statement, from 1
  std::string_view table;
  std::string_view column;
  std::string_view constraint;
};
// The body of an ErrorResponse ('E') or a NoticeResponse ('N'); nothing when it is broken or has
// no code.
std::optional<server_words> read_words(std::span<const std::byte> body) noexcept;

// The body of a ParameterStatus ('S'), which says that a setting has another value now: whether
// the server still reads a statement's text as this library does. It does not when it takes
// another encoding, or a backslash in a plain '...' for more than itself: then a quote ends
// somewhere else, and what was a value's text is a part of the statement. False for a broken one.
bool leaves_texts_alone(std::span<const std::byte> body) noexcept;

// One column of an answer, as the server describes it.
struct column {
  std::string_view name;
  std::uint32_t type;   // the type's number (OID)
  std::uint16_t format; // 0 text, 1 binary
};
// The body of a RowDescription ('T'), column by column.
class columns_reader {
public:
  explicit columns_reader(std::span<const std::byte> body) noexcept
      : reader_(body), left_(reader_.two()) {}

  [[nodiscard]] std::size_t left() const noexcept { return left_; }
  // The next one; nothing behind the last, or when the body is broken.
  std::optional<column> next() noexcept;
  // Behind the last: whether the body was whole and nothing is left over.
  [[nodiscard]] bool ended() const noexcept { return left_ == 0 && reader_.ended(); }

private:
  body_reader reader_;
  std::size_t left_;
};

// The body of a DataRow ('D'), value by value.
class values_reader {
public:
  constexpr explicit values_reader(std::span<const std::byte> body) noexcept
      : reader_(body), left_(reader_.two()) {}

  [[nodiscard]] constexpr std::size_t left() const noexcept { return left_; }
  // The next one: its bytes, whose data() is null for NULL and for nothing else. Behind the last
  // one, or when the body is broken, NULL too.
  constexpr std::span<const std::byte> next() noexcept {
    if (left_ == 0)
      return {};
    --left_;
    const std::uint32_t size = reader_.four();
    if (size == null_size)
      return {};
    return reader_.take(size);
  }
  [[nodiscard]] constexpr bool ended() const noexcept { return left_ == 0 && reader_.ended(); }

private:
  static constexpr std::uint32_t null_size = 0xffff'ffff;
  body_reader reader_;
  std::size_t left_;
};

// How many rows a CommandComplete ('C') says that it touched: 0 for a command that has none.
std::uint64_t rows_of(std::string_view tag) noexcept;

// Writes messages into memory of the caller's, which has room for all of them (asserted: who
// writes knows the size before).
class message_writer {
public:
  explicit message_writer(std::span<std::byte> room) noexcept : room_(room) {}

  // A message's head, and its length once all of it is written.
  void begin(char kind) noexcept {
    byte(static_cast<std::uint8_t>(kind));
    start_ = at_;
    four(0);
  }
  // The same for the first message of a connection, which has no kind.
  void begin() noexcept {
    start_ = at_;
    four(0);
  }
  void end() noexcept {
    store_be32(room_.data() + start_, static_cast<std::uint32_t>(at_ - start_));
  }

  void byte(std::uint8_t value) noexcept { *next(1) = std::byte{value}; }
  void two(std::uint16_t value) noexcept { store_be16(next(2), value); }
  void four(std::uint32_t value) noexcept { store_be32(next(4), value); }
  void eight(std::uint64_t value) noexcept { store_be64(next(8), value); }
  void bytes(std::span<const std::byte> from) noexcept {
    if (!from.empty())
      std::memcpy(next(from.size()), from.data(), from.size());
  }
  void bytes(std::string_view from) noexcept {
    bytes(std::as_bytes(std::span<const char>(from.data(), from.size())));
  }
  // With the 0 behind it. The text has none inside, which would end it there.
  void text(std::string_view from) noexcept {
    bytes(from);
    byte(0);
  }

  [[nodiscard]] std::size_t size() const noexcept { return at_; }
  [[nodiscard]] std::span<const std::byte> written() const noexcept { return room_.first(at_); }

private:
  std::byte* next(std::size_t count) noexcept {
    VTR_ASSERT(count <= room_.size() - at_);
    std::byte* const place = room_.data() + at_;
    at_ += count;
    return place;
  }

  std::span<std::byte> room_;
  std::size_t at_ = 0;
  std::size_t start_ = 0; // of the length of the message being written
};

} // namespace vtr::postgres
