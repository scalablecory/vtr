// NMEA 0183 sentence framing: finds `$...*hh<CR><LF>` and `!...*hh<CR><LF>` sentences in a
// byte stream fed in arbitrary chunks, checks their characters, length and checksum, and
// counts what it rejects. No allocation; the sentence buffer is part of the object.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace vtr::nmea {

// The longest sentence NMEA 0183 allows: 82 characters from the start delimiter through
// <CR><LF>. Proprietary sentences (ST's $PSTM...) can be longer; a framer for those takes
// a larger limit.
inline constexpr std::size_t standard_max_length = 82;

// The checksum: the exclusive or of every character between the start delimiter and '*'.
constexpr std::uint8_t checksum(std::string_view body) noexcept {
  std::uint8_t x = 0;
  for (char c : body)
    x = static_cast<std::uint8_t>(x ^ static_cast<std::uint8_t>(c));
  return x;
}

// A hexadecimal digit's value (either case), or -1.
constexpr int hex_value(char c) noexcept {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  return -1;
}

constexpr bool is_start_delimiter(char c) noexcept { return c == '$' || c == '!'; }

// A character allowed between the start delimiter and '*': printable ASCII except the
// delimiters and the reserved characters ('$', '!', '*', '\\', '~'). '^' (the hex escape
// of NMEA 0183 3.0) and ',' are allowed and left as they are.
constexpr bool is_sentence_char(char c) noexcept {
  const auto u = static_cast<unsigned char>(c);
  if (u < 0x20 || u > 0x7e)
    return false;
  return c != '$' && c != '!' && c != '*' && c != '\\' && c != '~';
}

// A framed sentence. The views point into the framer's buffer and stay valid until the
// next call to `feed` or `reset`.
struct sentence {
  char start = '$';      // '$' (parametric) or '!' (encapsulation)
  std::string_view body; // the address and fields: after the start delimiter, before '*'
  bool has_checksum = true;
};

// Why a sentence was rejected.
enum class reject : std::uint8_t {
  checksum_mismatch, // '*hh' does not match the characters
  bad_checksum,      // '*' not followed by exactly two hex digits and the line end
  missing_checksum,  // the line ended without '*hh' and the framer requires one
  too_long,          // longer than the framer's limit
  bad_character,     // a control, non-ASCII or reserved character inside the sentence
  interrupted,       // a start delimiter before the line ended: the new one is kept
};

// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(reject why) noexcept {
  switch (why) {
  case reject::checksum_mismatch:
    return "the checksum is wrong: characters were lost or changed on the line";
  case reject::bad_checksum:
    return "the checksum is not two hexadecimal digits";
  case reject::missing_checksum:
    return "there is no checksum: some devices send none";
  case reject::too_long:
    return "the sentence is too long: check the line's speed";
  case reject::bad_character:
    return "a character that no sentence has: check the line's speed";
  case reject::interrupted:
    return "the next sentence began before this one ended";
  }
  return "unknown error";
}

struct framer_config {
  // Reject sentences without '*hh'. NMEA 0183 makes the checksum mandatory in every
  // sentence since version 2.0; turn this off only for devices known to omit it.
  bool require_checksum = true;
};

// Counters, never reset by the framer. At 115200 baud a 64-bit counter of bytes cannot
// wrap in the life of the device, so they are plain increments.
struct framer_counters {
  std::uint64_t sentences = 0;         // accepted (with or without a checksum)
  std::uint64_t unchecked = 0;         // accepted without '*hh' (require_checksum off)
  std::uint64_t checksum_mismatch = 0; // rejections, one counter per reason
  std::uint64_t bad_checksum = 0;
  std::uint64_t missing_checksum = 0;
  std::uint64_t too_long = 0;
  std::uint64_t bad_character = 0;
  std::uint64_t interrupted = 0;
  std::uint64_t garbage_bytes = 0;    // bytes outside any sentence other than CR and LF
  std::uint64_t bare_terminators = 0; // accepted sentences ended by LF or CR alone

