// The bodies of read.hpp.
#pragma once

#include <vtr/json/detail/utf8.hpp>
#include <vtr/json/read.hpp>

namespace vtr::json {
namespace detail {

// A store of one piece, in a string: for the pointer of a refusal, all that is stored when a
// type owns what it holds.
class string_store_of {
public:
  explicit string_store_of(std::string& out) noexcept : out_(&out) {}
  void* allocate(std::size_t bytes, std::size_t /*align*/) noexcept {
    try {
      out_->resize(bytes);
      return out_->data();
    } catch (...) { // the refusal then has no pointer
      return nullptr;
    }
  }

private:
  std::string* out_;
};

} // namespace detail

inline mistake::mistake(std::string_view text, const read_failure& why)
    : code(why.code), offset(why.offset), pointer(why.pointer) {
  const place at = place_of(text, why.offset);
  line = at.line;
  column = at.column;
}

template <class T>
std::expected<T, mistake> read(std::string_view text) {
  detail::check_one_call<T>();
  if constexpr (readable<T> && owning<T>) {
    std::string pointer;
    detail::string_store_of store(pointer);
    auto got = read<T>(text, store);
    if (!got.has_value())
      return std::unexpected(mistake(text, got.error()));
    return static_cast<T&&>(*got);
  }
}

template <class T>
std::expected<T, mistake> read_at(std::string_view text, std::string_view pointer) {
  detail::check_one_call<T>();
  if constexpr (readable<T> && owning<T>) {
    detail::seeker<T> way(text, pointer);
    if (!way.seek())
      return std::unexpected(way.why());
    auto got = way.take();
    if (got.has_value() && !way.finish())
      return std::unexpected(way.why());
    return got;
  }
}

namespace detail {

template <class T, std::size_t Above>
seeker<T, Above>::seeker(std::string_view text, std::string_view pointer)
    : text_(text), pointer_(pointer), in_(text) {
  names_nothing_ = !pointer.empty() && pointer.front() != '/';
  for (std::size_t i = 0; i < pointer.size() && !names_nothing_; ++i) {
    if (pointer[i] == '/') {
      names_.emplace_back();
    } else if (pointer[i] != '~') {
      names_.back() += pointer[i];
    } else {
      ++i;
      names_nothing_ = i == pointer.size() || (pointer[i] != '0' && pointer[i] != '1');
      if (!names_nothing_)
        names_.back() += pointer[i] == '0' ? '~' : '/';
    }
  }
}

// An array's index as RFC 6901 4 writes it, "0" or digits that begin with another;
// `no_limit`, which no text has so many elements for, when `name` is none.
constexpr std::size_t index_of(std::string_view name) noexcept {
  if (name.empty() || (name.size() > 1 && name[0] == '0'))
    return no_limit;
  std::size_t index = 0;
  for (const char c : name) {
    if (!is_digit(c) || index > (no_limit - 9) / 10)
      return no_limit;
    index = index * 10 + static_cast<std::size_t>(c - '0');
  }
  return index;
}

template <class T, std::size_t Above>
bool seeker<T, Above>::missing(std::size_t offset) {
  if (finish()) { // else what is wrong with the text comes first
    missing_ = true;
    missing_at_ = offset;
  }
  return false;
}

template <class T, std::size_t Above>
bool seeker<T, Above>::seek() {
  token now = in_.next();
  if (names_nothing_) {
    names_.clear();
    (void)in_.skip();
    return missing(0);
  }
  for (const std::string& name : names_) {
    const std::size_t here = in_.offset();
    if (now == token::begin_object) {
      for (;;) {
        now = in_.next();
        if (now == token::error)
          return false;
        if (now == token::end_object)
          return missing(here);
        if (raw_equals(in_.text(), name))
          break;
        (void)in_.skip(); // an error comes again with the next token
      }
      now = in_.next();
    } else if (now == token::begin_array) {
      const std::size_t index = index_of(name);
      for (std::size_t at = 0;; ++at) {
        now = in_.next();
        if (now == token::error)
          return false;
        if (now == token::end_array)
          return missing(here);
        if (at == index)
          break;
        (void)in_.skip();
      }
    } else {
      return now != token::error && missing(here);
    }
  }
  return now != token::error;
}

template <class T, std::size_t Above>
std::expected<T, mistake> seeker<T, Above>::take() {
  std::string pointer;
  string_store_of store(pointer);
  auto got = binder<T, string_store_of, reader_type&>(in_, store).run_here();
  if (!got.has_value())
    return std::unexpected(mistake(text_, got.error()));
  return static_cast<T&&>(*got);
}

// Behind the value only containers on the way are open, one for each name: every other is
// skipped as it begins.
template <class T, std::size_t Above>
bool seeker<T, Above>::finish() {
  for (;;) {
    const token t = in_.next();
    if (t == token::end)
      return true;
    if (t == token::error)
      return false;
    if (t == token::key && raw_equals(in_.text(), names_[in_.depth() - 1])) {
      again_ = true;
      return false;
    }
    (void)in_.skip();
  }
}

template <class T, std::size_t Above>
mistake seeker<T, Above>::why() {
  if (missing_) {
    mistake is(text_, {error::missing_member, missing_at_, pointer_, false});
    return is;
  }
  std::size_t room = 0;
  for (const path_element& step : in_.path())
    room += 1 + (step.is_index() ? 20 : 2 * step.key.size());
  std::string pointer(room, '\0');
  const auto written = format_pointer(in_.path(), pointer);
  return {text_,
          {again_ ? error::duplicate_member : *in_.failure(), in_.offset(),
           written.value_or(std::string_view()), false}};
}

// The code point that begins at `at` as an `explain` shows it: itself, a space for a tab, or
// "?" for a control, a mark that turns or hides text, and a byte that is no UTF-8. `at`
// moves behind it.
inline std::string_view printable(std::string_view text, std::size_t& at) noexcept {
  const auto* const p = reinterpret_cast<const unsigned char*>(text.data() + at);
  const std::size_t length =
      *p < 0x80 ? 1
                : utf8_sequence_length(
                      p, reinterpret_cast<const unsigned char*>(text.data() + text.size()));
  const std::string_view shown = text.substr(at, length == 0 ? 1 : length);
  at += shown.size();
  if (*p == '\t')
    return " ";
  if (length == 0 || *p < 0x20 || *p == 0x7f)
    return "?";
  if (length == 2) {
    const unsigned point = (p[0] & 0x1fu) << 6 | (p[1] & 0x3fu);
    if (point < 0xa0 || point == 0xad || point == 0x61c)
      return "?";
  } else if (length == 3) {
    const unsigned point = (p[0] & 0x0fu) << 12 | (p[1] & 0x3fu) << 6 | (p[2] & 0x3fu);
    if ((point >= 0x200b && point <= 0x200f) || (point >= 0x2028 && point <= 0x202e) ||
        (point >= 0x2060 && point <= 0x206f) || point == 0xfeff)
      return "?";
  }
  return shown;
}

} // namespace detail

template <class T>
typename each<T>::iterator each<T>::begin() {
  if (state_ == state::fresh)
    step();
  return iterator(*this);
}

template <class T>
void each<T>::end_with(mistake why) {
  now_ = std::unexpected(static_cast<mistake&&>(why));
  state_ = state::last;
}

template <class T>
void each<T>::step() {
  if (state_ == state::last || state_ == state::done) {
    state_ = state::done;
    return;
  }
  if (state_ == state::fresh) {
    if (!way_.seek())
      return end_with(way_.why());
    if (way_.in().current() != token::begin_array) {
      way_.in().refuse(error::wrong_type);
      return end_with(way_.why());
    }
    state_ = state::element;
  }
  const token t = way_.in().next();
  if (t == token::error)
    return end_with(way_.why());
  if (t == token::end_array) {
    if (!way_.finish())
      return end_with(way_.why());
    state_ = state::done;
    return;
  }
  now_ = way_.take();
  if (!now_.has_value())
    state_ = state::last;
}

[[gnu::cold]] inline std::string explain(std::string_view text, const mistake& why) {
  constexpr std::size_t most = 72;   // characters shown of the line, and of the pointer
  constexpr std::size_t before = 48; // of them in front of the mark, when the line is longer
  std::string out = std::to_string(why.line) + ":" + std::to_string(why.column) + ": ";
  out += describe(read_failure{why.code, why.offset, {}, false});
  if (!why.names.empty()) {
    out += ' ';
    out += why.names;
  }
  if (!why.pointer.empty()) {
    out += " (";
    std::size_t at = 0;
    for (std::size_t n = 0; n < most && at < why.pointer.size(); ++n)
      out += detail::printable(why.pointer, at);
    out += at < why.pointer.size() ? "...)" : ")";
  }

  const std::size_t offset = why.offset < text.size() ? why.offset : text.size();
  std::size_t begin = offset;
  while (begin > 0 && text[begin - 1] != '\n')
    --begin;
  std::size_t end = text.find('\n', offset);
  end = end == std::string_view::npos ? text.size() : end;
  if (end > begin && end > offset && text[end - 1] == '\r')
    --end;
  const std::string_view line = text.substr(begin, end - begin);
  const std::size_t mark = offset - begin;
  if (line.empty()) // the place says it all
    return out;

  std::size_t at = 0;
  std::size_t ahead = 0; // characters of the line in front of the mark
  while (at < mark) {
    (void)detail::printable(line, at);
    ++ahead;
  }
  std::size_t skipped = ahead > before ? ahead - before : 0;
  ahead -= skipped;
  at = 0;
  for (; skipped > 0; --skipped)
    (void)detail::printable(line, at);
  out += "\n  ";
  for (std::size_t n = 0; n < most && at < line.size(); ++n)
    out += detail::printable(line, at);
  out += "\n  ";
  out.append(ahead, ' ');
  out += '^';
  return out;
}

} // namespace vtr::json
