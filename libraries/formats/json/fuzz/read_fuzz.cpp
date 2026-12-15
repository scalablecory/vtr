// Fuzzes the reader with any bytes as a JSON text, and checks what it hands out:
// - it ends (end or error) within one token per input byte, plus one;
// - each string and member name decodes into a buffer of exactly its raw size, to
//   well-formed UTF-8 that `raw_equals` matches;
// - each number converts as glibc's strtod and strtoll read it;
// - the path formats as a JSON Pointer;
// - `skip()` at a key or begin the first byte chooses returns the token a full read ends
//   the value with, at the depth it started from, and the token after it matches too;
// - a text read through to the end, written again token by token by the writer, reads
//   back to the same tokens, strings and numbers.
// Nothing here throws: the reader, conversions and writer return values.
#include <bit>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/json/detail/utf8.hpp>
#include <vtr/json/number.hpp>
#include <vtr/json/pointer.hpp>
#include <vtr/json/reader.hpp>
#include <vtr/json/string.hpp>
#include <vtr/json/writer.hpp>

using namespace vtr::json;

namespace {

void check(bool ok) {
  if (!ok)
    __builtin_trap();
}

// One token as a comparable record: its kind and decoded string or number value.
struct item {
  token kind;
  std::string text;
  bool operator==(const item&) const = default;
};

bool well_formed(std::string_view s) {
  const auto* p = reinterpret_cast<const unsigned char*>(s.data());
  const auto* end = p + s.size();
  while (p < end) {
    const std::size_t n = vtr::json::detail::utf8_sequence_length(p, end);
    if (n == 0)
      return false;
    p += n;
  }
  return true;
}

// The number's value as text both sides agree on: an integer's digits (a whole double
// in int64's range counts as one, since the writer writes "1.0" back as "1"), else a double's
// bits, else "x" (out of every range).
std::string number_key(std::string_view text) {
  if (const auto i = to_integer<std::int64_t>(text); i.has_value())
    return "i" + std::to_string(*i);
  const auto d = to_double(text);
  if (!d.has_value())
    return "x";
  constexpr double two_63 = 9223372036854775808.0;
  if (*d >= -two_63 && *d < two_63 && *d == static_cast<double>(static_cast<std::int64_t>(*d)))
    return "i" + std::to_string(static_cast<std::int64_t>(*d));
  return "d" + std::to_string(std::bit_cast<std::uint64_t>(*d));
}

void check_number(std::string_view text) {
  const std::string copy(text);
  const auto d = to_double(text);
  const double reference = std::strtod(copy.c_str(), nullptr);
  if (d.has_value())
    check(std::bit_cast<std::uint64_t>(*d) == std::bit_cast<std::uint64_t>(reference));
  else
    check(d.error() == error::out_of_range && reference - reference != 0); // infinite
  const auto i = to_integer<std::int64_t>(text);
  if (i.has_value()) {
    errno = 0;
    const long long ll = std::strtoll(copy.c_str(), nullptr, 10);
    check(errno == 0 && ll == *i);
  }
}

template <class Reader>
std::vector<item> read_items(std::string_view text, bool& ended) {
  Reader r(text);
  std::vector<item> items;
  std::vector<char> buf;
  for (std::size_t steps = 0;; ++steps) {
    check(steps <= text.size() + 1);
    const token t = r.next();
    if constexpr (requires { r.path(); }) {
      std::vector<char> pointer(4096);
      (void)format_pointer(r.path(), pointer);
    }
    if (t == token::end || t == token::error) {
      ended = t == token::end;
      check(ended != r.failure().has_value());
      return items;
    }
    std::string value;
    if (t == token::key || t == token::string) {
      buf.assign(r.text().size(), 0);
      const auto s = r.string_value(buf);
      check(s.has_value() && well_formed(*s) && raw_equals(r.text(), *s));
      value.assign(*s);
    } else if (t == token::number) {
      check_number(r.text());
      value = number_key(r.text());
    }
    items.push_back({t, value});
  }
}

// Reads `text` again up to its `at`th token (a key or a begin), skips from there, and
// checks the skip against the full read `items` (which `ended` or failed after its last
// item): the token it returns, the depth after it, and the token after that.
template <class Reader>
void check_skip(std::string_view text, const std::vector<item>& items, bool ended, std::size_t at) {
  // Where the skipped value ends in `items`: a key's scalar value, or the matching end.
  std::size_t last = at;
  if (items[at].kind == token::key && last + 1 < items.size() &&
      items[last + 1].kind != token::begin_object && items[last + 1].kind != token::begin_array)
    ++last;
  else {
    if (items[at].kind == token::key)
      ++last; // the value's begin, or past the items when the text ends after the key
    for (std::size_t open = 0; last < items.size(); ++last) {
      const token kind = items[last].kind;
      if (kind == token::begin_object || kind == token::begin_array)
        ++open;
      else if ((kind == token::end_object || kind == token::end_array) && --open == 0)
        break;
    }
  }
  Reader r(text);
  for (std::size_t i = 0; i <= at; ++i)
    check(r.next() == items[i].kind);
  const std::size_t depth_after =
      items[at].kind == token::key ? r.depth() : r.depth() - 1; // the begin's own level closes
  const token skipped = r.skip();
  if (last >= items.size()) { // the full read failed inside the skipped value
    check(!ended && skipped == token::error);
    return;
  }
  check(skipped == items[last].kind);
  check(r.depth() == depth_after);
  const token after = r.next();
  if (last + 1 < items.size())
    check(after == items[last + 1].kind);
  else
    check(after == (ended ? token::end : token::error));
}

// Writes `items` back as JSON; returns the text.
std::string rewrite(const std::vector<item>& items) {
  // Room for the worst case: every decoded byte escaped as \u00XX, a number as long as a
  // double's text, and punctuation.
  std::size_t room = 64;
  for (const item& it : items)
    room += 32 + 6 * it.text.size();
  std::string out(room, '\0');
  basic_writer<buffer_sink, writer_options{.max_depth = 4096}> w{buffer_sink{out}};
  for (const item& it : items) {
    switch (it.kind) {
    case token::begin_object:
      w.begin_object();
      break;
    case token::end_object:
      w.end_object();
      break;
    case token::begin_array:
      w.begin_array();
      break;
    case token::end_array:
      w.end_array();
      break;
    case token::key:
      w.key(it.text);
      break;
    case token::string:
      w.value(std::string_view(it.text));
      break;
    case token::number:
      if (it.text[0] == 'i')
        w.value(std::strtoll(it.text.c_str() + 1, nullptr, 10));
      else if (it.text[0] == 'd')
        w.value(std::bit_cast<double>(std::strtoull(it.text.c_str() + 1, nullptr, 10)));
      else
        w.null(); // a number out of every range: not rewritten
      break;
    case token::literal_true:
      w.value(true);
      break;
    case token::literal_false:
      w.value(false);
      break;
    case token::null:
      w.null();
      break;
    default:
      break;
    }
  }
  check(w.complete());
  return std::string(w.out().view());
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  // The text on the heap at exactly its size, so ASan sees a read past its end.
  const std::vector<char> text(data, data + size);
  const std::string_view view(text.data(), text.size());
  bool ended = false;
  using deep_reader = basic_reader<reader_options{.max_depth = 4096, .track_path = true}>;
  const std::vector<item> items = read_items<deep_reader>(view, ended);
  // Skip at the key or begin the first byte chooses (counted among those tokens).
  std::vector<std::size_t> skippable;
  for (std::size_t i = 0; i < items.size(); ++i)
    if (items[i].kind == token::key || items[i].kind == token::begin_object ||
        items[i].kind == token::begin_array)
      skippable.push_back(i);
  if (!skippable.empty())
    check_skip<deep_reader>(view, items, ended, skippable[data[0] % skippable.size()]);
  bool shallow_ended = false;
  (void)read_items<reader>(view, shallow_ended);
  if (!ended)
    return 0;
  bool again_ended = false;
  const std::string again = rewrite(items);
  std::vector<item> reread =
      read_items<basic_reader<reader_options{.max_depth = 4096}>>(again, again_ended);
  check(again_ended);
  // Numbers out of every range were written as null; compare with that in mind.
  std::vector<item> expected = items;
  for (item& it : expected)
    if (it.kind == token::number && it.text == "x")
      it = {token::null, ""};
  check(reread == expected);
  return 0;
}