  std::uint64_t rejected() const noexcept {
    return checksum_mismatch + bad_checksum + missing_checksum + too_long + bad_character +
           interrupted;
  }
};

enum class event : std::uint8_t {
  need_more, // every byte given was consumed and no sentence ended
  sentence,  // a sentence ended: `current()` holds it
  rejected,  // a sentence was rejected: `feed_result::why` says why
};

struct feed_result {
  std::size_t consumed = 0; // bytes of the input used; feed the rest again
  event what = event::need_more;
  reject why = reject::checksum_mismatch; // meaningful when what == rejected
};

// Max is the longest sentence accepted, counted from the start delimiter through
// <CR><LF> (so a sentence ended by LF alone may be one character longer than with CR LF;
// the limit is applied to the characters before the terminator, Max - 2).
template <std::size_t Max = standard_max_length>
class basic_framer {
  static_assert(Max >= 8, "a sentence needs room for a delimiter, an address and '*hh'");

public:
  static constexpr std::size_t max_length = Max;

  constexpr basic_framer() noexcept = default;
  constexpr explicit basic_framer(framer_config cfg) noexcept : cfg_(cfg) {}

  // Consumes bytes until a sentence ends or is rejected, or the input is used up. Call
  // again with the unconsumed rest. A line end at the start of the next call finishes a
  // sentence that ended with CR in the previous one.
  constexpr feed_result feed(std::string_view in) noexcept {
    return feed_bytes(in.data(), in.size());
  }
  feed_result feed(std::span<const std::uint8_t> in) noexcept {
    return feed_bytes(reinterpret_cast<const char*>(in.data()), in.size());
  }
  feed_result feed(std::span<const std::byte> in) noexcept {
    return feed_bytes(reinterpret_cast<const char*>(in.data()), in.size());
  }

  // Feeds all of `in`, calling `on_sentence(const sentence&)` for each accepted sentence.
  // Returns the number of sentences accepted.
  template <class F>
  constexpr std::size_t feed_all(std::string_view in, F&& on_sentence) noexcept {
    std::size_t n = 0;
    while (!in.empty()) {
      const feed_result r = feed(in);
      in.remove_prefix(r.consumed);
      if (r.what == event::sentence) {
        ++n;
        on_sentence(current());
      }
    }
    return n;
  }

  // The last accepted sentence; valid until the next feed or reset.
  constexpr sentence current() const noexcept {
    if (len_ == 0)
      return sentence{};
    return sentence{buf_[0], std::string_view(buf_.data() + 1, len_ - 1), has_checksum_};
  }

  constexpr const framer_counters& counters() const noexcept { return counters_; }
  constexpr const framer_config& config() const noexcept { return cfg_; }

  // Drops any partial sentence (after a UART error or a baud rate change). Counters stay.
  constexpr void reset() noexcept {
    state_ = state::idle;
    len_ = 0;
  }

private:
  // Characters before the terminator: the delimiter, the body and '*hh'.
  static constexpr std::size_t capacity = Max - 2;

  enum class state : std::uint8_t {
    idle,        // between sentences
    body,        // after the start delimiter
    check1,      // after '*'
    check2,      // after the first hex digit
    after_check, // after '*hh', expecting the line end
    skip_lf,     // after a CR that ended a line: swallow one LF
    discard,     // after a rejection: drop up to the line end or the next delimiter
  };

  constexpr void begin(char c) noexcept {
    buf_[0] = c;
    len_ = 1;
    sum_ = 0;
    state_ = state::body;
  }

  // Ends a line on byte `c` (CR or LF) after an accepted or rejected sentence.
  constexpr void end_line(char c, bool count_bare) noexcept {
    if (c == '\r') {
      state_ = state::skip_lf;
      count_bare_ = count_bare;
    } else {
      state_ = state::idle;
      if (count_bare)
        ++counters_.bare_terminators;
    }
  }

