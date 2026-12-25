// The writer's template bodies (writer.hpp).
#pragma once

#include <bit>
#include <type_traits>
#include <vtr/core/panic.hpp>
#include <vtr/json/detail/utf8.hpp>
#include <vtr/json/number.hpp>
#include <vtr/json/writer.hpp>

namespace vtr::json {

namespace detail {
// The escape of `byte` (`"`, `\` or a control, U+0000 to U+001F) into `out`; returns its
// length: the short form where JSON has one, else `\u00XX` (RFC 8259 7).
constexpr std::size_t escape_of(unsigned char byte, char (&out)[6]) noexcept {
  constexpr char hex[] = "0123456789abcdef";
  out[0] = '\\';
  switch (byte) {
  case '"':
  case '\\':
    out[1] = static_cast<char>(byte);
    return 2;
  case '\b':
    out[1] = 'b';
    return 2;
  case '\f':
    out[1] = 'f';
    return 2;
  case '\n':
    out[1] = 'n';
    return 2;
  case '\r':
    out[1] = 'r';
    return 2;
  case '\t':
    out[1] = 't';
    return 2;
  default:
    out[1] = 'u';
    out[2] = '0';
    out[3] = '0';
    out[4] = hex[byte >> 4];
    out[5] = hex[byte & 0xf];
    return 6;
  }
}
} // namespace detail

template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::fail(error e) noexcept {
  if (failed_)
    return;
  failed_ = true;
  failure_ = e;
}

template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::put(std::string_view bytes) noexcept {
  if (failed_)
    return;
  if (!sink_.write(bytes))
    fail(error::overflow);
}

// Checks that a value may come here and writes the comma before it.
template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::before_value() noexcept {
  if (depth_ == 0) {
    VTR_ASSERT(!done_); // one top-level value only
    return;
  }
  if (top_is_object()) {
    VTR_ASSERT(after_key_); // a member's value needs its name first
    after_key_ = false;
    return;
  }
  if (need_comma_)
    put(",");
  if constexpr (Options.indent > 0)
    new_line();
}

template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::new_line() noexcept
  requires(Options.indent > 0)
{
  put("\n");
  for (std::size_t i = 0; i < depth_; ++i)
    put(std::string_view("          ", Options.indent));
}

template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::after_value() noexcept {
  if (depth_ == 0)
    done_ = true;
  else
    need_comma_ = true;
}

template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::write_scalar(std::string_view text) noexcept {
  before_value();
  put(text);
  after_value();
}

template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::open(bool object, char bracket) noexcept {
  before_value();
  VTR_ASSERT(depth_ < max_depth);
  const std::uint64_t bit = std::uint64_t{1} << (depth_ % 64);
  if (object)
    kinds_[depth_ / 64] |= bit;
  else
    kinds_[depth_ / 64] &= ~bit;
  ++depth_;
  need_comma_ = false;
  put(std::string_view(&bracket, 1));
}

template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::close(bool object, char bracket) noexcept {
  VTR_ASSERT(depth_ > 0 && top_is_object() == object); // closes what is open
  VTR_ASSERT(!after_key_);                             // no member name without its value
  if constexpr (Options.indent > 0) {
    --depth_;
    if (need_comma_) // an empty one stays on its line: [] and {}
      new_line();
    put(std::string_view(&bracket, 1));
  } else {
    put(std::string_view(&bracket, 1));
    --depth_;
  }
  after_value();
}

template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::begin_object() noexcept {
  open(true, '{');
}

template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::end_object() noexcept {
  close(true, '}');
}

template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::begin_array() noexcept {
  open(false, '[');
}

template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::end_array() noexcept {
  close(false, ']');
}

template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::key(std::string_view name) noexcept {
  VTR_ASSERT(depth_ > 0 && top_is_object()); // member names only in an object
  VTR_ASSERT(!after_key_);                   // the previous member has its value
  if (need_comma_)
    put(",");
  if constexpr (Options.indent > 0)
    new_line();
  write_string(name);
  put(Options.indent > 0 ? std::string_view(": ") : std::string_view(":"));
  after_key_ = true; // need_comma_ stays: the value's after_value() (or close()) sets it
}

template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::value(std::string_view text) noexcept {
  before_value();
  write_string(text);
  after_value();
}

// `text` in quotes: runs of bytes that need no escape are written as they are, each
// other byte as its escape; UTF-8 sequences are checked whole.
template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::write_string(std::string_view text) noexcept {
  put("\"");
  const char* run = text.data(); // the first byte not yet written
  const char* at = run;
  const char* const end = text.data() + text.size();
  while (at < end) {
    const auto byte = static_cast<unsigned char>(*at);
    if (byte >= 0x20 && byte != '"' && byte != '\\' && byte < 0x80) {
      ++at;
      continue;
    }
    if (byte >= 0x80) {
      const std::size_t n = detail::utf8_sequence_length(
          reinterpret_cast<const unsigned char*>(at), reinterpret_cast<const unsigned char*>(end));
      if (n == 0) {
        fail(error::invalid_utf8);
        return;
      }
      at += n;
      continue;
    }
    put(std::string_view(run, static_cast<std::size_t>(at - run)));
    char escape[6];
    put(std::string_view(escape, detail::escape_of(byte, escape)));
    run = ++at;
  }
  put(std::string_view(run, static_cast<std::size_t>(at - run)));
  put("\"");
}

template <sink Sink, writer_options Options>
  requires(Options.valid())
template <detail::number T>
void basic_writer<Sink, Options>::value(T n) noexcept {
  char reversed[20];
  int count = 0;
  bool negative = false;
  // The magnitude as unsigned, computed without overflowing T at its minimum.
  auto magnitude = static_cast<std::make_unsigned_t<T>>(n);
  if constexpr (std::is_signed_v<T>) {
    negative = n < 0;
    if (negative)
      magnitude = static_cast<std::make_unsigned_t<T>>(0u - magnitude);
  }
  std::uint64_t m = magnitude;
  do {
    reversed[count++] = static_cast<char>('0' + m % 10);
    m /= 10;
  } while (m > 0);
  char text[21];
  std::size_t length = 0;
  if (negative)
    text[length++] = '-';
  while (count > 0)
    text[length++] = reversed[--count];
  write_scalar(std::string_view(text, length));
}

template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::value(double d) noexcept {
  constexpr std::uint64_t exponent_mask = 0x7ff0000000000000u;
  if ((std::bit_cast<std::uint64_t>(d) & exponent_mask) == exponent_mask) {
    before_value(); // the structure stays checked; the value is refused
    fail(error::not_finite);
    after_value();
    return;
  }
  char text[charconv::max_double_chars];
  const std::size_t length = charconv::format_double(d, text);
  write_scalar(std::string_view(text, length));
}

template <sink Sink, writer_options Options>
  requires(Options.valid())
void basic_writer<Sink, Options>::single(float f) noexcept {
  constexpr std::uint32_t exponent_mask = 0x7f800000u;
  if ((std::bit_cast<std::uint32_t>(f) & exponent_mask) == exponent_mask) {
    before_value();
    fail(error::not_finite);
    after_value();
    return;
  }
  char text[charconv::max_float_chars];
  const std::size_t length = charconv::format_float(f, text);
  write_scalar(std::string_view(text, length));
}

} // namespace vtr::json
