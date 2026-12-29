#include <algorithm>
#include <cstring>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/memcached/wire.hpp>

namespace vtr::memcached {

namespace {

// Puts words into a line that has the room.
class line_writer {
public:
  explicit line_writer(std::span<char> room) noexcept : room_(room) {}
  void add(std::string_view text) noexcept {
    std::ranges::copy(text, room_.data() + size_);
    size_ += text.size();
  }
  void add(std::uint64_t number) noexcept {
    size_ += charconv::format_integer(number, room_.subspan(size_));
  }
  [[nodiscard]] std::string_view line() const noexcept { return {room_.data(), size_}; }

private:
  std::span<char> room_;
  std::size_t size_ = 0;
};

// Takes the first word off `line`; empty when there is none, or behind a second blank.
std::string_view next_word(std::string_view& line) noexcept {
  const std::size_t end = std::min(line.find(' '), line.size());
  const std::string_view word = line.substr(0, end);
  line.remove_prefix(std::min(end + 1, line.size()));
  return word;
}

struct code {
  std::string_view word;
  answer::kind what;
};
constexpr code codes[] = {
    {"HD", answer::kind::done},       {"EN", answer::kind::missing},
    {"NF", answer::kind::not_found},  {"NS", answer::kind::not_kept},
    {"EX", answer::kind::not_kept},   {"MN", answer::kind::alive},
    {"VA", answer::kind::value},      {"SERVER_ERROR", answer::kind::refused},
    {"ERROR", answer::kind::crowded}, // with the words below alone
};
constexpr std::string_view crowded_words = "Too many open connections";

constexpr answer broken{.what = answer::kind::broken};

// What the flags of an answer say. Those that this does not know belong to what it never asks
// for, or to what another program did with the entry.
struct flags {
  std::optional<std::uint32_t> number;
  std::optional<std::uint64_t> token;
  std::string_view key;
  bool to_be_filled = false; // by whom this is answered
  bool being_filled = false; // by somebody else

  // False: one of them makes no sense, or comes twice.
  bool read(std::string_view words) noexcept {
    while (!words.empty()) {
      const std::string_view word = next_word(words);
      const std::string_view rest = word.substr(std::min<std::size_t>(word.size(), 1));
      if (word.starts_with('O') && !number_from(rest, number))
        return false;
      if (word.starts_with('c') && !number_from(rest, token))
        return false;
      if (word.starts_with('k') && !std::exchange(key, rest).empty())
        return false;
      to_be_filled |= word == "W";
      being_filled |= word == "Z";
    }
    return true;
  }

private:
  template <class T>
  static bool number_from(std::string_view digits, std::optional<T>& out) noexcept {
    const auto value = charconv::to_integer<T>(digits);
    if (!value || out)
      return false;
    out = *value;
    return true;
  }
};

} // namespace

std::string_view write_head(const command& what, std::span<char, most_command> room) noexcept {
  line_writer out(room);
  if (what.what == command::kind::alive) {
    out.add("mn\r\n");
    return out.line();
  }
  VTR_ASSERT(good_key(what.key));
  const std::uint32_t seconds = std::min(what.seconds, most_seconds);
  switch (what.what) {
  case command::kind::get:
    out.add("mg ");
    out.add(what.key);
    out.add(" k v");
    if (seconds != 0) {
      out.add(" c N");
      out.add(seconds);
    }
    break;
  case command::kind::fill:
    out.add("ms ");
    out.add(what.key);
    out.add(" ");
    out.add(what.value_size);
    out.add(" C");
    out.add(what.token);
    if (seconds != 0) {
      out.add(" T");
      out.add(seconds);
    }
    break;
  case command::kind::remove:
    out.add("md ");
    out.add(what.key);
    break;
  case command::kind::give_back:
    out.add("md ");
    out.add(what.key);
    out.add(" C");
    out.add(what.token);
    break;
  case command::kind::alive:
    break;
  }
  out.add(" O");
  out.add(what.number);
  out.add("\r\n");
  return out.line();
}

answer read_answer(std::span<const std::byte> bytes, std::size_t most_value) noexcept {
  const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  const std::size_t end = text.substr(0, most_line).find('\n');
  if (end == std::string_view::npos)
    return text.size() < most_line ? answer{} : broken;
  if (end == 0 || text[end - 1] != '\r')
    return broken;
  std::string_view line = text.substr(0, end - 1);
  const std::string_view word = next_word(line);
  const auto* const found = std::ranges::find(codes, word, &code::word);
  if (found == std::end(codes))
    return broken;
  answer out{.what = found->what, .size = end + 1};
  if (out.what == answer::kind::refused) // the server's own words follow
    return out;
  if (out.what == answer::kind::crowded)
    return line == crowded_words ? out : broken;
  std::uint32_t length = 0;
  if (out.what == answer::kind::value) {
    const auto told = charconv::to_integer<std::uint32_t>(next_word(line));
    if (!told || *told > most_server_value)
      return broken;
    length = *told;
  }
  flags said;
  if (!said.read(line))
    return broken;
  out.number = said.number;
  out.key = said.key;
  if (out.what != answer::kind::value)
    return out;
  out.size += std::uint64_t{length} + 2;
  if (length > most_value) {
    out.what = answer::kind::too_large;
    return out;
  }
  if (bytes.size() < out.size)
    return {.what = answer::kind::more, .size = out.size};
  if (text[end + 1 + length] != '\r' || text[end + 2 + length] != '\n')
    return broken;
  // An entry that waits for its value is an empty one with one of these.
  if (length == 0 && said.to_be_filled && said.token) {
    out.what = answer::kind::place;
    out.token = *said.token;
  } else if (length == 0 && (said.to_be_filled || said.being_filled)) {
    out.what = answer::kind::missing;
  } else {
    out.value = bytes.subspan(end + 1, length);
  }
  return out;
}

} // namespace vtr::memcached