  constexpr feed_result fail(std::size_t consumed, reject why, char c) noexcept {
    switch (why) {
    case reject::checksum_mismatch:
      ++counters_.checksum_mismatch;
      break;
    case reject::bad_checksum:
      ++counters_.bad_checksum;
      break;
    case reject::missing_checksum:
      ++counters_.missing_checksum;
      break;
    case reject::too_long:
      ++counters_.too_long;
      break;
    case reject::bad_character:
      ++counters_.bad_character;
      break;
    case reject::interrupted:
      ++counters_.interrupted;
      break;
    }
    // The byte that caused the rejection: a delimiter starts the next sentence, a line
    // end ends this one, anything else is dropped with the rest of the line.
    if (is_start_delimiter(c))
      begin(c);
    else if (c == '\r' || c == '\n')
      end_line(c, false);
    else
      state_ = state::discard;
    return {consumed, event::rejected, why};
  }

  constexpr feed_result accept(std::size_t consumed, char c, bool has_checksum) noexcept {
    has_checksum_ = has_checksum;
    ++counters_.sentences;
    if (!has_checksum)
      ++counters_.unchecked;
    end_line(c, true);
    return {consumed, event::sentence, reject::checksum_mismatch};
  }

  constexpr feed_result feed_bytes(const char* p, std::size_t n) noexcept {
    std::size_t i = 0;
    while (i < n) {
      const char c = p[i++];
      switch (state_) {
      case state::skip_lf:
        state_ = state::idle;
        if (c == '\n')
          break;
        if (count_bare_)
          ++counters_.bare_terminators;
        [[fallthrough]];
      case state::idle:
        if (is_start_delimiter(c))
          begin(c);
        else if (c != '\r' && c != '\n')
          ++counters_.garbage_bytes;
        break;
      case state::discard:
        if (is_start_delimiter(c))
          begin(c);
        else if (c == '\n')
          state_ = state::idle;
        break;
      case state::body:
        if (c == '*') {
          if (len_ + 3 > capacity)
            return fail(i, reject::too_long, c);
          state_ = state::check1;
        } else if (c == '\r' || c == '\n') {
          if (cfg_.require_checksum)
            return fail(i, reject::missing_checksum, c);
          return accept(i, c, false);
        } else if (is_start_delimiter(c)) {
          return fail(i, reject::interrupted, c);
        } else if (!is_sentence_char(c)) {
          return fail(i, reject::bad_character, c);
        } else if (len_ == capacity) {
          return fail(i, reject::too_long, c);
        } else {
          buf_[len_++] = c;
          sum_ = static_cast<std::uint8_t>(sum_ ^ static_cast<std::uint8_t>(c));
        }
        break;
      case state::check1:
        if (hex_value(c) < 0)
          return fail(i, is_start_delimiter(c) ? reject::interrupted : reject::bad_checksum, c);
        given_ = static_cast<std::uint8_t>(hex_value(c) << 4);
        state_ = state::check2;
        break;
      case state::check2:
        if (hex_value(c) < 0)
          return fail(i, is_start_delimiter(c) ? reject::interrupted : reject::bad_checksum, c);
        given_ = static_cast<std::uint8_t>(given_ | hex_value(c));
        state_ = state::after_check;
        break;
      case state::after_check:
        if (c == '\r' || c == '\n') {
          if (given_ != sum_)
            return fail(i, reject::checksum_mismatch, c);
          return accept(i, c, true);
        }
        return fail(i, is_start_delimiter(c) ? reject::interrupted : reject::bad_checksum, c);
      }
    }
    return {i, event::need_more, reject::checksum_mismatch};
  }

  std::array<char, capacity> buf_{};
  std::size_t len_ = 0;
  framer_config cfg_{};
  framer_counters counters_{};
  state state_ = state::idle;
  std::uint8_t sum_ = 0;
  std::uint8_t given_ = 0;
  bool has_checksum_ = true;
  bool count_bare_ = false;
};

using framer = basic_framer<>;

} // namespace vtr::nmea
