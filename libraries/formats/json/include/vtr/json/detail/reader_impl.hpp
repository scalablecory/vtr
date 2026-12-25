// The reader's template bodies (reader.hpp).
#pragma once

#include <vtr/json/detail/utf8.hpp>
#include <vtr/json/number.hpp>
#include <vtr/json/reader.hpp>
#include <vtr/json/string.hpp>

namespace vtr::json {

template <reader_options Options>
  requires(Options.valid())
token basic_reader<Options>::fail(error e, const char* where) noexcept {
  failure_ = e;
  token_begin_ = where;
  text_ = {};
  current_ = token::error;
  state_ = state::finished;
  return token::error;
}

template <reader_options Options>
  requires(Options.valid())
token basic_reader<Options>::fail_between(error e) noexcept {
  if constexpr (Options.track_path)
    path_[depth_ - 1] = {.key = {}, .index = no_index}; // path() then names the container
  return fail(e, pos_);
}

template <reader_options Options>
  requires(Options.valid())
void basic_reader<Options>::skip_whitespace() noexcept {
  while (pos_ < end_ && (*pos_ == ' ' || *pos_ == '\n' || *pos_ == '\r' || *pos_ == '\t'))
    ++pos_;
}

template <reader_options Options>
  requires(Options.valid())
token basic_reader<Options>::next() noexcept {
  if (state_ == state::finished)
    return current_;
  skip_whitespace();
  token_begin_ = pos_;
  switch (state_) {
  case state::finished:
    return current_;
  case state::value:
    return read_value();
  case state::first_in_array:
    if (pos_ < end_ && *pos_ == ']')
      return close(token::end_array);
    return read_value();
  case state::first_in_object:
    if (pos_ < end_ && *pos_ == '}')
      return close(token::end_object);
    return read_key();
  case state::member_name:
    return read_key();
  case state::colon:
    if (pos_ == end_)
      return fail(error::unexpected_end, pos_);
    if (*pos_ != ':')
      return fail(error::unexpected_character, pos_);
    ++pos_;
    skip_whitespace();
    token_begin_ = pos_;
    return read_value();
  case state::after_value: {
    if (pos_ == end_)
      return fail_between(error::unexpected_end);
    const char c = *pos_;
    const bool object = top_is_object();
    if (c == ',') {
      ++pos_;
      skip_whitespace();
      token_begin_ = pos_;
      return object ? read_key() : read_value();
    }
    if (c == (object ? '}' : ']'))
      return close(object ? token::end_object : token::end_array);
    return fail_between(error::unexpected_character);
  }
  case state::top_done:
    if (pos_ != end_)
      return fail(error::trailing_content, pos_);
    text_ = {};
    current_ = token::end;
    state_ = state::finished;
    return token::end;
  }
  return fail(error::unexpected_character, pos_); // not reached: every state returns
}

template <reader_options Options>
  requires(Options.valid())
token basic_reader<Options>::read_value() noexcept {
  if constexpr (Options.track_path) {
    if (depth_ > 0 && !top_is_object()) { // the next element of an array
      path_element& level = path_[depth_ - 1];
      level.index = level.index == no_index ? 0 : level.index + 1;
    }
  }
  if (pos_ == end_)
    return fail(error::unexpected_end, pos_);
  switch (*pos_) {
  case '{':
    return open(true, token::begin_object);
  case '[':
    return open(false, token::begin_array);
  case '"':
    return read_string(token::string);
  case 't':
    return read_literal("true", token::literal_true);
  case 'f':
    return read_literal("false", token::literal_false);
  case 'n':
    return read_literal("null", token::null);
  default:
    if (*pos_ == '-' || detail::is_digit(*pos_))
      return read_number();
    return fail(error::unexpected_character, pos_);
  }
}

template <reader_options Options>
  requires(Options.valid())
token basic_reader<Options>::read_key() noexcept {
  if constexpr (Options.track_path)
    path_[depth_ - 1] = path_element{{}, no_index};
  if (pos_ == end_)
    return fail(error::unexpected_end, pos_);
  if (*pos_ != '"')
    return fail(error::unexpected_character, pos_);
  const token t = read_string(token::key);
  if constexpr (Options.track_path) {
    if (t == token::key)
      path_[depth_ - 1].key = text_;
  }
  return t;
}

// From the opening quote at pos_: validates up to the closing quote (escapes, UTF-8, no
// raw control characters) and hands out the contents.
template <reader_options Options>
  requires(Options.valid())
token basic_reader<Options>::read_string(token kind) noexcept {
  const char* p = pos_ + 1;
  bool escaped = false;
  for (;;) {
    if (p == end_)
      return fail(error::unexpected_end, p);
    const auto c = static_cast<unsigned char>(*p);
    if (c == '"')
      break;
    if (c == '\\') {
      const auto e = detail::parse_escape(p, end_);
      if (!e.has_value())
        return fail(e.error(), p);
      escaped = true;
      p += e->length;
      continue;
    }
    if (c < 0x20)
      return fail(error::control_character, p);
    if (c < 0x80) {
      ++p;
      continue;
    }
    const std::size_t n = detail::utf8_sequence_length(
        reinterpret_cast<const unsigned char*>(p), reinterpret_cast<const unsigned char*>(end_));
    if (n == 0)
      return fail(error::invalid_utf8, p);
    p += n;
  }
  text_ = std::string_view(pos_ + 1, static_cast<std::size_t>(p - (pos_ + 1)));
  escaped_ = escaped;
  pos_ = p + 1;
  current_ = kind;
  if (kind == token::key)
    state_ = state::colon;
  else
    value_done();
  return kind;
}

template <reader_options Options>
  requires(Options.valid())
token basic_reader<Options>::read_number() noexcept {
  const detail::number_extent extent =
      detail::scan_number(std::string_view(pos_, static_cast<std::size_t>(end_ - pos_)));
  if (extent.end == 0)
    return fail(error::invalid_number, pos_);
  text_ = std::string_view(pos_, extent.end);
  pos_ += extent.end;
  // The text ends inside an array or object: this may be the beginning of a longer number.
  if (pos_ == end_ && depth_ > 0)
    return fail_between(error::unexpected_end);
  current_ = token::number;
  value_done();
  return token::number;
}

template <reader_options Options>
  requires(Options.valid())
token basic_reader<Options>::read_literal(std::string_view word, token kind) noexcept {
  const auto left = static_cast<std::size_t>(end_ - pos_);
  for (std::size_t i = 0; i < word.size(); ++i) {
    if (i == left)
      return fail(error::unexpected_end, pos_ + i);
    if (pos_[i] != word[i])
      return fail(error::unexpected_character, pos_ + i);
  }
  text_ = std::string_view(pos_, word.size());
  pos_ += word.size();
  current_ = kind;
  value_done();
  return kind;
}

template <reader_options Options>
  requires(Options.valid())
token basic_reader<Options>::open(bool object, token kind) noexcept {
  if (depth_ == max_depth)
    return fail(error::too_deep, pos_);
  const std::uint64_t bit = std::uint64_t{1} << (depth_ % 64);
  if (object)
    kinds_[depth_ / 64] |= bit;
  else
    kinds_[depth_ / 64] &= ~bit;
  if constexpr (Options.track_path)
    path_[depth_] = path_element{{}, no_index};
  ++depth_;
  text_ = std::string_view(pos_, 1);
  ++pos_;
  current_ = kind;
  state_ = object ? state::first_in_object : state::first_in_array;
  return kind;
}

template <reader_options Options>
  requires(Options.valid())
token basic_reader<Options>::close(token kind) noexcept {
  --depth_;
  text_ = std::string_view(pos_, 1);
  ++pos_;
  current_ = kind;
  value_done();
  return kind;
}

template <reader_options Options>
  requires(Options.valid())
token basic_reader<Options>::skip() noexcept {
  token t = current_;
  if (t == token::key) {
    t = next();
    if (t != token::begin_object && t != token::begin_array)
      return t;
  }
  if (t != token::begin_object && t != token::begin_array)
    return t;
  const std::size_t outer = depth_ - 1;
  for (;;) {
    t = next();
    if (t == token::error)
      return t;
    if ((t == token::end_object || t == token::end_array) && depth_ == outer)
      return t;
  }
}

template <reader_options Options>
  requires(Options.valid())
bool basic_reader<Options>::find(std::string_view name) noexcept {
  if (next() != token::begin_object)
    return false;
  while (next() == token::key) {
    if (raw_equals(text_, name))
      return true;
    if (skip() == token::error)
      return false;
  }
  return false;
}

template <reader_options Options>
  requires(Options.valid())
bool basic_reader<Options>::more() const noexcept {
  if (state_ == state::finished || state_ == state::top_done)
    return false;
  if (state_ != state::first_in_array && state_ != state::first_in_object &&
      state_ != state::after_value)
    return true; // a value or a name is due, whatever comes
  const char* p = pos_;
  while (p < end_ && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t'))
    ++p;
  return p == end_ || *p != (top_is_object() ? '}' : ']');
}

template <reader_options Options>
  requires(Options.valid())
void basic_reader<Options>::refuse(error why) noexcept {
  if (current_ != token::error)
    (void)fail(why, token_begin_);
}

template <reader_options Options>
  requires(Options.valid())
std::expected<std::string_view, error>
basic_reader<Options>::string_value(std::span<char> out) const noexcept {
  if (!escaped_ || (current_ != token::key && current_ != token::string))
    return text_;
  return unescape(text_, out);
}

} // namespace vtr::json
